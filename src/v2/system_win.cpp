// ISystem real (Win32). NADA aqui roda nos testes automáticos além de leituras
// (monitores, lista de processos): fechar/subir o Explorer, matar processos, o
// registro e SPI_SETWORKAREA só são exercidos de verdade na Task 11, com o Lucas.
#include "v2/system.h"

#include "v2/envvars.h"
#include "v2/winproc.h"

#include <QDebug>
#include <QDir>
#include <QSet>
#include <QTimeZone>

#include <algorithm>
#include <atomic>

#include <windows.h>
#include <tlhelp32.h>
#include <userenv.h>

#include <string>
#include <vector>

namespace v2 {

std::unique_ptr<ISystem> ISystem::create()
{
    const QString v = qEnvironmentVariable("TAMASHI2_SYSTEM");
    if (!sys::usingFakeSystem())
        return sys::createWinSystem();
    if (v.startsWith(QLatin1String("log:")))
        return sys::createLogSystem(v.mid(4));
    // Nunca a real por engano: valor desconhecido = só anota, sem arquivo.
    qWarning().noquote() << "TAMASHI2_SYSTEM desconhecido:" << v << "- usando o sistema falso sem log";
    return sys::createLogSystem(QString());
}

namespace sys {

bool usingFakeSystem()
{
    return !qEnvironmentVariable("TAMASHI2_SYSTEM").isEmpty();
}

int testEnvInt(const char *name, int def)
{
    if (!usingFakeSystem())
        return def; // produção: ganchos de teste não valem
    bool ok = false;
    const int v = qEnvironmentVariableIntValue(name, &ok);
    return ok && v >= 0 ? v : def;
}

QString scopedName(const QString &base)
{
    const QString scope = usingFakeSystem() ? qEnvironmentVariable("TAMASHI2_SETTINGS_SCOPE") : QString();
    return scope.isEmpty() ? base : base + QLatin1Char('-') + scope;
}

bool systemShuttingDown()
{
    if (usingFakeSystem()) {
        if (qEnvironmentVariableIntValue("TAMASHI2_FAKE_SESSION_ENDING") == 1)
            return true;
        bool ok = false;
        const int polls = qEnvironmentVariableIntValue("TAMASHI2_FAKE_SESSION_ENDING_POLLS", &ok);
        if (ok && polls > 0) {
            static std::atomic<int> calls{0};
            return calls.fetch_add(1) < polls;
        }
    }
    return GetSystemMetrics(SM_SHUTTINGDOWN) != 0;
}

const QStringList &addedEnvVars()
{
    static const QStringList l = [] {
        QStringList out;
        for (const char *n : envvars::kAll)
            out << QString::fromLatin1(n);
        return out;
    }();
    return l;
}

QStringList withoutAddedEnv(const QStringList &entries)
{
    QStringList out;
    for (const QString &e : entries) {
        // "=C:=C:\dir" (diretório por unidade): o nome começa depois do primeiro '='.
        const qsizetype eq = e.indexOf(QLatin1Char('='), 1);
        const QString name = eq > 0 ? e.left(eq) : e;
        if (name.startsWith(QLatin1String(envvars::kTestPrefix), Qt::CaseInsensitive)
            || addedEnvVars().contains(name, Qt::CaseInsensitive))
            continue;
        out << e;
    }
    return out;
}

BOOL createProcessBreakaway(const wchar_t *app, wchar_t *cmd, DWORD flags, void *env, const wchar_t *cwd,
                            PROCESS_INFORMATION *pi, bool *brokeAway, DWORD *firstError)
{
    STARTUPINFOW si{};
    si.cb = sizeof si;
    if (firstError)
        *firstError = 0;
    if (brokeAway)
        *brokeAway = true;
    if (CreateProcessW(app, cmd, nullptr, nullptr, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, env, cwd, &si, pi))
        return TRUE;
    const DWORD err = GetLastError();
    if (firstError)
        *firstError = err;
    if (brokeAway)
        *brokeAway = false;
    // ERROR_ACCESS_DENIED = o job não permite sair; qualquer outro erro também tenta de
    // novo (o processo dentro do job é melhor que nenhum processo).
    si = STARTUPINFOW{};
    si.cb = sizeof si;
    return CreateProcessW(app, cmd, nullptr, nullptr, FALSE, flags, env, cwd, &si, pi);
}

const QStringList &deniedExes()
{
    // Defesa extra: killProcesses nunca fecha estes, peça quem pedir.
    static const QStringList l{
        QStringLiteral("explorer.exe"),
        QStringLiteral("tamashi2.exe"),
        QStringLiteral("tamashi2-watchdog.exe"),
        QStringLiteral("tamashi.exe"),
        QStringLiteral("winlogon.exe"),
        QStringLiteral("csrss.exe"),
        QStringLiteral("services.exe"),
        QStringLiteral("lsass.exe"),
        QStringLiteral("svchost.exe"),
        QStringLiteral("dwm.exe"),
        QStringLiteral("smss.exe"),
        QStringLiteral("wininit.exe"),
        QStringLiteral("system"),
        QStringLiteral("registry"),
        QStringLiteral("memory compression"),
        QStringLiteral("fontdrvhost.exe"),
        QStringLiteral("sihost.exe"),
        QStringLiteral("ctfmon.exe"),
        QStringLiteral("conhost.exe"),
        QStringLiteral("taskhostw.exe"),
        QStringLiteral("userinit.exe"),
        QStringLiteral("logonui.exe"),
        QStringLiteral("lsaiso.exe"),
        QStringLiteral("audiodg.exe"),
        QStringLiteral("startmenuexperiencehost.exe"),
        QStringLiteral("shellexperiencehost.exe"),
        QStringLiteral("shellhost.exe"),
        QStringLiteral("textinputhost.exe"),
        QStringLiteral("runtimebroker.exe"),
        QStringLiteral("applicationframehost.exe"),
        QStringLiteral("searchindexer.exe"), // o indexador (WSearch) nunca é desligado
        QStringLiteral("searchprotocolhost.exe"),
        QStringLiteral("searchfilterhost.exe"),
    };
    return l;
}

bool isDenied(const QString &exeName)
{
    QString n = exeName.trimmed();
    const qsizetype slash = qMax(n.lastIndexOf(QLatin1Char('\\')), n.lastIndexOf(QLatin1Char('/')));
    if (slash >= 0)
        n = n.mid(slash + 1);
    n = n.trimmed();
    if (n.isEmpty())
        return true;
    return deniedExes().contains(n, Qt::CaseInsensitive);
}

QStringList allowedRoots()
{
    QStringList roots;
    const auto add = [&](const char *env, const char *sub) {
        const QString base = qEnvironmentVariable(env).trimmed();
        if (!base.isEmpty())
            roots << base + QLatin1Char('\\') + QLatin1String(sub);
    };
    add("WINDIR", "SystemApps");
    add("WINDIR", "System32");
    add("ProgramFiles", "WindowsApps");
    add("ProgramFiles(x86)", "WindowsApps");
    add("LOCALAPPDATA", "Microsoft\\WindowsApps");
    return roots;
}

namespace {
// Barras normais, ".." resolvido, sem barra no fim, minúsculas. Só caminho absoluto
// com letra de unidade ("c:/..."); o resto vira vazio.
QString normPath(const QString &p)
{
    QString n = QDir::cleanPath(QDir::fromNativeSeparators(p.trimmed())).toLower();
    while (n.size() > 3 && n.endsWith(QLatin1Char('/')))
        n.chop(1);
    if (n.size() < 3 || !n[0].isLetter() || n[1] != QLatin1Char(':') || n[2] != QLatin1Char('/'))
        return {};
    return n;
}
} // namespace

bool isAllowedPath(const QString &fullPath, const QStringList &roots)
{
    const QString p = normPath(fullPath);
    if (p.isEmpty())
        return false;
    for (const QString &r : roots) {
        const QString root = normPath(r);
        if (root.size() > 3 && p.startsWith(root + QLatin1Char('/')))
            return true;
    }
    return false;
}

bool isAllowedPath(const QString &fullPath)
{
    return isAllowedPath(fullPath, allowedRoots());
}

bool isWindowsExplorerPath(const QString &fullPath, const QString &windowsDir)
{
    const QString p = normPath(fullPath);
    const QString dir = normPath(windowsDir);
    return !p.isEmpty() && !dir.isEmpty() && p == dir + QStringLiteral("/explorer.exe");
}

bool isWindowsExplorerPath(const QString &fullPath)
{
    static const QString dir = [] {
        wchar_t win[MAX_PATH];
        const UINT n = GetWindowsDirectoryW(win, MAX_PATH);
        return n && n < MAX_PATH ? QString::fromWCharArray(win, int(n)) : QString();
    }();
    return isWindowsExplorerPath(fullPath, dir);
}

namespace {

constexpr UINT kExitExplorerMsg = 0x5B4; // não documentada: "Sair do Explorer"
constexpr DWORD kCloseTimeoutMs = 10000;
constexpr DWORD kLaunchTimeoutMs = 15000;
constexpr DWORD kKillWaitMs = 2000;
constexpr DWORD kShellKillWaitMs = 5000;
constexpr UINT kTrayPingMs = 500;
constexpr DWORD kOwnLaunchWaitMs = 20000;
constexpr wchar_t kAdvancedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced";
constexpr wchar_t kSeparateProcess[] = L"SeparateProcess";

struct Handle
{
    HANDLE h = nullptr;
    explicit Handle(HANDLE x = nullptr) : h(x) { }
    ~Handle()
    {
        if (h && h != INVALID_HANDLE_VALUE)
            CloseHandle(h);
    }
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&o) noexcept : h(o.h) { o.h = nullptr; }
    explicit operator bool() const { return h && h != INVALID_HANDLE_VALUE; }
};

std::vector<BYTE> tokenUser(HANDLE token)
{
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (!size)
        return {};
    std::vector<BYTE> buf(size);
    if (!GetTokenInformation(token, TokenUser, buf.data(), size, &size))
        return {};
    return buf;
}

const std::vector<BYTE> &ownUser()
{
    static const std::vector<BYTE> u = [] {
        HANDLE t = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t))
            return std::vector<BYTE>();
        Handle tok(t);
        return tokenUser(t);
    }();
    return u;
}

