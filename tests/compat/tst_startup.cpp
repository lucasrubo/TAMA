// Partida e saída do tamashi2.exe (src/main.cpp, src/v2/startup.*, src/v2/wallpaper.*).
// O exe só roda com o sistema falso (TAMASHI2_SYSTEM=log:<arq>), pasta de estado,
// escopo de configuração e batimento próprios e --no-ui: nada do Windows real (v1,
// Explorer, registro, área de trabalho) é tocado.
#include "v2/startup.h"
#include "v2/system.h"
#include "v2/takeover.h"
#include "v2/takeoverstate.h"
#include "v2/wallpaper.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <windows.h>

namespace {

QByteArray readAll(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return f.readAll();
}

void writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(data);
}

} // namespace

class tst_startup : public QObject
{
    Q_OBJECT

    QTemporaryDir m_tmp;
    QString m_state, m_log;
    int m_seq = 0;

    QString pathTxt() const { return m_state + QStringLiteral("/state/caelestia/wallpaper/path.txt"); }

    QProcessEnvironment env() const
    {
        QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
        for (const QString &k : e.keys())
            if (k.startsWith(QLatin1String("TAMASHI2_")))
                e.remove(k);
        const QString tag = QStringLiteral("%1-%2").arg(QCoreApplication::applicationPid()).arg(m_seq);
        e.insert(QStringLiteral("TAMASHI2_SYSTEM"), QStringLiteral("log:") + m_log);
        e.insert(QStringLiteral("TAMASHI2_STATE_DIR"), m_state);
        e.insert(QStringLiteral("TAMASHI2_SETTINGS_SCOPE"), QStringLiteral("TestStartup-") + tag);
        e.insert(QStringLiteral("TAMASHI2_HEARTBEAT_NAME"), QStringLiteral("Local\\Tamashi2HeartbeatStartup-") + tag);
        e.insert(QStringLiteral("TAMASHI2_RESTORE_LOCK_MS"), QStringLiteral("5000"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_RETRY_MS"), QStringLiteral("0,50,50"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SECOND_LOOK_MS"), QStringLiteral("50"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SHUTDOWN_WAIT_MS"), QStringLiteral("300"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_WAIT_MS"), QStringLiteral("2000"));
        // Esperas do restore (Winlogon depois do original; um explorer.exe subindo) curtas.
        e.insert(QStringLiteral("TAMASHI2_WINLOGON_WAIT_MS"), QStringLiteral("1000"));
        e.insert(QStringLiteral("TAMASHI2_STARTING_WAIT_MS"), QStringLiteral("1000"));
        e.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        return e;
    }

    QString appLog() const { return QString::fromUtf8(readAll(QDir(m_state).filePath(QStringLiteral("tamashi2.log")))); }

    // Pid do watchdog que o app anotou ("watchdog lançado, pid N"; o n-ésimo).
    quint32 watchdogPid(int nth = 1) const
    {
        const QString log = appLog();
        const QString key = QStringLiteral("watchdog lançado, pid ");
        int from = 0;
        quint32 pid = 0;
        for (int i = 0; i < nth; ++i) {
            const int at = int(log.indexOf(key, from));
            if (at < 0)
                return 0;
            from = at + 1;
            const int start = at + int(key.size());
            int end = start;
            while (end < log.size() && log[end].isDigit())
                ++end;
            pid = log.mid(start, end - start).toUInt();
        }
        return pid;
    }

