#include "v2/watchdog.h"
#include "v2/explorermode.h"

#include "v2/crash.h"
#include "v2/hiddenwindows.h"
#include "v2/hangdetector.h"
#include "v2/paths.h"
#include "v2/system.h"
#include "v2/takeover.h"
#include "v2/takeoverstate.h"
#include "v2/winproc.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <algorithm>

#include <windows.h>

namespace v2 {

namespace {

constexpr int kHotkeyId = 0x5432; // "T2"
constexpr qint64 kDefaultHangMs = 30000;
constexpr qint64 kDefaultStartupHangMs = 150000;
constexpr qint64 kDefaultExitHangMs = 90000; // saída religando o Explorer

const char *phaseName(HangDetector::Phase p)
{
    switch (p) {
    case HangDetector::Phase::Starting:
        return "starting";
    case HangDetector::Phase::Exiting:
        return "exiting";
    case HangDetector::Phase::Running:
        break;
    }
    return "running";
}

constexpr int kDefaultLockMs = 15000;
constexpr int kDefaultSecondLookMs = 8000;
constexpr int kDefaultShutdownWaitMs = 60000;
constexpr int kHotkeyWinlogonWaitMs = 1500; // atalho de emergência: Explorer logo
constexpr int kShutdownPollMs = 500;
constexpr int kSpawnerWaitMs = 10000;
constexpr qint64 kLogRotateBytes = 512 * 1024;
constexpr wchar_t kWindowClass[] = L"Tamashi2Watchdog";

// Mapeamento do batimento: [0] carimbo (nunca 0), [1] fase.
constexpr DWORD kBeatBytes = 2 * sizeof(quint64);

// Relógio monotônico em ms que não anda com a máquina suspensa.
qint64 nowMs()
{
    ULONGLONG t = 0;
    QueryUnbiasedInterruptTime(&t); // unidades de 100 ns
    return qint64(t / 10000);
}

int envInt(const char *name, int def)
{
    return sys::testEnvInt(name, def); // só com o sistema falso
}

QString g_logPath;

void appendLog(const QString &text)
{
    const QString line = QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss.zzz ")) + text + u'\n';
    OutputDebugStringW(reinterpret_cast<const wchar_t *>(line.utf16()));
    if (g_logPath.isEmpty())
        return;
    QFile f(g_logPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text))
        f.write(line.toUtf8());
}

void logHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    static const char *const kinds[] = {"debug", "warning", "critical", "fatal", "info"};
    const char *kind = type >= 0 && type < int(std::size(kinds)) ? kinds[type] : "?";
    appendLog(QStringLiteral("[%1] %2").arg(QLatin1String(kind), msg));
}

QString imageName(HANDLE proc)
{
    wchar_t buf[MAX_PATH * 4];
    DWORD len = DWORD(std::size(buf));
    if (!QueryFullProcessImageNameW(proc, 0, buf, &len))
        return {};
    return QFileInfo(QString::fromWCharArray(buf, int(len))).fileName();
}

QString ownExePath()
{
    wchar_t exe[32768];
    const DWORD n = GetModuleFileNameW(nullptr, exe, DWORD(std::size(exe)));
    if (!n || n >= std::size(exe))
        return {};
    return QString::fromWCharArray(exe, int(n));
}

// Derruba o v2 vigiado, só se o handle for mesmo de um tamashi2.exe com esse pid (o
// vigiado é sempre o app, tamashi2.exe; nunca um tamashi2-watchdog.exe).
void killWatched(HANDLE proc, DWORD pid, int code, const char *why)
{
    const DWORD actualPid = GetProcessId(proc);
    const QString name = imageName(proc);
    if (actualPid != pid || name.compare(QLatin1String("tamashi2.exe"), Qt::CaseInsensitive) != 0) {
        appendLog(QStringLiteral("kill refused (%1): handle is pid %2 image '%3', expected tamashi2.exe pid %4")
                      .arg(QLatin1String(why)).arg(actualPid).arg(name).arg(pid));
        return;
    }
    if (!TerminateProcess(proc, UINT(code))) {
        appendLog(QStringLiteral("TerminateProcess failed (%1): error %2; v2 still alive; restoring alongside it")
                      .arg(QLatin1String(why)).arg(GetLastError()));
        return;
    }
    if (WaitForSingleObject(proc, 5000) != WAIT_OBJECT_0)
        appendLog(QStringLiteral("pid %1 still alive 5 s after TerminateProcess; v2 still alive; restoring alongside it").arg(pid));
    else
        appendLog(QStringLiteral("pid %1 terminated (%2)").arg(pid).arg(QLatin1String(why)));
}

