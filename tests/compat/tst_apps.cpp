// Apps do launcher (compat/io/launchsystem.*, compat/core/desktopentries.*): só com o
// FakeLaunchSystem injetado. Nenhum teste enumera o Iniciar real nem abre app.
#include "core/desktopentries.h"
#include "core/models.h"
#include "io/launchsystem.h"
#include "io/launchsystem_fake.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_IoPlugin)

namespace {

const QString kCalc = QStringLiteral("Microsoft.WindowsCalculator_8wekyb3d8bbwe!App");
const QString kCode = QStringLiteral("{6D809377-6AF0-444B-8957-A3773F02200E}\\Microsoft VS Code\\Code.exe");
const QString kNote = QStringLiteral("{1AC14E77-02E7-4E5D-B744-2EB1AE5198B7}\\notepad.exe");

AppInfo app(const QString &id, const QString &name, const QString &exec = {}, const QString &cls = {})
{
    AppInfo a;
    a.id = id;
    a.name = name;
    a.icon = id;
    a.execString = exec;
    a.startupClass = cls;
    return a;
}

QList<AppInfo> threeApps()
{
    return {app(kCode, QStringLiteral("Visual Studio Code"), QStringLiteral("C:\\Apps\\Code.exe"), QStringLiteral("code")),
            app(kCalc, QStringLiteral("Calculadora"), {}, kCalc),
            app(kNote, QStringLiteral("Bloco de Notas"), QStringLiteral("C:\\Windows\\notepad.exe"), QStringLiteral("notepad"))};
}

} // namespace

class TstApps : public QObject
{
    Q_OBJECT

    FakeLaunchSystem *m_fake = nullptr;

    FakeLaunchSystem *install()
    {
        auto f = std::make_unique<FakeLaunchSystem>();
        m_fake = f.get();
        ILaunchSystem::setInstanceForTest(std::move(f));
        return m_fake;
    }

    // Cria o catálogo e espera a primeira carga.
    static std::unique_ptr<DesktopEntries> loaded()
    {
        auto de = std::unique_ptr<DesktopEntries>(DesktopEntries::create(nullptr, nullptr));
        QSignalSpy spy(de.get(), &DesktopEntries::loaded);
        if (!spy.wait(5000) && spy.isEmpty())
            qWarning("carga não chegou");
        return de;
    }

    static DesktopEntry *entry(DesktopEntries *de, const QString &id)
    {
        return de->byId(id);
    }

private slots:
    void init() { install(); }

    void cleanup()
    {
        // Espera cargas pendentes antes de trocar o falso (o trabalho segura um shared_ptr).
        QThreadPool::globalInstance()->waitForDone(10000);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        ILaunchSystem::setInstanceForTest(nullptr);
        m_fake = nullptr;
    }

    void appClassForExeAndAumid()
    {
        QCOMPARE(appClassFor(QStringLiteral("C:/Apps/Code.exe"), QString()), QStringLiteral("code"));
        QCOMPARE(appClassFor(QStringLiteral("C:\\X\\Code.exe"), QString()), QStringLiteral("code"));
        QCOMPARE(appClassFor(QString(), kCalc), kCalc);
        QCOMPARE(appClassFor(QStringLiteral("C:/Apps/Code.exe"), kCalc), kCalc);
        QCOMPARE(appClassFor(QString(), QString()), QString());
    }

    void catalogLoadsFakeApps()
    {
        m_fake->apps = threeApps();
        auto de = loaded();
        QCOMPARE(de->applications()->values().size(), 3);
        QCOMPARE(m_fake->enumerateCount.load(), 1);
        // Ordenados por nome.
        QCOMPARE(de->applications()->values().at(0)->property("name").toString(), QStringLiteral("Bloco de Notas"));
        QCOMPARE(de->applications()->values().at(2)->property("name").toString(), QStringLiteral("Visual Studio Code"));
    }

