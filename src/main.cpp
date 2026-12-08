#include "core/quickshell.h"
#include "hyprbackend.h"
#include "hookinstaller.h"
#include "io/commandrouter.h"
#include "io/ipcserver.h"
#include "system/hardware.h"
#include "pipewire/audiobackend.h"
#include "shortcuts/globalshortcut.h"
#include "shortcuts/keyboardhook.h"
#include "staticplugins.h"
#include "v2/autostartv2.h"
#include "v2/autostartsettings.h"
#include "v2/crash.h"
#include "v2/envvars.h"
#include "v2/fonts.h"
#include "v2/paths.h"
#include "v2/startup.h"
#include "v2/explorermode.h"
#include "v2/system.h"
#include "v2/takeover.h"
#include "v2/takeoverstate.h"
#include "v2/wallpaper.h"
#include "v2/watchdog.h"
#include "wayland/panelwindow.h"
#include "wayland/reservationhub.h"
#include "windows/appiconprovider.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QMutex>
#include <QQmlApplicationEngine>
#include <QtQml/qqml.h>
#include <QStringList>
#include <QTimer>

#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <memory>
#include <string>

#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shobjidl.h>

// Partida (instância única já pega):
//   0. Só com --takeover: espera até 60 s o shell do Explorer existir (a tarefa do logon
//      pode disparar antes do Explorer do userinit); nunca lança o Explorer nessa espera.
//   1. Takeover::restoreStale(Startup): o que uma execução anterior deixou desligado.
//   2. Com --takeover: fecha o v1 (tamashi.exe --quit, até 10 s); se ele não sai,
//      segue SEM --takeover (a bandeja do v1 brigaria com o shell).
//   3. Gira o log e instala o marcador de queda (o que foi logado antes fica guardado
//      na memória e vai para o log novo); seedWallpaper logo depois, antes do watchdog
//      (um wallpaper em servidor fora do ar pode segurar a thread por dezenas de s).
//   4. O watchdog (WatchdogLink: tamashi2.exe --spawn-watchdog lança tamashi2-watchdog.exe
//      destacado; espera até 2 s ele ficar pronto). Depois do restore. Sem watchdog
//      pronto, nada de --takeover: uma queda deixaria o Explorer morto.
//   5. Takeover::engage() (só com --takeover), antes de qualquer janela ou engine: ele
//      pode segurar a thread principal por até ~40 s.
//   6. startHeartbeat() só depois que o engage voltou (o watchdog não conta travamento
//      antes do primeiro batimento). Fase STARTING (timeout de 150 s no watchdog) até o
//      primeiro tick do loop de eventos, que marca RUNNING (30 s).
//   7. Ligado: o ReservationHub recebe as áreas originais do takeover.json (as de antes
//      de fechar o Explorer); suppressTick() a cada 5 s (o poll do hub é dele, 1 s) e, no
//      mesmo ritmo, confere se o watchdog vive: morto = relança uma vez; falhou = desliga
//      o takeover (hook fora, área restaurada, Explorer religado) e segue sem ele.
//   8. O qs/shell.qml (a menos que --no-ui).
// Saída (aboutToQuit, --quit de outro processo, --quit-after, shell.qml que não carregou):
//   fecha as janelas → destrói a engine → hub restoreOriginalWorkAreas() (com o Explorer
//   ainda fora) → Takeover::release() (religa o Explorer) → panelAppBars::removeStale().
// Fim de sessão (WM_ENDSESSION TRUE, janela de topo escondida Tamashi2Session): hub
//   restoreOriginalWorkAreas() → Takeover::releaseForLogoff() (síncrono, sem religar o
//   Explorer); o Windows pode encerrar o processo logo depois.
// Argumentos: v2/startup.h (--takeover, --restore, --no-ui, --quit-after <ms>,
// --ipc-server), mais --quit, --crash-test[=modo], --watchdog <pid>,
// --spawn-watchdog <pid> e --ipc abaixo.
// IPC: com o shell carregado (ou --no-ui --ipc-server) o servidor do pipe
// v2::startup::ipcPipeName() atende `tamashi2.exe --ipc …` (compat/io/ipcserver.h).

// Janela só de mensagens: o --quit de outro processo acha esta por classe
// e manda WM_COPYDATA com dwData = kQuitMessage.
static constexpr ULONG_PTR kQuitMessage = 0x54324951; // "T2IQ"
static constexpr wchar_t kControlClass[] = L"Tamashi2Control";

