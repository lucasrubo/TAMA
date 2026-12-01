#include "v2/startup.h"

#include "v2/usersid.h"
#include "v2/watchdog.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QDeadlineTimer>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QThread>

#include <windows.h>
#include <tlhelp32.h>

#include <atomic>
#include <string>

namespace v2::startup {

Options parseOptions(int argc, char *argv[])
{
    Options o;
    for (int i = 1; i < argc; ++i) {
        const char *a = argv[i];
        if (qstrcmp(a, "--takeover") == 0) {
            o.takeover = true;
        } else if (qstrcmp(a, "--restore") == 0) {
            o.restore = true;
        } else if (qstrcmp(a, "--install-autostart") == 0) {
            o.installAutostart = true;
        } else if (qstrcmp(a, "--admin") == 0) {
            o.autostartAdmin = true;
        } else if (qstrcmp(a, "--uninstall-autostart") == 0) {
            o.uninstallAutostart = true;
        } else if (qstrcmp(a, "--no-ui") == 0) {
            o.noUi = true;
        } else if (qstrcmp(a, "--shortcuts") == 0) {
            o.shortcuts = true;
        } else if (qstrcmp(a, "--ipc-server") == 0) {
            o.ipcServer = true;
        } else if (qstrcmp(a, "--quit-after") == 0 && i + 1 < argc) {
            bool ok = false;
            const int ms = QByteArray(argv[++i]).toInt(&ok);
            if (ok && ms >= 0)
                o.quitAfterMs = ms;
        }
    }
    return o;
}

QString instanceMutexName()
{
    const QString scope = sys::usingFakeSystem() ? qEnvironmentVariable("TAMASHI2_SETTINGS_SCOPE") : QString();
    return scope.isEmpty() ? QStringLiteral("Local\\Tamashi2") : QStringLiteral("Local\\Tamashi2-") + scope;
}

QString ipcPipeNameFor(bool fakeSystem, const QString &scope, quint32 sessionId, const QString &userSid)
{
    if (fakeSystem && !scope.isEmpty())
        return QStringLiteral("Tamashi2-ipc-") + scope;
    const QByteArray sidHash = userSid.isEmpty()
        ? QByteArray("nosid")
        : QCryptographicHash::hash(userSid.toUtf8(), QCryptographicHash::Sha256).toHex().left(8);
    return QStringLiteral("Tamashi2-ipc-%1-%2").arg(sessionId).arg(QString::fromLatin1(sidHash));
}

QString ipcPipeName()
{
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return ipcPipeNameFor(sys::usingFakeSystem(), qEnvironmentVariable("TAMASHI2_SETTINGS_SCOPE"), quint32(session),
                          usersid::processUserSid());
}

const char *resultName(Takeover::EngageResult r)
{
    using E = Takeover::EngageResult;
    switch (r) {
    case E::Engaged: return "Engaged";
    case E::SkippedElevated: return "SkippedElevated";
    case E::AlreadyEngaged: return "AlreadyEngaged";
    case E::StateWriteFailed: return "StateWriteFailed";
    case E::ShellCloseFailed: return "ShellCloseFailed";
    case E::Busy: return "Busy";
    case E::NoShellToTakeOver: return "NoShellToTakeOver";
    case E::RegistryUnreadable: return "RegistryUnreadable";
    }
    return "?";
}

const char *resultName(Takeover::RestoreResult r)
{
    using R = Takeover::RestoreResult;
    switch (r) {
    case R::NothingToDo: return "NothingToDo";
    case R::Restored: return "Restored";
    case R::Incomplete: return "Incomplete";
    case R::SkippedLiveOwner: return "SkippedLiveOwner";
    case R::Busy: return "Busy";
    }
    return "?";
}

int runRestore()
{
    auto sys = ISystem::create();
    const QString dir = v2::stateDir();
    const Takeover::RestoreResult r = Takeover::restoreStale(sys.get(), dir, Takeover::RestoreMode::Explicit);
    // Rastro do caminho de emergência (sem log do app: --restore não sobe o app).
    QFile log(QDir(dir).filePath(QStringLiteral("restore.log")));
    if (log.size() > 256 * 1024)
        log.remove();
    if (log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        log.write(QStringLiteral("%1 --restore mode=Explicit result=%2 pid=%3\n")
                      .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                           QLatin1String(resultName(r)))
                      .arg(GetCurrentProcessId())
                      .toUtf8());
    }
    switch (r) {
    case Takeover::RestoreResult::Incomplete: return 1;
    case Takeover::RestoreResult::Busy: return 3;
    default: return 0;
    }
}