    void entryPropertiesMatchQuickshell()
    {
        m_fake->apps = threeApps();
        m_fake->apps[0].comment = QStringLiteral("Editor");
        m_fake->apps[0].keywords = {QStringLiteral("ide")};
        auto de = loaded();
        DesktopEntry *e = entry(de.get(), kCode);
        QVERIFY(e);
        QCOMPARE(e->property("id").toString(), kCode);
        QCOMPARE(e->property("name").toString(), QStringLiteral("Visual Studio Code"));
        QCOMPARE(e->property("icon").toString(), kCode);
        QCOMPARE(e->property("execString").toString(), QStringLiteral("C:\\Apps\\Code.exe"));
        QCOMPARE(e->property("startupClass").toString(), QStringLiteral("code"));
        QCOMPARE(e->property("comment").toString(), QStringLiteral("Editor"));
        QCOMPARE(e->property("keywords").toStringList(), QStringList{QStringLiteral("ide")});
        QCOMPARE(e->property("runInTerminal").toBool(), false);
        QCOMPARE(e->property("noDisplay").toBool(), false);
        QVERIFY(e->property("categories").toStringList().isEmpty());
        QCOMPARE(e->property("command").toStringList(),
                 (QStringList{QStringLiteral("explorer.exe"), QStringLiteral("shell:AppsFolder\\") + kCode}));
    }

    // O AppEntry do Caelestia liga o sinal de notificação de cada uma destas.
    void appEntryPropertiesHaveNotifySignals()
    {
        const QMetaObject &mo = DesktopEntry::staticMetaObject;
        for (const char *name : {"name", "comment", "execString", "startupClass", "genericName", "categories", "keywords"}) {
            const int i = mo.indexOfProperty(name);
            QVERIFY2(i >= 0, name);
            QVERIFY2(mo.property(i).hasNotifySignal(), name);
        }
    }

    void duplicateAndNamelessAppsDropped()
    {
        m_fake->apps = threeApps();
        m_fake->apps << app(kCode, QStringLiteral("Visual Studio Code (2)"))
                     << app(QStringLiteral("Sem.Nome!App"), QString());
        auto de = loaded();
        QCOMPARE(de->applications()->values().size(), 3);
        QVERIFY(!de->byId(QStringLiteral("Sem.Nome!App")));
    }

    void executeOpensAppsFolderLater()
    {
        m_fake->apps = threeApps();
        auto de = loaded();
        DesktopEntry *e = entry(de.get(), kCalc);
        QVERIFY(e);
        e->execute();
        QVERIFY(m_fake->calls.isEmpty());
        QCoreApplication::processEvents();
        QCOMPARE(m_fake->calls, QStringList{QStringLiteral("open shell:AppsFolder\\") + kCalc + QStringLiteral("||")});
    }

    void enumerationRunsOffMainThread()
    {
        m_fake->apps = threeApps();
        m_fake->enumerateDelayMs = 3000;
        QElapsedTimer t;
        t.start();
        auto de = std::unique_ptr<DesktopEntries>(DesktopEntries::create(nullptr, nullptr));
        de->refresh();
        QVERIFY2(t.elapsed() < 200, qPrintable(QStringLiteral("%1 ms").arg(t.elapsed())));
        QCOMPARE(de->applications()->values().size(), 0);
        QTRY_COMPARE_WITH_TIMEOUT(de->applications()->values().size(), 3, 5000);
    }