static LRESULT CALLBACK controlProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COPYDATA) {
        const auto *data = reinterpret_cast<const COPYDATASTRUCT *>(lp);
        if (data && data->dwData == kQuitMessage) {
            QMetaObject::invokeMethod(qApp, [] { QCoreApplication::quit(); }, Qt::QueuedConnection);
            return TRUE;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Log em %LOCALAPPDATA%\Tamashi2\tamashi2.log: o exe é WIN32, sem console, e os
// avisos do QML só aparecem aqui. Cada subida gira o anterior para tamashi2.prev*.log
// (o log da execução que caiu sobrevive) e cada linha vai para o disco na hora.
// Antes de o arquivo abrir (restore e v1 vêm antes do giro) as linhas ficam em memória.
static QMutex g_logMutex;
static QFile *g_log = nullptr;
static QByteArray g_pendingLog;

static void logMessage(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    static const char *const kinds[] = { "debug", "warning", "critical", "fatal", "info" };
    const char *kind = type >= 0 && type < int(std::size(kinds)) ? kinds[type] : "?";
    QString line = QStringLiteral("%1 [%2] %3").arg(QTime::currentTime().toString(QStringLiteral("HH:mm:ss.zzz")),
                                                    QLatin1String(kind), msg);
    if (ctx.file && !msg.contains(QLatin1String(ctx.file)))
        line += QStringLiteral(" (%1:%2)").arg(QString::fromUtf8(ctx.file)).arg(ctx.line);
    line += u'\n';
    QMutexLocker lock(&g_logMutex);
    if (g_log) {
        g_log->write(line.toUtf8());
        g_log->flush();
    } else if (g_pendingLog.size() < 256 * 1024) {
        g_pendingLog += line.toUtf8();
    }
    OutputDebugStringW(reinterpret_cast<const wchar_t *>(line.utf16()));
}

// Gira e abre o log; descarrega nele o que foi logado antes.
static void openLog(QFile &log, const QString &state)
{
    log.setFileName(QDir(state).filePath(QStringLiteral("tamashi2.log")));
    // Se o log anterior não pôde ser girado (arquivo preso), acrescenta: nunca o apaga.
    const bool rotated = v2::crash::rotateLog(log.fileName());
    QMutexLocker lock(&g_logMutex);
    if (log.open(QIODevice::WriteOnly | (rotated ? QIODevice::Truncate : QIODevice::Append) | QIODevice::Text)) {
        log.write(g_pendingLog);
        log.flush();
        g_log = &log;
    }
    g_pendingLog.clear();
}

static void closeLog()
{
    // O message handler fica instalado (o hook de qFatal pega quedas no teardown);
    // só o arquivo sai de cena antes do QFile morrer.
    QMutexLocker lock(&g_logMutex);
    g_log = nullptr;
}

// Como o `//@ pragma DefaultEnv` do shell.qml: só define se ainda não houver valor.
static void defaultEnv(const char *name, const char *value)
{
    if (!qEnvironmentVariableIsSet(name))
        qputenv(name, value);
}

#pragma warning(push)
#pragma warning(disable : 4717) // recursão infinita de propósito
static int overflowStack(int depth)
{
    volatile char pad[4096];
    pad[0] = char(depth);
    return overflowStack(depth + 1) + pad[0];
}
#pragma warning(pop)

// --crash-test[=av|stack|abort|fatal]: só instala o handler e provoca a queda (testes
// do marcador). Não sobe engine, não pega o mutex nem mexe no Windows. Só roda com
// TAMASHI2_STATE_DIR definida, para nunca sobrescrever o marcador real.
static int crashTest(const char *mode)
{
    if (!qEnvironmentVariableIsSet("TAMASHI2_STATE_DIR")) {
        fprintf(stderr, "--crash-test recusado: defina TAMASHI2_STATE_DIR (pasta descartável)\n");
        OutputDebugStringW(L"tamashi2: --crash-test recusado sem TAMASHI2_STATE_DIR\n");
        return 2;
    }
    v2::crash::installCrashHandler(v2::stateDir());
    v2::crash::setDetail("crash-test");
    // Nenhum diálogo de erro do Windows segurando o processo do teste.
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (qstrcmp(mode, "stack") == 0)
        return overflowStack(0); // c00000fd
    if (qstrcmp(mode, "abort") == 0)
        std::abort();
    if (qstrcmp(mode, "fatal") == 0)
        qFatal("crash-test fatal");
    if (*mode && qstrcmp(mode, "av") != 0) {
        fprintf(stderr, "--crash-test: modo desconhecido %s\n", mode);
        return 2;
    }
    int *volatile target = nullptr;
    *target = 0x7A; // c0000005
    return 0;
}

// --quit: fecha a cópia aberta e espera ela sair. Código 0 = fechou ou não havia
// nenhuma aberta (não é erro); 2 = a cópia não respondeu/continua viva. Espera até
// 90 s (o mesmo que a fase EXITING do watchdog): com --takeover a saída garante o
// Explorer (encerrar o original que ficou, até 5 s; esperar o Winlogon, até 15 s; esperar
// um explorer.exe que já está subindo, até 20 s; só então launchExplorerShell, até ~15 s;
// mais o mutex de restore), e cortar antes daria 2 numa saída saudável.
static constexpr DWORD kQuitWaitMs = 90000;

static int quitRunning()
{
    int exitCode = 0;
    const HWND target = FindWindowExW(HWND_MESSAGE, nullptr, kControlClass, nullptr);
    if (target) {
        DWORD pid = 0;
        GetWindowThreadProcessId(target, &pid);
        COPYDATASTRUCT data{kQuitMessage, 0, nullptr};
        DWORD_PTR result = 0;
        if (!SendMessageTimeoutW(target, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 3000, &result))
            exitCode = 2;
        if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
            if (WaitForSingleObject(p, kQuitWaitMs) != WAIT_OBJECT_0)
                exitCode = 2;
            CloseHandle(p);
        } else {
            // Sem acesso ao processo (elevado): espera a janela de controle sumir.
            for (DWORD i = 0; i < kQuitWaitMs / 100 && IsWindow(target); ++i)
                Sleep(100);
            if (IsWindow(target))
                exitCode = 2;
        }
    }
    return exitCode;
}

// Saída do --ipc: o exe é WIN32 e nasce sem console. stdout/stderr já redirecionados
// (pipe, arquivo) são usados como vieram; senão escreve no console do processo pai
// (AttachConsole), se houver. cmd/PowerShell não esperam um exe WIN32 terminar, então
// no console interativo a saída pode aparecer depois do prompt; com redirecionamento
// (`| more`, `> arq`, QProcess) e no código de saída (`start /wait`) tudo chega certo.
static HANDLE ipcStdHandle(DWORD which)
{
    const HANDLE h = GetStdHandle(which);
    if (h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN)
        return h;
    static const HANDLE console = [] {
        if (!AttachConsole(ATTACH_PARENT_PROCESS))
            return INVALID_HANDLE_VALUE;
        return CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    }();
    return console;
}

static void ipcWrite(DWORD which, const QString &text)
{
    const HANDLE h = ipcStdHandle(which);
    if (h == INVALID_HANDLE_VALUE || text.isEmpty())
        return;
    DWORD mode = 0, written = 0;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, text.utf16(), DWORD(text.size()), &written, nullptr);
    } else {
        const QByteArray utf8 = text.toUtf8();
        WriteFile(h, utf8.constData(), DWORD(utf8.size()), &written, nullptr);
    }
}

