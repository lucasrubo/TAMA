// Host real da bandeja: uma janela Shell_TrayWnd do v2 que recebe o Shell_NotifyIcon dos
// apps. Só existe enquanto nenhum outro processo (o Explorer) tem uma Shell_TrayWnd: com o
// takeover ligado ela sobe; se o Explorer volta (fim do takeover, Windows religando o
// shell) ela sai e a bandeja dele assume. A detecção do v2 (src/v2/system_win.cpp) e o
// workarea só contam Shell_TrayWnd de explorer.exe, então esta janela não os confunde.
#include "systemtray.h"

#include "shell/taskbar.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QSet>
#include <QStringList>
#include <QTimer>

#include <atomic>
#include <future>
#include <thread>

#include <windows.h>
#include <shellapi.h>

namespace {

constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";
constexpr int kPollMs = 2000;

UINT taskbarCreatedMsg()
{
    static const UINT msg = RegisterWindowMessageW(L"TaskbarCreated");
    return msg;
}

// Shell_TrayWnd de outro processo (o Explorer), ou nula.
HWND foreignTray()
{
    const DWORD self = GetCurrentProcessId();
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, kTrayClass, nullptr))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != self)
            return h;
    }
    return nullptr;
}

// "A barra foi recriada" para os apps reenviarem os ícones, menos para as janelas do próprio
// v2: as AppBars dele (panelwindow/ReservationHub) se registrariam de novo no meio do repasse
// e a reserva da área de trabalho se perdia (modo Explorer, 2026-11-25).
QString exeOfPid(DWORD pid);

struct AnnounceStats
{
    int sent = 0;
    QStringList failed; // exe dos que o Windows recusou (UIPI: app elevado)
};

BOOL CALLBACK notifyOther(HWND h, LPARAM lp)
{
    auto *st = reinterpret_cast<AnnounceStats *>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId())
        return TRUE;
    if (SendNotifyMessageW(h, taskbarCreatedMsg(), 0, 0)) {
        ++st->sent;
    } else {
        const QString exe = exeOfPid(pid);
        const QString name = exe.isEmpty() ? QStringLiteral("pid%1").arg(pid) : exe;
        if (!st->failed.contains(name))
            st->failed << name;
    }
    return TRUE;
}

void announceTaskbarCreated()
{
    AnnounceStats st;
    EnumWindows(notifyOther, reinterpret_cast<LPARAM>(&st));
    qInfo("[SystemTray] TaskbarCreated para %d janelas; recusado por: %s", st.sent,
          qPrintable(st.failed.join(QLatin1String(", "))));
}

QString exeOfPid(DWORD pid)
{
    if (!pid)
        return QString();
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p)
        return QString();
    wchar_t buf[MAX_PATH * 2];
    DWORD len = DWORD(std::size(buf));
    QString name;
    if (QueryFullProcessImageNameW(p, 0, buf, &len))
        name = QFileInfo(QString::fromWCharArray(buf, int(len))).completeBaseName();
    CloseHandle(p);
    return name;
}

QString exeBaseName(HWND owner)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(owner, &pid);
    return exeOfPid(pid);
}

#pragma pack(push, 1)
struct NotifyIconIdentifier // Shell_NotifyIconGetRect (dwData = 3)
{
    DWORD dwMagic;
    DWORD dwMessage; // 1 = canto superior esquerdo, 2 = inferior direito
    DWORD cbSize;
    DWORD dwPadding;
    DWORD hWnd;
    UINT uID;
    GUID guidItem;
};
#pragma pack(pop)

class WinTrayHost : public QObject
{
public:
    explicit WinTrayHost(TrayModel *model)
        : QObject(model)
        , m_model(model)
    {
        s_self = this;
        model->setClicker([](const SystemTrayItem &item, TrayClick b) { click(item, b); });
        connect(&m_timer, &QTimer::timeout, this, &WinTrayHost::tick);
        m_timer.start(kPollMs);
        connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [this] {
            // Antes do takeover religar o Explorer: a barra nova recebe os ícones sozinha.
            m_timer.stop();
            stop();
        });
        QTimer::singleShot(0, this, &WinTrayHost::tick);
    }

    ~WinTrayHost() override
    {
        // Só a janela (e a thread dela): o modelo (pai) já está sendo destruído.
        closeWindow();
        if (s_self == this)
            s_self = nullptr;
    }

