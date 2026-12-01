// Testes do módulo compat `Quickshell` (singleton, Variants, LazyLoader...).
#include "core/quickshell.h"
#include "io/commandrouter.h"
#include "v2/paths.h"

#include <QDir>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScreen>
#include <QTemporaryDir>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_IoPlugin)

class TstCore : public QObject
{
    Q_OBJECT

    std::unique_ptr<QObject> create(QQmlEngine &engine, const QByteArray &qml)
    {
        QQmlComponent c(&engine);
        c.setData(qml, QUrl(QStringLiteral("file:///tst_core/inline.qml")));
        std::unique_ptr<QObject> obj(c.create());
        if (!obj)
            qWarning().noquote() << c.errorString();
        return obj;
    }

    static int count(QObject *variants)
    {
        return variants->property("instances").value<QList<QObject *>>().size();
    }

private slots:
    void shellPathEncodes()
    {
        QQmlEngine engine;
        auto *qs = engine.singletonInstance<QuickshellGlobal *>("Quickshell", "Quickshell");
        QVERIFY(qs);
        qs->setShellDir(QString::fromUtf8("C:/Users/l\xc3\xba" "cas/My Shell"));
        const QString expected = QStringLiteral("file:///C:/Users/l%C3%BAcas/My%20Shell/assets/a%20b.ttf");
        QCOMPARE(qs->shellPath(QStringLiteral("assets/a b.ttf")), expected);

        // O QML enxerga a mesma instância (quirk do singleton com create()).
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "QtObject { property string p: Quickshell.shellPath(\"assets/a b.ttf\");"
                                  " property string d: Quickshell.shellDir }");
        QVERIFY(obj);
        QCOMPARE(obj->property("p").toString(), expected);
        QCOMPARE(obj->property("d").toString(), qs->shellDir());
    }

    void variantsFollowsModel()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "Variants { model: [1, 2, 3]; QtObject {} }");
        QVERIFY(obj);
        QCOMPARE(count(obj.get()), 3);
        obj->setProperty("model", QVariantList{1});
        QCOMPARE(count(obj.get()), 1);
        obj->setProperty("model", QVariantList{});
        QCOMPARE(count(obj.get()), 0);
        QCoreApplication::processEvents();
    }

    void variantsReusesInstances()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "Variants { model: [1, 2, 3]; QtObject { required property var modelData } }");
        QVERIFY(obj);
        const auto before = obj->property("instances").value<QList<QObject *>>();
        QCOMPARE(before.size(), 3);
        obj->setProperty("model", QVariantList{2, 3, 4});
        const auto after = obj->property("instances").value<QList<QObject *>>();
        QCOMPARE(after.size(), 3);
        QCOMPARE(after[0], before[1]); // 2 mantido
        QCOMPARE(after[1], before[2]); // 3 mantido
        QCOMPARE(after[2]->property("modelData").toInt(), 4);
        QCoreApplication::processEvents();
    }

    void variantsOverScreens()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "Variants { model: Quickshell.screens;"
                                  " QtObject { required property ShellScreen modelData; property string nm: modelData.name } }");
        QVERIFY(obj);
        const auto inst = obj->property("instances").value<QList<QObject *>>();
        QCOMPARE(inst.size(), QGuiApplication::screens().size());
        QCOMPARE(inst[0]->property("nm").toString(), QGuiApplication::screens()[0]->name());
    }

    void screensLikeQtApplication()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "QtObject {"
                                  " property int n: Quickshell.screens.length;"
                                  " property string first: Quickshell.screens.filter(s => true)[0]?.name ?? '';"
                                  " property int w: Quickshell.screens[0].width;"
                                  " property string vx: typeof Quickshell.screens[0].virtualX;"
                                  " property string mdl: typeof Quickshell.screens[0].model }");
        QVERIFY(obj);
        QCOMPARE(obj->property("n").toInt(), QGuiApplication::screens().size());
        QCOMPARE(obj->property("first").toString(), QGuiApplication::screens()[0]->name());
        QCOMPARE(obj->property("w").toInt(), QGuiApplication::screens()[0]->geometry().width());
        QCOMPARE(obj->property("vx").toString(), QStringLiteral("number"));
        QCOMPARE(obj->property("mdl").toString(), QStringLiteral("string"));
    }

    void envMapsToWindows()
    {
        QQmlEngine engine;
        qputenv("TAMASHI_TST_VAR", "abc");
        qunsetenv("XDG_STATE_HOME");
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "QtObject {"
                                  " property var v: Quickshell.env('TAMASHI_TST_VAR');"
                                  " property bool missing: Quickshell.env('TAMASHI_NAO_EXISTE') === undefined;"
                                  " property string home: Quickshell.env('HOME');"
                                  " property string state: Quickshell.env('XDG_STATE_HOME') }");
        QVERIFY(obj);
        QCOMPARE(obj->property("v").toString(), QStringLiteral("abc"));
        QVERIFY(obj->property("missing").toBool());
        QVERIFY(!obj->property("home").toString().isEmpty());
        QVERIFY(!obj->property("home").toString().contains(u'\\'));
        QCOMPARE(obj->property("state").toString(),
                 QDir::fromNativeSeparators(v2::stateDir()) + QStringLiteral("/state"));
    }

    // SHELL e USER (lidos pelo SysInfo.qml) existem no Linux; sem eles o .split() do
    // SysInfo lança TypeError. Equivalentes Windows: %ComSpec% e %USERNAME%.
    void envShellAndUserDefaults()
    {
        QQmlEngine engine;
        const bool hadShell = qEnvironmentVariableIsSet("SHELL"), hadUser = qEnvironmentVariableIsSet("USER");
        const QByteArray oldShell = qgetenv("SHELL"), oldUser = qgetenv("USER");
        qunsetenv("SHELL");
        qunsetenv("USER");
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "QtObject {"
                                  " property string shell: Quickshell.env('SHELL');"
                                  " property string user: Quickshell.env('USER') }");
        if (hadShell)
            qputenv("SHELL", oldShell);
        if (hadUser)
            qputenv("USER", oldUser);
        QVERIFY(obj);
        QCOMPARE(obj->property("shell").toString(), QDir::fromNativeSeparators(qEnvironmentVariable("ComSpec")));
        QVERIFY(!obj->property("shell").toString().isEmpty());
        QCOMPARE(obj->property("user").toString(), qEnvironmentVariable("USERNAME"));
    }

    void iconPathResolves()
    {
        QQmlEngine engine;
        auto *qs = engine.singletonInstance<QuickshellGlobal *>("Quickshell", "Quickshell");
        const QString exe = QCoreApplication::applicationFilePath();
        QVERIFY(qs->iconPath(exe).startsWith(QStringLiteral("image://appicon/file/")));
        const QString aumid = QStringLiteral("Microsoft.WindowsCalculator_8wekyb3d8bbwe!App");
        const QString url = qs->iconPath(aumid);
        QVERIFY(url.startsWith(QStringLiteral("image://appicon/app/")));
        const QByteArray b64 = url.mid(QStringLiteral("image://appicon/app/").size()).toLatin1();
        QCOMPARE(QString::fromUtf8(QByteArray::fromBase64(b64, QByteArray::Base64UrlEncoding)), aumid);
        // Nome de tema freedesktop: sem equivalente no Windows.
        QCOMPARE(qs->iconPath(QStringLiteral("image-missing")), QString());
        QCOMPARE(qs->iconPath(QStringLiteral("image-missing"), true), QString());
        QVERIFY(qs->iconPath(QStringLiteral("folder-x"), exe).startsWith(QStringLiteral("image://appicon/file/")));
        QCOMPARE(qs->iconPath(QVariant()), QString());

        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "QtObject { property string a: Quickshell.iconPath(undefined, 'image-missing');"
                                  " property string b: Quickshell.iconPath('image://x/y') }");
        QVERIFY(obj);
        QCOMPARE(obj->property("a").toString(), QString());
        QCOMPARE(obj->property("b").toString(), QStringLiteral("image://x/y"));
    }

    void processIdAndClipboard()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "QtObject { property int pid: Quickshell.processId;"
                                  " function copy(t) { Quickshell.clipboardText = t } }");
        QVERIFY(obj);
        QCOMPARE(obj->property("pid").toLongLong(), QCoreApplication::applicationPid());
        QMetaObject::invokeMethod(obj.get(), "copy", Q_ARG(QVariant, QStringLiteral("xyz")));
        auto *qs = engine.singletonInstance<QuickshellGlobal *>("Quickshell", "Quickshell");
        QCOMPARE(qs->clipboardText(), QStringLiteral("xyz"));
    }

    void execDetachedRoutesLock()
    {
        int locks = 0;
        auto old = CommandRouter::setLockAction([&locks] { ++locks; });
        // Falha de asserção não pode deixar a ação de teste (nem o LockWorkStation real) instalada.
        const auto restore = qScopeGuard([&old] { CommandRouter::setLockAction(old); });
        {
            QQmlEngine engine;
            auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                      "QtObject { Component.onCompleted: Quickshell.execDetached(['loginctl', 'lock-session']) }");
            QVERIFY(obj);
            QCOMPARE(locks, 0); // despacho é enfileirado
            QTRY_COMPARE(locks, 1);
        }
    }

    void lazyLoaderLifecycle()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "LazyLoader { QtObject { property int x: 7 } }");
        QVERIFY(obj);
        QVERIFY(!obj->property("item").value<QObject *>());
        obj->setProperty("active", true);
        auto *item = obj->property("item").value<QObject *>();
        QVERIFY(item);
        QCOMPARE(item->property("x").toInt(), 7);
        obj->setProperty("active", false);
        QVERIFY(!obj->property("item").value<QObject *>());

        obj->setProperty("activeAsync", true);
        QTRY_VERIFY(obj->property("item").value<QObject *>());
        QVERIFY(obj->property("active").toBool());
        QVERIFY(!obj->property("loading").toBool());
        QCoreApplication::processEvents();
    }

    void shellRootScopePersistent()
    {
        QQmlEngine engine;
        auto obj = create(engine, "import QtQml\nimport Quickshell\n"
                                  "ShellRoot { id: root; settings.watchFiles: false; property bool got: false;"
                                  " Scope { PersistentProperties { reloadableId: 'x'; property int a: 1;"
                                  "  onLoaded: root.got = true } } }");
        QVERIFY(obj);
        QVERIFY(obj->property("got").toBool());
        auto *settings = obj->property("settings").value<QObject *>();
        QVERIFY(settings);
        QCOMPARE(settings->property("watchFiles").toBool(), false);
    }
};

QTEST_MAIN(TstCore)
#include "tst_core.moc"