// --ipc <alvo> <função> [args…] | --ipc show: cliente do servidor de IPC da instância
// aberta. Antes do mutex e sem QGuiApplication. Códigos: ipcserver.h (0/1/2/3).
static int ipcClient(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    v2::ipc::ClientIo io;
    io.out = [](const QString &s) { ipcWrite(STD_OUTPUT_HANDLE, s); };
    io.err = [](const QString &s) { ipcWrite(STD_ERROR_HANDLE, s); };
    return v2::ipc::runIpcClient(app.arguments().mid(2), v2::startup::ipcPipeName(), io);
}

// Servidor do --ipc; o alvo `selftest` só com o sistema falso e TAMASHI2_IPC_SELFTEST=1
// (teste de ponta a ponta com --no-ui). Elevado (ISystem::isElevated, lido no main): sem
// servidor — um processo comum do mesmo usuário poderia comandar o shell elevado.
static bool g_elevated = false;

struct IpcService {
    v2::ipc::IpcServer server{v2::startup::ipcPipeName()};
    std::unique_ptr<v2::ipc::SelfTestHandler> selftest;

    IpcService()
    {
        if (g_elevated) {
            qWarning("ipc: processo elevado; servidor do --ipc não sobe");
            return;
        }
        if (v2::sys::usingFakeSystem() && qEnvironmentVariableIntValue("TAMASHI2_IPC_SELFTEST") == 1)
            selftest = std::make_unique<v2::ipc::SelfTestHandler>();
        if (!server.listen())
            qWarning("ipc: servidor não subiu; --ipc não vai achar esta instância");
    }
};

// Todo o estado do Caelestia dentro de %LOCALAPPDATA%\Tamashi2: Paths.qml e o
// plugin C++ leem as XDG_* (config em Tamashi2\caelestia, no lugar de
// ~/.config/caelestia). runtime faz o papel do tmpfs: limpo a cada subida.
static void setupXdgEnv(const QString &state)
{
    // Os nomes vêm de v2/envvars.h (a mesma lista que tira estas do Explorer relançado).
    namespace ev = v2::envvars;
    const QString base = QDir::fromNativeSeparators(state);
    QDir(base + QStringLiteral("/runtime")).removeRecursively();
    qputenv(ev::kXdgConfigHome, base.toUtf8());
    qputenv(ev::kXdgCacheHome, (base + QStringLiteral("/cache")).toUtf8());
    qputenv(ev::kXdgStateHome, (base + QStringLiteral("/state")).toUtf8());
    qputenv(ev::kXdgRuntimeDir, (base + QStringLiteral("/runtime")).toUtf8());
    v2::makeXdgDirs();
    // Cache do compilador QML dentro de Tamashi2 (o padrão do Qt usa org/app e
    // criaria Tamashi2\Tamashi2\cache); só se o usuário não definiu.
    if (!qEnvironmentVariableIsSet(ev::kQmlDiskCachePath)) {
        const QString qmlCache = base + QStringLiteral("/cache/qmlcache");
        QDir().mkpath(qmlCache);
        qputenv(ev::kQmlDiskCachePath, QDir::toNativeSeparators(qmlCache).toUtf8());
    }
}