private:
    // Dois jeitos: sem Explorer (takeover) a janela do v2 É a bandeja; com o Explorer vivo
    // (modo Explorer) ela fica NA FRENTE da dele na ordem Z (os apps acham a primeira
    // Shell_TrayWnd), guarda os ícones e repassa tudo ao Explorer, como o v1 fazia.
    void tick()
    {
        const HWND foreign = foreignTray();
        const bool wantProxy = foreign != nullptr;
        // Diagnóstico: TAMASHI2_NO_TRAY_PROXY=1 desliga a bandeja no modo Explorer.
        static const bool noProxy = qEnvironmentVariableIntValue("TAMASHI2_NO_TRAY_PROXY") == 1;
        if (wantProxy && noProxy) {
            if (m_hwnd)
                stop();
            return;
        }
        if (m_hwnd && m_proxy != wantProxy) {
            qInfo("[SystemTray] Explorer %s: trocando o jeito da bandeja", wantProxy ? "voltou" : "saiu");
            stop();
        }
        if (!m_hwnd)
            start(wantProxy);
        if (m_hwnd && m_proxy) {
            if (foreign != m_explorerTray) {
                // Explorer (re)iniciado: a barra nova nasce na frente e os apps mandam só para
                // ela; volta para a frente e pede os ícones de novo.
                const bool first = m_explorerTray == nullptr;
                m_explorerTray = foreign;
                if (!first)
                    QTimer::singleShot(1500, this, [] { announceTaskbarCreated(); });
            }
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        if (m_hwnd)
            m_model->prune([](quint32 owner) { return !IsWindow(HWND(quintptr(owner))); });
    }

    void start(bool proxy)
    {
        static bool registered = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kTrayClass;
            return RegisterClassW(&wc) != 0;
        }();
        Q_UNUSED(registered);
        m_proxy = proxy;
        m_explorerTray = proxy ? foreignTray() : nullptr;
        // A janela mora numa thread só dela: as AppBars do próprio v2 (panelwindow) também
        // acham esta Shell_TrayWnd primeiro; com a janela na thread da tela, o repasse ao
        // Explorer rodava aninhado na espera da própria thread e a reserva da área de
        // trabalho se perdia (modo Explorer, 2026-11-25).
        std::promise<HWND> ready;
        std::future<HWND> got = ready.get_future();
        const DWORD exStyle = WS_EX_TOOLWINDOW | (proxy ? WS_EX_TOPMOST : 0);
        m_thread = std::thread([exStyle, &ready] {
            HWND h = CreateWindowExW(exStyle, kTrayClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                     GetModuleHandleW(nullptr), nullptr);
            if (h) {
                // Os apps (nível de integridade comum) mandam WM_COPYDATA para cá.
                ChangeWindowMessageFilterEx(h, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
                ChangeWindowMessageFilterEx(h, taskbarCreatedMsg(), MSGFLT_ALLOW, nullptr);
            }
            ready.set_value(h);
            if (!h)
                return;
            MSG msg;
            while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        });
        m_hwnd = got.get();
        if (!m_hwnd) {
            m_thread.join();
            qWarning("[SystemTray] não criou a Shell_TrayWnd");
            return;
        }
        if (proxy) {
            // AppBar repassada por esta janela não vale para o Explorer (o v1 já tinha visto):
            // durante cada chamada de AppBar do v2 (taskbar::appBarCall) ela sai da frente e o
            // Windows entrega direto na barra do Explorer.
            const HWND h = m_hwnd;
            taskbar::setTrayYield([h](bool yield) {
                SetWindowPos(h, yield ? HWND_BOTTOM : HWND_TOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            });
        }
        if (proxy)
            qInfo("[SystemTray] bandeja do v2 ligada na frente da do Explorer (repasse); pedindo os ícones aos apps");
        else
            qInfo("[SystemTray] bandeja do v2 ligada (sem Explorer); pedindo os ícones aos apps");
        // Os apps reenviam os ícones quando "a barra é recriada"; duas vezes para os lentos.
        for (int ms : {300, 2000}) {
            QTimer::singleShot(ms, this, [this] {
                if (m_hwnd)
                    announceTaskbarCreated();
            });
        }
    }

    // Fecha a janela na thread dela e espera a thread sair.
    void closeWindow()
    {
        taskbar::setTrayYield({});
        if (m_hwnd) {
            PostMessageW(m_hwnd, kCloseMsg, 0, 0);
            m_hwnd = nullptr;
        }
        if (m_thread.joinable())
            m_thread.join();
    }

    void stop()
    {
        closeWindow();
        m_explorerTray = nullptr;
        m_known.clear(); // a thread da janela já saiu
        m_logged.clear();
        m_model->clear();
    }

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == kCloseMsg) {
            DestroyWindow(hwnd);
            PostQuitMessage(0);
            return 0;
        }
        if (msg == WM_COPYDATA && s_self)
            return s_self->copyData(reinterpret_cast<HWND>(wp), reinterpret_cast<const COPYDATASTRUCT *>(lp));
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    // Modo Explorer: repassa a mensagem à barra do Explorer e devolve a resposta dela.
    LRESULT forward(HWND from, const COPYDATASTRUCT *cds, bool *ok = nullptr)
    {
        DWORD_PTR result = 0;
        const HWND tray = m_explorerTray.load();
        const bool sent = m_proxy && tray && IsWindow(tray)
            && SendMessageTimeoutW(tray, WM_COPYDATA, reinterpret_cast<WPARAM>(from),
                                   reinterpret_cast<LPARAM>(cds), SMTO_ABORTIFHUNG, 1000, &result);
        if (ok)
            *ok = sent;
        return sent ? LRESULT(result) : 0;
    }

    LRESULT copyData(HWND from, const COPYDATASTRUCT *cds)
    {
        if (!cds)
            return 0;
        if (cds->dwData == 3 && cds->cbData >= sizeof(NotifyIconIdentifier) && cds->lpData) {
            // O app quer saber onde está o ícone: o mais perto que temos é o cursor (sobre a barra).
            NotifyIconIdentifier id;
            memcpy(&id, cds->lpData, sizeof(id));
            POINT p;
            GetCursorPos(&p);
            return id.dwMessage == 2 ? MAKELONG(p.x + 16, p.y + 16) : MAKELONG(p.x - 16, p.y - 16);
        }
        std::optional<TrayEvent> e = parseTrayCopyData(cds->dwData, cds->lpData, cds->cbData);
        if (!e)
            return forward(from, cds); // AppBar e o resto: quem responde é o Explorer (0 sem ele)
        const QString key = trayKey(e->owner, e->uid, e->guid);
        if (e->kind == TrayEvent::Modify && !m_known.contains(key)) {
            // Ícone que não temos (o app o pôs no Explorer antes do v2 subir): FALSE, como a
            // barra de verdade faz, e o app manda o NIM_ADD completo (com a mensagem de clique).
            // O SecurityHealthSystray responde ao TaskbarCreated só com MODIFY; repassado, o
            // Explorer dizia "ok" e o ícone nunca chegava aqui (2026-11-26).
            logEvent(*e);
            return FALSE;
        }
        if (e->kind == TrayEvent::Add)
            m_known.insert(key);
        else if (e->kind == TrayEvent::Delete)
            m_known.remove(key);
        // O HICON é do app e pode sumir: vira imagem agora.
        QImage image;
        if ((e->flags & traywire::kNifIcon) && e->hIcon)
            image = QImage::fromHICON(reinterpret_cast<HICON>(quintptr(e->hIcon)));
        if (e->kind == TrayEvent::Add)
            e->exe = exeBaseName(HWND(quintptr(e->owner)));
        logEvent(*e);
        // O modelo muda na fila, nunca dentro do proc (o QML reage na hora).
        QMetaObject::invokeMethod(
            m_model, [model = m_model, ev = *e, image] { model->apply(ev, image); }, Qt::QueuedConnection);
        // Modo Explorer: o Explorer também fica com o ícone (a barra dele volta inteira na saída).
        if (m_proxy) {
            bool ok = false;
            const LRESULT r = forward(from, cds, &ok);
            // ADD que o Explorer recusa por já ter o ícone: para o app vale o nosso "sim".
            if (ok && e->kind != TrayEvent::Add)
                return r;
        }
        return TRUE;
    }

    // Diagnóstico da bandeja (só na thread da janela): ADD/DELETE sempre, MODIFY uma vez por
    // ícone. Responde "por que o ícone X não aparece" sem adivinhar.
    void logEvent(const TrayEvent &e)
    {
        const QString key = trayKey(e.owner, e.uid, e.guid);
        if (e.kind == TrayEvent::Modify && m_logged.contains(key))
            return;
        if (e.kind != TrayEvent::Add && e.kind != TrayEvent::Delete && e.kind != TrayEvent::Modify)
            return;
        m_logged.insert(key);
        const QString exe = e.exe.isEmpty() ? exeBaseName(HWND(quintptr(e.owner))) : e.exe;
        static const char *kinds[] = {"ADD", "MODIFY", "DELETE", "SETFOCUS", "SETVERSION"};
        qInfo("[SystemTray] %s %s uid=%u flags=0x%x%s%s", kinds[e.kind], qPrintable(exe), e.uid, e.flags,
              (e.flags & traywire::kNifState) && e.hidden ? " HIDDEN" : "",
              e.guid.isEmpty() ? "" : qPrintable(QLatin1String(" guid=") + e.guid));
    }

    static void click(const SystemTrayItem &item, TrayClick button)
    {
        const HWND owner = HWND(quintptr(item.owner));
        if (!IsWindow(owner) || !item.callback)
            return;
        // O app vai abrir janela ou menu: deixa ele vir para a frente.
        DWORD pid = 0;
        GetWindowThreadProcessId(owner, &pid);
        AllowSetForegroundWindow(pid);
        POINT p;
        GetCursorPos(&p);
        const bool v4 = item.version >= traywire::kVersion4;
        const UINT cb = item.callback;
        const UINT uid = item.uid;
        // PostMessage: assíncrono, nunca trava a barra (nem roda nada dentro do handler QML).
        auto post = [&](UINT m) {
            const WPARAM w = v4 ? MAKEWPARAM(p.x, p.y) : uid;
            const LPARAM l = v4 ? MAKELPARAM(m, uid) : m;
            PostMessageW(owner, cb, w, l);
        };
        if (button == TrayClick::Right) {
            post(WM_RBUTTONDOWN);
            post(WM_RBUTTONUP);
            if (v4)
                post(WM_CONTEXTMENU);
        } else {
            post(WM_LBUTTONDOWN);
            post(WM_LBUTTONUP);
            if (v4)
                post(NIN_SELECT);
        }
    }

    static WinTrayHost *s_self;
    TrayModel *m_model;
    HWND m_hwnd = nullptr;
    static constexpr UINT kCloseMsg = WM_APP + 0x51;
    std::thread m_thread;         // dona da janela (ver start)
    std::atomic<bool> m_proxy{false}; // modo Explorer: na frente da barra dele, repassando
    std::atomic<HWND> m_explorerTray{nullptr};
    QTimer m_timer;
    QSet<QString> m_logged; // thread da janela
    QSet<QString> m_known;  // chaves dos ícones que recebemos (thread da janela)
};

WinTrayHost *WinTrayHost::s_self = nullptr;

} // namespace

void startWinTrayHost(TrayModel *model)
{
    new WinTrayHost(model);
}