const char *resultName(Takeover::RestoreResult r)
{
    switch (r) {
    case Takeover::RestoreResult::NothingToDo: return "nothing-to-do";
    case Takeover::RestoreResult::Restored: return "restored";
    case Takeover::RestoreResult::Incomplete: return "incomplete";
    case Takeover::RestoreResult::SkippedLiveOwner: return "skipped-live-owner";
    case Takeover::RestoreResult::Busy: return "busy";
    }
    return "?";
}

// Intervalos (ms) antes de cada tentativa de restauração: ~60 s no total.
// TAMASHI2_WATCHDOG_RETRY_MS="0,10,10" muda isso nos testes (só com o sistema falso).
QList<int> retrySchedule()
{
    QList<int> out;
    if (sys::usingFakeSystem()) {
        for (const QString &part : qEnvironmentVariable("TAMASHI2_WATCHDOG_RETRY_MS").split(u',', Qt::SkipEmptyParts)) {
            bool ok = false;
            const int v = part.trimmed().toInt(&ok);
            if (ok && v >= 0)
                out << v;
        }
    }
    if (out.isEmpty())
        out = {0, 2000, 4000, 8000, 15000, 15000, 15000};
    return out;
}

// Repassa tudo e conta os launchExplorerShell (o "segundo olhar" só vem depois de um
// resultado que não lançou o Explorer).
class CountingSystem : public ISystem
{
public:
    explicit CountingSystem(std::unique_ptr<ISystem> inner) : m(std::move(inner)) {}
    int launches = 0;

    bool isElevated() override { return m->isElevated(); }
    bool processRunning(const QString &exe) override { return m->processRunning(exe); }
    bool explorerShellRunning() override { return m->explorerShellRunning(); }
    bool shellTrayResponsive() override { return m->shellTrayResponsive(); }
    QList<quint32> shellProcessIds() override { return m->shellProcessIds(); }
    QDateTime processCreatedUtc(quint32 pid) override { return m->processCreatedUtc(pid); }
    bool processIsExplorer(quint32 pid) override { return m->processIsExplorer(pid); }
    bool terminateShellProcess(quint32 pid, const QDateTime &createdBefore) override
    {
        return m->terminateShellProcess(pid, createdBefore);
    }
    bool shellTrayHung(int minMs) override { return m->shellTrayHung(minMs); }
    QList<StartingExplorer> startingExplorers() override { return m->startingExplorers(); }
    bool explorerAliveWithoutTray(quint32 pid, const QDateTime &created) override
    {
        return m->explorerAliveWithoutTray(pid, created);
    }
    std::optional<QDateTime> shellCreatedUtc() override { return m->shellCreatedUtc(); }
    bool otherTamashi2Running() override { return m->otherTamashi2Running(); }
    bool processAlive(quint32 pid) override { return m->processAlive(pid); }
    bool closeExplorerShell() override { return m->closeExplorerShell(); }
    bool launchExplorerShell() override
    {
        ++launches;
        return m->launchExplorerShell();
    }
    int killProcesses(const QStringList &n) override { return m->killProcesses(n); }
    std::optional<quint32> readSeparateProcess(bool *readable) override { return m->readSeparateProcess(readable); }
    void writeSeparateProcess(std::optional<quint32> v) override { m->writeSeparateProcess(v); }
    QList<MonitorWorkArea> monitors() override { return m->monitors(); }
    bool setWorkArea(const QRect &mon, const QRect &work) override { return m->setWorkArea(mon, work); }
    bool windowMatches(quintptr hwnd, quint32 pid, const QString &cls) override
    {
        return m->windowMatches(hwnd, pid, cls);
    }
    void showWindowNoActivate(quintptr hwnd) override { m->showWindowNoActivate(hwnd); }

private:
    std::unique_ptr<ISystem> m;
};

// O estado é de um takeover mais novo cujo dono (outro tamashi2.exe) ainda vive: não
// é nosso para desfazer. Dono mais novo morto = desfaz também.
bool newerLiveOwner(ISystem *sys, const LoadResult &r, qint64 watchedPid)
{
    if (r.status != LoadStatus::Ok || r.state.pid == watchedPid)
        return false;
    const bool alive = r.state.pid > 0 && r.state.pid <= qint64(0xFFFFFFFF) && sys->processAlive(quint32(r.state.pid));
    if (alive)
        appendLog(QStringLiteral("state belongs to a newer takeover (pid %1, watched %2); not undoing")
                      .arg(r.state.pid).arg(watchedPid));
    else
        appendLog(QStringLiteral("state belongs to pid %1 (watched %2), which is not alive either; restoring")
                      .arg(r.state.pid).arg(watchedPid));
    return alive;
}