DWORD ownSession()
{
    DWORD s = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &s);
    return s;
}

// Mesma sessão e mesmo usuário (SID do token) que este processo. Quem não deixa ler
// o token (protegido, de outro usuário) não é nosso.
bool sameUserSession(DWORD pid)
{
    DWORD s = 0;
    if (!ProcessIdToSessionId(pid, &s) || s != ownSession())
        return false;
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!proc)
        return false;
    HANDLE t = nullptr;
    if (!OpenProcessToken(proc.h, TOKEN_QUERY, &t))
        return false;
    Handle tok(t);
    const std::vector<BYTE> theirs = tokenUser(t);
    const std::vector<BYTE> &mine = ownUser();
    if (theirs.empty() || mine.empty())
        return false;
    return EqualSid(reinterpret_cast<const TOKEN_USER *>(theirs.data())->User.Sid,
        reinterpret_cast<const TOKEN_USER *>(mine.data())->User.Sid);
}

QString imagePathOf(HANDLE proc)
{
    wchar_t buf[MAX_PATH * 2];
    DWORD len = DWORD(std::size(buf));
    if (!QueryFullProcessImageNameW(proc, 0, buf, &len))
        return {};
    return QString::fromWCharArray(buf, int(len));
}

// Linha de comando de outro processo (NtQueryInformationProcess, classe 60 =
// ProcessCommandLineInformation, Windows 8.1+). Vazia se não deu para ler.
QString commandLineOf(HANDLE proc)
{
    using NtQip = LONG(NTAPI *)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    static const auto ntqip = reinterpret_cast<NtQip>(
        reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess")));
    if (!ntqip)
        return {};
    ULONG need = 0;
    ntqip(proc, 60, nullptr, 0, &need);
    if (need == 0 || need > 64 * 1024)
        return {};
    QByteArray buf(int(need), Qt::Uninitialized);
    if (ntqip(proc, 60, buf.data(), need, &need) < 0)
        return {};
    struct Us { USHORT Length; USHORT MaximumLength; PWSTR Buffer; };
    const auto *us = reinterpret_cast<const Us *>(buf.constData());
    if (!us->Buffer || us->Length == 0)
        return {};
    return QString::fromWCharArray(us->Buffer, us->Length / 2);
}

// explorer.exe que é só janela de pasta (SeparateProcess / "/separate": o COM o sobe com
// "/factory,{...} -Embedding"), nunca o shell. Sem ele na conta, uma pasta aberta com o
// takeover segurava o restore até 2 × 20 s achando que o shell estava subindo (24/11).
bool isFolderOnlyExplorer(const QString &cmdLine)
{
    return cmdLine.contains(QLatin1String("/factory,"), Qt::CaseInsensitive)
        || cmdLine.contains(QLatin1String("-Embedding"), Qt::CaseInsensitive);
}

QString fileNameOf(const QString &full)
{
    return full.mid(full.lastIndexOf(QLatin1Char('\\')) + 1);
}

// A imagem do pid é %WINDIR%\explorer.exe (caminho completo, não só o nome).
bool isWindowsExplorerPid(DWORD pid)
{
    Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    return proc && isWindowsExplorerPath(imagePathOf(proc.h));
}

// Processos desta sessão e usuário com algum desses nomes (minúsculas), fora este.
std::vector<DWORD> findProcesses(const QSet<QString> &lowerNames)
{
    std::vector<DWORD> out;
    Handle snap(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    if (!snap)
        return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    const DWORD self = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap.h, &pe); ok; ok = Process32NextW(snap.h, &pe)) {
        if (pe.th32ProcessID == self || pe.th32ProcessID == 0)
            continue;
        if (!lowerNames.contains(QString::fromWCharArray(pe.szExeFile).toLower()))
            continue;
        if (sameUserSession(pe.th32ProcessID))
            out.push_back(pe.th32ProcessID);
    }
    return out;
}

