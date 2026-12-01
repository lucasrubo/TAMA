// Motor do takeover (src/v2/takeover.*, src/v2/system*): desligar e religar o
// Explorer. Tudo contra um ISystem falso (ou a versão que só anota): nenhum teste
// mata processo, fecha o Explorer, mexe no registro ou na área de trabalho de verdade.
#include "v2/hiddenwindows.h"
#include "v2/system.h"
#include "v2/takeover.h"
#include "v2/takeoverstate.h"

#include <QDir>
#include <QScopeGuard>
#include <QFile>
#include <QElapsedTimer>
#include <QMap>
#include <QMutex>
#include <QSemaphore>
#include <QSet>
#include <QTemporaryDir>
#include <QThread>
#include <QTimeZone>
#include <QtTest>

#include <functional>

#include <windows.h>

using namespace v2;

namespace {

QString rectStr(const QRect &r)
{
    return QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}

// Sistema falso: guarda a ordem das chamadas mutadoras e simula o mundo.
class FakeSystem : public ISystem
{
public:
    explicit FakeSystem(const QString &dir) : dir(dir) { }

    QString dir;
    QMutex mu;
    QStringList calls; // só as mutadoras
    bool shell = true;
    bool elevated = false;
    bool other = false;
    bool closeOk = true;
    bool launchOk = true;
    QStringList running;
    std::optional<quint32> sep;
    QList<MonitorWorkArea> mons{{QStringLiteral("\\\\.\\DISPLAY1"), QRect(0, 0, 3440, 1440), QRect(0, 0, 3440, 1400)}};
    int launches = 0;
    QSet<quint32> alive;          // pids de tamashi2 vivos
    int shellDiesOnPoll = 0;      // > 0: depois de um close que falhou, o shell cai nessa checagem
    int pollsAfterFailedClose = 0;
    bool closeFailed = false;
    std::function<void()> onLaunch; // roda dentro do launchExplorerShell (corridas)
    bool sawMutation = false;
    LoadResult atFirstMutation;
    // Hora em que o shell de pé nasceu (padrão: antes de qualquer takeover = o original).
    std::optional<QDateTime> created = QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC);
    int dyingPolls = 0;       // > 0: o shell original sai depois de n leituras (C1)
    int shellPolls = 0;       // leituras de explorerShellRunning/shellTrayResponsive
    bool sepUnreadable = false;
    // Fase 2b: processos explorer.exe (mesmo usuário/sessão) vivos e a hora em que nasceram;
    // os donos da barra; a barra responde; o 0x5B4 tira a barra mas deixa o processo; o
    // Winlogon sobe um shell novo n ms depois de um processo de shell ser encerrado.
    QMap<quint32, QDateTime> procs{{4000u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC)}};
    QList<quint32> owners{4000u};
    bool responsive = true;
    bool closeLeavesProcess = false;
    bool terminateOk = true;
    int respawnAfterMs = -1; // < 0: o Winlogon nunca sobe nada
    bool respawnPending = false;
    QElapsedTimer respawnTimer;
    quint32 nextPid = 6000;
    QList<quint32> terminated;
    std::function<void()> onWaitPoll; // roda numa shellTrayResponsive depois do 1º startingExplorers
    int twoShells = 0;      // launchExplorerShell com outro shell subindo (nunca deve acontecer)
    int hungForMs = -1;      // >= 0: a barra travada volta a responder depois disso
    int hungChecks = 0;
    int startingChecks = 0;
    // Um shell subindo: o processo (sem barra) existe; a barra aparece em startingTrayMs.
    quint32 startingPid = 0;
    int startingTrayMs = -1;
    QElapsedTimer startingTimer;
    // Task 4: o Winlogon religa o shell n ms depois de cada 0x5B4 que derrubou a barra.
    int respawnOnCloseMs = -1;
    std::function<void()> onClose; // roda dentro do closeExplorerShell, antes de a barra sumir
    int idsCalls = 0;
    std::function<void(int)> onIds; // roda no começo de cada shellProcessIds (n = contagem)
    // Troca o dono da barra por um shell novo (o religado morreu, o Winlogon subiu outro).
    void swapShellLocked()
    {
        for (quint32 p : owners)
            procs.remove(p);
        newShell();
    }

    int count(const QString &prefix)
    {
        QMutexLocker l(&mu);
        int n = 0;
        for (const QString &c : calls)
            n += c.startsWith(prefix);
        return n;
    }

    bool isElevated() override { QMutexLocker l(&mu); return elevated; }
    bool processRunning(const QString &exe) override
    {
        QMutexLocker l(&mu);
        if (exe.compare(QLatin1String("explorer.exe"), Qt::CaseInsensitive) == 0)
            return shell;
        return running.contains(exe, Qt::CaseInsensitive);
    }
    bool explorerShellRunning() override
    {
        QMutexLocker l(&mu);
        poll();
        return shell;
    }
    bool shellTrayResponsive() override
    {
        QMutexLocker l(&mu);
        poll();
        if (onWaitPoll && startingChecks > 0) { // uma vez, já na espera de um shell subindo
            const std::function<void()> f = std::move(onWaitPoll);
            onWaitPoll = nullptr;
            f(); // com o mutex: o gancho mexe direto nos campos
        }
        return shell && responsive;
    }
    QList<StartingExplorer> startingLockedForTest()
    {
        QMutexLocker l(&mu);
        return startingLocked();
    }
    QList<quint32> shellProcessIds() override
    {
        QMutexLocker l(&mu);
        ++idsCalls;
        if (onIds)
            onIds(idsCalls); // com o mutex: o gancho mexe direto nos campos
        QList<quint32> out;
        if (shell)
            for (quint32 p : owners)
                if (procs.contains(p))
                    out << p;
        return out;
    }
    QDateTime processCreatedUtc(quint32 pid) override { QMutexLocker l(&mu); return procs.value(pid); }
    bool processIsExplorer(quint32 pid) override { QMutexLocker l(&mu); return procs.contains(pid); }
    bool terminateShellProcess(quint32 pid, const QDateTime &createdBefore) override
    {
        QMutexLocker l(&mu);
        mutation(QStringLiteral("terminateShellProcess %1").arg(pid));
        if (!terminateOk || !procs.contains(pid))
            return false;
        if (createdBefore.isValid() && !(procs.value(pid) < createdBefore))
            return false;
        procs.remove(pid);
        terminated << pid;
        if (owners.removeAll(pid) > 0 && owners.isEmpty())
            shell = false;
        if (respawnAfterMs >= 0 && !shell) {
            respawnPending = true;
            respawnTimer.start();
        }
        return true;
    }
    // Travada de verdade = a barra existe e não responde; com hungForMs < minMs ela volta a
    // responder dentro da janela de sondagem (falha passageira: não está travada).
    bool shellTrayHung(int minMs) override
    {
        QMutexLocker l(&mu);
        ++hungChecks;
        poll();
        if (!shell || responsive)
            return false;
        if (hungForMs >= 0 && hungForMs < minMs) {
            responsive = true;
            return false;
        }
        return true;
    }
    // explorer.exe jovens (< 45 s) que não são donos de barra.
    QList<StartingExplorer> startingExplorers() override
    {
        QMutexLocker l(&mu);
        ++startingChecks;
        poll();
        return startingLocked();
    }
    bool explorerAliveWithoutTray(quint32 pid, const QDateTime &createdAt) override
    {
        QMutexLocker l(&mu);
        poll();
        return procs.contains(pid) && !(shell && owners.contains(pid))
            && (!createdAt.isValid() || procs.value(pid) == createdAt);
    }
    std::optional<QDateTime> shellCreatedUtc() override
    {
        QMutexLocker l(&mu);
        return shell ? created : std::nullopt;
    }
    // Um explorer.exe nasce agora sem barra; a barra aparece em trayMs (< 0: nunca).
    void startExplorer(quint32 pid, int trayMs, int ageMs = 0)
    {
        QMutexLocker l(&mu);
        procs.insert(pid, QDateTime::currentDateTimeUtc().addMSecs(-ageMs));
        startingPid = pid;
        startingTrayMs = trayMs;
        startingTimer.start();
    }
    // O Winlogon sobe um shell daqui a ms (sem um encerramento antes: o original saiu sozinho).
    void scheduleRespawn(int ms)
    {
        QMutexLocker l(&mu);
        respawnAfterMs = ms;
        respawnPending = true;
        respawnTimer.start();
    }
    bool otherTamashi2Running() override { QMutexLocker l(&mu); return other; }
    bool processAlive(quint32 pid) override { QMutexLocker l(&mu); return alive.contains(pid); }
    bool closeExplorerShell() override
    {
        QMutexLocker l(&mu);
        mutation(QStringLiteral("closeExplorerShell"));
        if (onClose)
            onClose();
        if (closeOk)
            dropTray();
        if (closeOk && respawnOnCloseMs >= 0) {
            respawnAfterMs = respawnOnCloseMs;
            respawnPending = true;
            respawnTimer.start();
        }
        closeFailed = !closeOk;
        return closeOk;
    }
    bool launchExplorerShell() override
    {
        {
            QMutexLocker l(&mu);
            mutation(QStringLiteral("launchExplorerShell"));
            ++launches;
        }
        QThread::msleep(50); // alarga a janela de corrida do teste concorrente
        if (onLaunch)
            onLaunch();
        QMutexLocker l(&mu);
        if (launchOk) {
            if (!shell && (respawnPending || !startingLocked().isEmpty()))
                ++twoShells; // lançado com outro shell subindo
            if (!shell)
                newShell();
            closeFailed = false; // um shell novo
        }
        return launchOk && responsive;
    }
    int killProcesses(const QStringList &names) override
    {
        QMutexLocker l(&mu);
        mutation(QStringLiteral("killProcesses ") + names.join(QLatin1Char(',')));
        int n = 0;
        for (const QString &x : names)
            n += running.removeAll(x);
        return n;
    }
    std::optional<quint32> readSeparateProcess(bool *readable = nullptr) override
    {
        QMutexLocker l(&mu);
        if (readable)
            *readable = !sepUnreadable;
        return sepUnreadable ? std::nullopt : sep;
    }
    void writeSeparateProcess(std::optional<quint32> v) override
    {
        QMutexLocker l(&mu);
        mutation(QStringLiteral("writeSeparateProcess ") + (v ? QString::number(*v) : QStringLiteral("-")));
        sep = v;
        sepUnreadable = false;
    }
    QList<MonitorWorkArea> monitors() override { QMutexLocker l(&mu); return mons; }
    // Janelas de outros programas (áreas de trabalho próprias): HWND -> (pid, classe) "de hoje".
    QMap<quintptr, QPair<quint32, QString>> liveWindows;
    bool windowMatches(quintptr hwnd, quint32 pid, const QString &cls) override
    {
        QMutexLocker l(&mu);
        const auto it = liveWindows.constFind(hwnd);
        return it != liveWindows.constEnd() && it->first == pid && it->second == cls;
    }
    void showWindowNoActivate(quintptr hwnd) override
    {
        QMutexLocker l(&mu);
        mutation(QStringLiteral("showWindow 0x") + QString::number(qulonglong(hwnd), 16));
    }
    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        QMutexLocker l(&mu);
        mutation(QStringLiteral("setWorkArea %1 -> %2").arg(rectStr(monitor), rectStr(work)));
        for (MonitorWorkArea &m : mons)
            if (m.monitor == monitor)
                m.work = work;
        return true;
    }

private:
    QList<StartingExplorer> startingLocked() const
    {
        const QDateTime now = QDateTime::currentDateTimeUtc();
        QList<StartingExplorer> out;
        for (auto it = procs.cbegin(); it != procs.cend(); ++it) {
            if (shell && owners.contains(it.key()))
                continue;
            const qint64 age = it.value().isValid() ? it.value().msecsTo(now) : -1;
            if (age >= 0 && age < sys::kExplorerYoungMs)
                out.push_back({it.key(), it.value()});
        }
        return out;
    }
    // Com o mutex. Cada leitura de "shell de pé" conta (C1, carência, Winlogon).
    void poll()
    {
        ++shellPolls;
        if (startingPid && startingTrayMs >= 0 && !shell && startingTimer.elapsed() >= startingTrayMs) {
            owners = {startingPid}; // o shell que subia mostrou a barra
            created = procs.value(startingPid);
            shell = true;
            responsive = true;
            startingPid = 0;
        }
        if (respawnPending && !shell && respawnTimer.elapsed() >= respawnAfterMs) {
            respawnPending = false;
            newShell(); // o Winlogon subiu o shell sozinho
        }
        if (closeFailed && shellDiesOnPoll > 0 && ++pollsAfterFailedClose >= shellDiesOnPoll && shell)
            dropTray();
        if (shell && dyingPolls > 0 && --dyingPolls == 0)
            dropTray();
    }
    // A barra some; o processo do shell sai junto, ou não (build 26300).
    void dropTray()
    {
        shell = false;
        if (!closeLeavesProcess)
            for (quint32 p : owners)
                procs.remove(p);
        owners.clear();
    }
    void newShell()
    {
        const quint32 pid = nextPid++;
        const QDateTime now = QDateTime::currentDateTimeUtc();
        procs.insert(pid, now);
        owners = {pid};
        created = now;
        shell = true;
        responsive = true;
        closeFailed = false; // um shell novo não "cai tarde"
    }
    void mutation(const QString &c)
    {
        calls << c;
        if (!sawMutation) {
            sawMutation = true;
            atFirstMutation = loadTakeoverState(dir);
        }
    }
};