bool startWatchdog(WatchdogLink &link, bool respawn)
{
    if (sys::usingFakeSystem()) {
        const char *var = respawn ? "TAMASHI2_FAKE_WATCHDOG_RESPAWN_FAILS" : "TAMASHI2_FAKE_WATCHDOG_SPAWN_FAILS";
        if (qEnvironmentVariableIntValue(var) == 1) {
            qWarning("watchdog: falha simulada (%s)", var);
            return false;
        }
    }
    return link.start();
}

bool waitForShell(ISystem *sys, int timeoutMs, int pollMs)
{
    if (timeoutMs < 0)
        timeoutMs = sys::testEnvInt("TAMASHI2_SHELL_WAIT_MS", 60000);
    if (sys->shellTrayResponsive())
        return true;
    qInfo("startup: sem shell do Explorer ainda (logon?); esperando até %d ms antes do restore", timeoutMs);
    const QDeadlineTimer deadline(timeoutMs);
    while (!deadline.hasExpired()) {
        QThread::msleep(qBound(1, pollMs, int(qMax<qint64>(1, deadline.remainingTime()))));
        if (sys->shellTrayResponsive()) {
            qInfo("startup: o shell do Explorer apareceu");
            return true;
        }
    }
    qWarning("startup: nenhum shell em %d ms; seguindo (o restore do início pode subir o Explorer)", timeoutMs);
    return false;
}

namespace {
bool closeAppOnly(qintptr lParam)
{
    return (quint64(lParam) & ENDSESSION_CLOSEAPP) != 0;
}
} // namespace

SessionAction sessionAction(unsigned msg, quintptr wParam, qintptr lParam)
{
    if (msg == WM_QUERYENDSESSION)
        return SessionAction::AllowEnd;
    if (msg == WM_ENDSESSION && wParam && !closeAppOnly(lParam))
        return SessionAction::EndSession;
    return SessionAction::None;
}

namespace {
std::atomic<bool> g_sessionEnding{false};
} // namespace

bool noteSessionMessage(unsigned msg, quintptr wParam, qintptr lParam)
{
    if (msg == WM_ENDSESSION && closeAppOnly(lParam))
        return false; // Restart Manager: não é logoff
    if (msg == WM_ENDSESSION && wParam) {
        if (!g_sessionEnding.exchange(true))
            qInfo("session ending (message 0x%x)", msg);
        return true;
    }
    if (msg == WM_ENDSESSION && !wParam) {
        if (g_sessionEnding.exchange(false))
            qInfo("session end cancelled");
        return true;
    }
    return false;
}

void resetSessionEnding()
{
    g_sessionEnding = false;
}

bool sessionEnding()
{
    return g_sessionEnding || sys::systemShuttingDown();
}

bool SessionEndFilter::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *)
{
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        if (const auto *m = static_cast<const MSG *>(message))
            noteSessionMessage(m->message, m->wParam, m->lParam);
    }
    return false; // nunca consome: o Qt segue com o tratamento dele
}

void releaseTakeover(Takeover &takeover, bool ending)
{
    if (ending) {
        takeover.releaseForLogoff();
        qInfo("exit: session ending, takeover released for logoff (Explorer not relaunched)");
    } else {
        takeover.release();
        qInfo("exit: takeover released");
    }
}

bool v1Running()
{
    DWORD mySession = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &mySession);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof pe;
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe)) {
        if (_wcsicmp(pe.szExeFile, L"tamashi.exe") != 0)
            continue;
        DWORD session = 0;
        // Sessão ilegível conta como desta (na dúvida, o v1 está aqui).
        found = !ProcessIdToSessionId(pe.th32ProcessID, &session) || session == mySession;
    }
    CloseHandle(snap);
    return found;
}