struct Tray
{
    HWND hwnd;
    DWORD pid;
};

// Janelas de topo da classe dadas cujo dono é um explorer.exe desta sessão/usuário.
std::vector<Tray> findTrays(const wchar_t *cls)
{
    std::vector<Tray> out;
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, cls, nullptr)) != nullptr) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (!pid || !isWindowsExplorerPid(pid))
            continue;
        if (sameUserSession(pid))
            out.push_back({h, pid});
    }
    return out;
}

// Pids donos de Shell_TrayWnd ou Shell_SecondaryTrayWnd.
QSet<DWORD> trayOwners()
{
    QSet<DWORD> owners;
    for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (const Tray &t : findTrays(cls))
            owners.insert(t.pid);
    return owners;
}

// FILETIME (100 ns desde 1601) -> UTC; inválido se antes de 1970.
QDateTime fileTimeUtc(const FILETIME &c)
{
    const quint64 ticks = (quint64(c.dwHighDateTime) << 32) | c.dwLowDateTime;
    constexpr quint64 kEpochDiff = 116444736000000000ULL;
    if (ticks < kEpochDiff)
        return {};
    return QDateTime::fromMSecsSinceEpoch(qint64((ticks - kEpochDiff) / 10000), QTimeZone::UTC);
}

QDateTime createdUtcOf(HANDLE proc)
{
    FILETIME c, e, k, u;
    if (!GetProcessTimes(proc, &c, &e, &k, &u))
        return {};
    return fileTimeUtc(c);
}