// O mutex de restore (o mesmo do restoreStale; recursivo na mesma thread).
class WatchdogLock
{
public:
    WatchdogLock()
    {
        const std::wstring name = restoreMutexName().toStdWString();
        m_h = CreateMutexW(nullptr, FALSE, name.c_str());
        if (!m_h)
            return;
        const DWORD w = WaitForSingleObject(m_h, DWORD(envInt("TAMASHI2_RESTORE_LOCK_MS", kDefaultLockMs)));
        m_owned = (w == WAIT_OBJECT_0 || w == WAIT_ABANDONED);
    }
    ~WatchdogLock()
    {
        if (m_owned)
            ReleaseMutex(m_h);
        if (m_h)
            CloseHandle(m_h);
    }
    bool created() const { return m_h != nullptr; }
    bool owned() const { return m_owned; }

private:
    HANDLE m_h = nullptr;
    bool m_owned = false;
};

// Uma tentativa, com o mesmo mutex que o restoreStale pega (recursivo na mesma
// thread): entre ler o dono do estado e restaurar, ninguém grava um estado novo.
QString attemptRestore(ISystem *sys, qint64 watchedPid, const QString &dir)
{
    WatchdogLock lock;
    if (!lock.created())
        return QStringLiteral("lock-failed");
    if (!lock.owned())
        return QStringLiteral("busy");
    if (newerLiveOwner(sys, loadTakeoverState(dir), watchedPid))
        return QStringLiteral("newer-owner");
    return QLatin1String(resultName(Takeover::restoreStale(sys, dir, Takeover::RestoreMode::Explicit)));
}

// Segundo olhar (C1): o primeiro pode ter visto o shell ORIGINAL ainda saindo do 0x5B4
// (de pé) e não religado nada. Sem estado, sem shell e sem outro tamashi2 vivo (que pode
// estar no meio de um takeover novo) = sobe o Explorer. Estado presente = restore normal.
QString secondLook(CountingSystem *sys, qint64 watchedPid, const QString &dir)
{
    WatchdogLock lock;
    if (!lock.owned())
        appendLog(QStringLiteral("second look without the restore mutex"));
    const LoadResult r = loadTakeoverState(dir);
    if (newerLiveOwner(sys, r, watchedPid))
        return QStringLiteral("newer-owner");
    if (r.status != LoadStatus::Missing)
        return QLatin1String(resultName(Takeover::restoreStale(sys, dir, Takeover::RestoreMode::Explicit)));
    if (sys->shellTrayResponsive())
        return QStringLiteral("shell-up");
    if (sys->otherTamashi2Running())
        return QStringLiteral("other-tamashi2-alive");
    if (sys->explorerShellRunning()) {
        // Barra travada de um explorer.exe que não sabemos se é o original: nunca é
        // encerrada, e nada é lançado por cima dela.
        appendLog(QStringLiteral("second look: a taskbar exists but does not respond; not launching over it "
                                 "(restart Explorer from Task Manager)"));
        return QStringLiteral("hung-shell");
    }
    appendLog(QStringLiteral("second look: no state and no shell; ensuring Explorer"));
    // Pelo Takeover: um shell que já está subindo (explorerStartingNow) é esperado, não coberto.
    const int before = sys->launches;
    if (!Takeover::ensureShell(sys, nullptr, Takeover::RestoreMode::Explicit))
        return QStringLiteral("launch-failed");
    return sys->launches > before ? QStringLiteral("launched") : QStringLiteral("shell-up");
}

// Sessão acabando: espera até ~60 s ela acabar de fato (o processo morre junto) ou o
// desligamento ser cancelado. Devolve true se cancelado (restaurar normalmente).
bool sessionEndCancelled()
{
    const int waitMs = envInt("TAMASHI2_WATCHDOG_SHUTDOWN_WAIT_MS", kDefaultShutdownWaitMs);
    const qint64 deadline = nowMs() + waitMs;
    appendLog(QStringLiteral("session ending; waiting up to %1 ms for it to end or be cancelled").arg(waitMs));
    while (nowMs() < deadline) {
        Sleep(DWORD(qMin(kShutdownPollMs, qMax(1, waitMs))));
        if (!sys::systemShuttingDown())
            return true;
    }
    return !sys::systemShuttingDown();
}