V1Close closeV1(int timeoutMs)
{
    if (sys::usingFakeSystem()) {
        qInfo("v1 close skipped (log system)");
        return V1Close::SkippedFakeSystem;
    }
    if (!v1Running())
        return V1Close::NotRunning;
    const QString exe = QDir::toNativeSeparators(
        qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("/Programs/Tamashi/tamashi.exe"));
    if (!QFileInfo(exe).isFile()) {
        qWarning().noquote() << "v1 rodando, mas" << exe << "não existe; não dá para fechá-lo";
        return V1Close::StillRunning;
    }
    qInfo().noquote() << "v1 rodando; mandando" << exe << "--quit";
    const QDeadlineTimer deadline(timeoutMs);
    std::wstring cmd = QStringLiteral("\"%1\" --quit").arg(exe).toStdWString();
    const std::wstring app = exe.toStdWString();
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(app.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si,
                       &pi)) {
        WaitForSingleObject(pi.hProcess, DWORD(qMax<qint64>(0, deadline.remainingTime())));
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else {
        qWarning() << "v1: CreateProcess(--quit) falhou, erro" << GetLastError();
    }
    while (v1Running()) {
        if (deadline.hasExpired()) {
            qWarning("v1 não saiu em %d ms", timeoutMs);
            return V1Close::StillRunning;
        }
        QThread::msleep(100);
    }
    qInfo("v1 fechado");
    return V1Close::Closed;
}

// Sem o Explorer, o Windows desenha cada janela minimizada como uma tirinha de título no
// canto inferior esquerdo. O Explorer liga ARW_HIDE quando sobe (minimizada = some da
// tela); com o takeover o v2 faz o mesmo. Sem SPIF_UPDATEINIFILE: não grava no perfil, e o
// Explorer, ao voltar, deixa como sempre deixa (ARW_HIDE).
static void hideMinimizedStubs()
{
    if (sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        return;
    MINIMIZEDMETRICS mm{sizeof(mm)};
    if (!SystemParametersInfoW(SPI_GETMINIMIZEDMETRICS, sizeof(mm), &mm, 0)) {
        qWarning("takeover: SPI_GETMINIMIZEDMETRICS falhou (%lu)", GetLastError());
        return;
    }
    if (mm.iArrange & ARW_HIDE)
        return;
    mm.iArrange |= ARW_HIDE;
    if (SystemParametersInfoW(SPI_SETMINIMIZEDMETRICS, sizeof(mm), &mm, 0)) {
        ArrangeIconicWindows(GetDesktopWindow()); // as que já estavam minimizadas também somem
        qInfo("takeover: janelas minimizadas escondidas (ARW_HIDE), como com o Explorer");
    } else {
        qWarning("takeover: SPI_SETMINIMIZEDMETRICS falhou (%lu)", GetLastError());
    }
}

bool engage(Takeover &takeover, ISystem *sys)
{
    const Takeover::EngageResult r = takeover.engage();
    qInfo("engage returned: %s", resultName(r));
    switch (r) {
    case Takeover::EngageResult::Engaged:
    case Takeover::EngageResult::AlreadyEngaged:
        hideMinimizedStubs();
        return true;
    case Takeover::EngageResult::ShellCloseFailed:
        // O engage já desfez tudo; o shell estava de pé antes, então tem de estar agora.
        // Pelo Takeover (com os pids do estado): nunca um explorer.exe lançado com o
        // original vivo sem barra.
        if (!sys->shellTrayResponsive()) {
            qWarning("takeover: o shell ficou fora depois da falha; garantindo o Explorer");
            const TakeoverState st = takeover.state();
            Takeover::ensureShell(sys, &st, Takeover::RestoreMode::Explicit);
        }
        break;
    default:
        break;
    }
    qWarning("takeover não ligado (%s); seguindo sem --takeover", resultName(r));
    return false;
}

} // namespace v2::startup