void writeRaw(const QString &dir, const QByteArray &data)
{
    QFile f(takeoverStatePath(dir));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}

QString bgList() { return Takeover::backgroundApps().join(QLatin1Char(',')); }

QStringList readLines(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

const char *kFakeVars[] = {"TAMASHI2_SYSTEM", "TAMASHI2_FAKE_EXPLORER", "TAMASHI2_FAKE_ELEVATED",
    "TAMASHI2_FAKE_SEPARATEPROCESS", "TAMASHI2_FAKE_OTHER_TAMASHI2", "TAMASHI2_FAKE_RUNNING",
    "TAMASHI2_FAKE_CLOSE_FAILS", "TAMASHI2_FAKE_LAUNCH_FAILS", "TAMASHI2_FAKE_MONITORS", "TAMASHI2_FAKE_ALIVE_PIDS",
    "TAMASHI2_RESTORE_LOCK_MS", "TAMASHI2_CLOSE_GRACE_MS", "TAMASHI2_SHELL_EXIT_WAIT_MS", "TAMASHI2_FAKE_SHELL_NEW",
    "TAMASHI2_FAKE_SHELL_DYING_POLLS", "TAMASHI2_FAKE_SHELL_APPEARS_POLLS", "TAMASHI2_SETTINGS_SCOPE",
    "TAMASHI2_FAKE_LAUNCH_FAILS_FIRST", "TAMASHI2_FAKE_SHELL_PIDS", "TAMASHI2_FAKE_EXTRA_EXPLORERS",
    "TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS", "TAMASHI2_FAKE_TERMINATE_FAILS", "TAMASHI2_FAKE_WINLOGON_RESPAWN_MS",
    "TAMASHI2_FAKE_TRAY_HUNG", "TAMASHI2_WINLOGON_WAIT_MS", "TAMASHI2_STARTING_WAIT_MS",
    "TAMASHI2_FAKE_WINLOGON_PROC_MS", "TAMASHI2_FAKE_TERMINATE_SLOW_EXIT_MS", "TAMASHI2_FAKE_LAUNCH_TRAY_MS",
    "TAMASHI2_FAKE_TRAY_HUNG_FOR_MS", "TAMASHI2_FAKE_RESPAWN_DURING_MS", "TAMASHI2_RESPAWN_RESPONSIVE_WAIT_MS",
    "TAMASHI2_RESPAWN_MAX_CLOSES", "TAMASHI2_RESPAWN_WINDOW_MS", "TAMASHI2_RESPAWN_LOCK_MS",
    "TAMASHI2_RESPAWN_MAX_TOTAL"};

// Segura o mutex Local\Tamashi2Restore noutra thread (o dono do mutex é a thread).
class LockHolder
{
public:
    LockHolder()
    {
        m_t = QThread::create([this] {
            HANDLE h = CreateMutexW(nullptr, FALSE, L"Local\\Tamashi2Restore");
            WaitForSingleObject(h, INFINITE);
            m_held.release();
            m_done.acquire();
            ReleaseMutex(h);
            CloseHandle(h);
        });
        m_t->start();
        m_held.acquire();
    }
    ~LockHolder()
    {
        m_done.release();
        m_t->wait();
        delete m_t;
    }

private:
    QThread *m_t;
    QSemaphore m_held, m_done;
};

} // namespace

class tst_takeover : public QObject
{
    Q_OBJECT
    std::unique_ptr<QTemporaryDir> m_tmp;
    QString dir() const { return m_tmp->path(); }

private slots:
    void init()
    {
        m_tmp = std::make_unique<QTemporaryDir>();
        QVERIFY(m_tmp->isValid());
        for (const char *v : kFakeVars)
            qunsetenv(v);
        // Ganchos de teste valem (sem arquivo: o FakeSystem é o mundo) e as esperas do
        // restore ficam curtas: a do Winlogon (com shellPids e nenhum vivo, sempre) e a de
        // um explorer.exe subindo. Os testes que medem essas esperas sobrescrevem.
        qputenv("TAMASHI2_SYSTEM", "log:");
        qputenv("TAMASHI2_WINLOGON_WAIT_MS", "300");
        qputenv("TAMASHI2_STARTING_WAIT_MS", "300");
    }
    void cleanup()
    {
        for (const char *v : kFakeVars)
            qunsetenv(v);
    }