static HWND createControlWindow()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = controlProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kControlClass;
    RegisterClassW(&wc);
    const HWND control = CreateWindowExW(0, kControlClass, L"Tamashi2", 0, 0, 0, 0, 0,
                                         HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    // Processos elevados só recebem WM_COPYDATA se a mensagem for liberada.
    if (control)
        ChangeWindowMessageFilterEx(control, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    return control;
}

// Brilho (2026-11-26): o Brightness.qml do Caelestia chama brightnessctl/ddcutil (Linux).
// Rotas para o DDC/CI da v1 (hardware::read/writeBrightness, monitores externos): a leitura
// responde "a b c <atual> 100" como o `sh -c "echo a b c $(brightnessctl g) $(brightnessctl m)"`;
// a escrita roda numa thread só dela e aplica só o último valor pedido (o DDC é lento).
static void installBrightnessRoutes()
{
    struct Writer
    {
        std::mutex mu;
        std::condition_variable cv;
        int pending = -1;
    };
    static Writer *w = [] {
        auto *wr = new Writer;
        std::thread([wr] {
            for (;;) {
                int value;
                {
                    std::unique_lock lock(wr->mu);
                    wr->cv.wait(lock, [wr] { return wr->pending >= 0; });
                    value = wr->pending;
                    wr->pending = -1;
                }
                if (!hardware::writeBrightness(value))
                    qWarning("[brilho] o monitor não aceitou %d%% (DDC/CI desligado no monitor?)", value);
            }
        }).detach();
        return wr;
    }();
    CommandRouter::setExtraRoute(QStringLiteral("brightness"),
                                 [](const QStringList &args, bool detached) -> std::optional<RouteResult> {
        if (!detached && args.size() == 3 && args[0] == u"sh" && args[1] == u"-c"
            && args[2].contains(QLatin1String("brightnessctl g"))) {
            int percent = -1;
            if (!hardware::readBrightness(&percent))
                return RouteResult{true, 1, {}};
            return RouteResult{true, 0, QStringLiteral("a b c %1 100\n").arg(percent)};
        }
        if (args.size() == 3 && args[0] == u"brightnessctl" && args[1] == u"s") {
            bool ok = false;
            const int percent = QString(args[2]).remove(u'%').toInt(&ok);
            if (!ok)
                return RouteResult{true, 1, {}};
            {
                std::lock_guard lock(w->mu);
                w->pending = std::clamp(percent, 0, 100);
            }
            w->cv.notify_one();
            return RouteResult{true, 0, {}};
        }
        // Sem ddcutil: o Brightness.qml cai no caminho do brightnessctl acima.
        if (args.size() >= 2 && args[0] == u"ddcutil" && args[1] == u"detect")
            return RouteResult{true, 0, {}};
        return std::nullopt;
    });
}

// Presença como "app" no Gerenciador de Tarefas (2026-11-26): uma janela de topo visível
// "TAMA" com o ícone do exe, fora da tela e oculta pelo DWM (cloak), com WS_EX_APPWINDOW
// (sem ele, ou com WS_EX_TOOLWINDOW, o Gerenciador não a conta como app) e sem o botão
// da barra (ITaskbarList::DeleteTab), que é o que a tirava do Win+Tab. A lista de janelas
// do v2 ignora o próprio processo.
// Tira o botão da barra (e com ele o item do Win+Tab), sem tirar a janela de "app".
static void removeTaskbarTab(HWND h)
{
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); // S_FALSE se o Qt já fez
    ITaskbarList *tb = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&tb)))) {
        if (SUCCEEDED(tb->HrInit()))
            tb->DeleteTab(h);
        tb->Release();
    }
    if (SUCCEEDED(co))
        CoUninitialize();
}

static LRESULT CALLBACK appPresenceProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (msg == taskbarCreated)
        removeTaskbarTab(hwnd); // Explorer (re)iniciado: o botão volta, tira de novo
    if (msg == WM_CLOSE)
        return 0; // "Finalizar tarefa" pelo Gerenciador derruba o processo, não só a janela
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND createAppPresenceWindow()
{
    constexpr wchar_t kClass[] = L"TamaAppWindow";
    WNDCLASSW wc{};
    wc.lpfnWndProc = appPresenceProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hIcon = LoadIconW(wc.hInstance, L"IDI_ICON1");
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    const HWND h = CreateWindowExW(WS_EX_APPWINDOW | WS_EX_NOACTIVATE, kClass, L"TAMA", WS_POPUP, -32000, -32000, 1, 1,
                                   nullptr, nullptr, wc.hInstance, nullptr);
    if (!h)
        return nullptr;
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(h, DWMWA_CLOAK, &cloak, sizeof(cloak));
    ShowWindow(h, SW_SHOWNOACTIVATE);
    removeTaskbarTab(h);
    return h;
}

// Janela de topo escondida para o fim de sessão: WM_QUERYENDSESSION/WM_ENDSESSION só
// chegam a janelas de topo (a de controle é HWND_MESSAGE) e são mandadas direto ao
// wndproc, sem passar pelo loop do Qt (um QAbstractNativeEventFilter não as veria
// numa janela que não é do Qt).
static constexpr wchar_t kSessionClass[] = L"Tamashi2Session";
static std::function<void()> g_onEndSession;