    // Mata o watchdog DESTE teste (sistema falso), conferindo antes que é a imagem dele.
    static bool killTestWatchdog(quint32 pid)
    {
        const HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h)
            return false;
        wchar_t buf[MAX_PATH * 2];
        DWORD len = DWORD(std::size(buf));
        const bool ok = QueryFullProcessImageNameW(h, 0, buf, &len)
            && QFileInfo(QString::fromWCharArray(buf, int(len))).fileName() == QLatin1String("tamashi2-watchdog.exe")
            && TerminateProcess(h, 9) && WaitForSingleObject(h, 5000) == WAIT_OBJECT_0;
        CloseHandle(h);
        return ok;
    }

    // Roda o tamashi2.exe e devolve o código de saída (negativo = não terminou).
    int run(const QStringList &args, const QProcessEnvironment &e, int timeoutMs = 60000)
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        if (!QFileInfo::exists(exe)) {
            qWarning() << "TAMASHI2_EXE inválido:" << exe;
            return -12345;
        }
        QProcess p;
        p.setProcessEnvironment(e);
        p.start(exe, args);
        if (!p.waitForStarted(10000) || !p.waitForFinished(timeoutMs)) {
            p.kill();
            p.waitForFinished();
            return -12346;
        }
        return p.exitCode();
    }

    // O watchdog que o exe lança anota "watchdog done" ao terminar.
    bool waitWatchdogDone(int runs = 1, int timeoutMs = 20000) const
    {
        QElapsedTimer t;
        t.start();
        const QString path = QDir(m_state).filePath(QStringLiteral("watchdog.log"));
        while (t.elapsed() < timeoutMs) {
            if (readAll(path).count("watchdog done") >= runs)
                return true;
            QThread::msleep(100);
        }
        return false;
    }

    QStringList mutations() const
    {
        QStringList out;
        for (const QByteArray &line : readAll(m_log).split('\n'))
            for (const char *m : {"closeExplorerShell", "launchExplorerShell", "killProcesses", "writeSeparateProcess", "setWorkArea"})
                if (line.startsWith(m))
                    out << QString::fromUtf8(line);
        return out;
    }

    // Índice da primeira linha (a partir de `from`) que começa com `prefix`; -1 se não há.
    static int indexOf(const QList<QByteArray> &lines, const QByteArray &prefix, int from = 0)
    {
        for (int i = qMax(0, from); i < lines.size(); ++i)
            if (lines[i].startsWith(prefix))
                return i;
        return -1;
    }

    static int indexContaining(const QList<QByteArray> &lines, const QByteArray &text, int from = 0)
    {
        for (int i = qMax(0, from); i < lines.size(); ++i)
            if (lines[i].contains(text))
                return i;
        return -1;
    }