    // --- janelas escondidas (hidden-windows.json) ---
    void restore_stale_shows_hidden_windows()
    {
        FakeSystem fake(dir());
        fake.liveWindows.insert(0x1a2b, {100u, QStringLiteral("Notepad")});
        fake.liveWindows.insert(0x3c4d, {200u, QStringLiteral("Chrome_WidgetWin_1")});
        const QString path = hiddenWindowsPath(dir());
        QVERIFY(writeHiddenWindows(path, {{0x1a2b, 100u, QStringLiteral("Notepad")},
                                          {0x3c4d, 200u, QStringLiteral("Chrome_WidgetWin_1")}}));
        QVERIFY(QFile::exists(path));
        // Sem estado de takeover e com o shell de pé: o resultado segue sendo NothingToDo.
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::NothingToDo);
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("showWindow 0x1a2b"), QStringLiteral("showWindow 0x3c4d")}));
        QVERIFY(!QFile::exists(path));
    }
    void hidden_file_skips_reused_hwnd()
    {
        FakeSystem fake(dir());
        fake.liveWindows.insert(0x1a2b, {100u, QStringLiteral("Notepad")});
        fake.liveWindows.insert(0x3c4d, {999u, QStringLiteral("Outro")}); // HWND reaproveitado
        const QString path = hiddenWindowsPath(dir());
        QVERIFY(writeHiddenWindows(path, {{0x1a2b, 100u, QStringLiteral("Notepad")},
                                          {0x3c4d, 200u, QStringLiteral("Chrome_WidgetWin_1")},
                                          {0x5e6f, 300u, QStringLiteral("Fechada")}})); // nem existe
        QCOMPARE(restoreHiddenWindows(&fake, path), 1);
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("showWindow 0x1a2b")}));
        QVERIFY(!QFile::exists(path));
        QCOMPARE(restoreHiddenWindows(&fake, path), 0); // sem arquivo: nada
    }
    void hidden_file_corrupt_is_discarded()
    {
        FakeSystem fake(dir());
        const QString path = hiddenWindowsPath(dir());
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ isto nao e json");
        f.close();
        QCOMPARE(restoreHiddenWindows(&fake, path), 0);
        QVERIFY(!QFile::exists(path));
        QVERIFY(fake.calls.isEmpty());
    }
    void release_shows_hidden_windows()
    {
        FakeSystem fake(dir());
        fake.liveWindows.insert(0x1a2b, {100u, QStringLiteral("Notepad")});
        const QString path = hiddenWindowsPath(dir());
        QVERIFY(writeHiddenWindows(path, {{0x1a2b, 100u, QStringLiteral("Notepad")}}));
        Takeover t(&fake, dir()); // sem engage: mesmo assim as janelas voltam
        t.release();
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("showWindow 0x1a2b")}));
        QVERIFY(!QFile::exists(path));
    }

    void restore_stale_busy_still_shows_hidden()
    {
        qputenv("TAMASHI2_SYSTEM", "log:"); // gancho de teste só com o sistema falso (I7)
        qputenv("TAMASHI2_RESTORE_LOCK_MS", "200");
        FakeSystem fake(dir());
        fake.liveWindows.insert(0x1a2b, {100u, QStringLiteral("Notepad")});
        const QString path = hiddenWindowsPath(dir());
        QVERIFY(writeHiddenWindows(path, {{0x1a2b, 100u, QStringLiteral("Notepad")}}));
        {
            LockHolder hold; // outro restorer preso no mutex
            QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Busy);
        }
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("showWindow 0x1a2b")}));
        QVERIFY(!QFile::exists(path));
    }
    void live_other_owner_file_is_left_alone()
    {
        FakeSystem fake(dir());
        fake.liveWindows.insert(0x1a2b, {100u, QStringLiteral("Notepad")});
        fake.alive.insert(7777u); // outro tamashi2 vivo é o dono
        const QString path = hiddenWindowsPath(dir());
        const QList<HiddenWindow> list{{0x1a2b, 100u, QStringLiteral("Notepad")}};
        QVERIFY(writeHiddenWindows(path, list, 7777u));
        QCOMPARE(restoreHiddenWindows(&fake, path), 0);
        QVERIFY(QFile::exists(path));
        QVERIFY(fake.calls.isEmpty());
        // Startup também respeita; Explicit (watchdog, --restore) ignora o dono vivo.
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup),
                 Takeover::RestoreResult::NothingToDo);
        QVERIFY(QFile::exists(path));
        QVERIFY(fake.calls.isEmpty());
        QCOMPARE(restoreHiddenWindows(&fake, path, true), 1);
        QVERIFY(!QFile::exists(path));
        // Dono morto: mostra. Formato antigo (array puro, sem dono): mostra.
        fake.calls.clear();
        QVERIFY(writeHiddenWindows(path, list, 8888u));
        QCOMPARE(restoreHiddenWindows(&fake, path), 1);
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(R"([{"hwnd":"0x1a2b","pid":100,"cls":"Notepad"}])");
        f.close();
        QCOMPARE(restoreHiddenWindows(&fake, path), 1);
        QVERIFY(!QFile::exists(path));
    }

    void engageSavesStateBeforeAnyChange()
    {
        FakeSystem fake(dir());
        fake.sep = 0u;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QVERIFY(fake.sawMutation);
        QCOMPARE(fake.atFirstMutation.status, LoadStatus::Ok);
        QCOMPARE(fake.atFirstMutation.state.explorerWasRunning, true);
        QCOMPARE(fake.atFirstMutation.state.separateProcessOriginal, std::optional<quint32>(0u));
        QCOMPARE(fake.atFirstMutation.state.workAreas.size(), 1);
        QCOMPARE(fake.atFirstMutation.state.workAreas[0].work, QRect(0, 0, 3440, 1400));
        QCOMPARE(fake.atFirstMutation.state.pid, QCoreApplication::applicationPid());
    }

    void engageOrder()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("writeSeparateProcess 1"),
                                 QStringLiteral("killProcesses ") + bgList(), QStringLiteral("closeExplorerShell")}));
        QVERIFY(t.engaged());
    }

    void engageRecordsKilledProcesses()
    {
        FakeSystem fake(dir());
        fake.running = {QStringLiteral("Widgets.exe"), QStringLiteral("notepad.exe")};
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        const LoadResult r = loadTakeoverState(dir());
        QCOMPARE(r.status, LoadStatus::Ok);
        QCOMPARE(r.state.killedProcesses, QStringList{QStringLiteral("Widgets.exe")});
    }

    void releaseRestoresEverything_data()
    {
        QTest::addColumn<bool>("hadValue");
        QTest::newRow("ausente") << false;
        QTest::newRow("existia=0") << true;
    }
    void releaseRestoresEverything()
    {
        QFETCH(bool, hadValue);
        FakeSystem fake(dir());
        if (hadValue)
            fake.sep = 0u;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        // O hub do shell reservou a barra (Explorer morto).
        fake.mons[0].work = QRect(0, 48, 3440, 1392);
        fake.calls.clear();

        t.release();
        QCOMPARE(fake.launches, 1);
        QCOMPARE(fake.calls,
            (QStringList{QStringLiteral("setWorkArea 0,0,3440,1440 -> 0,0,3440,1400"),
                QStringLiteral("writeSeparateProcess ") + (hadValue ? QStringLiteral("0") : QStringLiteral("-")),
                QStringLiteral("launchExplorerShell")}));
        QCOMPARE(fake.sep, hadValue ? std::optional<quint32>(0u) : std::nullopt);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        QVERIFY(!t.engaged());
    }

    void releaseForLogoffRestoresWithoutExplorer()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.mons[0].work = QRect(0, 48, 3440, 1392);
        fake.calls.clear();

        t.releaseForLogoff();
        QCOMPARE(fake.launches, 0); // o Winlogon sobe o shell no próximo logon
        // Só o registro: nada de SPI_SETWORKAREA (broadcast) no logoff.
        QCOMPARE(fake.calls, QStringList{QStringLiteral("writeSeparateProcess -")});
        QVERIFY(!fake.sep.has_value());
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        QVERIFY(!t.engaged());
        t.release(); // depois do logoff, nada
        QCOMPARE(fake.launches, 0);
    }

    void releaseForLogoffKeepsOtherState()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        // Outro takeover gravou o estado dele: não é nosso, não apaga.
        TakeoverState other = loadTakeoverState(dir()).state;
        other.pid = 999999;
        QVERIFY(saveTakeoverState(other, dir()));
        fake.calls.clear();
        t.releaseForLogoff();
        QCOMPARE(fake.calls, QStringList());
        QVERIFY(QFile::exists(takeoverStatePath(dir())));
    }

    void releaseForLogoffWithoutEngageDoesNothing()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        t.releaseForLogoff();
        QCOMPARE(fake.calls, QStringList());
    }

    void releaseSkipsWorkAreaWhenUnchanged()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        t.release();
        QCOMPARE(fake.count(QStringLiteral("setWorkArea")), 0);
    }

    void releaseIsIdempotent()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        t.release();
        t.release();
        QCOMPARE(fake.launches, 1);
    }

    void releaseWithoutEngageDoesNothing()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        t.release();
        QVERIFY(fake.calls.isEmpty());
    }

    // I5: sem shell nenhum (logon antes do Explorer do userinit) não há o que desligar:
    // nada é tocado nem gravado, e não conta como ligado.
    void engageNoShellToTakeOver()
    {
        FakeSystem fake(dir());
        fake.shell = false;
        fake.running = {QStringLiteral("Widgets.exe")};
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::NoShellToTakeOver);
        QVERIFY(!t.engaged());
        QCOMPARE(fake.calls, QStringList()); // nem SeparateProcess, nem apps, nem shell
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        t.release();
        QCOMPARE(fake.calls, QStringList());
    }

    // Um estado anterior que diz "o Explorer estava rodando" (restore que não conseguiu
    // religá-lo) ainda liga: o release deste o religa.
    void engageWithoutShellButOldStateStillEngages()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        } // queda: shell fora, estado fica
        fake.launchOk = false;
        Takeover t2(&fake, dir());
        QCOMPARE(t2.engage(), Takeover::EngageResult::Engaged);
        QCOMPARE(t2.state().explorerWasRunning, true);
    }

    // M3: SeparateProcess existe mas é ilegível (tipo errado): não liga, nada tocado.
    void engageRegistryUnreadable()
    {
        FakeSystem fake(dir());
        fake.sepUnreadable = true;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::RegistryUnreadable);
        QVERIFY(!t.engaged());
        QCOMPARE(fake.calls, QStringList());
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        QVERIFY(fake.shell);
    }

    // C1: o v2 morreu logo depois do 0x5B4; o shell ORIGINAL ainda está de pé saindo.
    // O restore vigia, ele cai, e o Explorer volta exatamente uma vez.
    void restoreWaitsForDyingOriginalShell()
    {
        qputenv("TAMASHI2_SYSTEM", "log:"); // ganchos de teste valem
        qputenv("TAMASHI2_SHELL_EXIT_WAIT_MS", "5000");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        // "Ainda saindo": o shell original de pé, cai depois de 3 leituras.
        fake.shell = true;
        fake.dyingPolls = 3;
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() < 4000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.launches, 1);
        QVERIFY(fake.shell);
        QCOMPARE(fake.sep, std::nullopt);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        // Ordem: SeparateProcess antes do Explorer (ele lê o valor ao subir).
        const qsizetype sepAt = fake.calls.lastIndexOf(QStringLiteral("writeSeparateProcess -"));
        QVERIFY(sepAt >= 0 && sepAt < fake.calls.lastIndexOf(QStringLiteral("launchExplorerShell")));
    }

    // C1: o shell original não sai na janela: é saudável, nada é lançado.
    void restoreOriginalShellStaysUp()
    {
        qputenv("TAMASHI2_SYSTEM", "log:");
        qputenv("TAMASHI2_SHELL_EXIT_WAIT_MS", "300");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.shell = true; // original (created = 2000), não cai
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY(timer.elapsed() >= 290);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.sep, std::nullopt); // SeparateProcess restaurado mesmo assim
        QCOMPARE(fake.count(QStringLiteral("setWorkArea")), 0); // nunca com o Explorer vivo
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // C1: um shell que nasceu depois do takeover é novo e saudável: sem espera nenhuma.
    void restoreNewShellNoWait()
    {
        qputenv("TAMASHI2_SYSTEM", "log:");
        qputenv("TAMASHI2_SHELL_EXIT_WAIT_MS", "10000");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.shell = true;
        fake.created = QDateTime::currentDateTimeUtc().addSecs(5);
        fake.dyingPolls = 2; // nem chega a ser vigiado
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() < 1000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.launches, 0);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // C1: hora ilegível conta como possivelmente o original (vigia).
    void restoreUnknownShellAgeWaits()
    {
        qputenv("TAMASHI2_SYSTEM", "log:");
        qputenv("TAMASHI2_SHELL_EXIT_WAIT_MS", "5000");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.shell = true;
        fake.created = std::nullopt;
        fake.dyingPolls = 2;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
    }

    // --- Fase 2b: fechar = a barra sumiu; restaurar = encerrar o original e esperar o Winlogon ---

    // Build 26300: o 0x5B4 tira a barra, mas o explorer.exe original continua vivo.
    void closeSucceedsWhenTrayGoneEvenIfProcessLives()
    {
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QVERIFY(t.engaged());
        QVERIFY(!fake.shell);
        QVERIFY(fake.procs.contains(4000u)); // o processo segue vivo
        QCOMPARE(fake.launches, 0);          // e nada foi lançado por cima dele

        // O sistema que só anota: closeExplorerShell = 1 com o processo vivo.
        const QString log = QDir(dir()).filePath(QStringLiteral("close.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS", "1");
        auto s = ISystem::create();
        QCOMPARE(s->shellProcessIds(), QList<quint32>{4000u});
        QVERIFY(s->closeExplorerShell());
        QVERIFY(!s->explorerShellRunning());
        QVERIFY(!s->shellTrayResponsive());
        QCOMPARE(s->shellProcessIds(), QList<quint32>());
        QVERIFY(s->processIsExplorer(4000u));
        QCOMPARE(s->processCreatedUtc(4000u).date().year(), 2000);
        const QStringList lines = readLines(log);
        QVERIFY(lines.contains(QStringLiteral("closeExplorerShell = 1")));
        QVERIFY(lines.contains(QStringLiteral("shellProcessIds = 4000")));
        QVERIFY(lines.contains(QStringLiteral("shellProcessIds = -")));
        QVERIFY(lines.contains(QStringLiteral("processIsExplorer 4000 = 1")));
        QVERIFY(lines.contains(QStringLiteral("shellTrayResponsive = 0")));
    }

    // Os pids dos shells são lidos ANTES do 0x5B4 e gravados antes de qualquer mudança.
    void engageStoresShellPids()
    {
        FakeSystem fake(dir());
        fake.procs.insert(4100u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC));
        fake.owners = {4000u, 4100u}; // barra principal + secundária
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QVERIFY(fake.sawMutation);
        QCOMPARE(fake.atFirstMutation.status, LoadStatus::Ok);
        QCOMPARE(fake.atFirstMutation.state.shellPids, (QList<quint32>{4000u, 4100u}));
        QCOMPARE(t.state().shellPids, (QList<quint32>{4000u, 4100u}));
    }

    // O caso real: original vivo sem barra. O restore o encerra (uma vez) e o Winlogon
    // sobe o shell sozinho em 2 s: nenhum explorer.exe é lançado.
    void restoreKillsLingeringOriginalThenWaitsForWinlogon()
    {
        qputenv("TAMASHI2_WINLOGON_WAIT_MS", "15000"); // a espera de produção
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        fake.respawnAfterMs = 2000;
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        } // queda
        fake.mons[0].work = QRect(0, 48, 3440, 1392); // a reserva do hub ficou
        fake.calls.clear();
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() >= 1900 && timer.elapsed() < 12000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 1);
        QCOMPARE(fake.terminated, QList<quint32>{4000u});
        QCOMPARE(fake.launches, 0);
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        // Ordem: área e SeparateProcess antes de mexer no shell.
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("setWorkArea 0,0,3440,1440 -> 0,0,3440,1400"),
                                 QStringLiteral("writeSeparateProcess -"), QStringLiteral("terminateShellProcess 4000")}));
    }

    // O mesmo pela saída normal (release).
    void releaseKillsLingeringOriginalThenWaitsForWinlogon()
    {
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        fake.respawnAfterMs = 100;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        t.release();
        QCOMPARE(fake.terminated, QList<quint32>{4000u});
        QCOMPARE(fake.launches, 0);
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Encerrou, mas nenhum shell em 15 s (aqui 300 ms) e nenhum original vivo: lança uma vez.
    void restoreLaunchesOnlyIfNoShellAppears()
    {
        qputenv("TAMASHI2_SYSTEM", "log:"); // ganchos de teste valem
        qputenv("TAMASHI2_WINLOGON_WAIT_MS", "300");
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true; // respawnAfterMs < 0: o Winlogon não sobe nada
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.calls.clear();
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() >= 290 && timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 1);
        QCOMPARE(fake.launches, 1);
        QVERIFY(fake.calls.indexOf(QStringLiteral("terminateShellProcess 4000"))
                < fake.calls.indexOf(QStringLiteral("launchExplorerShell")));
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Atalho de emergência: o watchdog encurta a espera pelo Winlogon sem variável de
    // ambiente (a variável só vale com o sistema falso; na rodada real ela foi ignorada).
    void winlogonWaitOverrideWithoutEnv()
    {
        qunsetenv("TAMASHI2_WINLOGON_WAIT_MS");
        Takeover::setWinlogonWaitMs(250);
        auto reset = qScopeGuard([] { Takeover::setWinlogonWaitMs(-1); });
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true; // o Winlogon não sobe nada
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() >= 240 && timer.elapsed() < 5000, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.launches, 1);
    }

    // O original vivo não pôde ser encerrado: NUNCA lançar outro explorer.exe; o estado fica.
    void neverLaunchWhileOriginalAlive()
    {
        qputenv("TAMASHI2_SYSTEM", "log:");
        qputenv("TAMASHI2_WINLOGON_WAIT_MS", "200");
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        fake.terminateOk = false;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        t.release();
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 1);
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok); // para uma nova tentativa
        QCOMPARE(fake.sep, std::nullopt); // o resto voltou
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        // Encerrar volta a funcionar: a próxima tentativa termina o trabalho.
        fake.terminateOk = true;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.terminated, QList<quint32>{4000u});
        QCOMPARE(fake.launches, 1); // o Winlogon não subiu nada em 200 ms
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Um explorer.exe vivo que não está nos shellPids nunca é encerrado.
    void restoreSkipsPidNotInState()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        } // o original (4000) saiu de verdade
        // Outro explorer.exe antigo (janela de pasta em processo próprio, por exemplo).
        fake.procs.insert(4100u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC));
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QVERIFY(fake.procs.contains(4100u));
        QCOMPARE(fake.launches, 1);
    }

    // Pid reaproveitado: um explorer.exe com o pid do original, mas nascido depois do
    // takeover, não é o original. Nunca é encerrado (nem conta como original vivo).
    void restoreSkipsPidCreatedAfterStart()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.procs.insert(4000u, QDateTime::currentDateTimeUtc().addSecs(60));
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QVERIFY(fake.procs.contains(4000u));
        QCOMPARE(fake.launches, 1);
        // Hora ilegível também não passa no guarda (nunca encerra), e na dúvida conta como
        // possivelmente o original: não lança nada por cima.
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        const quint32 shellPid = loadTakeoverState(dir()).state.shellPids.value(0);
        QVERIFY(shellPid != 0);
        fake.procs.insert(shellPid, QDateTime());
        const int before = fake.launches;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QCOMPARE(fake.launches, before);
    }

    // O original saiu sozinho durante o takeover e o Winlogon já subiu outro shell: nada a
    // encerrar nem abrir.
    void restoreWhenOriginalGoneAndShellResponsive()
    {
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.procs.remove(4000u);
        fake.procs.insert(7000u, QDateTime::currentDateTimeUtc().addSecs(1));
        fake.owners = {7000u};
        fake.created = QDateTime::currentDateTimeUtc().addSecs(1);
        fake.shell = true;
        fake.calls.clear();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.calls, QStringList{QStringLiteral("writeSeparateProcess -")});
        QCOMPARE(fake.launches, 0);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Estado da fase 2 (sem shellPids): restaurar garante o shell como antes, sem encerrar nada.
    void legacyStateWithoutShellPidsEnsuresShellWithoutKilling()
    {
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        fake.shell = false;
        fake.owners.clear(); // o original (4000) vivo, sem barra
        writeRaw(dir(), R"({"version":1,"pid":4242,"startedUtc":"2026-11-17T13:05:09.123Z","explorerWasRunning":true,"workAreas":[],"killedProcesses":[]})");
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QVERIFY(fake.procs.contains(4000u));
        QCOMPARE(fake.launches, 1);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Barra que existe mas não responde, do próprio original: trata como o passo (3).
    void restoreKillsHungOriginal()
    {
        FakeSystem fake(dir());
        fake.respawnAfterMs = 100;
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        // O original voltou a ter a barra (v2 morreu antes do 0x5B4 surtir efeito) e travou.
        fake.procs.insert(4000u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC));
        fake.owners = {4000u};
        fake.shell = true;
        fake.responsive = false;
        fake.mons[0].work = QRect(0, 48, 3440, 1392);
        fake.calls.clear();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.terminated, QList<quint32>{4000u});
        QCOMPARE(fake.launches, 0);
        QVERIFY(fake.shell && fake.responsive);
        QCOMPARE(fake.count(QStringLiteral("setWorkArea")), 0); // havia uma barra (travada): sem SPI
    }

    // Barra travada de um explorer.exe que não é o original (o segundo shell da rodada
    // real): não encerra, não lança outro por cima; loga e deixa o estado.
    void restoreLeavesUnknownHungShell()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.procs.insert(7000u, QDateTime::currentDateTimeUtc().addSecs(1));
        fake.owners = {7000u};
        fake.created = QDateTime::currentDateTimeUtc().addSecs(1);
        fake.shell = true;
        fake.responsive = false;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QCOMPARE(fake.launches, 0);
        QVERIFY(fake.procs.contains(7000u));
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        // Sem estado: o mesmo (nunca encerra nem lança por cima de uma barra travada).
        clearTakeoverState(dir());
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.launches, 0);
    }

    // --- Fase 2b, fix round 1 ---

    // Ruling 1: o estado tem shellPids, nenhum vive (o original saiu sozinho, sem o restore
    // encerrar nada) e não há barra: espera o Winlogon assim mesmo. A barra aparece sozinha
    // => nada lançado.
    void restoreWaitsForWinlogonWhenOriginalAlreadyGone()
    {
        qputenv("TAMASHI2_WINLOGON_WAIT_MS", "5000");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        } // queda; o original (4000) saiu junto com a barra
        QVERIFY(!fake.procs.contains(4000u));
        fake.scheduleRespawn(500); // o Winlogon já está subindo o shell
        fake.calls.clear();
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() >= 450 && timer.elapsed() < 4500, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Ruling 1: o mesmo, mas a barra não aparece na espera => lança uma vez, depois dela.
    void restoreLaunchesOnceAfterWinlogonWaitWhenOriginalGone()
    {
        FakeSystem fake(dir()); // TAMASHI2_WINLOGON_WAIT_MS=300 (init)
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() >= 290, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.launches, 1);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Ruling 2: um explorer.exe subindo (jovem, sem barra) é esperado, não coberto: a barra
    // dele aparece e nada é lançado.
    void restoreWaitsForStartingExplorerInsteadOfLaunching()
    {
        qputenv("TAMASHI2_STARTING_WAIT_MS", "5000");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.startExplorer(7000u, 900); // processo agora, barra em 0,9 s (depois da espera do Winlogon)
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY2(timer.elapsed() >= 850 && timer.elapsed() < 4500, qPrintable(QString::number(timer.elapsed())));
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.count(QStringLiteral("terminateShellProcess")), 0); // não é um original
        QVERIFY(fake.startingChecks >= 1);
        QCOMPARE(fake.owners, QList<quint32>{7000u});
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Ruling 2: se ele segue sem barra, nada é lançado por cima; o estado fica. Sem estado,
    // o mesmo. Quando a barra dele aparece, o próximo restore termina sem lançar.
    void neverLaunchOverStartingExplorer()
    {
        FakeSystem fake(dir()); // TAMASHI2_STARTING_WAIT_MS=300 (init)
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.startExplorer(7000u, -1); // nunca mostra a barra
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        QCOMPARE(fake.sep, std::nullopt); // o resto voltou
        // Sem estado (Missing): também espera e não lança.
        const TakeoverState kept = loadTakeoverState(dir()).state;
        clearTakeoverState(dir());
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.launches, 0);
        QVERIFY(saveTakeoverState(kept, dir()));
        // A barra dele aparece: o próximo restore acaba sem lançar.
        {
            QMutexLocker l(&fake.mu);
            fake.startingTrayMs = 0;
        }
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 0);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Fix round 2 (N1): um explorer.exe visto subindo que passa dos 45 s DURANTE a espera e
    // segue vivo sem barra continua bloqueando: vale a identidade (pid + hora), não a idade.
    void agingOutStartingExplorerNeverLaunches()
    {
        qputenv("TAMASHI2_STARTING_WAIT_MS", "1500");
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        // 44 s de idade: jovem agora, velho (> 45 s) quando a espera acabar.
        fake.startExplorer(7000u, -1, 44000);
        QCOMPARE(fake.startingLockedForTest().size(), 1);
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.startingLockedForTest().size(), 0); // envelheceu durante a espera
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.twoShells, 0);
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        // A barra dele aparece: o próximo restore termina sem lançar.
        {
            QMutexLocker l(&fake.mu);
            fake.startingTrayMs = 0;
        }
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.twoShells, 0);
    }

    // Fix round 2 (N1): o processo do retrato saiu durante a espera (e nada mais sobe):
    // lança uma vez, sem dois shells.
    void startingExplorerThatDiesAllowsOneLaunch()
    {
        FakeSystem fake(dir()); // STARTING_WAIT 300 (init)
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.startExplorer(7000u, -1);
        fake.onWaitPoll = [&fake] { fake.procs.remove(7000u); }; // saiu na primeira olhada
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
        QCOMPARE(fake.twoShells, 0);
    }

    // Fix round 2 (N2/N4) no sistema que só anota: hora ilegível conta como subindo; a
    // identidade usa a hora de criação; lançar com um respawn do Winlogon pendente anota
    // "TWO SHELLS" (e o processo do Winlogon não some em silêncio).
    void logSystemStartingIdentityAndTwoShells()
    {
        const QString recent = QDateTime::currentDateTimeUtc().addSecs(-10).toString(Qt::ISODateWithMs);
        const QString log = QDir(dir()).filePath(QStringLiteral("ident.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_EXTRA_EXPLORERS", ("4100@" + recent + ",4200@ilegivel").toUtf8());
        auto s = ISystem::create();
        const QList<ISystem::StartingExplorer> st = s->startingExplorers();
        QCOMPARE(st.size(), 2);
        QCOMPARE(st[0].pid, 4100u);
        QCOMPARE(st[1].pid, 4200u);
        QVERIFY(!st[1].created.isValid()); // falha segura: hora ilegível conta
        QVERIFY(s->explorerAliveWithoutTray(4100u, st[0].created));
        QVERIFY(!s->explorerAliveWithoutTray(4100u, st[0].created.addSecs(1))); // outro processo
        QVERIFY(s->explorerAliveWithoutTray(4200u, QDateTime()));
        QVERIFY(!s->explorerAliveWithoutTray(4000u, QDateTime())); // dono da barra
        QVERIFY(!s->explorerAliveWithoutTray(1234u, QDateTime()));
        QCOMPARE(readLines(log).filter(QStringLiteral("TWO SHELLS")), QStringList());

        // Respawn do Winlogon pendente (processo já de pé, barra daqui a 60 s) e um lançamento.
        const QString log2 = QDir(dir()).filePath(QStringLiteral("two.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log2).toUtf8());
        qunsetenv("TAMASHI2_FAKE_EXTRA_EXPLORERS");
        qputenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS", "60000");
        qputenv("TAMASHI2_FAKE_WINLOGON_PROC_MS", "0");
        auto s2 = ISystem::create();
        QVERIFY(s2->terminateShellProcess(4000u));
        const QList<ISystem::StartingExplorer> w = s2->startingExplorers();
        QCOMPARE(w.size(), 1);
        QVERIFY(s2->launchExplorerShell());
        QVERIFY(s2->explorerAliveWithoutTray(w[0].pid, w[0].created)); // o do Winlogon segue vivo
        QCOMPARE(readLines(log2).filter(QStringLiteral("TWO SHELLS")).size(), 1);
    }

    // Fix round 2: pelo Takeover, com o Winlogon subindo devagar (processo já, barra
    // depois das esperas), nada é lançado e nunca há dois shells.
    void slowWinlogonNeverTwoShells()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("slowwl.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_EXPLORER", "0");
        qputenv("TAMASHI2_FAKE_EXTRA_EXPLORERS", "4000");
        qputenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS", "60000");
        qputenv("TAMASHI2_FAKE_WINLOGON_PROC_MS", "50");
        TakeoverState st;
        st.pid = 4242;
        st.startedUtc = QDateTime::currentDateTimeUtc();
        st.explorerWasRunning = true;
        st.shellPids = {4000u};
        QVERIFY(saveTakeoverState(st, dir()));
        auto s = ISystem::create();
        QCOMPARE(Takeover::restoreStale(s.get(), dir()), Takeover::RestoreResult::Incomplete);
        const QStringList lines = readLines(log);
        QCOMPARE(lines.filter(QStringLiteral("terminateShellProcess")), QStringList{"terminateShellProcess 4000 = 1"});
        QCOMPARE(lines.filter(QStringLiteral("launchExplorerShell")), QStringList());
        QCOMPARE(lines.filter(QStringLiteral("TWO SHELLS")), QStringList());
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
    }

    // Ruling 4: o original dono de uma barra que só falhou uma sondagem (voltou a responder
    // antes dos 3 s) não é encerrado; travada de verdade (mais que 3 s), é.
    void hungOnlyAfterMinMs()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.procs.insert(4000u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC));
        fake.owners = {4000u};
        fake.shell = true;
        fake.responsive = false;
        fake.hungForMs = 1000; // < 3000: falha passageira
        fake.calls.clear();
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.hungChecks, 1);
        QCOMPARE(fake.terminated, QList<quint32>());
        QCOMPARE(fake.launches, 0);
        QVERIFY(fake.procs.contains(4000u));

        // Travada por mais que a janela: encerra (e o Winlogon sobe o shell).
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.procs.insert(4000u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC));
        fake.owners = {4000u};
        fake.shell = true;
        fake.responsive = false;
        fake.hungForMs = 5000;
        fake.respawnAfterMs = 50;
        QCOMPARE(loadTakeoverState(dir()).state.shellPids, QList<quint32>{4000u});
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.terminated, QList<quint32>{4000u});
        QCOMPARE(fake.launches, 0);

        // O sistema que só anota: TRAY_HUNG_FOR_MS < minMs = não travada (e volta a responder).
        const QString log = QDir(dir()).filePath(QStringLiteral("hung.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_TRAY_HUNG", "1");
        qputenv("TAMASHI2_FAKE_TRAY_HUNG_FOR_MS", "5000");
        auto s = ISystem::create();
        QVERIFY(!s->shellTrayResponsive());
        QVERIFY(s->shellTrayHung(3000));
        qputenv("TAMASHI2_FAKE_TRAY_HUNG_FOR_MS", "1000");
        QVERIFY(!s->shellTrayHung(3000));
        QVERIFY(s->shellTrayResponsive());
        QVERIFY(s->closeExplorerShell());
        QVERIFY(!s->shellTrayHung(3000)); // sem barra não há o que estar travado
        const QStringList lines = readLines(log);
        QVERIFY(lines.contains(QStringLiteral("shellTrayHung 3000 = 1")));
        QVERIFY(lines.contains(QStringLiteral("shellTrayHung 3000 = 0")));
    }

    // Ruling 1: um TerminateProcess aceito conta como encerrado mesmo se o processo demora a
    // sair (passa da espera): espera o Winlogon e, sem shell, lança (nunca "preso").
    void slowExitCountsAsEnded()
    {
        const auto saveOriginal = [this] {
            TakeoverState st;
            st.pid = 4242;
            st.startedUtc = QDateTime::currentDateTimeUtc();
            st.explorerWasRunning = true;
            st.shellPids = {4000u};
            QVERIFY(saveTakeoverState(st, dir()));
        };
        qputenv("TAMASHI2_FAKE_EXPLORER", "0");
        qputenv("TAMASHI2_FAKE_EXTRA_EXPLORERS", "4000"); // o original, vivo e sem barra
        qputenv("TAMASHI2_FAKE_TERMINATE_SLOW_EXIT_MS", "10000");

        // O sistema que só anota: aceito (= 1) com o processo ainda vivo; some depois.
        {
            const QString log = QDir(dir()).filePath(QStringLiteral("slow0.log"));
            qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
            qputenv("TAMASHI2_FAKE_TERMINATE_SLOW_EXIT_MS", "300");
            auto s = ISystem::create();
            QVERIFY(s->terminateShellProcess(4000u));
            QVERIFY(s->processIsExplorer(4000u)); // ainda saindo
            QVERIFY(!s->explorerStartingNow());   // um processo velho saindo não está "subindo"
            QThread::msleep(400);
            QVERIFY(!s->processIsExplorer(4000u));
            qputenv("TAMASHI2_FAKE_TERMINATE_SLOW_EXIT_MS", "10000");
        }

        // Com o Winlogon: nada lançado.
        {
            const QString log = QDir(dir()).filePath(QStringLiteral("slow1.log"));
            qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
            qputenv("TAMASHI2_WINLOGON_WAIT_MS", "3000");
            qputenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS", "200");
            saveOriginal();
            auto s = ISystem::create();
            QCOMPARE(Takeover::restoreStale(s.get(), dir()), Takeover::RestoreResult::Restored);
            const QStringList lines = readLines(log);
            QCOMPARE(lines.filter(QStringLiteral("terminateShellProcess")), QStringList{"terminateShellProcess 4000 = 1"});
            QCOMPARE(lines.filter(QStringLiteral("launchExplorerShell")), QStringList());
            QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        }

        // Sem o Winlogon: encerrado (não preso), então lança uma vez depois da espera.
        {
            const QString log = QDir(dir()).filePath(QStringLiteral("slow2.log"));
            qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
            qputenv("TAMASHI2_WINLOGON_WAIT_MS", "300");
            qunsetenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS");
            saveOriginal();
            auto s = ISystem::create();
            QCOMPARE(Takeover::restoreStale(s.get(), dir()), Takeover::RestoreResult::Restored);
            const QStringList lines = readLines(log);
            QCOMPARE(lines.filter(QStringLiteral("terminateShellProcess")), QStringList{"terminateShellProcess 4000 = 1"});
            QCOMPARE(lines.filter(QStringLiteral("launchExplorerShell")), QStringList{"launchExplorerShell = 1"});
            QCOMPARE(lines.filter(QStringLiteral("TWO SHELLS")), QStringList());
            QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        }
    }

    // O sistema que só anota modela "processo subiu, barra ainda não": o respawn do
    // Winlogon em duas etapas e um launchExplorerShell lento (que nunca lança um segundo).
    void logSystemShellStartingInStages()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("stages.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS", "1");
        qputenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS", "600");
        qputenv("TAMASHI2_FAKE_WINLOGON_PROC_MS", "50");
        auto s = ISystem::create();
        QVERIFY(!s->explorerStartingNow());
        QVERIFY(s->closeExplorerShell());
        QVERIFY(!s->explorerStartingNow()); // o original sem barra é velho: não está subindo
        QVERIFY(s->terminateShellProcess(4000u));
        QThread::msleep(150);
        QVERIFY(s->explorerStartingNow());   // o processo novo existe
        QVERIFY(!s->shellTrayResponsive());  // a barra ainda não
        QThread::msleep(600);
        QVERIFY(s->shellTrayResponsive());
        QVERIFY(!s->explorerStartingNow()); // agora é dono da barra

        // launchExplorerShell lento: processo na hora, barra depois; não lança um segundo.
        qunsetenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS");
        qunsetenv("TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS");
        qputenv("TAMASHI2_FAKE_LAUNCH_TRAY_MS", "400");
        QVERIFY(s->closeExplorerShell());
        const quint32 shellPid = s->shellProcessIds().value(0); // vazio: a barra sumiu
        QCOMPARE(shellPid, 0u);
        QVERIFY(!s->launchExplorerShell());
        QVERIFY(s->explorerStartingNow());
        QVERIFY(!s->launchExplorerShell()); // o primeiro ainda sobe: nenhum segundo
        QThread::msleep(500);
        QVERIFY(s->shellTrayResponsive());
        QCOMPARE(s->shellProcessIds().size(), 1);
        const QStringList lines = readLines(log);
        const QStringList seen = lines.filter(QStringLiteral("startingExplorers = "));
        QCOMPARE(seen.size() - seen.filter(QStringLiteral("startingExplorers = -")).size(), 2);
        QCOMPARE(lines.filter(QStringLiteral("TWO SHELLS")), QStringList());
    }

    // Ruling 4: no engage, shellPids antigos que não vivem mais (ou cujo pid foi
    // reaproveitado) são descartados; um original vivo segue.
    void engageDropsDeadOldShellPids()
    {
        FakeSystem fake(dir());
        fake.shell = false;
        fake.owners.clear();
        fake.procs.clear();
        fake.procs.insert(4100u, QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC)); // original vivo
        fake.procs.insert(4300u, QDateTime::currentDateTimeUtc().addSecs(60));                 // pid reaproveitado
        fake.terminateOk = false; // o restore anterior não consegue encerrar o 4100
        TakeoverState old;
        old.pid = 4242;
        old.startedUtc = QDateTime::currentDateTimeUtc();
        old.explorerWasRunning = true;
        old.shellPids = {4100u, 4200u, 4300u}; // 4200 morreu
        QVERIFY(saveTakeoverState(old, dir()));
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QCOMPARE(t.state().shellPids, QList<quint32>{4100u});
        QCOMPARE(loadTakeoverState(dir()).state.shellPids, QList<quint32>{4100u});
        QCOMPARE(fake.launches, 0);
    }

    // Ruling 4: o shell é %WINDIR%\explorer.exe pelo caminho completo.
    // Task 4 (rodada real 2026-11-24): o original saiu sozinho e o Winlogon religou um shell
    // novo durante o takeover. O v2 fecha de novo (pelo sistema falso que só anota, com o
    // respawn modelado por TAMASHI2_FAKE_RESPAWN_DURING_MS), também pelo tick assíncrono.
    void respawnDuringTakeoverIsClosedAgain()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("respawn.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_RESPAWN_DURING_MS", "300");
        auto s = ISystem::create();
        Takeover t(s.get(), dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QVERIFY(!s->explorerShellRunning());
        QTRY_VERIFY_WITH_TIMEOUT(s->shellTrayResponsive(), 3000); // o Winlogon religou
        const QList<quint32> born = s->shellProcessIds();
        QCOMPARE(born.size(), 1);
        QVERIFY(born[0] != 4000u);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        QVERIFY(!s->explorerShellRunning());
        QCOMPARE(readLines(log).filter(QStringLiteral("closeExplorerShell = 1")).size(), 2);
        QTRY_VERIFY_WITH_TIMEOUT(s->shellTrayResponsive(), 3000); // e religou de novo
        qunsetenv("TAMASHI2_FAKE_RESPAWN_DURING_MS"); // daqui em diante o Windows não religa mais

        // Pelo tick (a thread principal só dispara; a espera e o 0x5B4 rodam fora dela).
        QElapsedTimer tick;
        tick.start();
        t.respawnTick();
        QVERIFY2(tick.elapsed() < 1000, qPrintable(QString::number(tick.elapsed())));
        QTRY_VERIFY_WITH_TIMEOUT(!s->explorerShellRunning(), 5000);
        QTRY_COMPARE_WITH_TIMEOUT(readLines(log).filter(QStringLiteral("closeExplorerShell = 1")).size(), 3, 5000);
        // Nada de barra: nada a fazer.
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::NoShell);
        t.release();
        QVERIFY(s->shellTrayResponsive());
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        QCOMPARE(readLines(log).filter(QStringLiteral("TWO SHELLS")), QStringList());
    }

    // O pid (e a hora em que nasceu) do shell religado vai para o estado ANTES do 0x5B4.
    void respawnPidIsRecordedBeforeClose()
    {
        FakeSystem fake(dir());
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        QVERIFY(fake.explorerShellRunning()); // religado
        fake.respawnOnCloseMs = -1;
        const quint32 pid = fake.shellProcessIds().value(0);
        QVERIFY(pid != 0 && pid != 4000u);
        const QDateTime born = fake.processCreatedUtc(pid);
        LoadResult atClose;
        fake.onClose = [&] { atClose = loadTakeoverState(dir()); };
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        QCOMPARE(atClose.status, LoadStatus::Ok);
        QCOMPARE(atClose.state.shellPids, QList<quint32>{4000u}); // o original segue lá
        QCOMPARE(atClose.state.respawnShells.size(), 1);
        QCOMPARE(atClose.state.respawnShells[0].pid, pid);
        QCOMPARE(atClose.state.respawnShells[0].createdUtc, born);
        QCOMPARE(t.state().respawnShells.size(), 1);
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 2);
    }

    // Saindo (release / parada do vigia) ou depois de um --restore (estado apagado): nada é fechado.
    void respawnNotClosedWhileExiting()
    {
        FakeSystem fake(dir());
        fake.respawnOnCloseMs = 0;
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
            fake.respawnOnCloseMs = -1;
            QVERIFY(fake.explorerShellRunning());
            t.stopRespawnWatch(); // fase EXITING
            QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Stopped);
            t.respawnTick();
            QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 1);
            t.release();
            QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Stopped);
            QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 1);
        }
        // --restore (ou o watchdog) desfez o takeover com o app vivo: o estado sumiu.
        fake.calls.clear();
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.respawnOnCloseMs = -1;
        QVERIFY(fake.explorerShellRunning());
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Stopped);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Stopped);
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 1);
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(!QFile::exists(takeoverStatePath(dir()))); // o vigia não regravou o estado
    }

    // O Windows religa sempre: no máximo N fechamentos na janela; depois desiste e deixa o
    // Explorer de pé (nunca briga em loop).
    void respawnLoopGivesUp()
    {
        qputenv("TAMASHI2_RESPAWN_MAX_CLOSES", "3");
        FakeSystem fake(dir());
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        for (int i = 0; i < 3; ++i)
            QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::GaveUp);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Stopped);
        t.respawnTick();
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 4); // engage + 3
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(t.engaged()); // o v2 segue (com AppBars)
        // A janela: fechamentos antigos saem da conta.
        qputenv("TAMASHI2_RESPAWN_WINDOW_MS", "1");
        Takeover t2(&fake, QDir(dir()).filePath(QStringLiteral("b")));
        QCOMPARE(t2.engage(), Takeover::EngageResult::Engaged);
        for (int i = 0; i < 5; ++i) {
            QThread::msleep(5);
            QCOMPARE(t2.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        }
        fake.respawnOnCloseMs = -1;
        QVERIFY(fake.explorerShellRunning());
        t2.release();
        t.release();
        QCOMPARE(fake.twoShells, 0);
    }

    // Saída depois de fechar um shell religado que ficou vivo sem barra (build 26300): o
    // restore encerra o original E o religado (pid gravado, hora de criação conferida) e
    // espera o Winlogon; nada é lançado.
    void restoreAfterRespawnEndsTheRespawnedShell()
    {
        FakeSystem fake(dir());
        fake.closeLeavesProcess = true;
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.respawnOnCloseMs = -1;
        QVERIFY(fake.explorerShellRunning());
        const quint32 respawned = fake.shellProcessIds().value(0);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        QVERIFY(fake.procs.contains(4000u) && fake.procs.contains(respawned)); // vivos sem barra
        fake.respawnAfterMs = 100;
        t.release();
        QCOMPARE(fake.terminated, (QList<quint32>{4000u, respawned}));
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.twoShells, 0);
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // Um pid gravado como religado, mas reaproveitado (outra hora de criação), nunca é
    // encerrado; um que bate é; queda no meio do 0x5B4 do religado = o restore vigia a saída.
    void restoreRespawnGuards()
    {
        const QDateTime old(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC);
        const QDateTime born = QDateTime::currentDateTimeUtc().addSecs(-60);
        TakeoverState s;
        s.pid = 999999;
        s.startedUtc = born.addSecs(-30);
        s.explorerWasRunning = true;
        s.shellPids = {4000u};
        s.respawnShells = {{6000u, born}, {6100u, born}};
        QVERIFY(saveTakeoverState(s, dir()));
        FakeSystem fake(dir());
        fake.shell = false;
        fake.owners.clear();
        fake.procs = {{4000u, old}, {6000u, born}, {6100u, born.addSecs(5)}}; // 6100 reaproveitado
        fake.respawnAfterMs = 100;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.terminated, (QList<quint32>{4000u, 6000u}));
        QVERIFY(fake.procs.contains(6100u));
        QCOMPARE(fake.launches, 0);

        // O religado ainda tem a barra (o v2 caiu logo depois do 0x5B4): é vigiado e, se
        // sair, o restore garante o shell.
        fake.terminated.clear();
        const QDateTime now = QDateTime::currentDateTimeUtc().addSecs(-1);
        s.startedUtc = now.addSecs(-10);
        s.shellPids = {};
        s.respawnShells = {{7000u, now}};
        QVERIFY(saveTakeoverState(s, dir()));
        fake.procs = {{7000u, now}};
        fake.owners = {7000u};
        fake.shell = true;
        fake.responsive = true;
        fake.created = now;
        fake.dyingPolls = 3;
        fake.respawnAfterMs = -1;
        fake.respawnPending = false;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY(fake.shell && fake.responsive);
        QCOMPARE(fake.launches, 1); // o religado saiu (sem processo): lançado uma vez
    }

    // Fix round 1 (I-1): o religado A morre e o Winlogon sobe B enquanto o vigia espera o
    // mutex. A conferência depois de gravar vê um dono não gravado: nenhum 0x5B4. No ciclo
    // seguinte B é gravado e fechado, e A (morto) sai do estado (poda, I-2).
    void respawnShellChangedDuringLockNotClosed()
    {
        FakeSystem fake(dir());
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.respawnOnCloseMs = -1;
        QVERIFY(fake.explorerShellRunning());
        const quint32 a = fake.shellProcessIds().value(0);
        const int base = fake.idsCalls;
        fake.onIds = [&](int n) {
            if (n == base + 2) // a conferência depois de gravar
                fake.swapShellLocked();
        };
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Skipped);
        fake.onIds = nullptr;
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 1);
        const quint32 b = fake.shellProcessIds().value(0);
        QVERIFY(b != a && b != 0);
        QVERIFY(fake.shell && fake.responsive);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        const LoadResult r = loadTakeoverState(dir());
        QCOMPARE(r.state.respawnShells.size(), 1);
        QCOMPARE(r.state.respawnShells[0].pid, b);
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 2);
    }

    // Fix round 1 (I-2, M-2): um ciclo regular nunca passa do limite da janela; o teto total
    // da execução desiste mesmo assim, uma vez, e avisa o app (que tira o hook do Win).
    void respawnTotalCapGivesUp()
    {
        qputenv("TAMASHI2_RESPAWN_MAX_CLOSES", "100");
        qputenv("TAMASHI2_RESPAWN_WINDOW_MS", "1");
        qputenv("TAMASHI2_RESPAWN_MAX_TOTAL", "2");
        FakeSystem fake(dir());
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        int gaveUp = 0;
        t.setOnRespawnGaveUp([&] { ++gaveUp; });
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        for (int i = 0; i < 2; ++i) {
            QThread::msleep(5);
            QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        }
        QThread::msleep(5);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::GaveUp);
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Stopped);
        QCOMPARE(gaveUp, 1);
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 3); // engage + 2
        QVERIFY(fake.explorerShellRunning());
        // Os religados que morreram foram podados: o estado guarda no máximo o último.
        QVERIFY(loadTakeoverState(dir()).state.respawnShells.size() <= 1);
        fake.respawnOnCloseMs = -1;
        t.release();
        QCOMPARE(fake.twoShells, 0);
    }

    // Barra religada que não responde: nenhum 0x5B4 (nem gravação); tenta no próximo ciclo.
    void hungRespawnNotSentClose()
    {
        qputenv("TAMASHI2_RESPAWN_RESPONSIVE_WAIT_MS", "200");
        FakeSystem fake(dir());
        fake.respawnOnCloseMs = 0;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.respawnOnCloseMs = -1;
        QVERIFY(fake.explorerShellRunning());
        {
            QMutexLocker l(&fake.mu);
            fake.responsive = false;
        }
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::NotResponding);
        QVERIFY(timer.elapsed() >= 180);
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 1);
        QVERIFY(loadTakeoverState(dir()).state.respawnShells.isEmpty());
        {
            QMutexLocker l(&fake.mu);
            fake.responsive = true;
        }
        QCOMPARE(t.closeRespawnedShell(), Takeover::RespawnResult::Closed);
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 2);
    }

    void windowsExplorerFullPath()
    {
        const QString win = QStringLiteral("C:\\Windows");
        for (const char *ok : {"C:\\Windows\\explorer.exe", "c:/windows/EXPLORER.EXE", "C:\\Windows\\.\\explorer.exe",
                 "C:\\Windows\\System32\\..\\explorer.exe", " C:\\Windows\\explorer.exe "})
            QVERIFY2(sys::isWindowsExplorerPath(QString::fromLatin1(ok), win), ok);
        for (const char *bad : {"C:\\Windows\\System32\\explorer.exe", "D:\\Windows\\explorer.exe",
                 "C:\\Users\\x\\explorer.exe", "C:\\Windows\\explorer.exe.bak", "C:\\Windows\\xexplorer.exe",
                 "explorer.exe", "Windows\\explorer.exe", ""})
            QVERIFY2(!sys::isWindowsExplorerPath(QString::fromLatin1(bad), win), bad);
        QVERIFY(sys::isWindowsExplorerPath(QStringLiteral("C:\\Windows\\explorer.exe"), QStringLiteral("C:\\Windows\\")));
        QVERIFY(!sys::isWindowsExplorerPath(QStringLiteral("C:\\Windows\\explorer.exe"), QString()));
        // Sem a pasta: a do Windows (GetWindowsDirectoryW).
        const QString real = qEnvironmentVariable("SystemRoot") + QStringLiteral("\\explorer.exe");
        QVERIFY2(sys::isWindowsExplorerPath(real), qPrintable(real));
        QVERIFY(!sys::isWindowsExplorerPath(qEnvironmentVariable("SystemRoot") + QStringLiteral("\\System32\\explorer.exe")));
    }

    // Sistema que só anota: encerrar e o Winlogon subindo o shell sozinho.
    void logSystemTerminateAndWinlogon()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("term.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS", "1");
        qputenv("TAMASHI2_FAKE_EXTRA_EXPLORERS", "4100,4200@2100-01-01T00:00:00.000Z");
        auto s = ISystem::create();
        QVERIFY(s->shellTrayResponsive());
        QVERIFY(s->closeExplorerShell());
        QVERIFY(s->processIsExplorer(4100u));
        QCOMPARE(s->processCreatedUtc(4200u).date().year(), 2100);
        QVERIFY(!s->processIsExplorer(1234u));
        QVERIFY(!s->processCreatedUtc(1234u).isValid());
        QVERIFY(!s->terminateShellProcess(1234u)); // não é explorer.exe
        qputenv("TAMASHI2_FAKE_TERMINATE_FAILS", "1");
        QVERIFY(!s->terminateShellProcess(4000u));
        QVERIFY(s->processIsExplorer(4000u));
        qunsetenv("TAMASHI2_FAKE_TERMINATE_FAILS");
        // Guarda de hora no próprio encerramento: nascido depois = recusado.
        QVERIFY(!s->terminateShellProcess(4200u, QDateTime(QDate(2050, 1, 1), QTime(0, 0), QTimeZone::UTC)));
        qputenv("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS", "100");
        QVERIFY(s->terminateShellProcess(4000u));
        QVERIFY(!s->processIsExplorer(4000u));
        QVERIFY(!s->shellTrayResponsive());
        QThread::msleep(200);
        QVERIFY(s->shellTrayResponsive()); // o Winlogon subiu
        const QList<quint32> now = s->shellProcessIds();
        QCOMPARE(now.size(), 1);
        QVERIFY(now[0] != 4000u);
        QVERIFY(s->processCreatedUtc(now[0]).secsTo(QDateTime::currentDateTimeUtc()) < 60);
        // Barra travada programável.
        qputenv("TAMASHI2_FAKE_TRAY_HUNG", "1");
        QVERIFY(s->explorerShellRunning());
        QVERIFY(!s->shellTrayResponsive());
        const QStringList lines = readLines(log);
        QVERIFY(lines.contains(QStringLiteral("terminateShellProcess 1234 = 0")));
        QVERIFY(lines.contains(QStringLiteral("terminateShellProcess 4000 = 0")));
        QVERIFY(lines.contains(QStringLiteral("terminateShellProcess 4000 = 1")));
        QVERIFY(lines.contains(QStringLiteral("processCreatedUtc 4200 = 2100-01-01T00:00:00.000Z")));
        QVERIFY(lines.contains(QStringLiteral("processCreatedUtc 1234 = -")));
        QCOMPARE(lines.filter(QStringLiteral("launchExplorerShell")), QStringList());
    }

    // C1, produção: sem o sistema falso a janela é a padrão (10 s), o gancho não vale.
    void shellExitWaitEnvIgnoredInProduction()
    {
        qunsetenv("TAMASHI2_SYSTEM");
        qputenv("TAMASHI2_SHELL_EXIT_WAIT_MS", "1");
        QCOMPARE(sys::testEnvInt("TAMASHI2_SHELL_EXIT_WAIT_MS", 10000), 10000);
        qputenv("TAMASHI2_SYSTEM", "log:");
        QCOMPARE(sys::testEnvInt("TAMASHI2_SHELL_EXIT_WAIT_MS", 10000), 1);
        qputenv("TAMASHI2_SHELL_EXIT_WAIT_MS", "-5");
        QCOMPARE(sys::testEnvInt("TAMASHI2_SHELL_EXIT_WAIT_MS", 10000), 10000);
    }

    // M6: um v2 elevado no restore do início restaura o resto, mas nunca lança o Explorer.
    void restoreStartupElevatedNeverLaunches()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.elevated = true;
        fake.calls.clear();
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup),
                 Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.calls, QStringList{QStringLiteral("writeSeparateProcess -")}); // o resto volta
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok); // fica para um restore comum
        // Sem estado e sem shell: também não lança.
        clearTakeoverState(dir());
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup),
                 Takeover::RestoreResult::Incomplete);
        QCOMPARE(fake.launches, 0);
        // O caminho explícito (--restore de emergência) ainda lança (com aviso).
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
    }

    // M4: com o sistema falso e um escopo, o mutex de restore é outro objeto.
    void restoreMutexScoped()
    {
        qunsetenv("TAMASHI2_SYSTEM");
        QCOMPARE(restoreMutexName(), QStringLiteral("Local\\Tamashi2Restore"));
        qputenv("TAMASHI2_SETTINGS_SCOPE", "abc");
        QCOMPARE(restoreMutexName(), QStringLiteral("Local\\Tamashi2Restore")); // sem sistema falso: produção
        qputenv("TAMASHI2_SYSTEM", "log:");
        QCOMPARE(restoreMutexName(), QStringLiteral("Local\\Tamashi2Restore-abc"));
        QCOMPARE(sys::scopedName(QStringLiteral("Local\\X")), QStringLiteral("Local\\X-abc"));
    }

    // I1: o ambiente do Explorer relançado sem nada do que o v2 pôs no próprio ambiente.
    void cleanEnvironmentForExplorer()
    {
        for (const char *n : {"XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR",
                 "QML_DISK_CACHE_PATH", "QSG_RENDER_LOOP", "QS_NO_RELOAD_POPUP", "QS_DROP_EXPENSIVE_FONTS",
                 "QT_QUICK_FLICKABLE_WHEEL_DECELERATION"})
            QVERIFY2(sys::addedEnvVars().contains(QString::fromLatin1(n)), n);
        const QStringList in{QStringLiteral("=C:=C:\\Users\\x"), QStringLiteral("ALLUSERSPROFILE=C:\\ProgramData"),
            QStringLiteral("Path=C:\\Windows;C:\\Windows\\System32"), QStringLiteral("QML_DISK_CACHE_PATH=C:\\a"),
            QStringLiteral("QSG_RENDER_LOOP=threaded"), QStringLiteral("QS_DROP_EXPENSIVE_FONTS=1"),
            QStringLiteral("QS_NO_RELOAD_POPUP=1"), QStringLiteral("QT_QUICK_FLICKABLE_WHEEL_DECELERATION=10000"),
            QStringLiteral("QT_SCALE_FACTOR=1"), QStringLiteral("TAMASHI2_SYSTEM=log:x"),
            QStringLiteral("tamashi2_state_dir=C:\\s"), QStringLiteral("USERNAME=lucas"),
            QStringLiteral("xdg_cache_home=C:\\c"), QStringLiteral("XDG_CONFIG_HOME=C:\\x"),
            QStringLiteral("XDG_STATE_HOME=C:\\s"), QStringLiteral("XDG_RUNTIME_DIR=C:\\r"),
            QStringLiteral("XDG_DATA_HOME=C:\\d")};
        QCOMPARE(sys::withoutAddedEnv(in),
            (QStringList{QStringLiteral("=C:=C:\\Users\\x"), QStringLiteral("ALLUSERSPROFILE=C:\\ProgramData"),
                QStringLiteral("Path=C:\\Windows;C:\\Windows\\System32"), QStringLiteral("QT_SCALE_FACTOR=1"),
                QStringLiteral("USERNAME=lucas"), QStringLiteral("XDG_DATA_HOME=C:\\d")}));
        QCOMPARE(sys::withoutAddedEnv({}), QStringList());
    }

    // M3/C1/I5 no sistema que só anota (o que o exe e o watchdog usam nos testes).
    void logSystemShellLifecycle()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("sys.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_SHELL_DYING_POLLS", "2");
        qputenv("TAMASHI2_FAKE_SEPARATEPROCESS", "bad");
        {
            auto s = ISystem::create();
            QVERIFY(s->shellCreatedUtc().has_value());
            QCOMPARE(s->shellCreatedUtc()->date().year(), 2000); // o original
            QVERIFY(s->explorerShellRunning());  // 1ª leitura: ainda de pé
            QVERIFY(!s->explorerShellRunning()); // 2ª: saiu
            QVERIFY(!s->shellCreatedUtc().has_value());
            bool readable = true;
            QCOMPARE(s->readSeparateProcess(&readable), std::nullopt);
            QVERIFY(!readable);
            s->writeSeparateProcess(0u);
            QCOMPARE(s->readSeparateProcess(&readable), std::optional<quint32>(0u));
            QVERIFY(readable);
            QVERIFY(s->launchExplorerShell());
            QVERIFY(s->shellCreatedUtc()->secsTo(QDateTime::currentDateTimeUtc()) < 60); // novo
            QVERIFY(s->explorerShellRunning()); // o novo não "morre"
        }
        const QStringList lines = readLines(log);
        QVERIFY(lines.contains(QStringLiteral("readSeparateProcess = ?")));
        QVERIFY(lines.contains(QStringLiteral("shellCreatedUtc = -")));
    }

    void logSystemShellAppears()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("sys2.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_EXPLORER", "0");
        qputenv("TAMASHI2_FAKE_SHELL_APPEARS_POLLS", "3");
        auto s = ISystem::create();
        QVERIFY(!s->explorerShellRunning());
        QVERIFY(!s->explorerShellRunning());
        QVERIFY(s->explorerShellRunning()); // o Explorer do logon apareceu
        QVERIFY(s->explorerShellRunning());
        QCOMPARE(readLines(log).filter(QStringLiteral("launchExplorerShell")), QStringList());
    }

    void releaseKeepsStateWhenLaunchFails()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.launchOk = false;
        t.release();
        QCOMPARE(fake.launches, 1);
        // O Explorer não voltou: o estado fica para o próximo restore tentar de novo.
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        fake.launchOk = true;
        Takeover::restoreStale(&fake, dir());
        QCOMPARE(fake.launches, 2);
        QVERIFY(fake.shell);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void crashThenRestoreStale()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        } // queda simulada: o objeto some sem release()
        QVERIFY(!fake.shell);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(fake.sep, std::optional<quint32>(1u));

        Takeover::restoreStale(&fake, dir()); // processo "novo"
        QCOMPARE(fake.launches, 1);
        QVERIFY(fake.shell);
        QCOMPARE(fake.sep, std::nullopt);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void engageRestoresStaleFirst()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        } // queda
        Takeover t2(&fake, dir());
        QCOMPARE(t2.engage(), Takeover::EngageResult::Engaged);
        // O estado novo tem os originais de verdade, não os do takeover que caiu.
        QCOMPARE(t2.state().explorerWasRunning, true);
        QCOMPARE(t2.state().separateProcessOriginal, std::nullopt);
        t2.release();
        QCOMPARE(fake.sep, std::nullopt);
        QVERIFY(fake.shell);
    }

    void engageInheritsUnrestoredState()
    {
        // O restore do takeover anterior não conseguiu religar o Explorer: o estado novo
        // herda os originais, senão o release deste não religaria o Explorer.
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.launchOk = false;
        Takeover t2(&fake, dir());
        QCOMPARE(t2.engage(), Takeover::EngageResult::Engaged);
        QCOMPARE(t2.state().explorerWasRunning, true);
        QCOMPARE(t2.state().separateProcessOriginal, std::nullopt);
        fake.launchOk = true;
        t2.release();
        QVERIFY(fake.shell);
        QCOMPARE(fake.sep, std::nullopt);
    }

    void restoreStaleCorruptFile()
    {
        FakeSystem fake(dir());
        fake.shell = false;
        writeRaw(dir(), "{ lixo \x01\x02");
        Takeover::restoreStale(&fake, dir());
        QCOMPARE(fake.launches, 1);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));

        FakeSystem fake2(dir());
        writeRaw(dir(), "{ lixo \x01\x02");
        Takeover::restoreStale(&fake2, dir());
        QVERIFY(fake2.calls.isEmpty());
    }

    void restoreStaleUnknownVersion()
    {
        FakeSystem fake(dir());
        fake.shell = false;
        writeRaw(dir(), "{\"version\": 99}");
        Takeover::restoreStale(&fake, dir());
        QCOMPARE(fake.launches, 1);
    }

    void restoreStaleMissing()
    {
        FakeSystem fake(dir());
        Takeover::restoreStale(&fake, dir()); // Explorer de pé: nada
        QVERIFY(fake.calls.isEmpty());

        fake.shell = false;
        fake.other = true; // outro tamashi2 vivo (talvez no meio de um takeover): o início não mexe
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup),
            Takeover::RestoreResult::NothingToDo);
        QVERIFY(fake.calls.isEmpty());

        fake.other = false;
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
    }

    void restoreStaleExplicitIgnoresOtherTamashi2()
    {
        // --restore de emergência: um tamashi2 travado não impede o Explorer de voltar.
        FakeSystem fake(dir());
        fake.shell = false;
        fake.other = true;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
    }

    void restoreStaleConcurrent()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        const QString d = dir();
        QThread *a = QThread::create([&] { Takeover::restoreStale(&fake, d); });
        QThread *b = QThread::create([&] { Takeover::restoreStale(&fake, d); });
        a->start();
        b->start();
        QVERIFY(a->wait(30000));
        QVERIFY(b->wait(30000));
        delete a;
        delete b;
        QCOMPARE(fake.launches, 1);
        QCOMPARE(fake.count(QStringLiteral("writeSeparateProcess")), 2); // engage(1) + 1 restore
        QVERIFY(fake.shell);
    }

    void engageRefusesWhenElevated()
    {
        FakeSystem fake(dir());
        fake.elevated = true;
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::SkippedElevated);
        QVERIFY(fake.calls.isEmpty());
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        QVERIFY(!t.engaged());
        t.release();
        QVERIFY(fake.calls.isEmpty());
    }

    void engageShellCloseFails()
    {
        FakeSystem fake(dir());
        fake.closeOk = false; // e o shell fica de pé durante toda a carência
        Takeover t(&fake, dir(), 0, 300);
        QCOMPARE(t.engage(), Takeover::EngageResult::ShellCloseFailed);
        QVERIFY(!t.engaged());
        QCOMPARE(fake.sep, std::nullopt); // desfeito
        QCOMPARE(fake.launches, 0);       // o shell nunca caiu
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void engageShellCloseLateDeath()
    {
        // 0x5B4 "falhou" em 10 s, mas o shell estava numa saída lenta e cai na carência.
        FakeSystem fake(dir());
        fake.closeOk = false;
        fake.shellDiesOnPoll = 3;
        Takeover t(&fake, dir(), 0, 5000);
        QCOMPARE(t.engage(), Takeover::EngageResult::ShellCloseFailed);
        QVERIFY(fake.pollsAfterFailedClose >= 3);
        QCOMPARE(fake.launches, 1);
        QVERIFY(fake.shell);
        QCOMPARE(fake.sep, std::nullopt);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    // A barra sumiu tarde (na carência) e o processo original ficou: o release o encerra e
    // espera o Winlogon, em vez de lançar um segundo explorer.exe por cima dele.
    void engageShellCloseLateDeathProcessLingers()
    {
        FakeSystem fake(dir());
        fake.closeOk = false;
        fake.shellDiesOnPoll = 3;
        fake.closeLeavesProcess = true;
        fake.respawnAfterMs = 100;
        Takeover t(&fake, dir(), 0, 5000);
        QCOMPARE(t.engage(), Takeover::EngageResult::ShellCloseFailed);
        QCOMPARE(fake.terminated, QList<quint32>{4000u});
        QCOMPARE(fake.launches, 0);
        QVERIFY(fake.shell && fake.responsive);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void closeGraceFromEnv()
    {
        qputenv("TAMASHI2_SYSTEM", "log:"); // gancho de teste só com o sistema falso (I7)
        qputenv("TAMASHI2_CLOSE_GRACE_MS", "50");
        FakeSystem fake(dir());
        fake.closeOk = false;
        Takeover t(&fake, dir());
        QElapsedTimer timer;
        timer.start();
        QCOMPARE(t.engage(), Takeover::EngageResult::ShellCloseFailed);
        QVERIFY(timer.elapsed() < 5000);
        QCOMPARE(fake.launches, 0);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void engageBusyWhenRestoreLockHeld()
    {
        qputenv("TAMASHI2_SYSTEM", "log:"); // gancho de teste só com o sistema falso (I7)
        qputenv("TAMASHI2_RESTORE_LOCK_MS", "200");
        FakeSystem fake(dir());
        {
            LockHolder hold; // outro restorer no meio do trabalho
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Busy);
            QVERIFY(!t.engaged());
            QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Busy);
        }
        QVERIFY(fake.calls.isEmpty());
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
        Takeover t2(&fake, dir());
        QCOMPARE(t2.engage(), Takeover::EngageResult::Engaged); // mutex livre de novo
    }

    void restoreStaleKeepsNewerState()
    {
        // Um estado novo gravado enquanto o antigo era desfeito sobrevive ao undo.
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        TakeoverState newer;
        newer.pid = 9999;
        newer.startedUtc = QDateTime(QDate(2030, 1, 1), QTime(0, 0), QTimeZone::UTC);
        newer.explorerWasRunning = true;
        const QString d = dir();
        bool saved = false;
        fake.onLaunch = [&] { saved = saveTakeoverState(newer, d); };
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QVERIFY(saved);
        const LoadResult r = loadTakeoverState(dir());
        QCOMPARE(r.status, LoadStatus::Ok);
        QCOMPARE(r.state.pid, 9999);
    }

    void releaseKeepsOtherState()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        TakeoverState other = t.state();
        other.pid = 9999;
        QVERIFY(saveTakeoverState(other, dir()));
        t.release();
        QCOMPARE(fake.launches, 1); // o Explorer que este desligou volta
        QCOMPARE(loadTakeoverState(dir()).state.pid, 9999);
    }

    void restoreStaleModesAndLiveOwner()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir(), 4242);
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.alive = {4242};
        // Início: o dono é outro tamashi2 vivo, não mexe.
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup),
            Takeover::RestoreResult::SkippedLiveOwner);
        QCOMPARE(fake.launches, 0);
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
        // O engage de outra instância também não mexe.
        Takeover other(&fake, dir());
        fake.calls.clear();
        QCOMPARE(other.engage(), Takeover::EngageResult::Busy);
        QVERIFY(fake.calls.isEmpty());
        // --restore/watchdog: sempre restaura.
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void restoreStaleStartupDeadOwner()
    {
        FakeSystem fake(dir());
        {
            Takeover t(&fake, dir(), 4242);
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        // pid morto (ou reusado por outro exe): restaura.
        QCOMPARE(Takeover::restoreStale(&fake, dir(), Takeover::RestoreMode::Startup),
            Takeover::RestoreResult::Restored);
        QCOMPARE(fake.launches, 1);
        QVERIFY(!QFile::exists(takeoverStatePath(dir())));
    }

    void restoreStaleResults()
    {
        FakeSystem fake(dir());
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::NothingToDo);
        {
            Takeover t(&fake, dir());
            QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        }
        fake.launchOk = false;
        QCOMPARE(Takeover::restoreStale(&fake, dir()), Takeover::RestoreResult::Incomplete);
        QCOMPARE(loadTakeoverState(dir()).status, LoadStatus::Ok);
    }

    void engageStateWriteFails()
    {
        FakeSystem fake(dir());
        // Um arquivo no lugar da pasta: não dá para gravar o estado.
        const QString blocked = QDir(dir()).filePath(QStringLiteral("blocked"));
        QFile f(blocked);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        Takeover t(&fake, blocked);
        QCOMPARE(t.engage(), Takeover::EngageResult::StateWriteFailed);
        QVERIFY(fake.calls.isEmpty());
        QVERIFY(!t.engaged());
    }

    void suppressTickKillsOnlyBackgroundApps()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        t.suppressTick(); // sem takeover: nada
        QVERIFY(fake.calls.isEmpty());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.calls.clear();
        t.suppressTick();
        t.suppressTick();
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("killProcesses ") + bgList(), QStringLiteral("killProcesses ") + bgList()}));
        QCOMPARE(fake.count(QStringLiteral("closeExplorerShell")), 0);
    }

    void engageTwice()
    {
        FakeSystem fake(dir());
        Takeover t(&fake, dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        fake.calls.clear();
        QCOMPARE(t.engage(), Takeover::EngageResult::AlreadyEngaged);
        QVERIFY(fake.calls.isEmpty());
    }

    void backgroundAppsList()
    {
        QCOMPARE(Takeover::backgroundApps(),
            (QStringList{"Widgets.exe", "WidgetService.exe", "Copilot.exe", "SearchHost.exe", "SearchApp.exe",
                "GameBar.exe", "GameBarFTServer.exe", "GameBarPresenceWriter.exe", "PhoneExperienceHost.exe",
                "YourPhone.exe"}));
        QVERIFY(!Takeover::backgroundApps().contains(QStringLiteral("explorer.exe"), Qt::CaseInsensitive));
    }

    void denyList()
    {
        for (const char *n : {"explorer.exe", "tamashi2.exe", "tamashi2-watchdog.exe", "tamashi.exe", "winlogon.exe", "csrss.exe",
                 "services.exe", "lsass.exe", "svchost.exe", "dwm.exe", "SearchIndexer.exe",
                 "SearchProtocolHost.exe"}) {
            QVERIFY2(sys::deniedExes().contains(QString::fromLatin1(n), Qt::CaseInsensitive), n);
            QVERIFY2(sys::isDenied(QString::fromLatin1(n)), n);
        }
        QVERIFY(sys::isDenied(QStringLiteral("EXPLORER.EXE")));
        QVERIFY(sys::isDenied(QStringLiteral("C:\\Windows\\explorer.exe")));
        QVERIFY(sys::isDenied(QStringLiteral("  Explorer.exe ")));
        QVERIFY(sys::isDenied(QString())); // nome vazio nunca casa nada
        for (const QString &n : Takeover::backgroundApps())
            QVERIFY2(!sys::isDenied(n), qPrintable(n));
    }

    void allowedPaths()
    {
        const QStringList roots{QStringLiteral("C:\\Windows\\SystemApps"), QStringLiteral("C:\\Windows\\System32"),
            QStringLiteral("C:\\Program Files\\WindowsApps\\"), QStringLiteral("C:/Program Files (x86)/WindowsApps"),
            QStringLiteral("C:\\Users\\x\\AppData\\Local\\Microsoft\\WindowsApps")};
        for (const char *ok : {
                 "C:\\Windows\\SystemApps\\MicrosoftWindows.Client.CBS_cw5n1h2txyewy\\SearchHost.exe",
                 "c:\\windows\\system32\\GameBarPresenceWriter.exe",
                 "C:\\PROGRAM FILES\\WINDOWSAPPS\\Microsoft.Copilot_1.0_x64__8wekyb3d8bbwe\\Copilot.exe",
                 "C:/Program Files/WindowsApps/MicrosoftWindows.Client.WebExperience_1_x64__cw5n1h2txyewy/Widgets.exe",
                 "C:\\Program Files (x86)\\WindowsApps\\a\\GameBar.exe",
                 "C:\\Users\\x\\AppData\\Local\\Microsoft\\WindowsApps\\Copilot.exe"})
            QVERIFY2(sys::isAllowedPath(QString::fromLatin1(ok), roots), ok);
        for (const char *bad : {
                 "C:\\Users\\x\\tools\\copilot.exe",
                 "D:\\dev\\GameBar.exe",
                 "D:\\stuff\\WindowsApps\\Copilot.exe",             // WindowsApps no meio
                 "C:\\Users\\x\\Program Files\\WindowsApps\\Copilot.exe",
                 "C:\\Windows\\System32Evil\\Copilot.exe",          // prefixo sem separador
                 "C:\\Windows\\System32\\..\\..\\Users\\x\\Copilot.exe", // ".." resolvido
                 "C:\\Windows\\System32",                             // a própria pasta
                 "Copilot.exe", "System32\\Copilot.exe", ""})
            QVERIFY2(!sys::isAllowedPath(QString::fromLatin1(bad), roots), bad);
        QVERIFY(!sys::isAllowedPath(QStringLiteral("C:\\Windows\\System32\\x.exe"), QStringList()));

        // Raízes padrão vêm do ambiente: WINDIR\System32 está lá (variação de caixa).
        const QString sys32 = qEnvironmentVariable("WINDIR") + QStringLiteral("\\SYSTEM32\\GameBar.exe");
        QVERIFY(sys::isAllowedPath(sys32));
        QVERIFY(!sys::isAllowedPath(QStringLiteral("C:\\Users\\x\\tools\\copilot.exe")));
        QVERIFY(sys::allowedRoots().size() >= 3);
    }

    void logSystemRecordsAndShares()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("sys.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        auto a = ISystem::create();
        auto b = ISystem::create(); // "outro processo": mesmo arquivo
        QVERIFY(!a->isElevated());
        QVERIFY(a->explorerShellRunning());
        QVERIFY(a->processRunning(QStringLiteral("explorer.exe")));
        QVERIFY(!a->otherTamashi2Running());
        QVERIFY(!a->processAlive(4242));
        QCOMPARE(a->readSeparateProcess(), std::nullopt);
        QVERIFY(a->closeExplorerShell());
        QVERIFY(!b->explorerShellRunning());
        QVERIFY(!b->processRunning(QStringLiteral("EXPLORER.EXE")));
        QVERIFY(b->launchExplorerShell());
        QVERIFY(a->explorerShellRunning());
        a->writeSeparateProcess(1u);
        QCOMPARE(b->readSeparateProcess(), std::optional<quint32>(1u));
        b->writeSeparateProcess(std::nullopt);
        QCOMPARE(a->readSeparateProcess(), std::nullopt);
        QCOMPARE(a->killProcesses({QStringLiteral("Widgets.exe"), QStringLiteral("Copilot.exe")}), 0);
        const QList<MonitorWorkArea> m = b->monitors();
        QCOMPARE(m.size(), 1);
        QCOMPARE(m[0].device, QStringLiteral("\\\\.\\DISPLAY1"));
        QCOMPARE(m[0].monitor, QRect(0, 0, 3440, 1440));
        QCOMPARE(m[0].work, QRect(0, 0, 3440, 1400));
        QVERIFY(a->setWorkArea(QRect(0, 0, 3440, 1440), QRect(0, 48, 3440, 1392)));
        QCOMPARE(b->monitors()[0].work, QRect(0, 48, 3440, 1392));

        QCOMPARE(readLines(log),
            (QStringList{
                "isElevated = 0",
                "explorerShellRunning = 1",
                "processRunning explorer.exe = 1",
                "otherTamashi2Running = 0",
                "processAlive 4242 = 0",
                "readSeparateProcess = -",
                "closeExplorerShell = 1",
                "explorerShellRunning = 0",
                "processRunning EXPLORER.EXE = 0",
                "launchExplorerShell = 1",
                "explorerShellRunning = 1",
                "writeSeparateProcess 1",
                "readSeparateProcess = 1",
                "writeSeparateProcess -",
                "readSeparateProcess = -",
                "killProcesses Widgets.exe,Copilot.exe = 0",
                "monitors = \\\\.\\DISPLAY1 0,0,3440,1440 0,0,3440,1400",
                "setWorkArea 0,0,3440,1440 -> 0,48,3440,1392 = 1",
                "monitors = \\\\.\\DISPLAY1 0,0,3440,1440 0,48,3440,1392",
            }));
    }

    void logSystemEnvOverrides()
    {
        const QString log = QDir(dir()).filePath(QStringLiteral("sys.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        qputenv("TAMASHI2_FAKE_EXPLORER", "0");
        qputenv("TAMASHI2_FAKE_ELEVATED", "1");
        qputenv("TAMASHI2_FAKE_SEPARATEPROCESS", "0");
        qputenv("TAMASHI2_FAKE_OTHER_TAMASHI2", "1");
        qputenv("TAMASHI2_FAKE_RUNNING", "Widgets.exe,Copilot.exe");
        qputenv("TAMASHI2_FAKE_MONITORS", "0,0,1920,1080/0,0,1920,1040;1920,0,2560,1440/1920,0,2560,1400");
        auto s = ISystem::create();
        QVERIFY(!s->explorerShellRunning());
        QVERIFY(s->isElevated());
        QCOMPARE(s->readSeparateProcess(), std::optional<quint32>(0u));
        QVERIFY(s->otherTamashi2Running());
        qputenv("TAMASHI2_FAKE_ALIVE_PIDS", "7, 4242");
        QVERIFY(s->processAlive(4242));
        QVERIFY(!s->processAlive(8));
        QVERIFY(s->processRunning(QStringLiteral("widgets.exe")));
        QCOMPARE(s->killProcesses({QStringLiteral("Widgets.exe"), QStringLiteral("GameBar.exe")}), 1);
        const QList<MonitorWorkArea> m = s->monitors();
        QCOMPARE(m.size(), 2);
        QCOMPARE(m[1].device, QStringLiteral("\\\\.\\DISPLAY2"));
        QCOMPARE(m[1].monitor, QRect(1920, 0, 2560, 1440));
        QCOMPARE(m[1].work, QRect(1920, 0, 2560, 1400));

        qputenv("TAMASHI2_FAKE_CLOSE_FAILS", "1");
        qputenv("TAMASHI2_FAKE_LAUNCH_FAILS", "1");
        QVERIFY(!s->launchExplorerShell());
        QVERIFY(!s->explorerShellRunning());
    }

    void logSystemDrivesTakeover()
    {
        // Ponta a ponta com a versão que só anota (o que as Tasks 6/7 vão usar).
        const QString log = QDir(dir()).filePath(QStringLiteral("sys.log"));
        qputenv("TAMASHI2_SYSTEM", ("log:" + log).toUtf8());
        auto s = ISystem::create();
        Takeover t(s.get(), dir());
        QCOMPARE(t.engage(), Takeover::EngageResult::Engaged);
        t.release();
        QStringList mut;
        for (const QString &l : readLines(log))
            if (l.startsWith("write") || l.startsWith("kill") || l.startsWith("close") || l.startsWith("launch")
                || l.startsWith("setWorkArea"))
                mut << l;
        QCOMPARE(mut, (QStringList{"writeSeparateProcess 1", "killProcesses " + bgList() + " = 0",
                          "closeExplorerShell = 1", "writeSeparateProcess -", "launchExplorerShell = 1"}));
    }

    void unknownSystemValueIsNeverReal()
    {
        // Só leitura: a versão real diria "não elevado" (o teste não roda elevado).
        qputenv("TAMASHI2_SYSTEM", "bogus");
        qputenv("TAMASHI2_FAKE_ELEVATED", "1");
        QVERIFY(ISystem::create()->isElevated());
    }

    // A área de trabalho do takeover/restaurar nunca espera janela nenhuma: o
    // SPI_SETWORKAREA vai sem SPIF_SENDCHANGE (que manda WM_SETTINGCHANGE com
    // SendMessage e trava em qualquer janela de topo travada) e o aviso sai depois,
    // assíncrono (SendNotifyMessage). Funções falsas: nada real é escrito.
    void workAreaWriteNeverWaitsForWindows()
    {
        QList<QString> calls;
        unsigned flags = 99;
        sys::WorkAreaCalls fake;
        fake.set = [&](const QRect &work, unsigned f) {
            calls << QStringLiteral("set %1,%2,%3,%4").arg(work.x()).arg(work.y()).arg(work.width()).arg(work.height());
            flags = f;
            return true;
        };
        fake.notifyAll = [&] {
            calls << QStringLiteral("notify");
            return true;
        };
        QVERIFY(sys::writeWorkAreaNoWait(QRect(0, 0, 3440, 1400), fake));
        QCOMPARE(calls, (QList<QString>{QStringLiteral("set 0,0,3440,1400"), QStringLiteral("notify")}));
        QCOMPARE(flags, 0u); // sem SPIF_SENDCHANGE (nem SPIF_UPDATEINIFILE)

        // Falhou: não avisa ninguém.
        calls.clear();
        fake.set = [&](const QRect &, unsigned) {
            calls << QStringLiteral("set");
            return false;
        };
        QVERIFY(!sys::writeWorkAreaNoWait(QRect(0, 0, 3440, 1400), fake));
        QCOMPARE(calls, QList<QString>{QStringLiteral("set")});

        // O aviso que falha não desfaz a escrita.
        fake.set = [](const QRect &, unsigned) { return true; };
        fake.notifyAll = [] { return false; };
        QVERIFY(sys::writeWorkAreaNoWait(QRect(0, 0, 3440, 1400), fake));

        // As reais existem (não são chamadas aqui).
        const sys::WorkAreaCalls real = sys::realWorkAreaCalls();
        QVERIFY(real.set && real.notifyAll);
    }

    void realSystemReadOnly()
    {
        // Só leituras da versão real: nada é mudado.
        auto s = sys::createWinSystem();
        QVERIFY(!s->monitors().isEmpty());
        for (const MonitorWorkArea &m : s->monitors()) {
            QVERIFY(!m.device.isEmpty());
            QVERIFY(m.monitor.contains(m.work));
        }
        s->otherTamashi2Running(); // só não pode cair
        s->explorerShellRunning();
        s->explorerStartingNow(); // só enumera processos
        s->isElevated();
        QVERIFY(!s->processRunning(QStringLiteral("nao-existe-tamashi2-xyz.exe")));
        QVERIFY(!s->processAlive(GetCurrentProcessId())); // este é o tst_takeover.exe, não um tamashi2
        QVERIFY(!s->processAlive(0));
    }
};

QTEST_GUILESS_MAIN(tst_takeover)
#include "tst_takeover.moc"