// Restaura o que o pid vigiado deixou, tentando de novo (Explorer que não subiu a
// tempo, mutex preso), sem nunca desfazer um takeover mais novo de um dono vivo.
QString restoreFor(qint64 watchedPid, const QString &dir)
{
    // Sessão acabando: nada de Explorer lançado no meio do logoff (nem tentativas). O
    // estado, se ainda existir, fica para o próximo início. Desligamento cancelado: segue.
    if (sys::systemShuttingDown()) {
        if (!sessionEndCancelled()) {
            appendLog(QStringLiteral("session ending; skipped"));
            return QStringLiteral("session-ending");
        }
        appendLog(QStringLiteral("session end cancelled; restoring normally"));
    }
    CountingSystem sys(ISystem::create());
    const QList<int> schedule = retrySchedule();
    QString last;
    bool done = false;
    for (int i = 0; i < schedule.size(); ++i) {
        if (schedule[i] > 0)
            Sleep(DWORD(schedule[i]));
        last = attemptRestore(&sys, watchedPid, dir);
        appendLog(QStringLiteral("restore attempt %1/%2: %3").arg(i + 1).arg(schedule.size()).arg(last));
        if (last == QLatin1String("restored") || last == QLatin1String("nothing-to-do")
            || last == QLatin1String("newer-owner")) {
            done = true;
            break;
        }
    }
    if (!done && (last == QLatin1String("busy") || last == QLatin1String("lock-failed"))) {
        // Como o Takeover::release(): sem o mutex, o mínimo seguro é o shell de pé. As janelas
        // escondidas voltam mesmo assim (não dependem do mutex; idempotente); só o caminho do
        // dono mais novo vivo as deixa em paz.
        const bool newer = newerLiveOwner(&sys, loadTakeoverState(dir), watchedPid);
        if (!newer)
            restoreHiddenWindows(&sys, hiddenWindowsPath(dir), true);
        if (newer) {
            last = QStringLiteral("newer-owner");
        } else if (sys.shellTrayResponsive()) {
            last = QStringLiteral("fallback-shell-up");
        } else {
            // Com o estado: o original que ficou vivo é encerrado e o Winlogon tem a vez;
            // nunca um explorer.exe lançado com o original vivo.
            appendLog(QStringLiteral("restore mutex never free; ensuring Explorer without it"));
            const LoadResult r = loadTakeoverState(dir);
            const int before = sys.launches;
            const bool ok = Takeover::ensureShell(&sys, r.status == LoadStatus::Ok ? &r.state : nullptr,
                                                  Takeover::RestoreMode::Explicit);
            last = !ok ? QStringLiteral("fallback-failed")
                       : sys.launches > before ? QStringLiteral("fallback-launched") : QStringLiteral("fallback-recovered");
        }
    }

    // Segundo olhar depois de um sucesso que não lançou o Explorer: o shell visto de pé
    // podia ser o original no meio da saída.
    const bool success = last == QLatin1String("restored") || last == QLatin1String("nothing-to-do")
        || last == QLatin1String("fallback-shell-up") || last == QLatin1String("fallback-recovered");
    if (success && sys.launches == 0) {
        const int waitMs = envInt("TAMASHI2_WATCHDOG_SECOND_LOOK_MS", kDefaultSecondLookMs);
        appendLog(QStringLiteral("first look: %1 without launching Explorer; second look in %2 ms").arg(last).arg(waitMs));
        if (waitMs > 0)
            Sleep(DWORD(waitMs));
        if (sys::systemShuttingDown()) {
            appendLog(QStringLiteral("second look: session ending; skipped"));
        } else {
            const QString second = secondLook(&sys, watchedPid, dir);
            appendLog(QStringLiteral("second look: %1").arg(second));
            if (second == QLatin1String("launched") || second == QLatin1String("launch-failed")
                || second == QLatin1String("restored") || second == QLatin1String("incomplete"))
                last += QStringLiteral("+second-look-") + second;
        }
    }
    return last;
}

} // namespace

namespace watchdog {

bool startedNoLaterThan(void *target, void *reference)
{
    FILETIME tc, rc, e, k, u;
    if (!GetProcessTimes(HANDLE(target), &tc, &e, &k, &u) || !GetProcessTimes(HANDLE(reference), &rc, &e, &k, &u))
        return true; // ilegível: segue vigiando (desfazer o takeover de um v2 vivo seria pior)
    return CompareFileTime(&tc, &rc) <= 0;
}

QString watchdogExeName()
{
    return QStringLiteral("tamashi2-watchdog.exe");
}

QString readyEventName(quint32 watchedPid)
{
    return sys::scopedName(QStringLiteral("Local\\Tamashi2WatchdogReady")) + QStringLiteral("-%1").arg(watchedPid);
}

} // namespace watchdog

namespace {

class HeartbeatWriter;
QPointer<HeartbeatWriter> g_writer;

class HeartbeatWriter : public QObject
{
public:
    explicit HeartbeatWriter(QObject *parent)
        : QObject(parent)
    {
        const QString name = heartbeatName();
        m_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, kBeatBytes,
                                   reinterpret_cast<const wchar_t *>(name.utf16()));
        if (m_map)
            m_view = static_cast<volatile LONG64 *>(MapViewOfFile(m_map, FILE_MAP_WRITE, 0, 0, kBeatBytes));
        if (!m_view) {
            qWarning().noquote() << "heartbeat: não criou o mapeamento" << name << GetLastError();
            return;
        }
        InterlockedExchange64(m_view + 1, LONG64(watchdog::kPhaseStarting));
        beat();
        auto *timer = new QTimer(this);
        timer->setInterval(1000);
        connect(timer, &QTimer::timeout, this, [this] { beat(); });
        timer->start();
    }
    ~HeartbeatWriter() override
    {
        if (m_view)
            UnmapViewOfFile(const_cast<LONG64 *>(m_view));
        if (m_map)
            CloseHandle(m_map);
    }

