// Watchdog do v2 (src/v2/watchdog.*, src/v2/hangdetector.h): restaura o que o
// --takeover desligou quando o v2 sai, cai ou trava. Só com o sistema falso
// (TAMASHI2_SYSTEM=log:<arq>) e TAMASHI2_STATE_DIR temporária; o único processo que
// os testes matam é um dummy que o próprio teste lançou.
#include "v2/hangdetector.h"
#include "v2/takeoverstate.h"
#include "v2/watchdog.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <atomic>
#include <thread>

#include <windows.h>

namespace {

constexpr int kExitHang = int(0xE0000100);

QByteArray readAll(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

// Mapeamento de batimento de teste: [0] carimbo, [1] fase; segura o handle.
struct FakeBeat {
    HANDLE map = nullptr;
    quint64 *value = nullptr;
    quint64 *phase = nullptr;
    explicit FakeBeat(const QString &name, int initialPhase = v2::watchdog::kPhaseRunning)
    {
        map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 2 * sizeof(quint64),
                                 reinterpret_cast<const wchar_t *>(name.utf16()));
        if (map)
            value = static_cast<quint64 *>(MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, 2 * sizeof(quint64)));
        if (value) {
            phase = value + 1;
            *phase = quint64(initialPhase);
        }
    }
    ~FakeBeat()
    {
        if (value)
            UnmapViewOfFile(value);
        if (map)
            CloseHandle(map);
    }
};

} // namespace