static LRESULT CALLBACK sessionProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (v2::startup::sessionAction(msg, wp, lp)) {
    case v2::startup::SessionAction::AllowEnd:
        v2::startup::noteSessionMessage(msg, wp, lp); // não marca (só ENDSESSION marca)
        return TRUE; // nunca segura o logoff
    case v2::startup::SessionAction::EndSession:
        v2::startup::noteSessionMessage(msg, wp, lp);
        if (g_onEndSession)
            g_onEndSession();
        return 0;
    case v2::startup::SessionAction::None:
        // ENDSESSION(FALSE): desmarca; ENDSESSION_CLOSEAPP (Restart Manager): ignorado
        v2::startup::noteSessionMessage(msg, wp, lp);
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND createSessionWindow()
{
    WNDCLASSW wc{};
    wc.lpfnWndProc = sessionProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kSessionClass;
    RegisterClassW(&wc);
    return CreateWindowExW(WS_EX_TOOLWINDOW, kSessionClass, L"Tamashi2", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                           wc.hInstance, nullptr);
}

// Logoff/desligamento confirmado: o mesmo começo da saída, mas sem religar o Explorer.
static void endSession(v2::Takeover &takeover)
{
    qInfo("WM_ENDSESSION: sessão acabando");
    if (!takeover.engaged())
        return;
    if (auto *hub = v2::ReservationHub::instance())
        hub->suspend(); // sem SPI_SETWORKAREA no logoff
    takeover.releaseForLogoff();
    qInfo("logoff: takeover released (Explorer not relaunched)");
}

// Passos 0, 1 e 2 da partida. Devolve se o --takeover pode seguir.
static bool prepareTakeover(v2::ISystem *sys, const QString &state, bool takeover)
{
    if (takeover)
        v2::startup::waitForShell(sys); // 0: logon (nunca lança o Explorer)
    const auto restored = v2::Takeover::restoreStale(sys, state, v2::Takeover::RestoreMode::Startup);
    qInfo("startup: restoreStale(Startup) = %s", v2::startup::resultName(restored));
    if (!takeover)
        return false;
    if (v2::startup::closeV1() == v2::startup::V1Close::StillRunning) {
        qWarning("o v1 continua rodando; seguindo sem --takeover");
        return false;
    }
    return true;
}

// Passo 7: o hub assume a área de trabalho com as áreas de antes do takeover.
static void handOriginalsToHub(const QString &state)
{
    auto *hub = v2::ReservationHub::instance();
    if (!hub)
        return;
    const v2::LoadResult saved = v2::loadTakeoverState(state);
    if (saved.status == v2::LoadStatus::Ok && !saved.state.workAreas.isEmpty()) {
        hub->setOriginalWorkAreas(saved.state.workAreas);
        qInfo("work areas from takeover state: %d monitor(s)", int(saved.state.workAreas.size()));
    } else {
        qWarning("takeover.json sem áreas originais; o hub vai usar a foto dele");
    }
}

// O hook de teclado vivo (runShell): o desligamento do takeover no meio da execução (sem
// watchdog) tira o hook antes de religar o Explorer.
static v2::keys::KeyboardHook *g_keys = nullptr;

// Primeiro tick do loop de eventos: fase RUNNING do batimento (o watchdog passa do
// timeout de partida, 150 s, para o normal, 30 s).
static int execRunning(QGuiApplication &app)
{
    QTimer::singleShot(0, &app, [] {
        v2::markHeartbeatRunning();
        qInfo("heartbeat: event loop running");
    });
    return app.exec();
}

// Passo 8 e o loop. Fecha as janelas e destrói a engine antes de voltar.
static int runShell(QGuiApplication &app, bool noUi, bool wantHook, bool ipcWithoutUi, bool tilingAllowed,
                    bool ownWorkspaces)
{
    if (noUi) {
        qInfo("--no-ui: shell.qml não carregado");
        std::unique_ptr<IpcService> ipc;
        if (ipcWithoutUi)
            ipc = std::make_unique<IpcService>();
        return execRunning(app);
    }
    const QString qmlDir = QCoreApplication::applicationDirPath() + QStringLiteral("/qml");
    const QString shellDir = qmlDir + QStringLiteral("/qs");
    QuickshellGlobal::setDefaultShellDir(shellDir);

    int code = 1;
    QQmlApplicationEngine engine;
    engine.addImportPath(qmlDir);
    engine.addImageProvider(QStringLiteral("appicon"), new AppIconProvider);
    // "Iniciar com o Windows" / "como administrador" na tela de configurações.
    v2::registerAutostartQml();
    // Áudio já pedido antes do QML: o Audio.qml lê o sink no Component.onCompleted.
    AudioBackend::warmUp();
    // O gerenciador de janelas (tiling) com o takeover ou no modo Explorer, nunca só com
    // --shortcuts. Áreas próprias do Tamashi só no takeover (sem o Explorer a API de áreas do
    // Windows some); no modo Explorer as áreas são as do Windows. O HyprBackend (singleton do
    // QML) lê os flags ao ser criado.
    HyprBackend::setOwnWorkspacesAllowed(ownWorkspaces);
    HyprBackend::setTilingAllowed(tilingAllowed);
    engine.load(QUrl::fromLocalFile(shellDir + QStringLiteral("/shell.qml")));
    // Memória (2026-11-26): ~85% do working set são páginas que só a subida usa (QML
    // compilado, fontes, imagens já enviadas à GPU); o Gerenciador de Tarefas mostrava
    // ~330 MB com ~60 MB de uso real. Devolve ao Windows uma vez, 30 s depois de subir; o
    // que for usado de novo volta sozinho e fica. (Devolver a cada 10 min deixava tudo frio
    // de novo: abrir a aba Media do dashboard travava enquanto as páginas voltavam.)
    QTimer::singleShot(30 * 1000, &app, [] { SetProcessWorkingSetSize(GetCurrentProcess(), SIZE_T(-1), SIZE_T(-1)); });
    // Snap do Windows (2026-11-26): arrastar janela para borda/canto abria o encaixe e os
    // layouts do Windows, que brigam com as áreas/tiling do TAMA. Desliga só na memória
    // da sessão (sem SPIF_UPDATEINIFILE: um logon novo volta ao que estava) e religa ao sair.
    // Nunca em teste (o tst_startup roda o exe de verdade com o sistema falso).
    // O "estava ligado" vem do registro (o valor salvo do usuário), não da sessão: se um
    // TAMA anterior morreu sem religar, a sessão diz "desligado" e ninguém religaria.
    BOOL snapWas = FALSE;
    if (!v2::sys::usingFakeSystem() && !qEnvironmentVariableIsSet("TAMASHI2_TESTING")) {
        wchar_t val[8] = {};
        DWORD size = sizeof(val);
        const LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, L"Control Panel\\Desktop", L"WindowArrangementActive",
                                        RRF_RT_REG_SZ, nullptr, val, &size);
        snapWas = st != ERROR_SUCCESS || wcscmp(val, L"0") != 0; // sem valor = padrão ligado
    }
    if (snapWas) {
        if (SystemParametersInfoW(SPI_SETWINARRANGING, FALSE, nullptr, SPIF_SENDCHANGE))
            qInfo("[snap] encaixe de janelas do Windows desligado enquanto o TAMA roda");
        QObject::connect(&app, &QCoreApplication::aboutToQuit, [] {
            SystemParametersInfoW(SPI_SETWINARRANGING, TRUE, nullptr, SPIF_SENDCHANGE);
        });
    }
    if (engine.rootObjects().isEmpty()) {
        qCritical() << "shell.qml não carregou";
    } else {
        // Atalhos globais do Caelestia (compat/shortcuts/): só depois do shell carregado,
        // nunca com --no-ui, e só com o takeover ligado (Explorer fora) ou --shortcuts — com
        // o Explorer vivo e sem a flag o v2 é a fase 1 (engolir o Win quebraria o Iniciar).
        // Sai antes da engine (destruído no fim deste bloco).
        v2::keys::KeyboardHook keys(v2::keys::ShortcutRegistry::instance());
        if (!wantHook)
            qInfo("atalhos: sem takeover nem --shortcuts; hook de teclado não instalado");
        else if (!v2::keys::ShortcutRegistry::instance()->loadDefaultKeys() || !keys.install())
            qWarning("atalhos: hook de teclado não instalado; atalhos globais desligados");
        g_keys = &keys;
        // IPC só com o shell de pé (os IpcHandler já registrados); sai antes da engine.
        IpcService ipc;
        code = execRunning(app);
        g_keys = nullptr;
    }
    // Janelas (e AppBars das PanelWindow) somem antes da engine.
    for (QWindow *w : QGuiApplication::topLevelWindows())
        w->close();
    return code;
}