    void markPhase(int phase)
    {
        if (!m_view)
            return;
        InterlockedExchange64(m_view + 1, LONG64(phase));
        beat();
    }

private:
    void beat() { InterlockedExchange64(m_view, LONG64(nowMs()) + 1); } // nunca 0

    HANDLE m_map = nullptr;
    volatile LONG64 *m_view = nullptr;
};

} // namespace

QString heartbeatName()
{
    // O nome de teste só vale com o sistema falso: em produção é sempre o padrão.
    const QString n = sys::usingFakeSystem() ? qEnvironmentVariable("TAMASHI2_HEARTBEAT_NAME") : QString();
    return n.isEmpty() ? QStringLiteral("Local\\Tamashi2Heartbeat") : n;
}

Heartbeat readHeartbeatFull()
{
    Heartbeat hb;
    const QString name = heartbeatName();
    const HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, reinterpret_cast<const wchar_t *>(name.utf16()));
    if (!map)
        return hb;
    if (const void *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, kBeatBytes)) {
        const auto *v = static_cast<const volatile LONG64 *>(view);
        hb.beat = quint64(v[0]);
        hb.phase = int(v[1]);
        UnmapViewOfFile(view);
    }
    CloseHandle(map);
    return hb;
}

quint64 readHeartbeat()
{
    return readHeartbeatFull().beat;
}

void startHeartbeat(QObject *parent)
{
    g_writer = new HeartbeatWriter(parent);
}

void markHeartbeatRunning()
{
    if (g_writer)
        g_writer->markPhase(watchdog::kPhaseRunning);
}

void markHeartbeatExiting()
{
    if (g_writer)
        g_writer->markPhase(watchdog::kPhaseExiting);
}

// --- partida do watchdog -------------------------------------------------------------

int runSpawnWatchdog(const QStringList &args)
{
    const qsizetype at = args.indexOf(QStringLiteral("--spawn-watchdog"));
    bool ok = false;
    const qint64 pid64 = at >= 0 && at + 1 < args.size() ? args.at(at + 1).toLongLong(&ok) : 0;
    if (!ok || pid64 <= 0 || pid64 > qint64(0xFFFFFFFF))
        return 0;
    g_logPath = QDir(v2::stateDir()).filePath(QStringLiteral("watchdog.log"));

    const QString self = ownExePath();
    if (self.isEmpty())
        return 0;
    const QString dir = QFileInfo(self).absolutePath();
    QString exe = QDir(dir).filePath(watchdog::watchdogExeName());
    if (!QFileInfo::exists(exe)) {
        appendLog(QStringLiteral("spawner: %1 missing next to %2; using tamashi2.exe as the watchdog image "
                                 "(killing by name tamashi2 would also kill the watchdog)")
                      .arg(watchdog::watchdogExeName(), QDir::toNativeSeparators(self)));
        exe = self;
    }
    const std::wstring exeW = QDir::toNativeSeparators(exe).toStdWString();
    std::wstring cmd = QStringLiteral("\"%1\" --watchdog %2").arg(QDir::toNativeSeparators(exe)).arg(pid64).toStdWString();
    const std::wstring cwd = QDir::toNativeSeparators(dir).toStdWString();
    PROCESS_INFORMATION pi{};
    bool brokeAway = false;
    DWORD firstError = 0;
    // Destacado e fora do job (quando deixa): o watchdog não é filho do v2 (este processo
    // sai já) nem morre com o job da tarefa agendada.
    if (!sys::createProcessBreakaway(exeW.c_str(), cmd.data(), CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                                     nullptr, cwd.c_str(), &pi, &brokeAway, &firstError)) {
        appendLog(QStringLiteral("spawner: CreateProcess(%1) failed: error %2").arg(QFileInfo(exe).fileName()).arg(GetLastError()));
        return 0;
    }
    appendLog(QStringLiteral("spawner %1: started %2 pid %3 for pid %4 (%5)")
                  .arg(GetCurrentProcessId())
                  .arg(QFileInfo(exe).fileName())
                  .arg(pi.dwProcessId)
                  .arg(pid64)
                  .arg(brokeAway ? QStringLiteral("outside the job")
                                 : QStringLiteral("inside the parent's job; breakaway error %1").arg(firstError)));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return int(pi.dwProcessId);
}

