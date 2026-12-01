// Log rotativo e marcador de queda (src/v2/crash.*): a execução que caiu não perde o
// log e deixa <estado>/crash/last.txt + last.dmp.
#include "v2/crash.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <windows.h>

class tst_crash : public QObject
{
    Q_OBJECT

    static QByteArray readAll(const QString &path)
    {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly))
            return QByteArrayLiteral("<faltando>");
        return f.readAll();
    }

    static void writeFile(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(data);
    }

    // Abre sem FILE_SHARE_DELETE: nem apagar nem renomear funciona enquanto aberto
    // (como um visualizador de log segurando o arquivo).
    static HANDLE lockFile(const QString &path)
    {
        return CreateFileW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(path).utf16()),
                           GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    }

    // Todo o conteúdo dos arquivos da pasta (para "o texto sobreviveu em algum arquivo").
    static QByteArray allContents(const QDir &dir)
    {
        QByteArray all;
        for (const QString &name : dir.entryList(QDir::Files))
            all += readAll(dir.filePath(name)) + '\n';
        return all;
    }

    static QProcessEnvironment childEnv(const QString &stateDir)
    {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.remove(QStringLiteral("TAMASHI2_STATE_DIR"));
        if (!stateDir.isEmpty())
            env.insert(QStringLiteral("TAMASHI2_STATE_DIR"), stateDir);
        env.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));
        return env;
    }