bool exitedHandle(HANDLE proc)
{
    return WaitForSingleObject(proc, 0) != WAIT_TIMEOUT;
}

// A barra responde (WM_NULL com SMTO_ABORTIFHUNG): nunca bloqueia mais que kTrayPingMs.
bool trayResponds(HWND h)
{
    DWORD_PTR r = 0;
    return SendMessageTimeoutW(h, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, kTrayPingMs, &r) != 0;
}

BOOL CALLBACK collectMonitor(HMONITOR mon, HDC, LPRECT, LPARAM data)
{
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        const RECT &m = mi.rcMonitor;
        const RECT &w = mi.rcWork;
        reinterpret_cast<QList<MonitorWorkArea> *>(data)->append(MonitorWorkArea{QString::fromWCharArray(mi.szDevice),
            QRect(m.left, m.top, m.right - m.left, m.bottom - m.top),
            QRect(w.left, w.top, w.right - w.left, w.bottom - w.top)});
    }
    return TRUE;
}

class WinSystem : public ISystem
{
public:
    bool isElevated() override
    {
        HANDLE t = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &t))
            return false;
        Handle tok(t);
        TOKEN_ELEVATION e{};
        DWORD size = sizeof(e);
        return GetTokenInformation(t, TokenElevation, &e, size, &size) && e.TokenIsElevated;
    }

    bool processRunning(const QString &exeName) override
    {
        return !findProcesses({exeName.trimmed().toLower()}).empty();
    }

    bool explorerShellRunning() override { return !findTrays(L"Shell_TrayWnd").empty(); }

    bool shellTrayResponsive() override
    {
        for (const Tray &t : findTrays(L"Shell_TrayWnd"))
            if (trayResponds(t.hwnd))
                return true;
        return false;
    }

    QList<quint32> shellProcessIds() override
    {
        QList<quint32> out;
        for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
            for (const Tray &t : findTrays(cls))
                if (!out.contains(quint32(t.pid)))
                    out << quint32(t.pid);
        return out;
    }

    QDateTime processCreatedUtc(quint32 pid) override
    {
        if (!pid)
            return {};
        Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid)));
        return proc ? createdUtcOf(proc.h) : QDateTime();
    }

    bool processIsExplorer(quint32 pid) override
    {
        if (!pid)
            return false;
        Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, DWORD(pid)));
        if (!proc || exitedHandle(proc.h))
            return false;
        // Com o handle aberto o pid não pode ser reusado: sameUserSession(pid) é deste processo.
        return isWindowsExplorerPath(imagePathOf(proc.h)) && sameUserSession(DWORD(pid));
    }

    bool shellTrayHung(int minMs) override
    {
        const ULONGLONG start = GetTickCount64();
        for (;;) {
            const std::vector<Tray> trays = findTrays(L"Shell_TrayWnd");
            if (trays.empty())
                return false; // sem barra não há o que estar travado
            for (const Tray &t : trays)
                if (trayResponds(t.hwnd))
                    return false;
            if (GetTickCount64() - start >= ULONGLONG(qMax(0, minMs))) {
                // O Windows também acha que ela está pendurada?
                for (const Tray &t : trays)
                    if (IsHungAppWindow(t.hwnd))
                        return true;
                qInfo("system: a barra não respondeu às sondagens, mas IsHungAppWindow diz que não está pendurada");
                return false;
            }
            Sleep(500);
        }
    }

    QList<StartingExplorer> startingExplorers() override
    {
        const QSet<DWORD> owners = trayOwners();
        const QDateTime now = QDateTime::currentDateTimeUtc();
        QList<StartingExplorer> out;
        for (DWORD pid : findProcesses({QStringLiteral("explorer.exe")})) {
            if (owners.contains(pid))
                continue;
            Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
            if (!proc) {
                // Falha segura (como o "talvez" do Takeover): não dá para ver a idade.
                qWarning("system: explorer.exe %lu sem barra não abre (%lu); conta como subindo", pid, GetLastError());
                out.push_back({quint32(pid), QDateTime()});
                continue;
            }
            if (exitedHandle(proc.h))
                continue;
            const QString image = imagePathOf(proc.h);
            if (!image.isEmpty() && !isWindowsExplorerPath(image))
                continue; // um explorer.exe noutra pasta não é o shell
            if (isFolderOnlyExplorer(commandLineOf(proc.h)))
                continue; // janela de pasta, não o shell subindo
            const QDateTime created = createdUtcOf(proc.h);
            const qint64 age = created.isValid() ? created.msecsTo(now) : -1;
            if (image.isEmpty() || !created.isValid() || age < 0) {
                qWarning("system: explorer.exe %lu sem barra com caminho ou hora ilegível; conta como subindo", pid);
                out.push_back({quint32(pid), created});
            } else if (age < kExplorerYoungMs) {
                qInfo("system: explorer.exe %lu nasceu há %lld ms e ainda não tem barra (subindo?)", pid, age);
                out.push_back({quint32(pid), created});
            }
        }
        return out;
    }

    bool explorerAliveWithoutTray(quint32 pid, const QDateTime &created) override
    {
        const std::vector<DWORD> live = findProcesses({QStringLiteral("explorer.exe")});
        if (std::find(live.begin(), live.end(), DWORD(pid)) == live.end())
            return false;
        if (trayOwners().contains(DWORD(pid)))
            return false; // mostrou a barra
        Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, DWORD(pid)));
        if (!proc)
            return true; // segue na lista e não dá para conferir: falha segura
        if (exitedHandle(proc.h))
            return false;
        const QDateTime now = createdUtcOf(proc.h);
        if (created.isValid() && now.isValid() && now != created)
            return false; // pid reaproveitado: outro processo
        return true;
    }

    bool terminateShellProcess(quint32 pid, const QDateTime &createdBefore) override
    {
        if (!pid || pid == GetCurrentProcessId())
            return false;
        Handle proc(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid)));
        if (!proc) {
            qWarning("system: não abriu o pid %u para encerrar (%lu)", pid, GetLastError());
            return false;
        }
        if (exitedHandle(proc.h))
            return true; // já saiu
        // Tudo conferido neste handle (o pid não muda de dono enquanto ele está aberto).
        const QString image = imagePathOf(proc.h);
        if (GetProcessId(proc.h) != DWORD(pid) || !isWindowsExplorerPath(image) || !sameUserSession(DWORD(pid))) {
            qWarning().noquote() << "system: recusado encerrar o pid" << pid << "(imagem" << image
                                 << "ou outra sessão/usuário)";
            return false;
        }
        if (createdBefore.isValid()) {
            const QDateTime created = createdUtcOf(proc.h);
            if (!created.isValid() || !(created < createdBefore)) {
                qWarning("system: recusado encerrar o explorer.exe %u (nasceu depois do takeover ou hora ilegível)",
                         pid);
                return false;
            }
        }
        if (!TerminateProcess(proc.h, 1)) {
            qWarning("system: TerminateProcess(explorer.exe %u) falhou (%lu)", pid, GetLastError());
            return false;
        }
        const bool gone = WaitForSingleObject(proc.h, kShellKillWaitMs) == WAIT_OBJECT_0;
        if (gone)
            qInfo("system: explorer.exe %u encerrado", pid);
        else
            qWarning("system: explorer.exe %u aceitou o TerminateProcess mas ainda não saiu em 5 s "
                     "(conta como encerrado; o Winlogon é esperado)", pid);
        return true; // TerminateProcess aceito: encerrado, mesmo com saída lenta
    }

    std::optional<QDateTime> shellCreatedUtc() override
    {
        std::optional<QDateTime> oldest;
        for (const Tray &t : findTrays(L"Shell_TrayWnd")) {
            Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, t.pid));
            const QDateTime at = proc ? createdUtcOf(proc.h) : QDateTime();
            if (!at.isValid())
                continue;
            if (!oldest || at < *oldest)
                oldest = at;
        }
        return oldest;
    }

    bool otherTamashi2Running() override { return !findProcesses({QStringLiteral("tamashi2.exe")}).empty(); }

    bool processAlive(quint32 pid) override
    {
        if (!pid)
            return false;
        Handle proc(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, DWORD(pid)));
        if (!proc || WaitForSingleObject(proc.h, 0) != WAIT_TIMEOUT)
            return false;
        return fileNameOf(imagePathOf(proc.h)).compare(QLatin1String("tamashi2.exe"), Qt::CaseInsensitive) == 0;
    }

    bool closeExplorerShell() override
    {
        const std::vector<Tray> trays = findTrays(L"Shell_TrayWnd");
        const std::vector<Tray> secondary = findTrays(L"Shell_SecondaryTrayWnd");
        if (trays.empty() && secondary.empty())
            return true;

        // Handles antes de postar: só para anotar se os processos saíram (a barra sumir
        // basta; no build 26300 o explorer.exe original fica vivo sem ela).
        QSet<DWORD> pids;
        for (const Tray &t : trays)
            pids.insert(t.pid);
        for (const Tray &t : secondary)
            pids.insert(t.pid);
        std::vector<Handle> procs;
        for (DWORD pid : pids)
            procs.emplace_back(OpenProcess(SYNCHRONIZE, FALSE, pid));

        for (const Tray &t : trays)
            PostMessageW(t.hwnd, kExitExplorerMsg, 0, 0);

        const ULONGLONG deadline = GetTickCount64() + kCloseTimeoutMs;
        for (;;) {
            if (findTrays(L"Shell_TrayWnd").empty() && findTrays(L"Shell_SecondaryTrayWnd").empty()) {
                int alive = 0;
                for (const Handle &p : procs)
                    alive += (p && WaitForSingleObject(p.h, 0) == WAIT_TIMEOUT) ? 1 : 0;
                if (alive)
                    qInfo("system: a barra sumiu com 0x5B4; %d processo(s) do shell seguem vivos "
                          "(o restore os encerra)", alive);
                return true;
            }
            if (GetTickCount64() >= deadline)
                break;
            Sleep(100);
        }
        // Sem TerminateProcess aqui: fechar é o 0x5B4; encerrar o processo é do restore.
        qWarning("system: a barra não sumiu com 0x5B4 em %lu ms", kCloseTimeoutMs);
        return false;
    }

    bool launchExplorerShell() override
    {
        if (explorerShellRunning()) {
            // Nunca dois shells: com uma barra (mesmo travada) não lança nada.
            const bool ok = shellTrayResponsive();
            if (!ok)
                qWarning("system: há uma barra que não responde; o Explorer NÃO é lançado por cima dela");
            return ok;
        }
        // O explorer.exe que este objeto lançou ainda vive sem barra (o mesmo processo pela
        // hora de criação; sem limite de idade): espera ele, nunca lança um segundo.
        if (m_launchedPid && m_launchedAt.isValid() && explorerAliveWithoutTray(m_launchedPid, m_launchedAt)) {
            qWarning("system: o explorer.exe %u lançado antes segue vivo sem barra; esperando ele em vez de "
                     "lançar outro", m_launchedPid);
            const ULONGLONG until = GetTickCount64() + kOwnLaunchWaitMs;
            while (GetTickCount64() < until) {
                if (shellTrayResponsive())
                    return true;
                Sleep(100);
            }
            return shellTrayResponsive();
        }
        if (isElevated())
            qWarning("system: subindo o Explorer de um processo elevado (nascerá elevado)");

        wchar_t win[MAX_PATH];
        const UINT n = GetWindowsDirectoryW(win, MAX_PATH);
        if (!n || n >= MAX_PATH)
            return false;
        const std::wstring dir(win, n);
        const std::wstring exe = dir + L"\\explorer.exe";
        std::wstring cmd = L"\"" + exe + L"\"";

        // Ambiente limpo do usuário: nada das XDG_*/QS_*/QSG_*/QML_* que o v2 pôs no próprio
        // ambiente (todo app aberto pelo shell novo herdaria). Sem o bloco: cópia do ambiente
        // atual sem essas variáveis (addedEnvVars) nem as TAMASHI2_*.
        void *userEnv = nullptr;
        std::wstring fallbackEnv;
        {
            HANDLE t = nullptr;
            if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &t)) {
                Handle tok(t);
                if (!CreateEnvironmentBlock(&userEnv, t, FALSE)) {
                    qWarning("system: CreateEnvironmentBlock falhou (%lu); usando o ambiente atual filtrado",
                             GetLastError());
                    userEnv = nullptr;
                }
            } else {
                qWarning("system: OpenProcessToken falhou (%lu); usando o ambiente atual filtrado", GetLastError());
            }
        }
        if (!userEnv) {
            QStringList entries;
            if (wchar_t *block = GetEnvironmentStringsW()) {
                for (const wchar_t *p = block; *p; p += wcslen(p) + 1)
                    entries << QString::fromWCharArray(p);
                FreeEnvironmentStringsW(block);
            }
            for (const QString &e : withoutAddedEnv(entries)) {
                fallbackEnv += e.toStdWString();
                fallbackEnv.push_back(L'\0');
            }
            fallbackEnv.push_back(L'\0');
            if (fallbackEnv.size() == 1)
                fallbackEnv.push_back(L'\0'); // bloco vazio: dois nulos
        }
        void *env = userEnv ? userEnv : static_cast<void *>(fallbackEnv.data());

        PROCESS_INFORMATION pi{};
        bool brokeAway = false;
        DWORD firstError = 0;
        // Herda o token deste processo (não elevado por contrato): o shell nasce como o usuário.
        const BOOL created = createProcessBreakaway(exe.c_str(), cmd.data(), CREATE_UNICODE_ENVIRONMENT, env,
                                                    dir.c_str(), &pi, &brokeAway, &firstError);
        const DWORD createError = created ? 0 : GetLastError();
        if (userEnv)
            DestroyEnvironmentBlock(userEnv);
        if (!created) {
            qWarning("system: CreateProcessW(explorer.exe) falhou (%lu; com breakaway: %lu)", createError, firstError);
            return false;
        }
        qInfo("system: explorer.exe lançado, pid %lu (%s, ambiente %s)", pi.dwProcessId,
              brokeAway ? "fora do job" : "dentro do job do processo; breakaway negado",
              userEnv ? "do usuário" : "atual filtrado");
        m_launchedPid = quint32(pi.dwProcessId);
        m_launchedAt = createdUtcOf(pi.hProcess);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);

        const ULONGLONG deadline = GetTickCount64() + kLaunchTimeoutMs;
        while (GetTickCount64() < deadline) {
            if (shellTrayResponsive())
                return true;
            Sleep(100);
        }
        qWarning("system: o Explorer não mostrou uma barra que responda em %lu ms", kLaunchTimeoutMs);
        return shellTrayResponsive();
    }

    int killProcesses(const QStringList &exeNames) override
    {
        QSet<QString> want;
        for (const QString &n : exeNames) {
            if (isDenied(n)) {
                qWarning().noquote() << "system: recusado fechar" << n;
                continue;
            }
            want.insert(n.trimmed().toLower());
        }
        if (want.isEmpty())
            return 0;
        int killed = 0;
        const QStringList roots = allowedRoots();
        for (DWORD pid : findProcesses(want)) {
            Handle proc(OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
            if (!proc)
                continue;
            // Confere a imagem real deste handle (o pid pode ter sido reusado): nome da
            // lista, fora dos proibidos e dentro de uma pasta do Windows. Ilegível = não fecha.
            const QString full = imagePathOf(proc.h);
            const QString real = fileNameOf(full);
            if (full.isEmpty() || isDenied(real) || !want.contains(real.toLower()))
                continue;
            if (!isAllowedPath(full, roots)) {
                qInfo().noquote() << "system: não fecha" << full << "(fora das pastas do Windows)";
                continue;
            }
            if (!TerminateProcess(proc.h, 1))
                continue;
            WaitForSingleObject(proc.h, kKillWaitMs);
            ++killed;
        }
        return killed;
    }

    std::optional<quint32> readSeparateProcess(bool *readable) override
    {
        if (readable)
            *readable = true;
        DWORD v = 0;
        DWORD size = sizeof(v);
        DWORD type = 0;
        // Sem filtro de tipo: tipo errado tem de virar "ilegível", não "ausente".
        const LSTATUS s =
            RegGetValueW(HKEY_CURRENT_USER, kAdvancedKey, kSeparateProcess, RRF_RT_ANY, &type, &v, &size);
        if (s == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(DWORD))
            return quint32(v);
        if (s == ERROR_FILE_NOT_FOUND || s == ERROR_PATH_NOT_FOUND)
            return std::nullopt;
        if (readable)
            *readable = false;
        if (s == ERROR_SUCCESS || s == ERROR_MORE_DATA)
            qWarning("system: SeparateProcess existe com tipo %lu (não DWORD)", type);
        else
            qWarning("system: leitura de SeparateProcess falhou (%ld)", long(s));
        return std::nullopt;
    }

    void writeSeparateProcess(std::optional<quint32> v) override
    {
        HKEY key = nullptr;
        if (v) {
            LSTATUS s = RegCreateKeyExW(HKEY_CURRENT_USER, kAdvancedKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr);
            if (s == ERROR_SUCCESS) {
                const DWORD d = *v;
                s = RegSetValueExW(key, kSeparateProcess, 0, REG_DWORD, reinterpret_cast<const BYTE *>(&d), sizeof(d));
                RegCloseKey(key);
            }
            if (s != ERROR_SUCCESS)
                qWarning("system: gravar SeparateProcess falhou (%ld)", long(s));
            return;
        }
        LSTATUS s = RegOpenKeyExW(HKEY_CURRENT_USER, kAdvancedKey, 0, KEY_SET_VALUE, &key);
        if (s == ERROR_SUCCESS) {
            s = RegDeleteValueW(key, kSeparateProcess);
            RegCloseKey(key);
        }
        if (s != ERROR_SUCCESS && s != ERROR_FILE_NOT_FOUND)
            qWarning("system: apagar SeparateProcess falhou (%ld)", long(s));
    }

    QList<MonitorWorkArea> monitors() override
    {
        QList<MonitorWorkArea> out;
        EnumDisplayMonitors(nullptr, nullptr, &collectMonitor, reinterpret_cast<LPARAM>(&out));
        return out;
    }

    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        // Mesmas regras do compat/wayland/workarea.cpp: só área válida dentro de um
        // monitor que existe agora; sem SPIF_UPDATEINIFILE (nada vai para o perfil).
        if (!work.isValid() || work.isEmpty() || !monitor.contains(work))
            return false;
        bool present = false;
        for (const MonitorWorkArea &m : monitors())
            present = present || m.monitor == monitor;
        if (!present)
            return false;
        // Nunca espera janela nenhuma (sys::writeWorkAreaNoWait): um app travado na
        // saída não pode impedir o restaurar de encerrar o Explorer original.
        return sys::writeWorkAreaNoWait(work, sys::realWorkAreaCalls());
    }

    bool windowMatches(quintptr hwnd, quint32 pid, const QString &cls) override
    {
        const HWND h = reinterpret_cast<HWND>(hwnd);
        if (!hwnd || !IsWindow(h))
            return false;
        DWORD owner = 0;
        GetWindowThreadProcessId(h, &owner);
        wchar_t buf[256] = {};
        GetClassNameW(h, buf, 256);
        return owner == DWORD(pid) && QString::fromWCharArray(buf) == cls;
    }

    // Assíncrono: nunca espera (nem manda mensagem síncrona para) o outro processo.
    void showWindowNoActivate(quintptr hwnd) override
    {
        const HWND h = reinterpret_cast<HWND>(hwnd);
        ShowWindowAsync(h, IsIconic(h) ? SW_SHOWMINNOACTIVE : SW_SHOWNA);
    }