    void refreshCoalescesWhileInFlight()
    {
        m_fake->apps = threeApps();
        m_fake->enumerateDelayMs = 300;
        auto de = std::unique_ptr<DesktopEntries>(DesktopEntries::create(nullptr, nullptr));
        QSignalSpy spy(de.get(), &DesktopEntries::loaded);
        de->refresh();
        de->refresh();
        de->refresh();
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 5000);
        QTest::qWait(700); // nenhuma terceira carga
        QCOMPARE(m_fake->enumerateCount.load(), 2);
        QCOMPARE(spy.count(), 2);
    }

    void refreshKeepsObjectsForSameIds()
    {
        m_fake->apps = threeApps();
        auto de = loaded();
        QPointer<DesktopEntry> code = de->byId(kCode);
        QPointer<DesktopEntry> calc = de->byId(kCalc);
        QPointer<DesktopEntry> note = de->byId(kNote);
        QVERIFY(code && calc && note);

        m_fake->apps = threeApps();
        m_fake->apps[1].name = QStringLiteral("Calculadora 2");
        m_fake->apps.removeAt(2); // notepad sai
        QSignalSpy spy(de.get(), &DesktopEntries::loaded);
        de->refresh();
        QVERIFY(spy.wait(5000));
        QCOMPARE(de->byId(kCode), code.data());
        QCOMPARE(de->byId(kCalc), calc.data());
        QCOMPARE(calc->property("name").toString(), QStringLiteral("Calculadora 2"));
        QVERIFY(!de->byId(kNote));
        QCOMPARE(de->applications()->values().size(), 2);
        QVERIFY(!de->applications()->values().contains(note.data()));
        QTRY_VERIFY(note.isNull()); // deleteLater
    }

    void heuristicLookupMatchesClassIdAndName()
    {
        m_fake->apps = threeApps();
        auto de = loaded();
        DesktopEntry *code = de->byId(kCode);
        QVERIFY(code);
        QCOMPARE(de->heuristicLookup(QStringLiteral("code")), code);
        QCOMPARE(de->heuristicLookup(QStringLiteral("CODE")), code);
        QCOMPARE(de->heuristicLookup(kCode), code);
        QCOMPARE(de->heuristicLookup(QStringLiteral("visual studio code")), code);
        QCOMPARE(de->heuristicLookup(kCalc), de->byId(kCalc));
        QCOMPARE(de->heuristicLookup(QStringLiteral("Calculadora")), de->byId(kCalc));
        QVERIFY(!de->heuristicLookup(QStringLiteral("nada")));
        QVERIFY(!de->heuristicLookup(QString()));
    }

    void byIdReturnsEntry()
    {
        m_fake->apps = threeApps();
        auto de = loaded();
        DesktopEntry *e = de->byId(kNote);
        QVERIFY(e);
        QCOMPARE(e->property("name").toString(), QStringLiteral("Bloco de Notas"));
        QVERIFY(!de->byId(QStringLiteral("nao.existe")));
    }

    // Num processo de teste nada constrói o ILaunchSystem real: nem a volta à escolha
    // normal (setInstanceForTest(nullptr)), nem o marcador TAMASHI2_TESTING (CMake).
    void testProcessNeverBuildsReal()
    {
        QVERIFY(qEnvironmentVariableIsSet("TAMASHI2_TESTING"));
        ILaunchSystem::setInstanceForTest(nullptr);
        m_fake = nullptr;
        ILaunchSystem &sys = ILaunchSystem::instance();
        QVERIFY(dynamic_cast<FakeLaunchSystem *>(&sys));
        QVERIFY(sys.startMenuFolders().isEmpty());
        QCOMPARE(realLaunchSystemsCreated(), 0);
    }

    // O id vem do sistema: o QML não troca (byId e execute usam o original).
    void idIsReadOnly()
    {
        m_fake->apps = threeApps();
        auto de = loaded();
        DesktopEntry *e = de->byId(kCalc);
        QVERIFY(e);
        const QMetaProperty p = e->metaObject()->property(e->metaObject()->indexOfProperty("id"));
        QVERIFY(p.isValid());
        QVERIFY(!p.isWritable());
        QVERIFY(!e->setProperty("id", QStringLiteral("C:\\evil.exe")));
        QCOMPARE(e->property("id").toString(), kCalc);
        QCOMPARE(de->byId(kCalc), e);

        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\nQtObject { property QtObject entry\n"
                  "  function poke(): bool { try { entry.id = \"x\"; } catch (e) { return true; } return false; } }\n",
                  QUrl(QStringLiteral("file:///tst_apps/ro.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        obj->setProperty("entry", QVariant::fromValue<QObject *>(e));
        bool threw = false;
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "poke", Q_RETURN_ARG(bool, threw)));
        QVERIFY(threw);
        QCOMPARE(e->property("id").toString(), kCalc);
        e->execute();
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open shell:AppsFolder\\") + kCalc + QStringLiteral("||")});
    }

    // Id com aspas quebraria a linha de comando do explorer.exe (launch.cpp, elevado).
    void quotedIdsDropped()
    {
        m_fake->apps = threeApps();
        m_fake->apps << app(QStringLiteral("C:\\a\" & calc.exe"), QStringLiteral("Mau"));
        auto de = loaded();
        QCOMPARE(de->applications()->values().size(), 3);
        QVERIFY(!de->heuristicLookup(QStringLiteral("Mau")));
    }

    // Plano B do real (.lnk): o item abre o próprio atalho, não o shell:AppsFolder.
    void entryWithTargetOpensTarget()
    {
        const QString lnk = QStringLiteral("C:\\Users\\u\\Start Menu\\Programs\\Foo.lnk");
        AppInfo a = app(lnk, QStringLiteral("Foo"), QStringLiteral("C:\\Foo\\foo.exe"), QStringLiteral("foo"));
        a.target = lnk;
        m_fake->apps = {a};
        auto de = loaded();
        DesktopEntry *e = de->byId(lnk);
        QVERIFY(e);
        QCOMPARE(e->property("command").toStringList(), (QStringList{QStringLiteral("explorer.exe"), lnk}));
        e->execute();
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls, QStringList{QStringLiteral("open ") + lnk + QStringLiteral("||")});
    }

    void targetFromFakeJson()
    {
        const QList<AppInfo> apps = appsFromJson(R"([{"id":"a!App","name":"A"},{"id":"C:/x.lnk","name":"X","target":"C:/x.lnk"}])");
        QCOMPARE(apps.size(), 2);
        QVERIFY(apps[0].target.isEmpty());
        QCOMPARE(apps[1].target, QStringLiteral("C:/x.lnk"));
    }

    // A primeira carga entra de uma vez: um valuesChanged e um reset, nenhuma inserção por item.
    void firstLoadIsOneBatch()
    {
        m_fake->apps = threeApps();
        m_fake->enumerateDelayMs = 100;
        auto de = std::unique_ptr<DesktopEntries>(DesktopEntries::create(nullptr, nullptr));
        ObjectModel *model = de->applications();
        QSignalSpy values(model, &ObjectModel::valuesChanged);
        QSignalSpy resets(model, &QAbstractItemModel::modelReset);
        QSignalSpy inserts(model, &QAbstractItemModel::rowsInserted);
        QSignalSpy spy(de.get(), &DesktopEntries::loaded);
        QVERIFY(spy.wait(5000));
        QCOMPARE(model->values().size(), 3);
        QCOMPARE(values.count(), 1);
        QCOMPARE(resets.count(), 1);
        QCOMPARE(inserts.count(), 0);
        QCOMPARE(model->values().at(0)->property("name").toString(), QStringLiteral("Bloco de Notas"));
    }

    void qmlSeesDesktopEntries()
    {
        m_fake->apps = threeApps();
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\nimport Quickshell\n"
                  "QtObject {\n"
                  "  readonly property int count: DesktopEntries.applications.values.length\n"
                  "  readonly property string first: count > 0 ? DesktopEntries.applications.values[0].name : \"\"\n"
                  "  readonly property string codeIcon: count > 0 ? (DesktopEntries.heuristicLookup(\"code\")?.icon ?? \"\") : \"\"\n"
                  "  readonly property bool none: DesktopEntries.heuristicLookup(\"nada\") === null\n"
                  "  function run(): void { DesktopEntries.byId(\"" + kCalc.toUtf8() + "\").execute(); }\n"
                  "}\n",
                  QUrl(QStringLiteral("file:///tst_apps/inline.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        QTRY_COMPARE_WITH_TIMEOUT(obj->property("count").toInt(), 3, 5000);
        QCOMPARE(obj->property("first").toString(), QStringLiteral("Bloco de Notas"));
        QCOMPARE(obj->property("codeIcon").toString(), kCode);
        QVERIFY(obj->property("none").toBool());
        QVERIFY(QMetaObject::invokeMethod(obj.get(), "run"));
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls.size(), 1);
    }
};

QTEST_MAIN(TstApps)
#include "tst_apps.moc"