private slots:
    void rotateKeepsThree()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QDir dir(tmp.path());
        const QString log = dir.filePath(QStringLiteral("tamashi2.log"));
        // Cada execução: gira o log (como o main antes de abrir) e escreve o seu texto.
        for (int run = 1; run <= 5; ++run) {
            QVERIFY(v2::crash::rotateLog(log));
            writeFile(log, "run " + QByteArray::number(run));
        }
        QCOMPARE(readAll(log), QByteArrayLiteral("run 5"));
        QCOMPARE(readAll(dir.filePath(QStringLiteral("tamashi2.prev.log"))), QByteArrayLiteral("run 4"));
        QCOMPARE(readAll(dir.filePath(QStringLiteral("tamashi2.prev2.log"))), QByteArrayLiteral("run 3"));
        QCOMPARE(readAll(dir.filePath(QStringLiteral("tamashi2.prev3.log"))), QByteArrayLiteral("run 2"));
        QCOMPARE(dir.entryList(QDir::Files).size(), 4); // run 1 foi apagado

        // Mais uma rotação sem escrever: o atual some (o main recria) e o run 2 sai.
        QVERIFY(v2::crash::rotateLog(log));
        QVERIFY(!QFileInfo::exists(log));
        QCOMPARE(readAll(dir.filePath(QStringLiteral("tamashi2.prev.log"))), QByteArrayLiteral("run 5"));
        QCOMPARE(readAll(dir.filePath(QStringLiteral("tamashi2.prev3.log"))), QByteArrayLiteral("run 3"));
        QCOMPARE(dir.entryList(QDir::Files).size(), 3);
    }

    void rotateMissingFile()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString log = QDir(tmp.path()).filePath(QStringLiteral("tamashi2.log"));
        QVERIFY(v2::crash::rotateLog(log));
        QVERIFY(v2::crash::rotateLog(log, 1));
        QVERIFY(QDir(tmp.path()).entryList(QDir::Files).isEmpty());
    }

    // O mais antigo preso: a cadeia não anda, mas o log da última execução vai para o
    // nome com carimbo de hora e nenhum texto se perde.
    void rotateLockedOldest()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QDir dir(tmp.path());
        const QString log = dir.filePath(QStringLiteral("tamashi2.log"));
        writeFile(dir.filePath(QStringLiteral("tamashi2.prev3.log")), "old 3");
        writeFile(dir.filePath(QStringLiteral("tamashi2.prev2.log")), "old 2");
        writeFile(dir.filePath(QStringLiteral("tamashi2.prev.log")), "old 1");
        writeFile(log, "crashed run");
        const HANDLE h = lockFile(dir.filePath(QStringLiteral("tamashi2.prev3.log")));
        QVERIFY(h != INVALID_HANDLE_VALUE);
        const bool freed = v2::crash::rotateLog(log);
        CloseHandle(h);
        QVERIFY(freed);
        QVERIFY(!QFileInfo::exists(log));
        const QStringList stamped = dir.entryList({ QStringLiteral("tamashi2.2*.log") }, QDir::Files);
        QCOMPARE(stamped.size(), 1);
        QVERIFY2(QRegularExpression(QStringLiteral(R"(^tamashi2\.\d{8}-\d{6}\.log$)")).match(stamped.first()).hasMatch(),
                 qPrintable(stamped.first()));
        QCOMPARE(readAll(dir.filePath(stamped.first())), QByteArrayLiteral("crashed run"));
        const QByteArray all = allContents(dir);
        for (const char *text : { "old 3", "old 2", "old 1", "crashed run" })
            QVERIFY2(all.contains(text), text);
    }

    // O próprio log preso: rotateLog devolve false (o main abre com Append) e o texto
    // continua no arquivo.
    void rotateLockedLog()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QDir dir(tmp.path());
        const QString log = dir.filePath(QStringLiteral("tamashi2.log"));
        writeFile(log, "crashed run");
        const HANDLE h = lockFile(log);
        QVERIFY(h != INVALID_HANDLE_VALUE);
        const bool freed = v2::crash::rotateLog(log);
        CloseHandle(h);
        QVERIFY(!freed);
        QCOMPARE(readAll(log), QByteArrayLiteral("crashed run"));
    }

    void crashTestRefusesWithoutStateDir()
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY2(QFileInfo::exists(exe), qPrintable(QStringLiteral("TAMASHI2_EXE inválido: ") + exe));
        QProcess p;
        p.setProcessEnvironment(childEnv(QString()));
        p.start(exe, { QStringLiteral("--crash-test") });
        QVERIFY(p.waitForStarted(10000));
        QVERIFY(p.waitForFinished(30000));
        QCOMPARE(p.exitStatus(), QProcess::NormalExit);
        QCOMPARE(p.exitCode(), 2);
        QVERIFY2(p.readAllStandardError().contains("TAMASHI2_STATE_DIR"), "sem mensagem de recusa");
    }

    void crashTestWritesMarker_data()
    {
        QTest::addColumn<QString>("arg");
        QTest::addColumn<QByteArray>("code");
        QTest::addColumn<QByteArray>("address");
        QTest::addColumn<quint32>("exitCode"); // 0 = basta ser != 0
        QTest::newRow("av") << QStringLiteral("--crash-test") << QByteArray("c0000005") << QByteArray() << quint32(0xC0000005);
        QTest::newRow("stack") << QStringLiteral("--crash-test=stack") << QByteArray("c00000fd") << QByteArray() << quint32(0xC00000FD);
        QTest::newRow("abort") << QStringLiteral("--crash-test=abort") << QByteArray("e0000001") << QByteArray("address: n/a") << quint32(0);
        QTest::newRow("fatal") << QStringLiteral("--crash-test=fatal") << QByteArray("e0000003") << QByteArray("address: n/a") << quint32(0);
    }

    void crashTestWritesMarker()
    {
        QFETCH(QString, arg);
        QFETCH(QByteArray, code);
        QFETCH(QByteArray, address);
        QFETCH(quint32, exitCode);
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY2(QFileInfo::exists(exe), qPrintable(QStringLiteral("TAMASHI2_EXE inválido: ") + exe));
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        QProcess p;
        p.setProcessEnvironment(childEnv(tmp.path()));
        p.start(exe, { arg });
        QVERIFY(p.waitForStarted(10000));
        // Um diálogo do Windows (WER) ou um dump travado seguraria aqui até o timeout.
        QVERIFY2(p.waitForFinished(30000), "tamashi2 --crash-test não terminou (diálogo de erro ou trava?)");
        QVERIFY(p.exitCode() != 0);
        if (exitCode)
            QCOMPARE(quint32(p.exitCode()), exitCode); // SEH: sai com o código da exceção

        // O filho só cria crash/ na pasta de estado.
        QCOMPARE(QDir(tmp.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden),
                 QStringList{ QStringLiteral("crash") });
        const QString crash = QDir(tmp.path()).filePath(QStringLiteral("crash"));
        const QByteArray marker = readAll(crash + QStringLiteral("/last.txt"));
        QVERIFY2(marker.contains("exception: " + code), marker.constData());
        QVERIFY2(QRegularExpression(QStringLiteral(R"(time: \d{4}-\d\d-\d\dT\d\d:\d\d:\d\d)"))
                     .match(QString::fromUtf8(marker)).hasMatch(), marker.constData());
        QVERIFY2(marker.contains("version: "), marker.constData());
        QVERIFY2(QRegularExpression(QStringLiteral(R"(pid: \d+)")).match(QString::fromUtf8(marker)).hasMatch(),
                 marker.constData());
        QVERIFY2(marker.contains("detail: crash-test"), marker.constData());
        if (!address.isEmpty())
            QVERIFY2(marker.contains(address), marker.constData());
        QVERIFY2(!marker.contains("dump: failed"), marker.constData());
        const QFileInfo dmp(crash + QStringLiteral("/last.dmp"));
        QVERIFY(dmp.exists());
        QVERIFY2(dmp.size() > 1024, qPrintable(QString::number(dmp.size())));
    }

    void normalExitLeavesNoMarker()
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY2(QFileInfo::exists(exe), qPrintable(QStringLiteral("TAMASHI2_EXE inválido: ") + exe));
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString state = QDir(tmp.path()).filePath(QStringLiteral("state"));
        QVERIFY(QDir().mkpath(state));

        // Sistema falso, escopo e batimento próprios: nada do Windows real é tocado.
        QProcessEnvironment env = childEnv(state);
        const QString tag = QString::number(QCoreApplication::applicationPid());
        env.insert(QStringLiteral("TAMASHI2_SYSTEM"), QStringLiteral("log:") + QDir(tmp.path()).filePath(QStringLiteral("sys.log")));
        env.insert(QStringLiteral("TAMASHI2_SETTINGS_SCOPE"), QStringLiteral("TestCrash-") + tag);
        env.insert(QStringLiteral("TAMASHI2_HEARTBEAT_NAME"), QStringLiteral("Local\\Tamashi2HeartbeatCrash-") + tag);
        QProcess p;
        p.setProcessEnvironment(env);
        p.start(exe, { QStringLiteral("--no-ui"), QStringLiteral("--quit-after"), QStringLiteral("300") });
        QVERIFY(p.waitForStarted(10000));
        QVERIFY2(p.waitForFinished(60000), "tamashi2 --quit-after não terminou");
        QCOMPARE(p.exitStatus(), QProcess::NormalExit);
        QCOMPARE(p.exitCode(), 0);
        QVERIFY(!QFileInfo::exists(state + QStringLiteral("/crash/last.txt")));
        QVERIFY(readAll(state + QStringLiteral("/tamashi2.log")).contains("saindo"));

        // O watchdog lançado pelo exe termina sozinho (antes de a pasta temporária sumir).
        const QString wdLog = state + QStringLiteral("/watchdog.log");
        for (int i = 0; i < 200 && !readAll(wdLog).contains("watchdog done"); ++i)
            QThread::msleep(100);
        QVERIFY2(readAll(wdLog).contains("watchdog done"), readAll(wdLog).constData());
    }
};

QTEST_GUILESS_MAIN(tst_crash)
#include "tst_crash.moc"