quint32 spawnWatchdog()
{
    const QString exePath = ownExePath();
    if (exePath.isEmpty())
        return 0;
    const std::wstring exe = exePath.toStdWString();
    std::wstring cmd = QStringLiteral("\"%1\" --spawn-watchdog %2").arg(exePath).arg(GetCurrentProcessId()).toStdWString();
    const std::wstring cwd = QDir::toNativeSeparators(QFileInfo(exePath).absolutePath()).toStdWString();
    PROCESS_INFORMATION pi{};
    bool brokeAway = false;
    DWORD firstError = 0;
    if (!sys::createProcessBreakaway(exe.c_str(), cmd.data(), CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP,
                                     nullptr, cwd.c_str(), &pi, &brokeAway, &firstError)) {
        qWarning() << "watchdog: CreateProcess(--spawn-watchdog) falhou" << GetLastError();
        return 0;
    }
    if (!brokeAway)
        qWarning() << "watchdog: intermediário dentro do job do pai (sem breakaway): erro" << firstError;
    CloseHandle(pi.hThread);
    DWORD code = 0;
    const DWORD w = WaitForSingleObject(pi.hProcess, kSpawnerWaitMs);
    const bool exited = w == WAIT_OBJECT_0 && GetExitCodeProcess(pi.hProcess, &code);
    if (!exited)
        TerminateProcess(pi.hProcess, 1); // o intermediário desta chamada (nunca outro processo)
    CloseHandle(pi.hProcess);
    // O código de saída do intermediário é o pid do watchdog (0 = falhou). Pids nunca têm
    // o bit alto; um código de queda (0xC...) não é pid.
    if (!exited || code == 0 || code == STILL_ACTIVE || (code & 0x80000000u)) {
        qWarning("watchdog: o intermediário não lançou o watchdog (%s, código 0x%lx)",
                 exited ? "saiu" : "não saiu a tempo", code);
        return 0;
    }
    return quint32(code);
}

WatchdogLink::~WatchdogLink()
{
    reset();
}

void WatchdogLink::reset()
{
    if (m_proc)
        CloseHandle(HANDLE(m_proc));
    if (m_event)
        CloseHandle(HANDLE(m_event));
    m_proc = nullptr;
    m_event = nullptr;
    m_pid = 0;
}

bool WatchdogLink::start(int readyTimeoutMs)
{
    reset();
    const std::wstring evName = watchdog::readyEventName(GetCurrentProcessId()).toStdWString();
    // Manual: fica sinalizado depois do SetEvent do watchdog. Criado antes de lançar.
    m_event = CreateEventW(nullptr, TRUE, FALSE, evName.c_str());
    if (!m_event) {
        qWarning() << "watchdog: evento de prontidão não criado" << GetLastError();
        return false;
    }
    ResetEvent(HANDLE(m_event)); // um evento herdado de um watchdog anterior (respawn)
    const quint32 pid = spawnWatchdog();
    if (!pid) {
        reset();
        return false;
    }
    qInfo() << "watchdog lançado, pid" << pid;
    HANDLE proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!proc) {
        qWarning() << "watchdog: não abriu o processo" << pid << GetLastError();
        reset();
        return false;
    }
    const QString image = imageName(proc);
    if (image.compare(watchdog::watchdogExeName(), Qt::CaseInsensitive) != 0
        && image.compare(QLatin1String("tamashi2.exe"), Qt::CaseInsensitive) != 0) {
        qWarning().noquote() << "watchdog: o pid" << pid << "é" << image << "- não é o watchdog";
        CloseHandle(proc);
        reset();
        return false;
    }
    if (image.compare(watchdog::watchdogExeName(), Qt::CaseInsensitive) != 0)
        qWarning("watchdog: rodando como tamashi2.exe (falta tamashi2-watchdog.exe): matar pelo nome mata os dois");
    m_proc = proc;
    m_pid = pid;
    const HANDLE waits[2] = {HANDLE(m_event), proc};
    const DWORD r = WaitForMultipleObjects(2, waits, FALSE, DWORD(qMax(0, readyTimeoutMs)));
    if (r == WAIT_OBJECT_0) {
        qInfo("watchdog pronto (pid %u, %s)", pid, qPrintable(image));
        return true;
    }
    qWarning("watchdog: %s em %d ms", r == WAIT_OBJECT_0 + 1 ? "saiu antes de ficar pronto" : "não ficou pronto",
             readyTimeoutMs);
    reset();
    return false;
}

bool WatchdogLink::alive() const
{
    return m_proc && WaitForSingleObject(HANDLE(m_proc), 0) == WAIT_TIMEOUT;
}

// --- o watchdog -------------------------------------------------------------------------