// Saída, depois da engine destruída: hub → release → AppBars.
// O batimento para durante a saída (a thread principal está aqui, fora do loop), então a
// fase EXITING é gravada ANTES de qualquer trabalho de saída: o watchdog passa a tolerar
// 90 s (encerrar o original, esperar o Winlogon, lançar, mutex) em vez dos 30 s do
// RUNNING. Uma saída mais longa que isso é cortada pelo watchdog, que termina a
// restauração ele mesmo (restoreStale com o estado).
// Sessão acabando (o Qt pode ter chamado quit() por um WM_ENDSESSION numa janela dele
// antes de a Tamashi2Session ver a mensagem): releaseForLogoff, sem área de trabalho e
// sem religar o Explorer no meio do logoff.
static void shutdown(v2::Takeover &takeover, bool engaged)
{
    v2::markHeartbeatExiting(); // antes de tudo: a saída pode passar dos 30 s do RUNNING
    // Fase de saída: o vigia do shell religado não fecha mais nada (um 0x5B4 em andamento
    // termina antes de o hub mexer na área de trabalho).
    takeover.stopRespawnWatch();
    const bool ending = v2::startup::sessionEnding();
    if (engaged) {
        if (auto *hub = v2::ReservationHub::instance()) {
            if (ending) {
                hub->suspend();
            } else {
                hub->restoreOriginalWorkAreas(); // com o Explorer ainda fora
                qInfo("exit: work areas restored");
            }
        }
        v2::startup::releaseTakeover(takeover, ending); // religa o Explorer (fora do logoff)
    }
    if (!ending)
        panelAppBars::removeStale(); // ABM_REMOVE fala com o Explorer: não no logoff
}