class tst_watchdog : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString m_state, m_log, m_name, m_scope;
    int m_seq = 0;

    QProcessEnvironment env() const
    {
        QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
        for (const QString &k : e.keys())
            if (k.startsWith(QLatin1String("TAMASHI2_")))
                e.remove(k);
        e.insert(QStringLiteral("TAMASHI2_SYSTEM"), QStringLiteral("log:") + m_log);
        e.insert(QStringLiteral("TAMASHI2_STATE_DIR"), m_state);
        e.insert(QStringLiteral("TAMASHI2_HEARTBEAT_NAME"), m_name);
        e.insert(QStringLiteral("TAMASHI2_SETTINGS_SCOPE"), m_scope); // mutex de restore e evento próprios
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("0")); // o v2 derrubou o shell
        e.insert(QStringLiteral("TAMASHI2_RESTORE_LOCK_MS"), QStringLiteral("5000"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_RETRY_MS"), QStringLiteral("0,50,50"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SECOND_LOOK_MS"), QStringLiteral("50"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SHUTDOWN_WAIT_MS"), QStringLiteral("300"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_EXIT_WAIT_MS"), QStringLiteral("2000"));
        // Esperas do restore (Winlogon depois do original; um explorer.exe subindo) curtas.
        e.insert(QStringLiteral("TAMASHI2_WINLOGON_WAIT_MS"), QStringLiteral("1000"));
        e.insert(QStringLiteral("TAMASHI2_STARTING_WAIT_MS"), QStringLiteral("1000"));
        return e;
    }

    // O mutex de restore com o escopo do teste (nunca o Local\Tamashi2Restore do v2 real).
    std::wstring restoreMutex() const { return (QStringLiteral("Local\\Tamashi2Restore-") + m_scope).toStdWString(); }

    void writeState(qint64 pid, const QList<quint32> &shellPids = {})
    {
        v2::TakeoverState s;
        s.pid = pid;
        s.startedUtc = QDateTime::currentDateTimeUtc();
        s.explorerWasRunning = true;
        s.shellPids = shellPids;
        QVERIFY(v2::saveTakeoverState(s, m_state));
    }

    int count(const QString &method) const
    {
        int n = 0;
        for (const QByteArray &line : readAll(m_log).split('\n'))
            if (line.startsWith(method.toUtf8() + ' ') || line == method.toUtf8())
                ++n;
        return n;
    }

    // Linhas que mudam o mundo (o resto do log são só leituras).
    QStringList mutations() const
    {
        QStringList out;
        for (const QByteArray &line : readAll(m_log).split('\n'))
            for (const char *m : {"closeExplorerShell", "launchExplorerShell", "killProcesses", "writeSeparateProcess", "setWorkArea"})
                if (line.startsWith(m))
                    out << QString::fromUtf8(line);
        return out;
    }

    // Roda tamashi2.exe --watchdog <pid> e devolve o código de saída.
    int runWatchdog(quint32 pid, const QProcessEnvironment &e, int timeoutMs = 30000)
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        if (!QFileInfo::exists(exe)) {
            qWarning() << "TAMASHI2_EXE inválido:" << exe;
            return -12345;
        }
        QProcess p;
        p.setProcessEnvironment(e);
        p.start(exe, {QStringLiteral("--watchdog"), QString::number(pid)});
        if (!p.waitForStarted(10000) || !p.waitForFinished(timeoutMs)) {
            p.kill();
            p.waitForFinished();
            return -12346;
        }
        return p.exitCode();
    }

    QString watchdogLog() const { return QString::fromUtf8(readAll(QDir(m_state).filePath(QStringLiteral("watchdog.log")))); }

    static PROCESS_INFORMATION spawn(const QString &cmdLine)
    {
        STARTUPINFOW si{};
        si.cb = sizeof si;
        PROCESS_INFORMATION pi{};
        std::wstring cmd = cmdLine.toStdWString();
        CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
        return pi;
    }

    static void reap(PROCESS_INFORMATION &pi)
    {
        if (pi.hProcess) {
            if (WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT)
                TerminateProcess(pi.hProcess, 99); // só o dummy deste teste
            WaitForSingleObject(pi.hProcess, 5000);
            CloseHandle(pi.hProcess);
        }
        if (pi.hThread)
            CloseHandle(pi.hThread);
        pi = {};
    }

    // Cópia do ping.exe (binário assinado da Microsoft) chamada tamashi2.exe, rodando como
    // dummy: o watchdog só derruba um processo cuja imagem seja tamashi2.exe. Não copiar o exe
    // de teste: o Defender o põe em quarentena (heurística genérica).
    QString fakeTamashi2()
    {
        const QString dir = m_tmp.filePath(QStringLiteral("fake%1").arg(++m_seq));
        QDir().mkpath(dir);
        const QString path = QDir(dir).filePath(QStringLiteral("tamashi2.exe"));
        const QString src = QDir(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")))
                                .filePath(QStringLiteral("System32/ping.exe"));
        if (!QFile::copy(src, path))
            return {};
        return path;
    }

private slots:
    void init()
    {
        QVERIFY(m_tmp.isValid());
        ++m_seq;
        m_state = m_tmp.filePath(QStringLiteral("state%1").arg(m_seq));
        QDir().mkpath(m_state);
        m_log = m_tmp.filePath(QStringLiteral("sys%1.log").arg(m_seq));
        m_name = QStringLiteral("Local\\Tamashi2HeartbeatTest-%1-%2").arg(QCoreApplication::applicationPid()).arg(m_seq);
        m_scope = QStringLiteral("TestWatchdog-%1-%2").arg(QCoreApplication::applicationPid()).arg(m_seq);
    }

    // --- HangDetector (pura) ---

    void hangNeverBeforeFirstBeat()
    {
        v2::HangDetector d;
        QVERIFY(!d.isHung(1000000000));
    }

    void hangAfterTimeout()
    {
        v2::HangDetector d;
        d.heartbeat(1000);
        QVERIFY(!d.isHung(30999));
        QVERIFY(d.isHung(31001));
    }

    void hangRecovers()
    {
        v2::HangDetector d;
        d.heartbeat(1000);
        QVERIFY(d.isHung(35000));
        d.heartbeat(40000);
        QVERIFY(!d.isHung(40500));
    }

    // I6: STARTING (engine carregando) usa o timeout de partida; RUNNING, o normal.
    void hangStartupPhaseUsesLongTimeout()
    {
        v2::HangDetector d(30000, 150000);
        d.heartbeat(1000, false); // STARTING
        QVERIFY(!d.running());
        QVERIFY(!d.isHung(31001));  // 30 s não bastam na partida
        QVERIFY(!d.isHung(151000));
        QVERIFY(d.isHung(151001));
    }

    void hangRunningPhaseUsesNormalTimeout()
    {
        v2::HangDetector d(30000, 150000);
        d.heartbeat(1000, false);
        d.heartbeat(5000, true); // o loop rodou
        QVERIFY(d.running());
        QVERIFY(!d.isHung(35000));
        QVERIFY(d.isHung(35001));
        // A fase muda sem carimbo novo: só o timeout muda (o relógio do último carimbo fica).
        v2::HangDetector e(30000, 150000);
        e.heartbeat(1000, false);
        e.setRunning(true);
        QVERIFY(e.isHung(31001));
        QVERIFY(!v2::HangDetector(30000, 150000).isHung(1000000)); // nunca antes do primeiro
    }

    // Fase 2b: a saída (EXITING) tolera 90 s; volta ao normal se a fase mudar.
    void hangExitingPhaseUses90s()
    {
        v2::HangDetector d; // padrões: 30 s / 150 s / 90 s
        d.heartbeat(1000, v2::HangDetector::Phase::Exiting);
        QCOMPARE(d.phase(), v2::HangDetector::Phase::Exiting);
        QVERIFY(!d.running());
        QCOMPARE(d.timeoutMs(), qint64(90000));
        QVERIFY(!d.isHung(31001)); // os 30 s do RUNNING não valem na saída
        QVERIFY(!d.isHung(91000));
        QVERIFY(d.isHung(91001));
        v2::HangDetector e(30000, 150000, 90000);
        e.heartbeat(1000, true);
        e.setPhase(v2::HangDetector::Phase::Exiting); // fase nova sem carimbo novo
        QVERIFY(!e.isHung(31001));
        QVERIFY(e.isHung(91001));
    }

    // --- batimento ---

    // shutdown() grava EXITING (com um carimbo novo) antes do trabalho de saída.
    void heartbeatMarksExiting()
    {
        qputenv("TAMASHI2_HEARTBEAT_NAME", m_name.toUtf8());
        qputenv("TAMASHI2_SYSTEM", "log:");
        QObject owner;
        v2::startHeartbeat(&owner);
        v2::markHeartbeatRunning();
        const quint64 before = v2::readHeartbeat();
        Sleep(20);
        v2::markHeartbeatExiting();
        const v2::Heartbeat hb = v2::readHeartbeatFull();
        QCOMPARE(hb.phase, v2::watchdog::kPhaseExiting);
        QVERIFY(hb.beat > before);
        qunsetenv("TAMASHI2_HEARTBEAT_NAME");
        qunsetenv("TAMASHI2_SYSTEM");
    }

    void heartbeatStopsWhenMainThreadBlocked()
    {
        qputenv("TAMASHI2_HEARTBEAT_NAME", m_name.toUtf8());
        qputenv("TAMASHI2_SYSTEM", "log:"); // o nome de teste só vale com o sistema falso
        QObject owner;
        v2::startHeartbeat(&owner);
        const quint64 first = v2::readHeartbeat();
        QVERIFY(first != 0);
        QCOMPARE(v2::readHeartbeatFull().phase, v2::watchdog::kPhaseStarting);
        v2::markHeartbeatRunning();
        QCOMPARE(v2::readHeartbeatFull().phase, v2::watchdog::kPhaseRunning);
        QTRY_VERIFY_WITH_TIMEOUT(v2::readHeartbeat() != first, 3000); // bate com o loop vivo

        // Thread principal bloqueada: o valor lido de outra thread não anda.
        const quint64 before = v2::readHeartbeat();
        std::atomic<quint64> during{0};
        std::thread reader([&] {
            Sleep(2600);
            during = v2::readHeartbeat();
        });
        Sleep(3000);
        reader.join();
        QCOMPARE(quint64(during), before);

        QTRY_VERIFY_WITH_TIMEOUT(v2::readHeartbeat() != before, 3000); // volta a bater
        qunsetenv("TAMASHI2_HEARTBEAT_NAME");
        qunsetenv("TAMASHI2_SYSTEM");
    }

    // --- watchdog de ponta a ponta (tamashi2.exe --watchdog) ---

    void watchdogRestoresAfterExit()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 3 127.0.0.1 >nul & exit 5\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        const int code = runWatchdog(pi.dwProcessId, env());
        reap(pi);
        QCOMPARE(code, 5);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY(watchdogLog().contains(QLatin1String("exit")));
    }

    void watchdogSkipsWhenSessionEnding()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 5\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_SESSION_ENDING"), QStringLiteral("1"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 5);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 0);
        QCOMPARE(mutations(), QStringList());
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state))); // fica para o próximo início
        QVERIFY2(watchdogLog().contains(QLatin1String("session ending; skipped")), qPrintable(watchdogLog()));
        QVERIFY2(watchdogLog().contains(QLatin1String("waiting up to 300 ms")), qPrintable(watchdogLog()));
        QVERIFY(!watchdogLog().contains(QLatin1String("restore attempt")));
    }

    // I8: SM_SHUTTINGDOWN sumiu durante a espera (desligamento cancelado): restaura.
    void watchdogRestoresWhenSessionEndCancelled()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 5\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_SESSION_ENDING_POLLS"), QStringLiteral("2"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SHUTDOWN_WAIT_MS"), QStringLiteral("10000"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 5);
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("session end cancelled; restoring normally")), qPrintable(log));
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }

    // C1, dentro do undo: o v2 morreu com o shell ORIGINAL ainda saindo; ele cai durante
    // a vigia e o Explorer volta exatamente uma vez (sem segundo olhar).
    void watchdogWaitsForDyingOriginalShell()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_SHELL_DYING_POLLS"), QStringLiteral("3"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        QVERIFY(readAll(m_log).contains("launchExplorerShell = 1"));
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("shell original saiu durante o restore")), qPrintable(log));
        QVERIFY2(!log.contains(QLatin1String("second look")), qPrintable(log));
    }

    // C1, segundo olhar: o shell original resistiu à vigia do primeiro olhar (aqui: vigia
    // zero) e só caiu depois. O segundo olhar vê sem estado e sem shell e o religa.
    void watchdogSecondLookLaunchesWhenShellDiedLate()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_EXIT_WAIT_MS"), QStringLiteral("0"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_SHELL_DYING_POLLS"), QStringLiteral("2"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("first look: restored without launching Explorer")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("second look: launched")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("restore=restored+second-look-launched")), qPrintable(log));
    }

    // Fase 2b, o caso da rodada real: o v2 caiu com o shell fechado (sem barra) e o
    // explorer.exe original ainda vivo. O watchdog o encerra e o Winlogon sobe o shell:
    // nenhum explorer.exe lançado (o segundo shell por cima do original travava).
    void watchdogKillsLingeringOriginalAndWaitsForWinlogon()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 5\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId, {4000u});
        QProcessEnvironment e = env(); // TAMASHI2_FAKE_EXPLORER=0: sem barra
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXTRA_EXPLORERS"), QStringLiteral("4000"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS"), QStringLiteral("300"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 5);
        QCOMPARE(count(QStringLiteral("terminateShellProcess")), 1);
        QVERIFY(readAll(m_log).contains("terminateShellProcess 4000 = 1"));
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 0);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("second look: shell-up")), qPrintable(log));
    }

    // O original vivo não pôde ser encerrado: nenhuma tentativa lança outro explorer.exe e o
    // estado fica (próximo início / --restore tentam de novo).
    void watchdogNeverLaunchesWhileOriginalAlive()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 5\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId, {4000u});
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXTRA_EXPLORERS"), QStringLiteral("4000"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_TERMINATE_FAILS"), QStringLiteral("1"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 5);
        QCOMPARE(count(QStringLiteral("terminateShellProcess")), 3); // uma por tentativa
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 0);
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("restore=incomplete")), qPrintable(log));
    }

    // C1: o shell original continua de pé (saudável): nada é lançado, nem no segundo olhar.
    void watchdogOriginalShellStaysUp()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_EXIT_WAIT_MS"), QStringLiteral("300"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 0);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("second look: shell-up")), qPrintable(log));
        QVERIFY2(log.contains(QStringLiteral("considerado saudável")), qPrintable(log));
    }

    // C1: shell novo (nasceu depois do takeover) = sem vigia.
    void watchdogNewShellNoWait()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_SHELL_NEW"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_EXIT_WAIT_MS"), QStringLiteral("20000"));
        QElapsedTimer t;
        t.start();
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QVERIFY2(t.elapsed() < 15000, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 0);
        QVERIFY2(watchdogLog().contains(QLatin1String("nasceu depois do takeover")), qPrintable(watchdogLog()));
    }

    // I6: na fase STARTING (engine carregando) o timeout curto não derruba o v2.
    void watchdogStartupPhaseDoesNotKill()
    {
        const QString fake = fakeTamashi2();
        QVERIFY(!fake.isEmpty());
        PROCESS_INFORMATION pi = spawn(QStringLiteral("\"%1\" -n 6 127.0.0.1").arg(QDir::toNativeSeparators(fake)));
        QVERIFY(pi.hProcess);
        FakeBeat beat(m_name, v2::watchdog::kPhaseStarting);
        QVERIFY(beat.value);
        *beat.value = 4242; // um batimento na partida e nunca mais
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_HANG_TIMEOUT_MS"), QStringLiteral("1000"));
        e.insert(QStringLiteral("TAMASHI2_HANG_STARTUP_TIMEOUT_MS"), QStringLiteral("60000"));
        const int code = runWatchdog(pi.dwProcessId, e);
        DWORD dummyCode = 99;
        WaitForSingleObject(pi.hProcess, 5000);
        GetExitCodeProcess(pi.hProcess, &dummyCode);
        reap(pi);
        QCOMPARE(code, 0); // saiu sozinho
        QCOMPARE(dummyCode, DWORD(0));
        const QString log = watchdogLog();
        QVERIFY2(!log.contains(QLatin1String("hang:")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("heartbeat phase STARTING")), qPrintable(log));
    }

    // Fase 2b: na fase EXITING (a saída religando o Explorer) o timeout do RUNNING não
    // derruba o v2.
    void watchdogExitingPhaseDoesNotKill()
    {
        const QString fake = fakeTamashi2();
        QVERIFY(!fake.isEmpty());
        PROCESS_INFORMATION pi = spawn(QStringLiteral("\"%1\" -n 6 127.0.0.1").arg(QDir::toNativeSeparators(fake)));
        QVERIFY(pi.hProcess);
        FakeBeat beat(m_name, v2::watchdog::kPhaseExiting);
        QVERIFY(beat.value);
        *beat.value = 4343; // um batimento ao entrar na saída e nunca mais
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_HANG_TIMEOUT_MS"), QStringLiteral("1000"));
        e.insert(QStringLiteral("TAMASHI2_HANG_EXIT_TIMEOUT_MS"), QStringLiteral("60000"));
        const int code = runWatchdog(pi.dwProcessId, e);
        DWORD dummyCode = 99;
        WaitForSingleObject(pi.hProcess, 5000);
        GetExitCodeProcess(pi.hProcess, &dummyCode);
        reap(pi);
        QCOMPARE(code, 0); // saiu sozinho
        QCOMPARE(dummyCode, DWORD(0));
        const QString log = watchdogLog();
        QVERIFY2(!log.contains(QLatin1String("hang:")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("heartbeat phase EXITING")), qPrintable(log));
    }

    // ... e uma saída que passa do timeout da fase EXITING é cortada (anota "exiting").
    void watchdogExitingPhaseHangKills()
    {
        const QString fake = fakeTamashi2();
        QVERIFY(!fake.isEmpty());
        PROCESS_INFORMATION pi = spawn(QStringLiteral("\"%1\" -n 60 127.0.0.1").arg(QDir::toNativeSeparators(fake)));
        QVERIFY(pi.hProcess);
        FakeBeat beat(m_name, v2::watchdog::kPhaseExiting);
        QVERIFY(beat.value);
        *beat.value = 4344;
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_HANG_TIMEOUT_MS"), QStringLiteral("60000"));
        e.insert(QStringLiteral("TAMASHI2_HANG_EXIT_TIMEOUT_MS"), QStringLiteral("2000"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, kExitHang);
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("hang: no heartbeat for more than 2000 ms (exiting)")), qPrintable(log));
    }

    // I4: o watchdog sinaliza a prontidão depois de abrir o processo vigiado.
    void watchdogSignalsReady()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("ping.exe -n 60 127.0.0.1"));
        QVERIFY(pi.hProcess);
        const std::wstring evName =
            (QStringLiteral("Local\\Tamashi2WatchdogReady-%1-%2").arg(m_scope).arg(pi.dwProcessId)).toStdWString();
        const HANDLE ev = CreateEventW(nullptr, TRUE, FALSE, evName.c_str());
        QVERIFY(ev);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        QProcess w;
        w.setProcessEnvironment(e);
        w.start(qEnvironmentVariable("TAMASHI2_EXE"), {QStringLiteral("--watchdog"), QString::number(pi.dwProcessId)});
        QVERIFY(w.waitForStarted(10000));
        const DWORD r = WaitForSingleObject(ev, 10000);
        TerminateProcess(pi.hProcess, 0); // o dummy deste teste
        QVERIFY(w.waitForFinished(30000));
        reap(pi);
        CloseHandle(ev);
        QCOMPARE(r, DWORD(WAIT_OBJECT_0));
        QVERIFY2(watchdogLog().contains(QLatin1String("ready signalled")), qPrintable(watchdogLog()));
    }

    // I3: o intermediário lança o watchdog como tamashi2-watchdog.exe, destacado, e sai
    // devolvendo o pid dele.
    void spawnerStartsWatchdogImage()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("ping.exe -n 60 127.0.0.1"));
        QVERIFY(pi.hProcess);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        QProcess sp;
        sp.setProcessEnvironment(e);
        sp.start(qEnvironmentVariable("TAMASHI2_EXE"), {QStringLiteral("--spawn-watchdog"), QString::number(pi.dwProcessId)});
        QVERIFY(sp.waitForFinished(15000));
        const quint32 wdPid = quint32(sp.exitCode());
        QVERIFY2(wdPid != 0, qPrintable(watchdogLog()));
        const HANDLE wd = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, wdPid);
        QVERIFY(wd);
        wchar_t buf[MAX_PATH * 2];
        DWORD len = DWORD(std::size(buf));
        QVERIFY(QueryFullProcessImageNameW(wd, 0, buf, &len));
        const QString image = QFileInfo(QString::fromWCharArray(buf, int(len))).fileName();
        TerminateProcess(pi.hProcess, 0); // o dummy deste teste: o watchdog sai e "restaura"
        const DWORD done = WaitForSingleObject(wd, 30000);
        CloseHandle(wd);
        reap(pi);
        QCOMPARE(image, QStringLiteral("tamashi2-watchdog.exe"));
        QCOMPARE(done, DWORD(WAIT_OBJECT_0));
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("spawner")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("(tamashi2-watchdog.exe) watching pid")), qPrintable(log));
    }

    // I3: a cópia tamashi2-watchdog.exe nunca sobe o app (só --watchdog).
    void watchdogImageRefusesAppMode()
    {
        const QString exe = QFileInfo(qEnvironmentVariable("TAMASHI2_EXE")).absolutePath()
            + QStringLiteral("/tamashi2-watchdog.exe");
        QVERIFY2(QFileInfo::exists(exe), qPrintable(exe));
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        QProcess p;
        p.setProcessEnvironment(e);
        p.start(exe, {QStringLiteral("--no-ui"), QStringLiteral("--quit-after"), QStringLiteral("100")});
        QVERIFY(p.waitForFinished(15000));
        QCOMPARE(p.exitCode(), 2);
        QVERIFY(!QFileInfo::exists(QDir(m_state).filePath(QStringLiteral("tamashi2.log"))));
    }

    void watchdogRestoresAfterKill()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("ping.exe -n 60 127.0.0.1"));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QProcess w;
        w.setProcessEnvironment(env());
        w.start(exe, {QStringLiteral("--watchdog"), QString::number(pi.dwProcessId)});
        QVERIFY(w.waitForStarted(10000));
        QTRY_VERIFY_WITH_TIMEOUT(watchdogLog().contains(QLatin1String("watching")), 10000);
        TerminateProcess(pi.hProcess, 7); // "queda" do dummy deste teste
        QVERIFY(w.waitForFinished(30000));
        reap(pi);
        QCOMPARE(w.exitCode(), 7);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }

    void watchdogKillsHungApp()
    {
        const QString fake = fakeTamashi2();
        QVERIFY(!fake.isEmpty());
        PROCESS_INFORMATION pi = spawn(QStringLiteral("\"%1\" -n 60 127.0.0.1").arg(QDir::toNativeSeparators(fake)));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        FakeBeat beat(m_name); // fase RUNNING
        QVERIFY(beat.value);
        *beat.value = 12345; // um batimento e nunca mais
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_HANG_TIMEOUT_MS"), QStringLiteral("2000"));
        const int code = runWatchdog(pi.dwProcessId, e);
        const DWORD dummyState = WaitForSingleObject(pi.hProcess, 5000);
        DWORD dummyCode = 0;
        GetExitCodeProcess(pi.hProcess, &dummyCode);
        reap(pi);
        QCOMPARE(code, kExitHang);
        QCOMPARE(dummyState, DWORD(WAIT_OBJECT_0));
        QCOMPARE(dummyCode, DWORD(0xE0000100));
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY2(watchdogLog().contains(QLatin1String("hang")), qPrintable(watchdogLog()));
    }

    void watchdogRefusesToKillWrongProcess()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("ping.exe -n 60 127.0.0.1")); // não é tamashi2.exe
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        FakeBeat beat(m_name);
        QVERIFY(beat.value);
        *beat.value = 777;
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_HANG_TIMEOUT_MS"), QStringLiteral("2000"));
        const int code = runWatchdog(pi.dwProcessId, e);
        const DWORD alive = WaitForSingleObject(pi.hProcess, 0);
        reap(pi);
        QCOMPARE(code, kExitHang);
        QCOMPARE(alive, DWORD(WAIT_TIMEOUT)); // não foi derrubado
        QVERIFY2(watchdogLog().contains(QLatin1String("refused")), qPrintable(watchdogLog()));
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1); // restaura mesmo assim
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }

    void watchdogNoOpOnCleanExit()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1")); // o v2 saiu limpo
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(mutations(), QStringList());
    }

    // O estado é de um takeover mais novo (outro pid): o watchdog do antigo não desfaz.
    void watchdogIgnoresNewerState()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        const qint64 newer = qint64(pi.dwProcessId) + 4; // pid diferente (nunca igual ao do dummy)
        writeState(newer);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_ALIVE_PIDS"), QString::number(newer)); // dono novo vivo
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(mutations(), QStringList());
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY2(watchdogLog().contains(QLatin1String("newer takeover")), qPrintable(watchdogLog()));
    }

    void watchdogCorruptStateStillEnsuresExplorer()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        QFile f(v2::takeoverStatePath(m_state));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ isto não é json");
        f.close();
        const int code = runWatchdog(pi.dwProcessId, env());
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
    }

    // O dono mais novo também morreu: ninguém mais vai restaurar, então o watchdog restaura.
    void watchdogRestoresWhenNewerOwnerDead()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(qint64(pi.dwProcessId) + 4); // TAMASHI2_FAKE_ALIVE_PIDS vazio: morto
        const int code = runWatchdog(pi.dwProcessId, env());
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY2(watchdogLog().contains(QLatin1String("not alive either")), qPrintable(watchdogLog()));
    }

    // Explorer que não subiu na primeira: o watchdog tenta de novo.
    void watchdogRetriesAfterFailedLaunch()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_LAUNCH_FAILS_FIRST"), QStringLiteral("1"));
        const int code = runWatchdog(pi.dwProcessId, e);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 2);
        QVERIFY(readAll(m_log).contains("launchExplorerShell = 0"));
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY2(watchdogLog().contains(QLatin1String("restore attempt 2/3: restored")), qPrintable(watchdogLog()));
    }

    // Mutex de restore preso o tempo todo: no fim sobe o Explorer sem ele (como o release()).
    void watchdogFallbackWithoutMutex()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        writeState(pi.dwProcessId);
        const HANDLE held = CreateMutexW(nullptr, TRUE, restoreMutex().c_str());
        QVERIFY(held);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_RESTORE_LOCK_MS"), QStringLiteral("100"));
        const int code = runWatchdog(pi.dwProcessId, e);
        ReleaseMutex(held);
        CloseHandle(held);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(count(QStringLiteral("launchExplorerShell")), 1);
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("restore attempt 3/3: busy")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("restore=fallback-launched")), qPrintable(log));
    }

    // Dono mais novo vivo: nunca desfeito, nem depois de todas as tentativas sem mutex.
    void watchdogNewerLiveOwnerNeverUndone()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        const qint64 newer = qint64(pi.dwProcessId) + 4;
        writeState(newer);
        const HANDLE held = CreateMutexW(nullptr, TRUE, restoreMutex().c_str());
        QVERIFY(held);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_RESTORE_LOCK_MS"), QStringLiteral("100"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_ALIVE_PIDS"), QString::number(newer));
        const int code = runWatchdog(pi.dwProcessId, e);
        ReleaseMutex(held);
        CloseHandle(held);
        reap(pi);
        QCOMPARE(code, 0);
        QCOMPARE(mutations(), QStringList());
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY2(watchdogLog().contains(QLatin1String("restore=newer-owner")), qPrintable(watchdogLog()));
    }

    // Pid reusado: um processo que nasceu depois do watchdog não é o v2 que o lançou.
    void startedNoLaterThanDetectsRecycledPid()
    {
        PROCESS_INFORMATION a = spawn(QStringLiteral("ping.exe -n 30 127.0.0.1"));
        QVERIFY(a.hProcess);
        Sleep(50);
        PROCESS_INFORMATION b = spawn(QStringLiteral("ping.exe -n 30 127.0.0.1"));
        QVERIFY(b.hProcess);
        const bool older = v2::watchdog::startedNoLaterThan(a.hProcess, b.hProcess);
        const bool newer = v2::watchdog::startedNoLaterThan(b.hProcess, a.hProcess);
        const bool self = v2::watchdog::startedNoLaterThan(a.hProcess, a.hProcess);
        const bool parent = v2::watchdog::startedNoLaterThan(GetCurrentProcess(), a.hProcess);
        reap(a);
        reap(b);
        QVERIFY(older);
        QVERIFY(!newer);
        QVERIFY(self);
        QVERIFY(parent);
    }

    // O caminho do atalho de emergência roda e anota (o atalho em si só à mão, Task 11).
    void watchdogLogsHotkeyRegistration()
    {
        PROCESS_INFORMATION pi = spawn(QStringLiteral("cmd.exe /c \"ping -n 2 127.0.0.1 >nul & exit 0\""));
        QVERIFY(pi.hProcess);
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("1"));
        runWatchdog(pi.dwProcessId, e);
        reap(pi);
        const QString log = watchdogLog();
        QVERIFY2(log.contains(QLatin1String("hotkey registered")) || log.contains(QLatin1String("hotkey unavailable")),
                 qPrintable(log));
        // M4: com o sistema falso o watchdog de teste nunca toma o Ctrl+Alt+Shift+E real.
        QVERIFY2(log.contains(QLatin1String("Ctrl+Alt+Shift+F12 (fake system)")), qPrintable(log));
        QVERIFY2(!log.contains(QLatin1String("Ctrl+Alt+Shift+E")), qPrintable(log));
    }

    void watchdogRejectsBadArgs()
    {
        QCOMPARE(v2::runWatchdog({QStringLiteral("--watchdog")}), 2);
        QCOMPARE(v2::runWatchdog({QStringLiteral("--watchdog"), QStringLiteral("abc")}), 2);
        QCOMPARE(v2::runWatchdog({QStringLiteral("--watchdog"), QString::number(QCoreApplication::applicationPid())}), 2);
    }
};

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    tst_watchdog t;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&t, argc, argv);
}

#include "tst_watchdog.moc"