int runWatchdog(const QStringList &args)
{
    const qsizetype at = args.indexOf(QStringLiteral("--watchdog"));
    bool ok = false;
    const qint64 pid64 = at >= 0 && at + 1 < args.size() ? args.at(at + 1).toLongLong(&ok) : 0;
    if (!ok || pid64 <= 0 || pid64 > qint64(0xFFFFFFFF) || DWORD(pid64) == GetCurrentProcessId())
        return watchdog::kExitBadArgs;
    const DWORD pid = DWORD(pid64);
    const qint64 started = nowMs();

    const QString dir = v2::stateDir();
    g_logPath = QDir(dir).filePath(QStringLiteral("watchdog.log"));
    if (QFileInfo(g_logPath).size() > kLogRotateBytes)
        crash::rotateLog(g_logPath, 1);
    qInstallMessageHandler(logHandler); // o restore anota no watchdog.log
    // Nenhum diálogo de erro do Windows segurando o watchdog.
    SetErrorMode(GetErrorMode() | SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);

    HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc)
        proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    const DWORD openError = proc ? 0 : GetLastError();
    // O v2 sempre nasce antes do watchdog que ele lança: um pid mais novo que este watchdog
    // foi reusado por outro processo depois que o v2 morreu. Vigiar esse seria esperar à toa.
    bool recycled = false;
    if (proc && !watchdog::startedNoLaterThan(proc, GetCurrentProcess())) {
        recycled = true;
        CloseHandle(proc);
        proc = nullptr;
    }
    const qint64 hangMs = envInt("TAMASHI2_HANG_TIMEOUT_MS", int(kDefaultHangMs));
    const qint64 startupHangMs = envInt("TAMASHI2_HANG_STARTUP_TIMEOUT_MS", int(kDefaultStartupHangMs));
    const qint64 exitHangMs = envInt("TAMASHI2_HANG_EXIT_TIMEOUT_MS", int(kDefaultExitHangMs));
    HANDLE self = GetCurrentProcess();
    appendLog(QStringLiteral("watchdog %1 (%2) watching pid %3 (%4), hang timeout %5 ms (startup %6 ms, exit %7 ms), "
                             "heartbeat %8")
                  .arg(GetCurrentProcessId())
                  .arg(imageName(self))
                  .arg(pid)
                  .arg(proc ? imageName(proc) : QStringLiteral("not found"))
                  .arg(hangMs)
                  .arg(startupHangMs)
                  .arg(exitHangMs)
                  .arg(heartbeatName()));

    // Janela só de mensagens para o atalho de emergência. Com o sistema falso (testes) o
    // atalho é Ctrl+Alt+Shift+F12: um teste nunca toma o Ctrl+Alt+Shift+E do watchdog real.
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kWindowClass;
    RegisterClassW(&wc);
    const HWND hwnd = CreateWindowExW(0, kWindowClass, L"Tamashi2 watchdog", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                      wc.hInstance, nullptr);
    const bool fake = sys::usingFakeSystem();
    const UINT hotkeyVk = fake ? VK_F12 : 'E';
    const QString hotkeyText = fake ? QStringLiteral("Ctrl+Alt+Shift+F12 (fake system)") : QStringLiteral("Ctrl+Alt+Shift+E");
    bool hotkey = false;
    if (hwnd && RegisterHotKey(hwnd, kHotkeyId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, hotkeyVk)) {
        hotkey = true;
        appendLog(QStringLiteral("hotkey registered: %1").arg(hotkeyText));
    } else {
        appendLog(QStringLiteral("hotkey unavailable: %1 (error %2); continuing without it")
                      .arg(hotkeyText)
                      .arg(hwnd ? GetLastError() : 0));
    }

    // Pronto: o v2 espera este evento antes de ligar o takeover (I4). Só quando há o que
    // vigiar; sem o processo o watchdog vai direto restaurar.
    if (proc) {
        const std::wstring evName = watchdog::readyEventName(pid).toStdWString();
        HANDLE ready = OpenEventW(EVENT_MODIFY_STATE, FALSE, evName.c_str());
        if (ready) {
            SetEvent(ready);
            CloseHandle(ready);
            appendLog(QStringLiteral("ready signalled"));
        } else {
            appendLog(QStringLiteral("ready event not found (error %1); the app will not engage --takeover")
                          .arg(GetLastError()));
        }
    }

    QString reason = recycled ? QStringLiteral("recycled") : QStringLiteral("gone");
    int code = watchdog::kExitUnknown;
    if (proc) {
        HangDetector detector(hangMs, startupHangMs, exitHangMs);
        quint64 lastBeat = 0;
        int lastPhase = -1;
        qint64 nextPoll = nowMs();
        bool hotkeyPressed = false;
        int waitFailures = 0;
        for (;;) {
            const qint64 wait = qMax<qint64>(0, nextPoll - nowMs());
            const DWORD r = MsgWaitForMultipleObjects(1, &proc, FALSE, DWORD(wait), QS_ALLINPUT);
            if (r == WAIT_OBJECT_0) {
                DWORD exitCode = 0;
                GetExitCodeProcess(proc, &exitCode);
                code = int(exitCode);
                reason = QStringLiteral("exited");
                break;
            }
            if (r == WAIT_FAILED) {
                // Não larga a vigia por uma falha da espera: confere o processo e segue
                // sondando (sem girar em falso).
                if (waitFailures++ < 3)
                    appendLog(QStringLiteral("wait failed (error %1); polling").arg(GetLastError()));
                if (WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) {
                    DWORD exitCode = 0;
                    GetExitCodeProcess(proc, &exitCode);
                    code = int(exitCode);
                    reason = QStringLiteral("exited");
                    break;
                }
                Sleep(DWORD(std::clamp<qint64>(wait, 50, 1000)));
            }
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_HOTKEY && msg.wParam == kHotkeyId)
                    hotkeyPressed = true;
                else
                    DispatchMessageW(&msg);
            }
            if (hotkeyPressed) {
                appendLog(QStringLiteral("emergency hotkey pressed"));
                killWatched(proc, pid, watchdog::kExitHotkey, "hotkey");
                code = watchdog::kExitHotkey;
                reason = QStringLiteral("hotkey");
                break;
            }
            const qint64 now = nowMs();
            if (now >= nextPoll) {
                nextPoll = now + 1000;
                const Heartbeat hb = readHeartbeatFull();
                // Fase 0 (mapeamento antigo/sem fase) conta como RUNNING: o timeout curto.
                const HangDetector::Phase phase = hb.phase == watchdog::kPhaseStarting ? HangDetector::Phase::Starting
                    : hb.phase == watchdog::kPhaseExiting                              ? HangDetector::Phase::Exiting
                                                                                        : HangDetector::Phase::Running;
                if (hb.beat != 0 && hb.phase != lastPhase) {
                    appendLog(QStringLiteral("heartbeat phase %1").arg(QString::fromLatin1(phaseName(phase)).toUpper()));
                    lastPhase = hb.phase;
                }
                if (hb.beat != 0 && hb.beat != lastBeat) {
                    if (lastBeat == 0)
                        appendLog(QStringLiteral("first heartbeat"));
                    lastBeat = hb.beat;
                    detector.heartbeat(now, phase);
                } else if (hb.beat != 0) {
                    detector.setPhase(phase);
                }
                if (detector.isHung(now)) {
                    appendLog(QStringLiteral("hang: no heartbeat for more than %1 ms (%2)")
                                  .arg(detector.timeoutMs())
                                  .arg(QLatin1String(phaseName(detector.phase()))));
                    killWatched(proc, pid, watchdog::kExitHang, "hang");
                    code = watchdog::kExitHang;
                    reason = QStringLiteral("hang");
                    break;
                }
            }
        }
    } else if (recycled) {
        appendLog(QStringLiteral("pid %1 was created after this watchdog (recycled pid); the v2 is gone").arg(pid));
    } else {
        appendLog(QStringLiteral("pid %1 could not be opened (already gone?): error %2").arg(pid).arg(openError));
    }

    if (hotkey)
        UnregisterHotKey(hwnd, kHotkeyId);
    if (hwnd)
        DestroyWindow(hwnd);

    // Atalho de emergência: quem apertou está olhando para a tela sem barra. O Winlogon
    // leva ~20 s para religar o shell (rodada de 24/11), então a espera por ele cai para
    // 1,5 s e o Explorer é lançado logo. Escolha do Lucas: o risco é o Winlogon subir outro
    // shell por cima depois (na rodada de 24/11 o lançado saiu e o do Winlogon ficou).
    // (A 1ª versão usava TAMASHI2_WINLOGON_WAIT_MS, que só vale com o sistema falso: na
    // rodada real de 24/11 12:19 a espera seguiu em 15 s.)
    if (reason == QLatin1String("hotkey")) {
        Takeover::setWinlogonWaitMs(kHotkeyWinlogonWaitMs);
        appendLog(QStringLiteral("hotkey: Winlogon wait shortened to %1 ms").arg(kHotkeyWinlogonWaitMs));
    }
    const QString restore = restoreFor(pid, dir);
    // Modo Explorer: o v2 caído deixava a barra do Windows escondida; mostra de volta.
    explorermode::showExplorerTaskbars();
    appendLog(QStringLiteral("watchdog done: reason=%1 code=0x%2 duration=%3s restore=%4")
                  .arg(reason)
                  .arg(quint32(code), 8, 16, QLatin1Char('0'))
                  .arg(double(nowMs() - started) / 1000.0, 0, 'f', 1)
                  .arg(restore));
    if (proc)
        CloseHandle(proc);
    qInstallMessageHandler(nullptr);
    return code;
}

} // namespace v2