private slots:
    void init()
    {
        QVERIFY(m_tmp.isValid());
        ++m_seq;
        m_state = m_tmp.filePath(QStringLiteral("state%1").arg(m_seq));
        QDir().mkpath(m_state);
        m_log = m_tmp.filePath(QStringLiteral("sys%1.log").arg(m_seq));
    }

    // --- seedWallpaper (puro) ---

    void seedWritesWindowsWallpaper()
    {
        const QString jpg = m_tmp.filePath(QStringLiteral("wall%1.jpg").arg(m_seq));
        writeFile(jpg, "jpg");
        v2::seedWallpaper(m_state, [&] { return jpg; });
        QCOMPARE(QString::fromUtf8(readAll(pathTxt())), jpg);
    }

    void seedKeepsExisting()
    {
        const QString jpg = m_tmp.filePath(QStringLiteral("wall%1.jpg").arg(m_seq));
        writeFile(jpg, "jpg");
        writeFile(pathTxt(), "C:/meu/wallpaper.png");
        v2::seedWallpaper(m_state, [&] { return jpg; });
        QCOMPARE(readAll(pathTxt()), QByteArrayLiteral("C:/meu/wallpaper.png"));
    }

    void seedSkipsEmptyOrMissing()
    {
        v2::seedWallpaper(m_state, [] { return QString(); });
        QVERIFY(!QFileInfo::exists(pathTxt()));
        v2::seedWallpaper(m_state, [&] { return m_tmp.filePath(QStringLiteral("nao-existe.jpg")); });
        QVERIFY(!QFileInfo::exists(pathTxt()));
    }

    void seedWritesUncWithoutCheck()
    {
        // Servidor inexistente: conferir travaria até o timeout do SMB; grava sem conferir.
        const QString unc = QStringLiteral("\\\\tamashi-no-such-host\\share\\wall.jpg");
        QElapsedTimer t;
        t.start();
        v2::seedWallpaper(m_state, [&] { return unc; });
        QVERIFY2(t.elapsed() < 2000, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(readAll(pathTxt()), QByteArrayLiteral("//tamashi-no-such-host/share/wall.jpg"));
    }

    void sessionActionMapping()
    {
        using v2::startup::SessionAction;
        QCOMPARE(v2::startup::sessionAction(WM_QUERYENDSESSION, 0), SessionAction::AllowEnd);
        QCOMPARE(v2::startup::sessionAction(WM_ENDSESSION, TRUE), SessionAction::EndSession);
        QCOMPARE(v2::startup::sessionAction(WM_ENDSESSION, FALSE), SessionAction::None);
        QCOMPARE(v2::startup::sessionAction(WM_PAINT, TRUE), SessionAction::None);
        // I8: Restart Manager fechando apps (instalador) não é logoff.
        QCOMPARE(v2::startup::sessionAction(WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP), SessionAction::None);
        QCOMPARE(v2::startup::sessionAction(WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF), SessionAction::EndSession);
        QCOMPARE(v2::startup::sessionAction(WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP | ENDSESSION_CRITICAL),
                 SessionAction::None);
    }

    void remotePathDetection()
    {
        int calls = 0;
        const auto remote = [&](const QString &root) -> unsigned {
            ++calls;
            return root == QLatin1String("Z:\\") ? DRIVE_REMOTE : DRIVE_FIXED;
        };
        QVERIFY(v2::isRemotePath(QStringLiteral("Z:\\walls\\a.jpg"), remote));
        QVERIFY(!v2::isRemotePath(QStringLiteral("C:\\walls\\a.jpg"), remote));
        QCOMPARE(calls, 2);
        QVERIFY(v2::isRemotePath(QStringLiteral("\\\\host\\share\\a.jpg"), remote));
        QVERIFY(v2::isRemotePath(QStringLiteral("//host/share/a.jpg"), remote));
        QVERIFY(!v2::isRemotePath(QStringLiteral("relative.jpg"), remote));
        QCOMPARE(calls, 2); // UNC e relativo não perguntam o tipo da unidade
    }

    void sessionEndingFlag()
    {
        v2::startup::resetSessionEnding();
        QVERIFY(!v2::startup::sessionEnding());
        // I8: a pergunta não marca (outro app pode vetar o logoff depois dela).
        QVERIFY(!v2::startup::noteSessionMessage(WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF));
        QVERIFY(!v2::startup::sessionEnding());
        // Restart Manager: ignorado.
        QVERIFY(!v2::startup::noteSessionMessage(WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP));
        QVERIFY(!v2::startup::sessionEnding());
        QVERIFY(v2::startup::noteSessionMessage(WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF));
        QVERIFY(v2::startup::sessionEnding());
        // ENDSESSION_CLOSEAPP também não desmarca um logoff de verdade.
        QVERIFY(!v2::startup::noteSessionMessage(WM_ENDSESSION, FALSE, ENDSESSION_CLOSEAPP));
        QVERIFY(v2::startup::sessionEnding());
        QVERIFY(v2::startup::noteSessionMessage(WM_ENDSESSION, FALSE)); // cancelado
        QVERIFY(!v2::startup::sessionEnding());
        QVERIFY(!v2::startup::noteSessionMessage(WM_PAINT, 0));
        QVERIFY(!v2::startup::sessionEnding());

        // Filtro nativo: WM_ENDSESSION(TRUE) numa janela do Qt marca, sem consumir.
        v2::startup::SessionEndFilter filter;
        MSG msg{};
        msg.message = WM_ENDSESSION;
        msg.wParam = TRUE;
        qintptr result = 0;
        QVERIFY(!filter.nativeEventFilter(QByteArrayLiteral("windows_generic_MSG"), &msg, &result));
        QVERIFY(v2::startup::sessionEnding());
        v2::startup::resetSessionEnding();

        // Gancho de teste: só com o sistema falso.
        qputenv("TAMASHI2_FAKE_SESSION_ENDING", "1");
        QVERIFY(!v2::startup::sessionEnding());
        qputenv("TAMASHI2_SYSTEM", "log:");
        QVERIFY(v2::startup::sessionEnding());
        qunsetenv("TAMASHI2_SYSTEM");
        qunsetenv("TAMASHI2_FAKE_SESSION_ENDING");
        QVERIFY(!v2::startup::sessionEnding());
    }

    void releaseDecision_data()
    {
        QTest::addColumn<bool>("ending");
        QTest::newRow("sessão acabando") << true;
        QTest::newRow("saída normal") << false;
    }

    void releaseDecision()
    {
        QFETCH(bool, ending);
        const auto sys = v2::sys::createLogSystem(m_log);
        v2::Takeover t(sys.get(), m_state);
        QCOMPARE(t.engage(), v2::Takeover::EngageResult::Engaged);
        v2::startup::releaseTakeover(t, ending);
        const QByteArray log = readAll(m_log);
        QVERIFY2(log.contains("writeSeparateProcess -"), log.constData());
        QCOMPARE(log.count("launchExplorerShell"), ending ? 0 : 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }

    // --- o exe ---

    void startupFlowWithLogSystem()
    {
        const QProcessEnvironment e = env();
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("3000")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");

        // Sistema falso: a leitura do restoreStale(Startup) vem antes de qualquer mudança.
        const QList<QByteArray> sys = readAll(m_log).split('\n');
        const int firstRead = indexOf(sys, "shellTrayResponsive"); // o shell de pé = a barra responde
        const int sep1 = indexOf(sys, "writeSeparateProcess 1");
        const int kill = indexOf(sys, "killProcesses", sep1);
        const int close = indexOf(sys, "closeExplorerShell", kill);
        // Release: SeparateProcess volta ANTES de religar o Explorer (ele lê o valor ao subir).
        const int sepBack = indexOf(sys, "writeSeparateProcess -", close);
        const int launch = indexOf(sys, "launchExplorerShell", close);
        const QByteArray dump = readAll(m_log);
        QVERIFY2(firstRead == 0, dump.constData());
        QVERIFY2(sep1 > firstRead, dump.constData());
        QVERIFY2(kill > sep1, dump.constData());
        QVERIFY2(close > kill, dump.constData());
        QVERIFY2(sepBack > close, dump.constData());
        QVERIFY2(launch > sepBack, dump.constData());
        QCOMPARE(sys.count("launchExplorerShell = 1"), 1);
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));

        // O log do app: restore → watchdog → engage → batimento → saída na ordem.
        const QString appLogPath = QDir(m_state).filePath(QStringLiteral("tamashi2.log"));
        const QList<QByteArray> app = readAll(appLogPath).split('\n');
        const QByteArray appDump = readAll(appLogPath);
        const int restore = indexContaining(app, "startup: restoreStale(Startup)");
        const int v1 = indexContaining(app, "v1 close skipped (log system)");
        const int wd = indexContaining(app, "watchdog lançado");
        const int engaged = indexContaining(app, "engage returned: Engaged");
        const int beat = indexContaining(app, "heartbeat started");
        const int hub = indexContaining(app, "work areas from takeover state");
        const int exitHub = indexContaining(app, "exit: work areas restored");
        const int exitRelease = indexContaining(app, "exit: takeover released");
        QVERIFY2(restore >= 0, appDump.constData());
        QVERIFY2(v1 > restore, appDump.constData());
        QVERIFY2(wd > v1, appDump.constData());
        QVERIFY2(engaged > wd, appDump.constData());
        QVERIFY2(beat > engaged, appDump.constData());
        QVERIFY2(hub > engaged, appDump.constData());
        QVERIFY2(exitHub > beat, appDump.constData());
        QVERIFY2(exitRelease > exitHub, appDump.constData());

        // O watchdog viu o v2 sair e não teve o que fazer (estado já apagado, shell de pé).
        const QByteArray wdLog = readAll(QDir(m_state).filePath(QStringLiteral("watchdog.log")));
        QVERIFY2(wdLog.contains("reason=exited code=0x00000000"), wdLog.constData());
        // I3: o watchdog roda como tamashi2-watchdog.exe, lançado pelo intermediário; I4: pronto.
        QVERIFY2(wdLog.contains("(tamashi2-watchdog.exe) watching pid"), wdLog.constData());
        QVERIFY2(wdLog.contains("spawner"), wdLog.constData());
        QVERIFY2(wdLog.contains("ready signalled"), wdLog.constData());
        QVERIFY2(appDump.contains("watchdog pronto"), appDump.constData());
        // I6: a fase RUNNING é marcada no primeiro tick do loop.
        QVERIFY2(appDump.contains("heartbeat: event loop running"), appDump.constData());
        QVERIFY2(wdLog.contains("heartbeat phase RUNNING"), wdLog.constData());

        // Segunda execução: o log anterior foi girado.
        QCOMPARE(run({QStringLiteral("--no-ui"), QStringLiteral("--quit-after"), QStringLiteral("300")}, e), 0);
        QVERIFY2(waitWatchdogDone(2), "o segundo watchdog não terminou");
        QVERIFY(QFileInfo::exists(QDir(m_state).filePath(QStringLiteral("tamashi2.prev.log"))));
    }

    void startupWithoutFlagTouchesNothing()
    {
        QCOMPARE(run({QStringLiteral("--no-ui"), QStringLiteral("--quit-after"), QStringLiteral("500")}, env()), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        // Só leituras: nenhuma mudança no mundo falso.
        QCOMPARE(mutations(), QStringList());
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QByteArray appLog = readAll(QDir(m_state).filePath(QStringLiteral("tamashi2.log")));
        QVERIFY2(!appLog.contains("engage returned"), appLog.constData());
    }

    void takeoverRefusedWhenElevated()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_ELEVATED"), QStringLiteral("1"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("500")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        QCOMPARE(mutations(), QStringList());
        const QByteArray appLog = readAll(QDir(m_state).filePath(QStringLiteral("tamashi2.log")));
        QVERIFY2(appLog.contains("engage returned: SkippedElevated"), appLog.constData());
    }

    void takeoverNeedsWatchdog()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_WATCHDOG_SPAWN_FAILS"), QStringLiteral("1"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("500")}, e), 0);
        QCOMPARE(mutations(), QStringList());
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QByteArray appLog = readAll(QDir(m_state).filePath(QStringLiteral("tamashi2.log")));
        QVERIFY2(appLog.contains("sem watchdog; seguindo sem --takeover"), appLog.constData());
        QVERIFY2(!appLog.contains("engage returned"), appLog.constData());
        QVERIFY(!QFileInfo::exists(QDir(m_state).filePath(QStringLiteral("watchdog.log"))));
    }

    void endSessionReleasesWithoutExplorer()
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY(QFileInfo::exists(exe));
        QProcess p;
        p.setProcessEnvironment(env());
        p.start(exe, {QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("8000")});
        QVERIFY(p.waitForStarted(10000));
        const QString appLogPath = QDir(m_state).filePath(QStringLiteral("tamashi2.log"));
        QTRY_VERIFY_WITH_TIMEOUT(readAll(appLogPath).contains("work areas from takeover state"), 6000);
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state)));

        // A janela de fim de sessão deste processo.
        struct Find { DWORD pid; HWND hwnd; } find{DWORD(p.processId()), nullptr};
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto *f = reinterpret_cast<Find *>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            wchar_t cls[64] = {};
            GetClassNameW(h, cls, 64);
            if (pid == f->pid && wcscmp(cls, L"Tamashi2Session") == 0) {
                f->hwnd = h;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        QVERIFY(find.hwnd);

        DWORD_PTR result = 0;
        QVERIFY(SendMessageTimeoutW(find.hwnd, WM_QUERYENDSESSION, 0, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 5000, &result));
        QCOMPARE(result, DWORD_PTR(TRUE));
        // Cancelado: nada muda.
        QVERIFY(SendMessageTimeoutW(find.hwnd, WM_ENDSESSION, FALSE, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 5000, &result));
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state)));
        // Confirmado: síncrono, restaura sem religar o Explorer.
        QVERIFY(SendMessageTimeoutW(find.hwnd, WM_ENDSESSION, TRUE, ENDSESSION_LOGOFF, SMTO_ABORTIFHUNG, 10000, &result));
        const QList<QByteArray> sys = readAll(m_log).split('\n');
        const QByteArray dump = readAll(m_log);
        const int close = indexOf(sys, "closeExplorerShell");
        QVERIFY2(close >= 0, dump.constData());
        QVERIFY2(indexOf(sys, "writeSeparateProcess -", close) > close, dump.constData());
        QVERIFY2(indexOf(sys, "launchExplorerShell") < 0, dump.constData());
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY2(readAll(appLogPath).contains("logoff: takeover released"), readAll(appLogPath).constData());

        // O processo segue até o --quit-after (no logoff real o Windows o encerra).
        QVERIFY(p.waitForFinished(30000));
        QCOMPARE(p.exitCode(), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
    }

    // O Qt pode encerrar o loop por um WM_ENDSESSION numa janela dele: a saída normal,
    // com a sessão acabando, não religa o Explorer (nem o watchdog).
    void exitDuringSessionEndDoesNotLaunchExplorer()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_SESSION_ENDING"), QStringLiteral("1"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("1000")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        const QByteArray sysLog = readAll(m_log);
        QVERIFY2(sysLog.contains("closeExplorerShell = 1"), sysLog.constData());
        QVERIFY2(sysLog.contains("writeSeparateProcess -"), sysLog.constData());
        QVERIFY2(!sysLog.contains("launchExplorerShell"), sysLog.constData());
        QVERIFY2(!sysLog.contains("setWorkArea 0,0,3440,1440 -> 0,0,3440,1400"), sysLog.constData());
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        const QByteArray appLog = readAll(QDir(m_state).filePath(QStringLiteral("tamashi2.log")));
        QVERIFY2(appLog.contains("session ending, takeover released for logoff"), appLog.constData());
        const QByteArray wdLog = readAll(QDir(m_state).filePath(QStringLiteral("watchdog.log")));
        QVERIFY2(wdLog.contains("session ending; skipped"), wdLog.constData());
    }

    // I8: WM_ENDSESSION do Restart Manager (ENDSESSION_CLOSEAPP) não é logoff: nada muda.
    void restartManagerCloseIsNotLogoff()
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY(QFileInfo::exists(exe));
        QProcess p;
        p.setProcessEnvironment(env());
        p.start(exe, {QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("5000")});
        QVERIFY(p.waitForStarted(10000));
        const QString appLogPath = QDir(m_state).filePath(QStringLiteral("tamashi2.log"));
        QTRY_VERIFY_WITH_TIMEOUT(readAll(appLogPath).contains("work areas from takeover state"), 8000);
        struct Find { DWORD pid; HWND hwnd; } find{DWORD(p.processId()), nullptr};
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto *f = reinterpret_cast<Find *>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            wchar_t cls[64] = {};
            GetClassNameW(h, cls, 64);
            if (pid == f->pid && wcscmp(cls, L"Tamashi2Session") == 0) {
                f->hwnd = h;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&find));
        QVERIFY(find.hwnd);
        DWORD_PTR result = 0;
        QVERIFY(SendMessageTimeoutW(find.hwnd, WM_ENDSESSION, TRUE, ENDSESSION_CLOSEAPP, SMTO_ABORTIFHUNG, 5000, &result));
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state))); // nada liberado
        QVERIFY(!readAll(appLogPath).contains("logoff: takeover released"));
        QVERIFY(p.waitForFinished(30000));
        QCOMPARE(p.exitCode(), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        // Saída normal: o Explorer volta (não foi tratado como logoff).
        QCOMPARE(readAll(m_log).count("launchExplorerShell = 1"), 1);
        QVERIFY2(appLog().contains("exit: takeover released"), qPrintable(appLog()));
    }

    // I4: o watchdog morre com o takeover ligado: o app o relança uma vez e segue ligado.
    void watchdogKilledIsRespawned()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_CHECK_MS"), QStringLiteral("200"));
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QProcess p;
        p.setProcessEnvironment(e);
        p.start(exe, {QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("6000")});
        QVERIFY(p.waitForStarted(10000));
        QTRY_VERIFY_WITH_TIMEOUT(appLog().contains(QLatin1String("engage returned: Engaged")), 10000);
        const quint32 first = watchdogPid(1);
        QVERIFY(first != 0);
        QVERIFY(killTestWatchdog(first));
        QTRY_VERIFY_WITH_TIMEOUT(appLog().contains(QStringLiteral("watchdog relançado")), 10000);
        const quint32 second = watchdogPid(2);
        QVERIFY(second != 0 && second != first);
        QVERIFY(p.waitForFinished(30000));
        QCOMPARE(p.exitCode(), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog relançado não terminou");
        const QString log = appLog();
        QVERIFY2(log.contains(QLatin1String("WATCHDOG PERDIDO")), qPrintable(log));
        QVERIFY2(!log.contains(QLatin1String("SEM WATCHDOG")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("exit: takeover released")), qPrintable(log));
        QCOMPARE(readAll(m_log).count("launchExplorerShell = 1"), 1); // só a saída normal
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }

    // I4: o relançamento também falha: o app desliga o takeover (Explorer de volta) e segue.
    void watchdogLostAndRespawnFailsReleases()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_CHECK_MS"), QStringLiteral("200"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_WATCHDOG_RESPAWN_FAILS"), QStringLiteral("1"));
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QProcess p;
        p.setProcessEnvironment(e);
        p.start(exe, {QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("6000")});
        QVERIFY(p.waitForStarted(10000));
        QTRY_VERIFY_WITH_TIMEOUT(appLog().contains(QLatin1String("engage returned: Engaged")), 10000);
        const quint32 first = watchdogPid(1);
        QVERIFY(first != 0);
        QVERIFY(killTestWatchdog(first));
        // Desligado no meio da execução: o Explorer volta antes da saída.
        QTRY_VERIFY_WITH_TIMEOUT(appLog().contains(QLatin1String("takeover desligado por falta de watchdog")), 10000);
        QVERIFY(readAll(m_log).contains("launchExplorerShell = 1"));
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        QVERIFY(p.state() == QProcess::Running); // segue sem takeover
        QVERIFY(p.waitForFinished(30000));
        QCOMPARE(p.exitCode(), 0);
        const QString log = appLog();
        QVERIFY2(log.contains(QLatin1String("SEM WATCHDOG")), qPrintable(log));
        QCOMPARE(readAll(m_log).count("launchExplorerShell"), 1); // a saída não religa de novo
    }

    // I5: a tarefa do logon dispara antes do Explorer: o app espera o shell aparecer
    // (sem lançar nenhum) e só então liga o takeover.
    void takeoverWaitsForShellAtLogon()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("0"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_SHELL_APPEARS_POLLS"), QStringLiteral("4"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_WAIT_MS"), QStringLiteral("10000"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("500")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        const QList<QByteArray> sys = readAll(m_log).split('\n');
        const QByteArray dump = readAll(m_log);
        const int close = indexOf(sys, "closeExplorerShell = 1");
        QVERIFY2(close >= 0, dump.constData());
        QVERIFY2(indexOf(sys, "launchExplorerShell") > close, dump.constData()); // nenhum antes do close
        const QString log = appLog();
        QVERIFY2(log.contains(QLatin1String("o shell do Explorer apareceu")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("engage returned: Engaged")), qPrintable(log));
    }

    // I5: sem shell nenhum até o fim da espera e outro tamashi2 vivo (o restore não sobe
    // o Explorer): engage devolve NoShellToTakeOver e o app segue sem hook nem hub.
    void takeoverNoShellToTakeOver()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("0"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_OTHER_TAMASHI2"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_SHELL_WAIT_MS"), QStringLiteral("300"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("500")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        const QString log = appLog();
        QVERIFY2(log.contains(QLatin1String("nenhum shell em 300 ms")), qPrintable(log));
        QVERIFY2(log.contains(QLatin1String("engage returned: NoShellToTakeOver")), qPrintable(log));
        QVERIFY2(!log.contains(QLatin1String("work areas from takeover state")), qPrintable(log));
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        // Nada do takeover foi tocado. O único efeito é do watchdog depois da saída do app:
        // sem estado e sem shell, o restore explícito sobe o Explorer (o mínimo seguro).
        QCOMPARE(mutations(), QStringList{QStringLiteral("launchExplorerShell = 1")});
        const QString wd = QString::fromUtf8(readAll(QDir(m_state).filePath(QStringLiteral("watchdog.log"))));
        QVERIFY2(wd.contains(QLatin1String("reason=exited")), qPrintable(wd));
    }

    // M3: SeparateProcess ilegível: o exe não liga o takeover.
    void takeoverRegistryUnreadable()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_SEPARATEPROCESS"), QStringLiteral("bad"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("500")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        QVERIFY2(appLog().contains(QLatin1String("engage returned: RegistryUnreadable")), qPrintable(appLog()));
        QCOMPARE(mutations(), QStringList());
    }

    void restoreFlag()
    {
        v2::TakeoverState s;
        s.pid = 4242; // morto (TAMASHI2_FAKE_ALIVE_PIDS vazio)
        s.startedUtc = QDateTime::currentDateTimeUtc();
        s.explorerWasRunning = true;
        QVERIFY(v2::saveTakeoverState(s, m_state));
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("0"));
        QCOMPARE(run({QStringLiteral("--restore")}, e), 0);
        QCOMPARE(readAll(m_log).count("launchExplorerShell"), 1);
        const QByteArray restoreLog = readAll(QDir(m_state).filePath(QStringLiteral("restore.log")));
        QVERIFY2(restoreLog.contains("--restore mode=Explicit result=Restored"), restoreLog.constData());
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
        // --restore não sobe o app: nem log nem watchdog.
        QVERIFY(!QFileInfo::exists(QDir(m_state).filePath(QStringLiteral("tamashi2.log"))));
        QVERIFY(!QFileInfo::exists(QDir(m_state).filePath(QStringLiteral("watchdog.log"))));
    }

    // Fase 2b, o caso da rodada real de ponta a ponta: o 0x5B4 tira a barra mas o
    // explorer.exe original fica vivo. O engage conta isso como fechado; a saída encerra o
    // original (pid gravado) e o Winlogon sobe o shell: nenhum explorer.exe lançado.
    void takeoverLingeringOriginalIsTerminatedOnExit()
    {
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS"), QStringLiteral("300"));
        QCOMPARE(run({QStringLiteral("--takeover"), QStringLiteral("--no-ui"), QStringLiteral("--quit-after"),
                      QStringLiteral("1500")}, e), 0);
        QVERIFY2(waitWatchdogDone(), "o watchdog não terminou");
        const QList<QByteArray> sys = readAll(m_log).split('\n');
        const QByteArray dump = readAll(m_log);
        const int close = indexOf(sys, "closeExplorerShell = 1");
        const int sepBack = indexOf(sys, "writeSeparateProcess -", close);
        const int term = indexOf(sys, "terminateShellProcess 4000 = 1", close);
        QVERIFY2(close >= 0, dump.constData());
        QVERIFY2(sepBack > close, dump.constData());
        QVERIFY2(term > sepBack, dump.constData()); // SeparateProcess antes de mexer no shell
        QCOMPARE(dump.count("terminateShellProcess"), 1);
        QVERIFY2(!dump.contains("launchExplorerShell"), dump.constData());
        QVERIFY(!QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }

    void restoreFlagIncomplete()
    {
        v2::TakeoverState s;
        s.pid = 4242;
        s.startedUtc = QDateTime::currentDateTimeUtc();
        s.explorerWasRunning = true;
        QVERIFY(v2::saveTakeoverState(s, m_state));
        QProcessEnvironment e = env();
        e.insert(QStringLiteral("TAMASHI2_FAKE_EXPLORER"), QStringLiteral("0"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_LAUNCH_FAILS"), QStringLiteral("1"));
        QCOMPARE(run({QStringLiteral("--restore")}, e), 1);
        QVERIFY(QFileInfo::exists(v2::takeoverStatePath(m_state)));
    }
};

QTEST_GUILESS_MAIN(tst_startup)
#include "tst_startup.moc"