private:
    // O último explorer.exe que este objeto lançou (pid + hora de criação do handle).
    quint32 m_launchedPid = 0;
    QDateTime m_launchedAt;
};

} // namespace

bool writeWorkAreaNoWait(const QRect &work, const WorkAreaCalls &calls)
{
    // Sem SPIF_SENDCHANGE: ele manda WM_SETTINGCHANGE com SendMessage e espera cada
    // janela de topo (trava numa travada). O aviso vai depois, sem esperar ninguém.
    if (!calls.set || !calls.set(work, 0))
        return false;
    if (calls.notifyAll && !calls.notifyAll())
        qWarning("system: aviso WM_SETTINGCHANGE (SPI_SETWORKAREA) falhou (%lu)", GetLastError());
    return true;
}

WorkAreaCalls realWorkAreaCalls()
{
    WorkAreaCalls c;
    c.set = [](const QRect &work, unsigned flags) {
        RECT rc{work.x(), work.y(), work.x() + work.width(), work.y() + work.height()};
        if (!SystemParametersInfoW(SPI_SETWORKAREA, 0, &rc, flags)) {
            qWarning("system: SPI_SETWORKAREA falhou (%lu)", GetLastError());
            return false;
        }
        return true;
    };
    // Assíncrono para as janelas de outras threads (as maximizadas se reacomodam).
    c.notifyAll = [] { return SendNotifyMessageW(HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETWORKAREA, 0) != FALSE; };
    return c;
}

std::unique_ptr<ISystem> createWinSystem()
{
    return std::make_unique<WinSystem>();
}

} // namespace sys
} // namespace v2