// Animações engasgando com jogo aberto: o jogo em primeiro plano ganha a GPU e a CPU e os
// quadros do v2 perdem o vsync. Sobe a prioridade de agendamento na GPU (D3DKMT, a mesma do
// DWM em escala menor) e a de CPU para "acima do normal" (os filhos lançados voltam ao
// normal). TAMASHI2_NO_PRIORITY=1 desliga, para comparar (2026-11-26).
static void raiseShellPriority()
{
    if (qEnvironmentVariableIntValue("TAMASHI2_NO_PRIORITY") == 1) {
        qInfo("[prioridade] desligada (TAMASHI2_NO_PRIORITY)");
        return;
    }
    const BOOL cpu = SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    using SetGpuPrio = LONG(WINAPI *)(HANDLE, int);
    const auto setGpu = reinterpret_cast<SetGpuPrio>(
        GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTSetProcessSchedulingPriorityClass"));
    // D3DKMT_SCHEDULINGPRIORITYCLASS: 3 = acima do normal, 4 = alta.
    LONG gpuHigh = -1, gpuAbove = -1;
    if (setGpu) {
        gpuHigh = setGpu(GetCurrentProcess(), 4);
        if (gpuHigh != 0)
            gpuAbove = setGpu(GetCurrentProcess(), 3);
    }
    qInfo("[prioridade] CPU acima do normal: %s; GPU alta: 0x%lx%s", cpu ? "ok" : "falhou",
          static_cast<unsigned long>(gpuHigh),
          gpuHigh == 0 ? "" : qPrintable(QStringLiteral(", acima do normal: 0x%1").arg(gpuAbove, 0, 16)));
}

int main(int argc, char *argv[])
{
    if (argc >= 2 && qstrcmp(argv[1], "--quit") == 0)
        return quitRunning();

    if (argc >= 2 && qstrcmp(argv[1], "--ipc") == 0)
        return ipcClient(argc, argv);

    // --claude-hooks off [settings.json]: o desinstalador tira os hooks do TAMA do
    // ~/.claude/settings.json (senão o Claude roda um tamashi2-hook.exe que não existe mais).
    // Arquivo ilegível não é tocado. Ver compat/claude/hookinstaller.h.
    if (argc >= 3 && qstrcmp(argv[1], "--claude-hooks") == 0) {
        if (qstrcmp(argv[2], "off") != 0)
            return 2;
        const QString path = argc >= 4 ? QString::fromLocal8Bit(argv[3])
                                       : QDir::homePath() + QStringLiteral("/.claude/settings.json");
        const claude::RemoveResult r = claude::removeHooksFile(path);
        return r == claude::RemoveResult::Removed || r == claude::RemoveResult::Unchanged ? 0 : 1;
    }

    if (argc >= 2 && qstrncmp(argv[1], "--crash-test", 12) == 0 && (argv[1][12] == '\0' || argv[1][12] == '='))
        return crashTest(argv[1][12] == '=' ? argv[1] + 13 : "");

    // --watchdog <pid>: processo vigia (QCoreApplication, sem QML nem janela visível).
    // Antes do mutex de instância única: o vigia roda junto com o v2 que ele vigia.
    if (argc >= 2 && qstrcmp(argv[1], "--watchdog") == 0) {
        QCoreApplication app(argc, argv);
        return v2::runWatchdog(app.arguments().mid(1));
    }

    // A cópia tamashi2-watchdog.exe só existe para rodar o --watchdog: nunca sobe o app.
    {
        wchar_t self[MAX_PATH * 2];
        const DWORD n = GetModuleFileNameW(nullptr, self, DWORD(std::size(self)));
        const QString image = QString::fromWCharArray(self, int(n)).section(QLatin1Char('\\'), -1);
        if (image.compare(v2::watchdog::watchdogExeName(), Qt::CaseInsensitive) == 0) {
            OutputDebugStringW(L"tamashi2-watchdog.exe: só --watchdog <pid>\n");
            return 2;
        }
    }

    // --spawn-watchdog <pid>: intermediário que lança o watchdog destacado e sai na hora
    // (o código de saída é o pid do watchdog). Sem app Qt, sem mutex.
    if (argc >= 3 && qstrcmp(argv[1], "--spawn-watchdog") == 0) {
        QStringList args;
        for (int i = 1; i < argc; ++i)
            args << QString::fromLocal8Bit(argv[i]);
        return v2::runSpawnWatchdog(args);
    }

    const v2::startup::Options opt = v2::startup::parseOptions(argc, argv);

    // --restore: antes do mutex (tem de funcionar com outra cópia travada) e sem app Qt.
    if (opt.restore)
        return v2::startup::runRestore();

    // --install-autostart / --uninstall-autostart: só a tarefa agendada; sem mutex, app,
    // takeover, watchdog nem Explorer.
    if (opt.installAutostart || opt.uninstallAutostart)
        return v2::autostart::runCommand(opt.installAutostart, opt.autostartAdmin);

    // Duas instâncias brigariam pela barra e pelas AppBars.
    const std::wstring mutexName = v2::startup::instanceMutexName().toStdWString();
    HANDLE single = CreateMutexW(nullptr, TRUE, mutexName.c_str());
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        return 0;

    // Env padrão do shell.qml do Caelestia (lidas pelo Qt na subida). Nomes em v2/envvars.h.
    defaultEnv(v2::envvars::kQsNoReloadPopup, "1");
    defaultEnv(v2::envvars::kQsDropExpensiveFonts, "1");
    defaultEnv(v2::envvars::kQsgRenderLoop, "threaded");
    defaultEnv(v2::envvars::kQtQuickFlickableWheelDeceleration, "10000");

    QGuiApplication app(argc, argv);
    QCoreApplication::setOrganizationName(QStringLiteral("Tamashi2"));
    QCoreApplication::setApplicationName(QStringLiteral("Tamashi2"));
    qInstallMessageHandler(logMessage); // guarda em memória até o log abrir
    v2::startup::SessionEndFilter sessionFilter;
    app.installNativeEventFilter(&sessionFilter);

    const QString state = v2::stateDir(); // garante a pasta de estado
    const std::unique_ptr<v2::ISystem> sys = v2::ISystem::create();
    const bool canTakeover = prepareTakeover(sys.get(), state, opt.takeover); // 1, 2
    g_elevated = sys->isElevated(); // depois do restore (o primeiro acesso ao sistema é dele)

    QFile log;
    openLog(log, state); // 3
    // Depois do log: o hook de qFatal encadeia no logMessage (a linha fatal vai pro log).
    v2::crash::installCrashHandler(state);
    qInfo().noquote() << "tamashi2" << TAMASHI_VERSION << "subindo; Qt" << qVersion();
    raiseShellPriority();
    // Antes do watchdog e do engage: ler o wallpaper pode demorar (servidor fora).
    v2::seedWallpaper(state, &v2::currentWindowsWallpaper);

    v2::WatchdogLink watchdogLink;
    const bool watched = v2::startup::startWatchdog(watchdogLink); // 4
    bool takeover = canTakeover;
    if (!watched) {
        qWarning("sem watchdog; seguindo sem --takeover");
        takeover = false;
    }
    // TAMASHI2_ACCEPT_INJECTED_KEYS só vale com o sistema falso ou --shortcuts (KEYS.md).
    v2::keys::KeyboardHook::setShortcutsFlag(opt.shortcuts);

    setupXdgEnv(state);
    const HWND control = createControlWindow();
    createAppPresenceWindow();
    installBrightnessRoutes();

    // AppBars que uma execução que caiu deixou no Explorer, antes de qualquer PanelWindow
    // (e antes do engage, com o Explorer ainda de pé para atender o ABM_REMOVE).
    if (const int stale = panelAppBars::removeStale())
        qInfo() << "AppBars antigas removidas:" << stale;

    v2::Takeover takeoverEngine(sys.get(), state);
    g_onEndSession = [&takeoverEngine] { endSession(takeoverEngine); };
    const HWND session = createSessionWindow();
    const bool engaged = takeover && v2::startup::engage(takeoverEngine, sys.get()); // 5

    v2::startHeartbeat(&app); // 6
    qInfo("heartbeat started");

    QTimer suppress;
    QTimer watchdogCheck;
    QTimer shellRespawn;
    bool respawnUsed = false;
    if (engaged) { // 7
        handOriginalsToHub(state);
        QObject::connect(&suppress, &QTimer::timeout, &app, [&takeoverEngine] { takeoverEngine.suppressTick(); });
        suppress.start(5000);
        // O Windows (Winlogon) pode religar o shell durante o takeover: fecha de novo, fora da
        // thread principal (Takeover::respawnTick; limite anti-loop lá dentro).
        // Desistiu (o Explorer fica de pé): o Win não pode mais ser engolido, senão o Iniciar
        // de verdade não abre. Vem da thread do vigia: o hook sai na thread principal.
        takeoverEngine.setOnRespawnGaveUp([&app] {
            QMetaObject::invokeMethod(&app, [] {
                HyprBackend::setTilingAllowed(false); // o Explorer voltou: sem takeover não há tiling
                if (g_keys) {
                    g_keys->uninstall();
                    qWarning("atalhos: o Explorer ficou de pé (o v2 desistiu de fechar o shell religado); "
                             "hook de teclado removido, o Win volta ao Iniciar do Windows");
                }
            }, Qt::QueuedConnection);
        });
        QObject::connect(&shellRespawn, &QTimer::timeout, &app, [&takeoverEngine] { takeoverEngine.respawnTick(); });
        shellRespawn.start(v2::sys::testEnvInt("TAMASHI2_RESPAWN_CHECK_MS", 2000));
        // O watchdog tem de seguir vivo enquanto o Explorer está fora.
        QObject::connect(&watchdogCheck, &QTimer::timeout, &app,
                         [&watchdogCheck, &watchdogLink, &respawnUsed, &takeoverEngine, &suppress, &shellRespawn] {
            if (!takeoverEngine.engaged()) {
                watchdogCheck.stop();
                return;
            }
            if (watchdogLink.alive())
                return;
            qCritical("WATCHDOG PERDIDO: o watchdog (pid %u) saiu com o takeover ligado", watchdogLink.pid());
            if (!respawnUsed) {
                respawnUsed = true;
                if (v2::startup::startWatchdog(watchdogLink, true)) {
                    qWarning("watchdog relançado (pid %u); takeover segue ligado", watchdogLink.pid());
                    return;
                }
            }
            qCritical("SEM WATCHDOG: desligando o takeover (hook fora, área restaurada, Explorer religado) e "
                      "seguindo sem --takeover");
            watchdogCheck.stop();
            suppress.stop();
            shellRespawn.stop();
            takeoverEngine.stopRespawnWatch();
            HyprBackend::setTilingAllowed(false);
            if (g_keys)
                g_keys->uninstall();
            if (auto *hub = v2::ReservationHub::instance())
                hub->restoreOriginalWorkAreas(); // com o Explorer ainda fora
            takeoverEngine.release();
            qWarning("takeover desligado por falta de watchdog");
        });
        watchdogCheck.start(v2::sys::testEnvInt("TAMASHI2_WATCHDOG_CHECK_MS", 5000));
    }

    // Fontes padrão do Caelestia (ícones, mono, relógio), antes da engine.
    const int fonts = v2::loadBundledFonts(QCoreApplication::applicationDirPath() + QStringLiteral("/fonts"));
    qInfo() << "fontes embutidas carregadas:" << fonts;

    if (opt.quitAfterMs >= 0) {
        qInfo("--quit-after %d ms", opt.quitAfterMs);
        QTimer::singleShot(opt.quitAfterMs, &app, [] { QCoreApplication::quit(); });
    }

    // Modo Explorer (sem takeover): o Explorer segue rodando e o v2 só esconde a barra dele
    // (v2/explorermode.h). O hook de teclado liga também aqui: o Win abre o launcher do
    // Tamashi em vez do Iniciar (o v1 já fazia isso com o Explorer vivo). Nunca nos testes.
    const bool explorerMode = !engaged && !opt.noUi && !v2::sys::usingFakeSystem()
        && !qEnvironmentVariableIsSet("TAMASHI2_TESTING");
    if (explorerMode)
        v2::explorermode::start();
    const int code = runShell(app, opt.noUi, v2::keys::hookWanted(engaged || explorerMode, opt.shortcuts),
                              opt.ipcServer, engaged || explorerMode, engaged);
    v2::explorermode::stop();
    suppress.stop();
    watchdogCheck.stop();
    shellRespawn.stop();
    shutdown(takeoverEngine, takeoverEngine.engaged()); // desligado no meio (sem watchdog) = nada a fazer
    qInfo() << "tamashi2 saindo, código" << code;
    if (session)
        DestroyWindow(session);
    g_onEndSession = nullptr;
    if (control)
        DestroyWindow(control);
    CloseHandle(single);
    closeLog();
    return code;
}
