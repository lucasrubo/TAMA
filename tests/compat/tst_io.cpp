// Testes do módulo compat `Quickshell.Io` (FileView, Process, CommandRouter). O roteador
// só fala com o FakeLaunchSystem (instalado em init()): nada abre, nada desliga.
#include "io/commandrouter.h"
#include "io/launchsystem.h"
#include "io/launchsystem_fake.h"

#include <QFile>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_IoPlugin)

class TstIo : public QObject
{
    Q_OBJECT

    FakeLaunchSystem *m_fake = nullptr; // dono: ILaunchSystem (setInstanceForTest)

    std::unique_ptr<QObject> create(QQmlEngine &engine, const QString &qml)
    {
        QQmlComponent c(&engine);
        c.setData(qml.toUtf8(), QUrl(QStringLiteral("file:///tst_io/inline.qml")));
        std::unique_ptr<QObject> obj(c.create());
        if (!obj)
            qWarning().noquote() << c.errorString();
        return obj;
    }

    static QString jsString(const QString &s)
    {
        QString out = s;
        out.replace(u'\\', QStringLiteral("\\\\")).replace(u'"', QStringLiteral("\\\""));
        return u'"' + out + u'"';
    }

    static void writeFile(const QString &path, const QByteArray &data)
    {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(data);
    }

private slots:
    void fileViewMissingFile()
    {
        QTemporaryDir tmp;
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "FileView { path: %1; blockLoading: true; printErrors: false;"
                                                 " property int failed: 0; property int ok: 0;"
                                                 " onLoadFailed: err => failed++; onLoaded: ok++ }")
                                      .arg(jsString(tmp.filePath(QStringLiteral("nao.json")))));
        QVERIFY(obj);
        QCOMPARE(obj->property("failed").toInt(), 1);
        QCOMPARE(obj->property("ok").toInt(), 0);
        QString text = QStringLiteral("x");
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "text", Q_RETURN_ARG(QString, text)));
        QCOMPARE(text, QString());
    }

    void fileViewWatch()
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("w.txt"));
        writeFile(path, "a");
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "FileView { path: %1; watchChanges: true;"
                                                 " property int changes: 0; property int loads: 0;"
                                                 " onFileChanged: { changes++; reload() } onLoaded: loads++ }")
                                      .arg(jsString(path)));
        QVERIFY(obj);
        QTRY_COMPARE(obj->property("loads").toInt(), 1);
        writeFile(path, "b");
        QTRY_VERIFY_WITH_TIMEOUT(obj->property("changes").toInt() >= 1, 2000);
        QTRY_VERIFY(obj->property("loads").toInt() >= 2);
        QString text;
        QMetaObject::invokeMethod(obj.get(), "text", Q_RETURN_ARG(QString, text));
        QCOMPARE(text, QStringLiteral("b"));

        // Troca atômica (rename por cima) continua sendo vista.
        const int seen = obj->property("changes").toInt();
        QSaveFile save(path);
        QVERIFY(save.open(QIODevice::WriteOnly));
        save.write("c");
        QVERIFY(save.commit());
        QTRY_VERIFY_WITH_TIMEOUT(obj->property("changes").toInt() > seen, 2000);
    }

    void fileViewSetTextUnicodePath()
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QString::fromUtf8("pasta com espa\xc3\xa7o/l\xc3\xba" "cas.json"));
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "FileView { path: %1; printErrors: false }")
                                      .arg(jsString(path)));
        QVERIFY(obj);
        const QString content = QString::fromUtf8("{\"a\":\"\xc3\xa7\"}");
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "setText", Q_ARG(QString, content)));
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(QString::fromUtf8(f.readAll()), content);
        QString text;
        QMetaObject::invokeMethod(obj.get(), "text", Q_RETURN_ARG(QString, text));
        QCOMPARE(text, content);
    }

    void fileViewAdapter()
    {
        QTemporaryDir tmp;
        const QString path = tmp.filePath(QStringLiteral("a.json"));
        writeFile(path, R"({"name":"x","count":3})");
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "FileView { path: %1; blockLoading: true;"
                                                 " adapter: JsonAdapter { property string name; property int count } }")
                                      .arg(jsString(path)));
        QVERIFY(obj);
        auto *adapter = obj->property("adapter").value<QObject *>();
        QVERIFY(adapter);
        QCOMPARE(adapter->property("name").toString(), QStringLiteral("x"));
        QCOMPARE(adapter->property("count").toInt(), 3);
        adapter->setProperty("count", 5);
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "writeAdapter"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray written = f.readAll();
        QVERIFY(written.contains("\"count\": 5"));
        QVERIFY(written.contains("\"name\": \"x\""));
    }

    void init()
    {
        CommandRouter::resetWarnings();
        qunsetenv("TAMASHI2_FAKE_TERMINAL");
        m_fake = new FakeLaunchSystem;
        ILaunchSystem::setInstanceForTest(std::unique_ptr<ILaunchSystem>(m_fake));
    }

    void cleanup()
    {
        qunsetenv("TAMASHI2_FAKE_TERMINAL");
        ILaunchSystem::setInstanceForTest(nullptr);
        m_fake = nullptr;
    }

    // --- Ações e comandos de terminal do launcher (routeDetached) -------------------

    void quoteArgsWithSpacesAndQuotes()
    {
        QCOMPARE(quoteWindowsArgs({QStringLiteral("a b"), QStringLiteral("c\"d"), QStringLiteral("e\\")}),
                 QStringLiteral("\"a b\" \"c\\\"d\" e\\"));
        QCOMPARE(quoteWindowsArgs({}), QString());
        QCOMPARE(quoteWindowsArgs({QString()}), QStringLiteral("\"\""));
        // Barras antes de aspa (ou no fim de um argumento entre aspas) dobram.
        QCOMPARE(quoteWindowsArgs({QStringLiteral("x y\\")}), QStringLiteral("\"x y\\\\\""));
        QCOMPARE(quoteWindowsArgs({QStringLiteral("a\\\"b")}), QStringLiteral("\"a\\\\\\\"b\""));
        QCOMPARE(quoteWindowsArgs({QStringLiteral("C:\\a\\b"), QStringLiteral("htop")}),
                 QStringLiteral("C:\\a\\b htop"));
    }

    void terminalLaunchWindowsTerminal()
    {
        const QString wt = QStringLiteral("C:\\Users\\u\\AppData\\Local\\Microsoft\\WindowsApps\\wt.exe");
        TerminalLaunch t = terminalLaunch(wt, {QStringLiteral("htop")}, QStringLiteral("C:\\Users\\u"));
        QCOMPARE(t.file, wt);
        QCOMPARE(t.args, QStringLiteral("new-tab -d \"C:\\Users\\u\" -- htop"));
        t = terminalLaunch(wt, {QStringLiteral("htop"), QStringLiteral("a b")}, {});
        QCOMPARE(t.args, QStringLiteral("new-tab -- htop \"a b\""));
        t = terminalLaunch(wt, {}, QStringLiteral("C:\\Users\\u"));
        QCOMPARE(t.args, QStringLiteral("new-tab -d \"C:\\Users\\u\""));
        t = terminalLaunch(wt, {}, {});
        QCOMPARE(t.args, QString());
        // Pasta terminada em barra não escapa a aspa final.
        t = terminalLaunch(QStringLiteral("C:\\fake\\WT.EXE"), {}, QStringLiteral("C:\\"));
        QCOMPARE(t.args, QStringLiteral("new-tab -d \"C:\\\\\""));
    }

    // Primeiro token que o wt leria como subcomando/opção fica depois do `--`.
    void terminalLaunchWtOptionLikeCommand()
    {
        const QString wt = QStringLiteral("C:\\fake\\wt.exe");
        QCOMPARE(terminalLaunch(wt, {QStringLiteral("split-pane"), QStringLiteral("-p"), QStringLiteral("x")}, {}).args,
                 QStringLiteral("new-tab -- split-pane -p x"));
        QCOMPARE(terminalLaunch(wt, {QStringLiteral("--help")}, QStringLiteral("C:\\w")).args,
                 QStringLiteral("new-tab -d \"C:\\w\" -- --help"));
        QCOMPARE(terminalLaunch(wt, {QStringLiteral("new-tab")}, {}).args, QStringLiteral("new-tab -- new-tab"));
    }

    // Texto do launcher (CalcItem: fish -C "exec qalc -i '<math>'") nunca separa subcomandos
    // do wt: todo ';' vira '\;', no comando e na pasta; o resto vai só com as aspas do CRT.
    void terminalLaunchWtEscapesSemicolons()
    {
        const QString wt = QStringLiteral("C:\\fake\\wt.exe");
        TerminalLaunch t = terminalLaunch(
            wt, {QStringLiteral("fish"), QStringLiteral("-C"), QStringLiteral("exec qalc -i '1;2'")}, {});
        QCOMPARE(t.args, QStringLiteral("new-tab -- fish -C \"exec qalc -i '1\\;2'\""));
        t = terminalLaunch(wt,
                           {QStringLiteral("a;b"), QStringLiteral("x&y|z^w"), QStringLiteral("q\"r"),
                            QStringLiteral("%PATH%")},
                           QStringLiteral("C:\\a;b & c|d^e%f%"));
        QCOMPARE(t.args, QStringLiteral("new-tab -d \"C:\\a\\;b & c|d^e%f%\" -- a\\;b x&y|z^w \"q\\\"r\" %PATH%"));
        QVERIFY(!t.args.contains(QRegularExpression(QStringLiteral("[^\\\\];"))));
    }

    void terminalLaunchCmd()
    {
        const QString cmd = QStringLiteral("C:\\Windows\\System32\\cmd.exe");
        // Com comando: o programa abre direto (nunca pela linha do cmd).
        TerminalLaunch t = terminalLaunch(cmd, {QStringLiteral("htop")}, QStringLiteral("C:\\Users\\u"));
        QCOMPARE(t.file, QStringLiteral("htop"));
        QCOMPARE(t.args, QString());
        t = terminalLaunch(cmd, {QStringLiteral("dir"), QStringLiteral("a b")}, {});
        QCOMPARE(t.file, QStringLiteral("dir"));
        QCOMPARE(t.args, QStringLiteral("\"a b\""));
        // Sem comando: o cmd sozinho, sem argumentos.
        t = terminalLaunch(cmd, {}, QStringLiteral("C:\\Users\\u"));
        QCOMPARE(t.file, cmd);
        QCOMPARE(t.args, QString());
        t = terminalLaunch(cmd, {}, {});
        QCOMPARE(t.file, cmd);
        QCOMPARE(t.args, QString());
    }

    // Programa com espaço no caminho e argumento com espaço: só as aspas do CRT.
    void terminalLaunchCmdQuotedProgramAndArgs()
    {
        const TerminalLaunch t = terminalLaunch(QStringLiteral("C:\\Windows\\System32\\cmd.exe"),
                                                {QStringLiteral("C:\\Program Files\\x\\y.exe"), QStringLiteral("a b")},
                                                QStringLiteral("C:\\w & x"));
        QCOMPARE(t.file, QStringLiteral("C:\\Program Files\\x\\y.exe"));
        QCOMPARE(t.args, QStringLiteral("\"a b\""));
    }

    // Texto do launcher (CalcItem) com tudo que o cmd expandiria ou separaria: sem wt, nada
    // dele chega a um cmd.exe; o próprio programa recebe os argumentos com as aspas do CRT.
    void terminalLaunchWithoutWtNeverUsesCmdLine()
    {
        const QString cmd = QStringLiteral("C:\\Windows\\System32\\cmd.exe");
        const QString math = QStringLiteral("exec qalc -i 'QQ&calc %CMDCMDLINE:*QQ=x%'");
        TerminalLaunch t = terminalLaunch(cmd, {QStringLiteral("fish"), QStringLiteral("-C"), math}, {});
        QCOMPARE(t.file, QStringLiteral("fish"));
        QCOMPARE(t.args, QStringLiteral("-C \"exec qalc -i 'QQ&calc %CMDCMDLINE:*QQ=x%'\""));
        QVERIFY(!t.file.contains(QLatin1String("cmd"), Qt::CaseInsensitive));
        QVERIFY(!t.args.contains(QLatin1String("/k")) && !t.args.contains(QLatin1String("/c")));
        t = terminalLaunch(cmd,
                           {QStringLiteral("x"), QStringLiteral("a&b|c^d<e>f"), QStringLiteral("q\"r"),
                            QStringLiteral("%PATH%"), QStringLiteral("%VAR:a=a%")},
                           QStringLiteral("C:\\a;b & c|d^e%f%"));
        QCOMPARE(t.file, QStringLiteral("x"));
        QCOMPARE(t.args, QStringLiteral("a&b|c^d<e>f \"q\\\"r\" %PATH% %VAR:a=a%"));
    }

    // Pelo roteador: com o terminal falso = cmd.exe, o pedido aberto é o próprio programa.
    void terminalAliasWithoutWtOpensProgramDirectly()
    {
        qputenv("TAMASHI2_FAKE_TERMINAL", "C:\\Windows\\System32\\cmd.exe");
        m_fake->executables.insert(QStringLiteral("fish"), QStringLiteral("C:\\fish\\fish.exe"));
        CommandRouter::routeDetached({QStringLiteral("foot"), QStringLiteral("C:/x/qs/assets/wrap_term_launch.sh"),
                                      QStringLiteral("fish"), QStringLiteral("-C"),
                                      QStringLiteral("exec qalc -i 'QQ&calc %CMDCMDLINE:*QQ=x%'")},
                                     QStringLiteral("C:\\wd"));
        // Pelo caminho resolvido do .exe, os argumentos só com as aspas do CRT.
        QTRY_COMPARE(m_fake->calls,
                     QStringList{QStringLiteral(
                         "open C:\\fish\\fish.exe|-C \"exec qalc -i 'QQ&calc %CMDCMDLINE:*QQ=x%'\"|C:\\wd")});
        // Só o apelido: o cmd sozinho.
        m_fake->calls.clear();
        CommandRouter::routeDetached({QStringLiteral("kitty")});
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open C:\\Windows\\System32\\cmd.exe||")});
    }

    // O real age por padrão; nunca num processo de teste, e "0" desliga.
    void sessionActionsEnabledByDefault()
    {
        const QByteArray old = qgetenv("TAMASHI2_SESSION_ACTIONS");
        const bool had = qEnvironmentVariableIsSet("TAMASHI2_SESSION_ACTIONS");
        const QByteArray oldTesting = qgetenv("TAMASHI2_TESTING");
        const bool hadTesting = qEnvironmentVariableIsSet("TAMASHI2_TESTING");

        qputenv("TAMASHI2_TESTING", "1");
        qputenv("TAMASHI2_SESSION_ACTIONS", "1");
        QVERIFY(!sessionActionsEnabled()); // processo de teste: nunca

        qunsetenv("TAMASHI2_TESTING");
        qunsetenv("TAMASHI2_SESSION_ACTIONS");
        QVERIFY(sessionActionsEnabled());
        qputenv("TAMASHI2_SESSION_ACTIONS", "0");
        QVERIFY(!sessionActionsEnabled());
        for (const char *v : {"", "1", "true"}) {
            qputenv("TAMASHI2_SESSION_ACTIONS", v);
            QVERIFY2(sessionActionsEnabled(), v);
        }

        if (hadTesting)
            qputenv("TAMASHI2_TESTING", oldTesting);
        if (had)
            qputenv("TAMASHI2_SESSION_ACTIONS", old);
        else
            qunsetenv("TAMASHI2_SESSION_ACTIONS");
    }

    // Uma ação de sessão de cada vez: outra com uma pendente (ou rodando) é ignorada.
    void sessionActionsNotQueued()
    {
        QCOMPARE(CommandRouter::routeDetached({QStringLiteral("poweroff")}).handled, true);
        QCOMPARE(CommandRouter::routeDetached({QStringLiteral("reboot")}).handled, true);
        QCOMPARE(CommandRouter::routeDetached({QStringLiteral("poweroff")}).handled, true);
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("session poweroff")});
        QCOMPARE(m_fake->ignoredSessions, 2);
        QCoreApplication::processEvents();
        QCOMPARE(m_fake->calls.size(), 1);

        // Rodando (o real dentro do SetSuspendState): ainda ignora; depois de terminar, aceita.
        m_fake->calls.clear();
        m_fake->holdSession = true;
        CommandRouter::routeDetached({QStringLiteral("suspend")});
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("session suspend")});
        CommandRouter::routeDetached({QStringLiteral("suspend")});
        QCoreApplication::processEvents();
        QCOMPARE(m_fake->calls.size(), 1);
        QCOMPARE(m_fake->ignoredSessions, 3);
        m_fake->finishSession();
        m_fake->holdSession = false;
        CommandRouter::routeDetached({QStringLiteral("reboot")});
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("session suspend"), QStringLiteral("session reboot")}));
    }

    void sessionCommandsRouted_data()
    {
        QTest::addColumn<QStringList>("command");
        QTest::addColumn<QString>("expected");
        QTest::newRow("poweroff") << QStringList{QStringLiteral("poweroff")} << QStringLiteral("session poweroff");
        QTest::newRow("reboot") << QStringList{QStringLiteral("reboot")} << QStringLiteral("session reboot");
        QTest::newRow("logout") << QStringList{QStringLiteral("logout")} << QStringLiteral("session logout");
        QTest::newRow("suspendThenHibernate") << QStringList{QStringLiteral("suspendThenHibernate")}
                                              << QStringLiteral("session suspendthenhibernate");
        QTest::newRow("suspend-then-hibernate") << QStringList{QStringLiteral("suspend-then-hibernate")}
                                                << QStringLiteral("session suspendthenhibernate");
        QTest::newRow("systemctl suspend") << QStringList{QStringLiteral("systemctl"), QStringLiteral("suspend")}
                                           << QStringLiteral("session suspend");
        QTest::newRow("loginctl hibernate") << QStringList{QStringLiteral("loginctl"), QStringLiteral("hibernate")}
                                            << QStringLiteral("session hibernate");
        QTest::newRow("loginctl terminate-user ''")
            << QStringList{QStringLiteral("loginctl"), QStringLiteral("terminate-user"), QString()}
            << QStringLiteral("session logout");
    }

    void sessionCommandsRouted()
    {
        QFETCH(QStringList, command);
        QFETCH(QString, expected);
        const RouteResult r = CommandRouter::routeDetached(command);
        QCOMPARE(r.handled, true);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(m_fake->calls.isEmpty()); // nunca na hora
        QTRY_COMPARE(m_fake->calls, QStringList{expected});
    }

    // Só o comando exato vira sessão: `systemctl poweroff now` não.
    void sessionNeedsExactCommand()
    {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem rota: systemctl poweroff now")));
        const RouteResult r = CommandRouter::routeDetached(
            {QStringLiteral("systemctl"), QStringLiteral("poweroff"), QStringLiteral("now")});
        QCOMPARE(r.handled, false);
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    void terminalAliasOpensWindowsTerminal()
    {
        const RouteResult r = CommandRouter::routeDetached(
            {QStringLiteral("foot"), QStringLiteral("C:/x/qs/assets/wrap_term_launch.sh"), QStringLiteral("htop")});
        QCOMPARE(r.handled, true);
        QCOMPARE(r.exitCode, 0);
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open C:\\fake\\wt.exe|new-tab -- htop|")});

        // Os outros apelidos, com pasta de trabalho e sem o wrapper.
        m_fake->calls.clear();
        for (const char *alias : {"kitty", "alacritty", "wezterm", "ghostty", "xdg-terminal-exec"})
            CommandRouter::routeDetached({QString::fromLatin1(alias)}, QStringLiteral("C:\\w"));
        QTRY_COMPARE(m_fake->calls.size(), 5);
        for (const QString &c : std::as_const(m_fake->calls))
            QCOMPARE(c, QStringLiteral("open C:\\fake\\wt.exe|new-tab -d \"C:\\w\"|C:\\w"));
    }

    void terminalFallsBackToCmd()
    {
        qputenv("TAMASHI2_FAKE_TERMINAL", "C:\\Windows\\System32\\cmd.exe");
        // Sem wt e htop não é um .exe achado: sem rota (nunca "cmd /k htop" nem "open htop").
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem rota: foot .*wrap_term_launch.sh htop$")));
        RouteResult r = CommandRouter::routeDetached(
            {QStringLiteral("foot"), QStringLiteral("C:/x/qs/assets/wrap_term_launch.sh"), QStringLiteral("htop")});
        QCOMPARE(r.handled, false);
        QCOMPARE(r.exitCode, 127);
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());

        // Achado como .exe: abre pelo caminho resolvido.
        m_fake->executables.insert(QStringLiteral("htop"), QStringLiteral("C:\\tools\\htop.exe"));
        r = CommandRouter::routeDetached(
            {QStringLiteral("foot"), QStringLiteral("C:/x/qs/assets/wrap_term_launch.sh"), QStringLiteral("htop")});
        QCOMPARE(r.handled, true);
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open C:\\tools\\htop.exe||")});
    }

    // Sem wt: nada que o ShellExecute abriria por associação ou pelo cmd /c.
    void terminalWithoutWtOnlyOpensResolvedExe_data()
    {
        QTest::addColumn<QStringList>("command");
        const QString wrap = QStringLiteral("C:/x/qs/assets/wrap_term_launch.sh");
        QTest::newRow("vbs") << QStringList{QStringLiteral("foot"), wrap, QStringLiteral("evil.vbs")};
        QTest::newRow("url") << QStringList{QStringLiteral("foot"), wrap, QStringLiteral("https://x")};
        QTest::newRow("cmd shim") << QStringList{QStringLiteral("foot"), wrap, QStringLiteral("shim.cmd")};
        QTest::newRow("bat shim") << QStringList{QStringLiteral("kitty"), QStringLiteral("x.bat")};
        QTest::newRow("bare name resolving to .bat") << QStringList{QStringLiteral("foot"), wrap, QStringLiteral("fish")};
        QTest::newRow("relative .exe") << QStringList{QStringLiteral("foot"), wrap, QStringLiteral("rel")};
        QTest::newRow("not found") << QStringList{QStringLiteral("foot"), wrap, QStringLiteral("nada")};
    }

    void terminalWithoutWtOnlyOpensResolvedExe()
    {
        QFETCH(QStringList, command);
        qputenv("TAMASHI2_FAKE_TERMINAL", "C:\\Windows\\System32\\cmd.exe");
        // O falso "acha" todos, cada um com o que o PATH/associação daria.
        m_fake->executables.insert(QStringLiteral("evil.vbs"), QStringLiteral("C:\\x\\evil.vbs"));
        m_fake->executables.insert(QStringLiteral("https://x"), QStringLiteral("C:\\x\\https.exe"));
        m_fake->executables.insert(QStringLiteral("shim.cmd"), QStringLiteral("C:\\x\\shim.cmd"));
        m_fake->executables.insert(QStringLiteral("x.bat"), QStringLiteral("C:\\x\\x.bat"));
        m_fake->executables.insert(QStringLiteral("fish"), QStringLiteral("C:\\x\\fish.bat"));
        m_fake->executables.insert(QStringLiteral("rel"), QStringLiteral("rel.exe"));
        const RouteResult r = CommandRouter::routeDetached(command);
        QCOMPARE(r.handled, false);
        QCOMPARE(r.exitCode, 127);
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    // Opção do terminal do Linux logo depois do apelido: sem rota (com wt ou sem).
    void terminalFlagLikeFirstTokenUnrouted()
    {
        m_fake->executables.insert(QStringLiteral("htop"), QStringLiteral("C:\\tools\\htop.exe"));
        for (const char *term : {"C:\\fake\\wt.exe", "C:\\Windows\\System32\\cmd.exe"}) {
            qputenv("TAMASHI2_FAKE_TERMINAL", term);
            CommandRouter::resetWarnings();
            QCOMPARE(CommandRouter::routeDetached({QStringLiteral("kitty"), QStringLiteral("-e"), QStringLiteral("htop")})
                         .handled,
                     false);
            QCOMPARE(CommandRouter::routeDetached({QStringLiteral("wezterm"), QStringLiteral("start"),
                                                   QStringLiteral("--"), QStringLiteral("htop")})
                         .handled,
                     false);
            QCOMPARE(CommandRouter::routeDetached({QStringLiteral("foot"), QStringLiteral("C:/x/wrap_term_launch.sh"),
                                                   QStringLiteral("--help")})
                         .handled,
                     false);
        }
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    void xdgOpenOpensTarget()
    {
        const RouteResult r = CommandRouter::routeDetached(
            {QStringLiteral("xdg-open"), QStringLiteral("https://example.com/a b")});
        QCOMPARE(r.handled, true);
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open https://example.com/a b||")});
    }

    void windowsCommandLaunched()
    {
        m_fake->executables.insert(QStringLiteral("notepad.exe"), QStringLiteral("C:\\Windows\\notepad.exe"));
        const RouteResult r = CommandRouter::routeDetached({QStringLiteral("notepad.exe"), QStringLiteral("a b.txt")},
                                                           QStringLiteral("C:\\wd"));
        QCOMPARE(r.handled, true);
        QCOMPARE(r.exitCode, 0);
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open C:\\Windows\\notepad.exe|\"a b.txt\"|C:\\wd")});

        // Caminho absoluto do Windows também (o falso diz se existe).
        m_fake->calls.clear();
        m_fake->executables.insert(QStringLiteral("D:\\Apps\\x.bat"), QStringLiteral("D:\\Apps\\x.bat"));
        QCOMPARE(CommandRouter::routeDetached({QStringLiteral("D:\\Apps\\x.bat")}).handled, true);
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open D:\\Apps\\x.bat||")});

        // Nome com extensão que o falso não acha: sem rota.
        m_fake->calls.clear();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem rota: nada.exe")));
        QCOMPARE(CommandRouter::routeDetached({QStringLiteral("nada.exe")}).handled, false);
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    void linuxNamesOnPathAreNotLaunched()
    {
        const QStringList names{QStringLiteral("sh"), QStringLiteral("bash"), QStringLiteral("find"),
                                QStringLiteral("nmcli"), QStringLiteral("/usr/bin/foot")};
        for (const QString &n : names)
            m_fake->executables.insert(n, QStringLiteral("C:\\Program Files\\Git\\usr\\bin\\") + n + u".exe");
        for (const QString &n : names) {
            const RouteResult r = CommandRouter::routeDetached({n, QStringLiteral("-c"), QStringLiteral("x")});
            QCOMPARE(r.handled, false);
            QCOMPARE(r.exitCode, 127);
        }
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    void routeDetachedNeverLaunchesSynchronously()
    {
        m_fake->executables.insert(QStringLiteral("notepad.exe"), QStringLiteral("C:\\Windows\\notepad.exe"));
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell\n"
                                                 "QtObject { function go() { Quickshell.execDetached(['notepad.exe']);"
                                                 " Quickshell.execDetached({ command: ['notepad.exe', 'a b'],"
                                                 " workingDirectory: 'C:\\\\wd' }) } }"));
        QVERIFY(obj);
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "go"));
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("open C:\\Windows\\notepad.exe||"),
                                                 QStringLiteral("open C:\\Windows\\notepad.exe|\"a b\"|C:\\wd")}));
    }

    void processRouteNeverLaunches()
    {
        m_fake->executables.insert(QStringLiteral("notepad.exe"), QStringLiteral("C:\\Windows\\notepad.exe"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem rota: notepad.exe")));
        const RouteResult r = CommandRouter::route({QStringLiteral("notepad.exe")});
        QCOMPARE(r.handled, false);
        QCOMPARE(r.exitCode, 127);
        // Nem sessão nem terminal pelo route() (o Process).
        CommandRouter::route({QStringLiteral("poweroff")});
        CommandRouter::route({QStringLiteral("foot")});
        CommandRouter::route({QStringLiteral("xdg-open"), QStringLiteral("https://example.com")});
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    void caelestiaWallpaperStillUnrouted()
    {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem rota: caelestia wallpaper -f x")));
        const RouteResult r = CommandRouter::routeDetached(
            {QStringLiteral("caelestia"), QStringLiteral("wallpaper"), QStringLiteral("-f"), QStringLiteral("x")});
        QCOMPARE(r.handled, false);
        QCOMPARE(r.exitCode, 127);
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    // O lock-session continua pelo route() dentro do routeDetached.
    void routeDetachedKeepsRoutedCommands()
    {
        int locks = 0;
        auto old = CommandRouter::setLockAction([&locks] { ++locks; });
        const RouteResult r = CommandRouter::routeDetached({QStringLiteral("loginctl"), QStringLiteral("lock-session")});
        CommandRouter::setLockAction(old);
        QCOMPARE(r.handled, true);
        QCOMPARE(locks, 1);
        QCoreApplication::processEvents();
        QVERIFY(m_fake->calls.isEmpty());
    }

    // Um aviso por comando distinto: o mesmo comando de novo é silencioso.
    void routerWarnsOncePerCommand()
    {
        const QStringList nmcli{QStringLiteral("nmcli"), QStringLiteral("monitor")};
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^\\[cmd\\] sem rota: nmcli monitor$")));
        QCOMPARE(CommandRouter::route(nmcli).exitCode, 127);
        // Repetições e comando novo: conta os avisos por um handler próprio.
        int warnings = 0;
        static int *counter = nullptr;
        counter = &warnings;
        const QtMessageHandler prev = qInstallMessageHandler([](QtMsgType t, const QMessageLogContext &, const QString &m) {
            if (t == QtWarningMsg && m.contains(QLatin1String("sem rota:")) && counter)
                ++*counter;
        });
        CommandRouter::route(nmcli);
        CommandRouter::route(nmcli);
        QCOMPARE(warnings, 0);
        CommandRouter::route({QStringLiteral("nmcli"), QStringLiteral("device")});
        qInstallMessageHandler(prev);
        QCOMPARE(warnings, 1);
        counter = nullptr;
    }

    void routerUnknown()
    {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("^\\[cmd\\] sem rota: nmcli monitor$")));
        const RouteResult r = CommandRouter::route({QStringLiteral("nmcli"), QStringLiteral("monitor")});
        QCOMPARE(r.handled, false);
        QCOMPARE(r.exitCode, 127);
        QCOMPARE(r.stdoutText, QString());
    }

    void routerLockSession()
    {
        int locks = 0;
        auto old = CommandRouter::setLockAction([&locks] { ++locks; });
        const RouteResult r = CommandRouter::route({QStringLiteral("loginctl"), QStringLiteral("lock-session")});
        CommandRouter::setLockAction(old);
        QCOMPARE(r.handled, true);
        QCOMPARE(r.exitCode, 0);
        QCOMPARE(locks, 1);
    }

    void unknownCommand()
    {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem rota: nmcli monitor")));
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "Process { command: ['nmcli', 'monitor'];"
                                                 " property int code: -1; property int starts: 0;"
                                                 " onStarted: starts++; onExited: (c, s) => code = c }"));
        QVERIFY(obj);
        obj->setProperty("running", true);
        QTRY_COMPARE(obj->property("code").toInt(), 127);
        QCOMPARE(obj->property("running").toBool(), false);
        QCOMPARE(obj->property("starts").toInt(), 0);
        QVERIFY(obj->findChildren<QProcess *>().isEmpty());
    }

    void versionCommand()
    {
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "Process { command: ['quickshell', '--version']; running: true;"
                                                 " property string out; property int code: -1; property string order;"
                                                 " onStarted: order += 's'; onExited: (c, s) => { code = c; order += 'e' }"
                                                 " stdout: StdioCollector { onStreamFinished: { out = text; order += 'f' } } }"));
        QVERIFY(obj);
        QTRY_COMPARE(obj->property("code").toInt(), 0);
        QVERIFY(obj->property("out").toString().contains(QStringLiteral("2.0.0")));
        QCOMPARE(obj->property("out").toString().trimmed().split(u' ').value(1), QStringLiteral("2.0.0"));
        QCOMPARE(obj->property("order").toString(), QStringLiteral("sfe"));
        QCOMPARE(obj->property("running").toBool(), false);
    }

    void caelestiaVersionAndExec()
    {
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "Process { id: p; property string cli; property var lines: [];"
                                                 " stdout: SplitParser { onRead: data => p.lines = p.lines.concat([data]) }"
                                                 " function go() { exec(['sh', '-c', 'caelestia --version 2>/dev/null']) } }"));
        QVERIFY(obj);
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "go"));
        QTRY_VERIFY(!obj->property("lines").toList().isEmpty());
        const QString first = obj->property("lines").toList().value(0).toString();
        const auto m = QRegularExpression(QStringLiteral("caelestia-cli\\S*\\s+(\\d+(?:\\.\\d+)*)")).match(first);
        QVERIFY2(m.hasMatch(), qPrintable(first));
        QCOMPARE(m.captured(1), QStringLiteral("2.0.0"));
    }
};

QTEST_MAIN(TstIo)
#include "tst_io.moc"
