// Janelas do Windows no lugar do stub do Hyprland (compat/stubs/hyprland/windowsystem.*,
// hyprdispatch.*, hyprbackend.*, Hyprland.qml): só com o FakeWindowSystem injetado.
// Nenhum teste lê janelas reais nem foca/fecha/fixa janela de verdade.
#include "hyprbackend.h"
#include "hyprdispatch.h"
#include "windowsystem.h"
#include "windowsystem_fake.h"
#include "virtualdesktops.h"
#include "virtualdesktops_fake.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QThreadPool>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_HyprlandPlugin)

Q_DECLARE_METATYPE(WindowTraits)

namespace {

constexpr quintptr kCode = 0x1a2b;
constexpr quintptr kNote = 0x3c4d;
constexpr quintptr kOwn = 0x5e6f;
constexpr quintptr kDesk = 0x7a8b;

WindowInfo win(quintptr hwnd, const QString &title, const QString &cls, QRect rect = {10, 20, 800, 600})
{
    WindowInfo w;
    w.hwnd = hwnd;
    w.title = title;
    w.cls = cls;
    w.exePath = QStringLiteral("C:\\Apps\\%1.exe").arg(cls);
    w.pid = quint32(hwnd & 0xffff);
    w.rect = rect;
    w.monitor = QStringLiteral("FAKE-1");
    return w;
}

QList<WindowInfo> twoWindows()
{
    return {win(kCode, QStringLiteral("main.cpp - Code"), QStringLiteral("code")),
            win(kNote, QStringLiteral("notas.txt - Bloco de Notas"), QStringLiteral("notepad"), {100, 50, 640, 480})};
}

WindowTraits listed()
{
    WindowTraits t;
    t.visible = true;
    t.titleEmpty = false;
    return t;
}

} // namespace

class TstHyprland : public QObject
{
    Q_OBJECT

    FakeWindowSystem *m_fake = nullptr;

    // Instala um falso e espera a primeira varredura do backend novo.
    std::unique_ptr<HyprBackend> backend(const QList<WindowInfo> &wins, quintptr fg = 0, int delayMs = 0)
    {
        auto f = std::make_unique<FakeWindowSystem>();
        f->windows = wins;
        f->fg = fg;
        f->workAreas.insert(QStringLiteral("FAKE-1"), QRect(0, 0, 1920, 1040)); // só importa com tiling
        f->ownHwnds = {kOwn};
        f->desktopHwnds = {kDesk};
        f->snapshotDelayMs = delayMs;
        m_fake = f.get();
        HyprBackend::setSystemsForTest(std::move(f));
        auto b = std::make_unique<HyprBackend>(nullptr);
        if (delayMs == 0) {
            QSignalSpy spy(b.get(), &HyprBackend::snapshotApplied);
            if (!spy.wait(5000) && spy.isEmpty())
                qWarning("primeira varredura não chegou");
        }
        return b;
    }

    // Um "WinEvent" e espera a varredura que ele pede.
    bool rescan(HyprBackend *b)
    {
        QSignalSpy spy(b, &HyprBackend::snapshotApplied);
        m_fake->emitChanged();
        return spy.wait(5000) || !spy.isEmpty();
    }

    static QVariantMap windowAt(HyprBackend *b, int i) { return b->windows().at(i).toMap(); }

    FakeVirtualDesktopSystem *m_vd = nullptr;
    static QString did(int i) { return FakeVirtualDesktopSystem::fakeDesktopId(i); }

    // Janelas e n áreas falsas (a atual = `current`); espera a primeira varredura e, com a
    // API disponível, a lista de áreas.
    std::unique_ptr<HyprBackend> backendVd(const QList<WindowInfo> &wins, int n, int current, bool available = true)
    {
        auto f = std::make_unique<FakeWindowSystem>();
        f->windows = wins;
        f->fg = kCode;
        m_fake = f.get();
        auto d = std::make_unique<FakeVirtualDesktopSystem>();
        d->desktops = FakeVirtualDesktopSystem::makeDesktops(n);
        d->current = n > 0 ? d->desktops.at(current).id : QString();
        d->isAvailable = available;
        m_vd = d.get();
        HyprBackend::setSystemsForTest(std::move(f), std::move(d));
        auto b = std::make_unique<HyprBackend>(nullptr);
        QSignalSpy spy(b.get(), &HyprBackend::snapshotApplied);
        if (!spy.wait(5000) && spy.isEmpty())
            qWarning("primeira varredura não chegou");
        if (available && !QTest::qWaitFor([&] { return b->workspaces().size() == n; }, 5000))
            qWarning("lista de áreas não chegou");
        return b;
    }

    static QList<int> workspaceIds(HyprBackend *b)
    {
        QList<int> ids;
        for (const QVariant &v : b->workspaces())
            ids << v.toMap().value(QStringLiteral("id")).toInt();
        return ids;
    }

private slots:
    // O último dono solto numa thread do pool (a varredura) não destrói o sistema ali: o
    // delete vai para a thread principal.
    void windowSystemDeletedOnMainThread()
    {
        struct Probe : FakeWindowSystem
        {
            QThread **where;
            explicit Probe(QThread **w) : where(w) {}
            ~Probe() override { *where = QThread::currentThread(); }
        };
        QThread *deletedOn = nullptr;
        std::shared_ptr<IWindowSystem> sp = shareOnMainThread(std::make_unique<Probe>(&deletedOn));
        QThread *t = QThread::create([held = std::move(sp)]() mutable { held.reset(); });
        t->start();
        QVERIFY(t->wait(5000));
        delete t;
        QVERIFY(deletedOn == nullptr); // ainda não: enfileirado para a thread principal
        QTRY_VERIFY(deletedOn != nullptr);
        QCOMPARE(deletedOn, QThread::currentThread());

        // Na própria thread principal: na hora.
        deletedOn = nullptr;
        std::shared_ptr<IWindowSystem> sp2 = shareOnMainThread(std::make_unique<Probe>(&deletedOn));
        sp2.reset();
        QCOMPARE(deletedOn, QThread::currentThread());
    }

    void cleanup()
    {
        QThreadPool::globalInstance()->waitForDone(10000);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        m_fake = nullptr;
        m_vd = nullptr;
        HyprBackend::setTilingAllowed(false);
        HyprBackend::setOwnWorkspacesAllowed(true); // padrão dos testes: como no takeover
        HyprBackend::setTilingRulesPathForTest(QString());
    }

    void initTestCase()
    {
        HyprBackend::setOwnWorkspacesAllowed(true);
    }

    void vdApiForBuild_data()
    {
        QTest::addColumn<int>("build");
        QTest::addColumn<int>("api");
        QTest::newRow("19045 (Win10)") << 19045 << int(VdApi::None);
        QTest::newRow("22000 (Win11 21H2)") << 22000 << int(VdApi::None);
        QTest::newRow("22621") << 22621 << int(VdApi::Win11_22H2);
        QTest::newRow("22631") << 22631 << int(VdApi::Win11_22H2);
        QTest::newRow("26099") << 26099 << int(VdApi::Win11_22H2);
        QTest::newRow("26100") << 26100 << int(VdApi::Win11_24H2);
        QTest::newRow("26300") << 26300 << int(VdApi::Win11_24H2);
    }

    void vdApiForBuild()
    {
        QFETCH(int, build);
        QFETCH(int, api);
        QCOMPARE(int(::vdApiForBuild(build)), api);
    }

    void testProcessNeverBuildsRealDesktops()
    {
        std::unique_ptr<IVirtualDesktopSystem> s = IVirtualDesktopSystem::create();
        QVERIFY(dynamic_cast<FakeVirtualDesktopSystem *>(s.get()));
        QVERIFY(!s->available()); // sem TAMASHI2_FAKE_DESKTOPS
        QCOMPARE(realVirtualDesktopSystemsCreated(), 0);
    }

    void workspacesFromDesktops()
    {
        auto f = std::make_unique<FakeWindowSystem>();
        auto d = std::make_unique<FakeVirtualDesktopSystem>();
        d->desktops = FakeVirtualDesktopSystem::makeDesktops(3);
        d->desktops[0].name = QStringLiteral("Trabalho");
        d->current = d->desktops.at(1).id;
        HyprBackend::setSystemsForTest(std::move(f), std::move(d));
        HyprBackend b(nullptr);
        QTRY_COMPARE(workspaceIds(&b), (QList<int>{1, 2, 3}));
        QCOMPARE(b.activeWorkspace(), 2);
        QCOMPARE(b.workspaces().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Trabalho"));
        QCOMPARE(b.workspaces().at(1).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("2"));
        QCOMPARE(b.workspaces().at(2).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("3"));
    }

    void windowsMapToTheirDesktop()
    {
        QList<WindowInfo> wins = twoWindows();
        wins[0].desktopId = did(2).toLower(); // GUID sem diferença de caixa
        auto b = backendVd(wins, 3, 1);
        QTRY_COMPARE(windowAt(b.get(), 0).value(QStringLiteral("workspace")).toInt(), 3);
        QCOMPARE(windowAt(b.get(), 1).value(QStringLiteral("workspace")).toInt(), 2); // sem id: a ativa
    }

    void unknownBuildFallsBackToOneWorkspace()
    {
        QList<WindowInfo> wins = twoWindows();
        wins[0].desktopId = did(2);
        auto b = backendVd(wins, 3, 1, false);
        QTest::qWait(100);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1}));
        QCOMPARE(b->workspaces().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("1"));
        QCOMPARE(b->activeWorkspace(), 1);
        QCOMPARE(windowAt(b.get(), 0).value(QStringLiteral("workspace")).toInt(), 1);
        QCOMPARE(windowAt(b.get(), 1).value(QStringLiteral("workspace")).toInt(), 1);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("workspace 2")));
        QVERIFY(!b->dispatch(QStringLiteral("workspace 2")));
        QVERIFY(m_vd->calls.isEmpty());
    }

    void dispatchWorkspaceSwitches()
    {
        auto b = backendVd(twoWindows(), 3, 0);
        QSignalSpy raw(b.get(), &HyprBackend::rawEvent);
        QVERIFY(b->dispatch(QStringLiteral("workspace 3")));
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("switch ") + did(2)}));
        QTRY_COMPARE(b->activeWorkspace(), 3);
        bool sawWorkspace = false;
        for (const QList<QVariant> &e : raw)
            if (e.at(0).toString() == QLatin1String("workspace") && e.at(1).toString() == QLatin1String("3"))
                sawWorkspace = true;
        QVERIFY(sawWorkspace);
    }

    void workspaceCreatesOnDemand()
    {
        auto b = backendVd(twoWindows(), 2, 0);
        QVERIFY(b->dispatch(QStringLiteral("workspace 4")));
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("create 4")})); // alvo total
        QTRY_COMPARE(m_vd->calls, (QStringList{QStringLiteral("create 4"), QStringLiteral("switch ") + did(3)}));
        QTRY_COMPARE(b->activeWorkspace(), 4);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1, 2, 3, 4}));
    }

    void workspaceBeyondCapIgnored()
    {
        auto b = backendVd(twoWindows(), 3, 0);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("workspace 11")));
        QVERIFY(!b->dispatch(QStringLiteral("workspace 11")));
        QVERIFY(!b->dispatch(QStringLiteral("workspace 99")));
        QVERIFY(!b->dispatch(QStringLiteral("movetoworkspace 14,address:0x1a2b")));
        QTest::qWait(50);
        QVERIFY(m_vd->calls.isEmpty());
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1, 2, 3}));
    }

    void relativeWorkspaceClamps()
    {
        auto b = backendVd(twoWindows(), 3, 2);
        QCOMPARE(b->activeWorkspace(), 3);
        b->dispatch(QStringLiteral("workspace r+1")); // na última: nada, e nunca cria
        QTest::qWait(50);
        QVERIFY(m_vd->calls.isEmpty());
        QVERIFY(b->dispatch(QStringLiteral("workspace r-1")));
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("switch ") + did(1)}));
        QTRY_COMPARE(b->activeWorkspace(), 2);
        m_vd->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace r-5"))); // limita a 1
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("switch ") + did(0)}));
    }

    void moveToWorkspaceMovesAndFollows()
    {
        auto b = backendVd(twoWindows(), 3, 0);
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x1a2b")));
        QCOMPARE(m_vd->calls,
                 (QStringList{QStringLiteral("move 0x1a2b ") + did(1), QStringLiteral("switch ") + did(1)}));
        QTRY_COMPARE(b->activeWorkspace(), 2);
        m_vd->calls.clear();
        QVERIFY(!b->dispatch(QStringLiteral("movetoworkspace 2,address:0xdead"))); // desconhecida
        // Sem endereço = a ativa; área nova criada antes de mover.
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 5")));
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("create 5")}));
        QTRY_COMPARE(m_vd->calls, (QStringList{QStringLiteral("create 5"), QStringLiteral("move 0x1a2b ") + did(4),
                                               QStringLiteral("switch ") + did(4)}));
        QTRY_COMPARE(b->activeWorkspace(), 5);
    }

    void vdCanCreate_data()
    {
        QTest::addColumn<int>("build");
        QTest::addColumn<bool>("can");
        QTest::addColumn<int>("layout53F5");
        QTest::addColumn<int>("layoutA317");
        const int ro = int(VdLayout::ReadOnly), l22 = int(VdLayout::Layout22H2), l24 = int(VdLayout::Layout24H2);
        QTest::newRow("19045") << 19045 << false << ro << ro;
        QTest::newRow("22621") << 22621 << true << l22 << l22;
        QTest::newRow("22631") << 22631 << true << l22 << l22;
        QTest::newRow("26100") << 26100 << true << l24 << ro;
        QTest::newRow("26200") << 26200 << true << l24 << ro;
        QTest::newRow("26300") << 26300 << true << l24 << ro; // sonda de 25/11: create + remove ok
    }

    void vdCanCreate()
    {
        QFETCH(int, build);
        QFETCH(bool, can);
        QFETCH(int, layout53F5);
        QFETCH(int, layoutA317);
        QCOMPARE(::vdCanCreate(build), can);
        QCOMPARE(int(vdLayoutFor(build, VdIid::Iid53F5)), layout53F5);
        QCOMPARE(int(vdLayoutFor(build, VdIid::IidA317)), layoutA317);
        QCOMPARE(int(vdLayoutFor(build, VdIid::Other)), int(VdLayout::ReadOnly));
    }

    void createRefusedOnUnverifiedBuild()
    {
        auto f = std::make_unique<FakeWindowSystem>();
        f->windows = twoWindows();
        f->fg = kCode;
        m_fake = f.get();
        auto d = std::make_unique<FakeVirtualDesktopSystem>();
        d->desktops = FakeVirtualDesktopSystem::makeDesktops(2);
        d->current = d->desktops.at(0).id;
        d->createAllowed = false;
        m_vd = d.get();
        HyprBackend::setSystemsForTest(std::move(f), std::move(d));
        HyprBackend b(nullptr);
        QTRY_COMPARE(workspaceIds(&b), (QList<int>{1, 2}));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("recusado")));
        QVERIFY(!b.dispatch(QStringLiteral("workspace 4")));
        QVERIFY(!b.dispatch(QStringLiteral("movetoworkspace 2,address:0x1a2b"))); // mover também não
        QVERIFY(b.dispatch(QStringLiteral("workspace 2"))); // trocar continua
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("switch ") + did(1)}));
        QTRY_COMPARE(b.activeWorkspace(), 2);
        QCOMPARE(workspaceIds(&b), (QList<int>{1, 2}));
    }

    void repeatedCreateUsesTarget()
    {
        auto b = backendVd(twoWindows(), 2, 0);
        m_vd->jobDelayMs = 100;
        QVERIFY(b->dispatch(QStringLiteral("workspace 10")));
        QVERIFY(b->dispatch(QStringLiteral("workspace 10"))); // mesmo alvo: junta
        QVERIFY(b->dispatch(QStringLiteral("workspace 9")));  // alvo menor: só muda o destino
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("create 10")}));
        QTRY_COMPARE(b->activeWorkspace(), 9);
        QCOMPARE(m_vd->desktops.size(), 10);
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("create 10"), QStringLiteral("switch ") + did(8)}));
    }

    void failedCreateExpiresPending()
    {
        auto b = backendVd(twoWindows(), 2, 0);
        m_vd->createCap = 2; // o "Explorer" não cria nada
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 4,address:0x1a2b")));
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("create 4")}));
        QTest::qWait(150);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1, 2}));
        // Depois o usuário cria áreas por fora: nada de switch/move surpresa.
        m_vd->desktops = FakeVirtualDesktopSystem::makeDesktops(4);
        m_vd->emitChanged();
        QTRY_COMPARE(workspaceIds(b.get()), (QList<int>{1, 2, 3, 4}));
        QTest::qWait(100);
        QCOMPARE(m_vd->calls, (QStringList{QStringLiteral("create 4")}));
        QCOMPARE(b->activeWorkspace(), 1);
    }

    void hungVirtualDesktopFallsBackToOneWorkspace()
    {
        auto b = backendVd(twoWindows(), 3, 0);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1, 2, 3}));
        m_vd->jobDelayMs = 3000;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem resposta")));
        QElapsedTimer t;
        t.start();
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QVERIFY2(t.elapsed() < 200, "a thread principal esperou pelo trabalho");
        QTest::qWait(1200);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1}));
        QCOMPARE(b->activeWorkspace(), 1);
        QCOMPARE(windowAt(b.get(), 0).value(QStringLiteral("workspace")).toInt(), 1);
        QTRY_COMPARE_WITH_TIMEOUT(workspaceIds(b.get()), (QList<int>{1, 2, 3}), 5000);
        QCOMPARE(b->activeWorkspace(), 2);
    }

    void qmlWorkspacesAndActivate()
    {
        auto f = std::make_unique<FakeWindowSystem>();
        f->windows = twoWindows();
        f->fg = kCode;
        auto d = std::make_unique<FakeVirtualDesktopSystem>();
        d->desktops = FakeVirtualDesktopSystem::makeDesktops(3);
        d->current = d->desktops.at(1).id;
        FakeVirtualDesktopSystem *vd = d.get();
        HyprBackend::setSystemsForTest(std::move(f), std::move(d));
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData(R"(
            import QtQml
            import Quickshell.Hyprland
            QtObject {
                property int count: Hyprland.workspaces.values.length
                property int focusedId: Hyprland.focusedWorkspace?.id ?? -1
                property int monitors: Hyprland.monitors.values.length
                property bool allMonitorsActive: Hyprland.monitors.values.every(m => m.activeWorkspace === Hyprland.focusedWorkspace)
                property int monitorIpcWs: Hyprland.focusedMonitor?.lastIpcObject.activeWorkspace?.id ?? -1
                property bool wsOnFocusedMonitor: Hyprland.workspaces.values.every(w => w.monitor === Hyprland.focusedMonitor)
                property int activeCount: Hyprland.workspaces.values.filter(w => w.active).length
                property int firstIpcId: Hyprland.workspaces.values[0]?.lastIpcObject.id ?? -1
                property var firstWs: Hyprland.workspaces.values[0] ?? null
                function activateFirst(): void { Hyprland.workspaces.values[0].activate(); }
            }
        )", QUrl(QStringLiteral("qrc:/tst_hyprland_ws.qml")));
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QTRY_COMPARE(o->property("count").toInt(), 3);
        QTRY_COMPARE(o->property("focusedId").toInt(), 2);
        QVERIFY(o->property("monitors").toInt() >= 1);
        QVERIFY(o->property("allMonitorsActive").toBool());
        QCOMPARE(o->property("monitorIpcWs").toInt(), 2);
        QVERIFY(o->property("wsOnFocusedMonitor").toBool());
        QCOMPARE(o->property("activeCount").toInt(), 1);
        QCOMPARE(o->property("firstIpcId").toInt(), 1);
        QObject *first = o->property("firstWs").value<QObject *>();
        QVERIFY(first);

        QMetaObject::invokeMethod(o.get(), "activateFirst");
        QTRY_COMPARE(vd->calls, (QStringList{QStringLiteral("switch ") + did(0)}));
        QTRY_COMPARE(o->property("focusedId").toInt(), 1);
        QVERIFY(o->property("allMonitorsActive").toBool());
        QCOMPARE(o->property("monitorIpcWs").toInt(), 1);
        QCOMPARE(o->property("firstWs").value<QObject *>(), first); // reaproveitado pelo id
    }

    void isListedWindow_data()
    {
        QTest::addColumn<WindowTraits>("traits");
        QTest::addColumn<bool>("expected");
        QTest::newRow("comum") << listed() << true;
        WindowTraits t = listed();
        t.visible = false;
        QTest::newRow("invisível") << t << false;
        t = listed();
        t.toolWindow = true;
        QTest::newRow("ferramenta") << t << false;
        t.appWindow = true;
        QTest::newRow("ferramenta com WS_EX_APPWINDOW") << t << true;
        t = listed();
        t.owned = true;
        QTest::newRow("dona") << t << false;
        t = listed();
        t.titleEmpty = true;
        QTest::newRow("sem título") << t << false;
        t = listed();
        t.ownProcess = true;
        QTest::newRow("próprio processo") << t << false;
        t = listed();
        t.shellWindow = true;
        QTest::newRow("Progman") << t << false;
        t = listed();
        t.cloak = kCloakedApp;
        QTest::newRow("cloak de app") << t << false;
        t = listed();
        t.cloak = kCloakedInherited;
        QTest::newRow("cloak herdado") << t << false;
        t = listed();
        t.cloak = kCloakedShell;
        t.onCurrentDesktop = false;
        QTest::newRow("cloak de shell em outra área") << t << true;
        t.onCurrentDesktop = true;
        QTest::newRow("cloak de shell na atual") << t << false;
    }

    void isListedWindow()
    {
        QFETCH(WindowTraits, traits);
        QFETCH(bool, expected);
        QCOMPARE(::isListedWindow(traits), expected);
    }

    void parseDispatch_data()
    {
        QTest::addColumn<QString>("request");
        QTest::addColumn<int>("kind");
        QTest::addColumn<int>("number");
        QTest::addColumn<qulonglong>("window");
        QTest::addColumn<QString>("arg");
        QTest::newRow("workspace 3") << "workspace 3" << int(HyprDispatch::Workspace) << 3 << 0ull << "3";
        QTest::newRow("workspace r+1") << "workspace r+1" << int(HyprDispatch::WorkspaceRelative) << 1 << 0ull << "r+1";
        QTest::newRow("workspace r-1") << "workspace r-1" << int(HyprDispatch::WorkspaceRelative) << -1 << 0ull << "r-1";
        QTest::newRow("movetoworkspace com janela")
            << "movetoworkspace 4,address:0x1a2b" << int(HyprDispatch::MoveToWorkspace) << 4 << 0x1a2bull
            << "4,address:0x1a2b";
        QTest::newRow("movetoworkspace ativa") << "movetoworkspace 4" << int(HyprDispatch::MoveToWorkspace) << 4 << 0ull << "4";
        QTest::newRow("killwindow") << "killwindow address:0x1a2b" << int(HyprDispatch::KillWindow) << 0 << 0x1a2bull
                                    << "address:0x1a2b";
        QTest::newRow("focuswindow") << "focuswindow address:0x1a2b" << int(HyprDispatch::FocusWindow) << 0 << 0x1a2bull
                                     << "address:0x1a2b";
        QTest::newRow("minimizewindow") << "minimizewindow address:0x1a2b" << int(HyprDispatch::MinimizeWindow) << 0
                                        << 0x1a2bull << "address:0x1a2b";
        QTest::newRow("minimizewindow sem endereço") << "minimizewindow" << int(HyprDispatch::Unknown) << 0 << 0ull << "";
        QTest::newRow("pin") << "pin address:0x1a2b" << int(HyprDispatch::Pin) << 0 << 0x1a2bull << "address:0x1a2b";
        QTest::newRow("togglefloating") << "togglefloating address:0x1a2b" << int(HyprDispatch::ToggleFloating) << 0
                                        << 0x1a2bull << "address:0x1a2b";
        QTest::newRow("togglespecialworkspace") << "togglespecialworkspace special" << int(HyprDispatch::ToggleSpecial)
                                                << 0 << 0ull << "special";
        QTest::newRow("killwindow sem endereço") << "killwindow" << int(HyprDispatch::Unknown) << 0 << 0ull << "";
        QTest::newRow("focuswindow sem endereço") << "focuswindow" << int(HyprDispatch::Unknown) << 0 << 0ull << "";
        QTest::newRow("pin sem endereço = ativa") << "pin" << int(HyprDispatch::Pin) << 0 << 0ull << "";
        QTest::newRow("togglefloating sem endereço") << "togglefloating" << int(HyprDispatch::ToggleFloating) << 0
                                                    << 0ull << "";
        QTest::newRow("dpms off") << "dpms off" << int(HyprDispatch::Dpms) << 0 << 0ull << "off";
        QTest::newRow("movewindow l") << "movewindow l" << int(HyprDispatch::MoveWindow) << 0 << 0ull << "l";
        QTest::newRow("movewindow d") << "movewindow d" << int(HyprDispatch::MoveWindow) << 3 << 0ull << "d";
        QTest::newRow("movewindow x") << "movewindow x" << int(HyprDispatch::Unknown) << 0 << 0ull << "x";
        QTest::newRow("movewindow sem direção") << "movewindow" << int(HyprDispatch::Unknown) << 0 << 0ull << "";
        QTest::newRow("workspace abc") << "workspace abc" << int(HyprDispatch::Unknown) << 0 << 0ull << "abc";
        QTest::newRow("lixo") << "lixo" << int(HyprDispatch::Unknown) << 0 << 0ull << "";
        QTest::newRow("endereço inválido") << "killwindow address:0xzz" << int(HyprDispatch::Unknown) << 0 << 0ull
                                           << "address:0xzz";
    }

    void parseDispatch()
    {
        QFETCH(QString, request);
        QFETCH(int, kind);
        QFETCH(int, number);
        QFETCH(qulonglong, window);
        QFETCH(QString, arg);
        const HyprDispatch d = ::parseDispatch(request);
        QCOMPARE(int(d.kind), kind);
        QCOMPARE(d.number, number);
        QCOMPARE(qulonglong(d.window), window);
        QCOMPARE(d.arg, arg);
    }

    void testProcessNeverBuildsReal()
    {
        QVERIFY(qEnvironmentVariableIsSet("TAMASHI2_TESTING"));
        // Sem setSystemsForTest pendente: o backend cai no create(), que tem de dar o falso.
        { HyprBackend b(nullptr); }
        QThreadPool::globalInstance()->waitForDone(10000);
        std::unique_ptr<IWindowSystem> s = IWindowSystem::create();
        QVERIFY(dynamic_cast<FakeWindowSystem *>(s.get()));
        QCOMPARE(realWindowSystemsCreated(), 0);
    }

    void windowsFromJsonReadsFakeList()
    {
        const QList<WindowInfo> l = windowsFromJson(R"([{"hwnd":"0x1a2b","title":"T","class":"code","pid":7,
            "rect":[1,2,3,4],"monitor":"M","minimized":true,"fullscreen":true,"topmost":true,"desktopId":"{D}"},
            {"hwnd":15,"title":"U","cls":"x"}])");
        QCOMPARE(l.size(), 2);
        QCOMPARE(qulonglong(l[0].hwnd), 0x1a2bull);
        QCOMPARE(l[0].cls, QStringLiteral("code"));
        QCOMPARE(l[0].rect, QRect(1, 2, 3, 4));
        QVERIFY(l[0].minimized && l[0].fullscreen && l[0].topmost);
        QCOMPARE(l[0].desktopId, QStringLiteral("{D}"));
        QCOMPARE(qulonglong(l[1].hwnd), 15ull);
        QCOMPARE(l[1].cls, QStringLiteral("x"));
    }

    void windowsFromSnapshot()
    {
        auto b = backend(twoWindows());
        QCOMPARE(b->windows().size(), 2);
        const QVariantMap w = windowAt(b.get(), 0);
        QCOMPARE(w.value("address").toString(), QStringLiteral("1a2b"));
        QCOMPARE(w.value("title").toString(), QStringLiteral("main.cpp - Code"));
        QCOMPARE(w.value("class").toString(), QStringLiteral("code"));
        QCOMPARE(w.value("initialClass").toString(), QStringLiteral("code"));
        QCOMPARE(w.value("initialTitle").toString(), QStringLiteral("main.cpp - Code"));
        QCOMPARE(w.value("at").toList(), (QVariantList{10, 20}));
        QCOMPARE(w.value("size").toList(), (QVariantList{800, 600}));
        QCOMPARE(w.value("workspace").toInt(), 1);
        QCOMPARE(w.value("monitor").toString(), QStringLiteral("FAKE-1"));
        QCOMPARE(w.value("fullscreen").toInt(), 0);
        QCOMPARE(w.value("floating").toBool(), true);
        QCOMPARE(w.value("pinned").toBool(), false);
        QCOMPARE(w.value("mapped").toBool(), true);
        QCOMPARE(w.value("hidden").toBool(), false);
        QCOMPARE(w.value("xwayland").toBool(), false);
        QVERIFY(w.value("tags").toList().isEmpty());
        QCOMPARE(windowAt(b.get(), 1).value("address").toString(), QStringLiteral("3c4d"));
        QCOMPARE(b->workspaces().size(), 1);
        QCOMPARE(b->workspaces().at(0).toMap().value("id").toInt(), 1);
        QCOMPARE(b->workspaces().at(0).toMap().value("name").toString(), QStringLiteral("1"));
        QCOMPARE(b->activeWorkspace(), 1);
        QVERIFY(m_fake->eventsStarted());

        // Fullscreen/minimizada/fixada viram os campos do IPC; o título inicial fica.
        m_fake->windows[0].fullscreen = true;
        m_fake->windows[0].minimized = true;
        m_fake->windows[0].topmost = true;
        m_fake->windows[0].title = QStringLiteral("outro.cpp - Code");
        QVERIFY(rescan(b.get()));
        const QVariantMap w2 = windowAt(b.get(), 0);
        QCOMPARE(w2.value("fullscreen").toInt(), 2);
        QCOMPARE(w2.value("hidden").toBool(), true);
        QCOMPARE(w2.value("pinned").toBool(), true);
        QCOMPARE(w2.value("title").toString(), QStringLiteral("outro.cpp - Code"));
        QCOMPARE(w2.value("initialTitle").toString(), QStringLiteral("main.cpp - Code"));
    }

    void ownAndDesktopWindowsNeverListed()
    {
        QList<WindowInfo> wins = twoWindows();
        wins << win(kOwn, QStringLiteral("Tamashi"), QStringLiteral("tamashi2"))
             << win(kDesk, QStringLiteral("Program Manager"), QStringLiteral("explorer"));
        auto b = backend(wins);
        QCOMPARE(b->windows().size(), 2);
        for (const QVariant &v : b->windows()) {
            const QString a = v.toMap().value("address").toString();
            QVERIFY(a != QStringLiteral("5e6f") && a != QStringLiteral("7a8b"));
        }
    }

    void eventsAreCoalesced()
    {
        auto b = backend(twoWindows());
        const int base = m_fake->snapshotCount.load();
        QCOMPARE(base, 1);
        for (int i = 0; i < 100; ++i)
            m_fake->emitChanged();
        QTest::qWait(400);
        const int scans = m_fake->snapshotCount.load() - base;
        QVERIFY2(scans >= 1 && scans <= 2, qPrintable(QString::number(scans)));
        QVERIFY(m_fake->snapshotCount.load() <= 3);
    }

    void scanRequestedDuringScanRunsOnceAfter()
    {
        auto b = backend(twoWindows());
        m_fake->snapshotDelayMs = 900; // os 20 eventos (~300 ms) caem todos com ela rodando
        m_fake->emitChanged();
        QTest::qWait(150); // varredura em andamento
        for (int i = 0; i < 20; ++i) {
            m_fake->emitChanged();
            QTest::qWait(10);
        }
        QTest::qWait(2500);
        // a inicial + a do primeiro evento + exatamente uma juntando os 20 seguintes
        QCOMPARE(m_fake->snapshotCount.load(), 3);
    }

    void slowSnapshotDoesNotBlockMainThread()
    {
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("varredura de janelas lenta")));
        auto b = backend(twoWindows(), 0, 3000);
        m_fake->emitChanged();
        QElapsedTimer total;
        total.start();
        QElapsedTimer gap;
        gap.start();
        qint64 worst = 0;
        while (total.elapsed() < 100) {
            QTest::qWait(5);
            worst = qMax(worst, gap.restart());
        }
        QVERIFY2(worst < 100, qPrintable(QString::number(worst)));
        QVERIFY(b->windows().isEmpty()); // ainda não chegou
        QTRY_COMPARE_WITH_TIMEOUT(b->windows().size(), 2, 8000);
    }

    void activeFollowsForeground()
    {
        auto b = backend(twoWindows(), kCode);
        QCOMPARE(b->activeAddress(), QStringLiteral("1a2b"));
        QCOMPARE(windowAt(b.get(), 0).value("focusHistoryID").toInt(), 0);
        QSignalSpy spy(b.get(), &HyprBackend::rawEvent);
        m_fake->fg = kNote;
        QVERIFY(rescan(b.get()));
        QCOMPARE(b->activeAddress(), QStringLiteral("3c4d"));
        QCOMPARE(windowAt(b.get(), 1).value("focusHistoryID").toInt(), 0);
        QCOMPARE(windowAt(b.get(), 0).value("focusHistoryID").toInt(), 1);
        bool sawActive = false;
        for (const QList<QVariant> &e : spy)
            if (e.at(0).toString() == QStringLiteral("activewindow")) {
                sawActive = true;
                QCOMPARE(e.at(1).toString(), QStringLiteral("notepad,notas.txt - Bloco de Notas"));
            }
        QVERIFY(sawActive);
    }

    void openAndCloseRawEvents()
    {
        auto b = backend({twoWindows().at(0)});
        QSignalSpy spy(b.get(), &HyprBackend::rawEvent);
        m_fake->windows = twoWindows();
        QVERIFY(rescan(b.get()));
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("openwindow"));
        QCOMPARE(spy.at(0).at(1).toString(), QStringLiteral("3c4d,1,notepad,notas.txt - Bloco de Notas"));
        spy.clear();
        m_fake->windows.removeFirst();
        QVERIFY(rescan(b.get()));
        QCOMPARE(spy.size(), 1);
        QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("closewindow"));
        QCOMPARE(spy.at(0).at(1).toString(), QStringLiteral("1a2b"));
    }

    void activeIgnoresOwnWindows()
    {
        auto b = backend(twoWindows(), kCode);
        QCOMPARE(b->activeAddress(), QStringLiteral("1a2b"));
        m_fake->fg = kOwn; // clique na barra do v2
        QVERIFY(rescan(b.get()));
        QCOMPARE(b->activeAddress(), QStringLiteral("1a2b"));
        m_fake->fg = 0; // nada em foco no meio de um clique
        QVERIFY(rescan(b.get()));
        QCOMPARE(b->activeAddress(), QStringLiteral("1a2b"));
    }

    void desktopForegroundClearsActive()
    {
        auto b = backend(twoWindows(), kCode);
        QCOMPARE(b->activeAddress(), QStringLiteral("1a2b"));
        m_fake->fg = kDesk;
        QVERIFY(rescan(b.get()));
        QCOMPARE(b->activeAddress(), QString());
    }

    void closedActiveClearsActive()
    {
        auto b = backend(twoWindows(), kCode);
        QCOMPARE(b->activeAddress(), QStringLiteral("1a2b"));
        m_fake->windows.removeFirst();
        QVERIFY(rescan(b.get()));
        QCOMPARE(b->activeAddress(), QString());
        // Foco no v2 com a ativa já fechada: continua vazia.
        m_fake->fg = kOwn;
        QVERIFY(rescan(b.get()));
        QCOMPARE(b->activeAddress(), QString());
    }

    void dispatchFocusAndKill()
    {
        auto b = backend(twoWindows(), kNote);
        QVERIFY(b->dispatch(QStringLiteral("focuswindow address:0x1a2b")));
        QVERIFY(b->dispatch(QStringLiteral("killwindow address:0x1a2b")));
        // Nunca dentro do handler que chamou.
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("focus 0x1a2b"), QStringLiteral("close 0x1a2b")}));
        // Sem endereço focus/kill não caem na ativa.
        m_fake->calls.clear();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("killwindow")));
        QVERIFY(!b->dispatch(QStringLiteral("killwindow")));
        QVERIFY(!b->dispatch(QStringLiteral("focuswindow")));
        QTest::qWait(50);
        QVERIFY(m_fake->calls.isEmpty());
    }

    static QVariantMap windowByHwnd(HyprBackend *b, quintptr hwnd)
    {
        for (const QVariant &v : b->windows())
            if (v.toMap().value(QStringLiteral("address")).toString() == HyprBackend::addressOf(hwnd))
                return v.toMap();
        return {};
    }

    static int countCalls(const QStringList &calls, const QString &prefix)
    {
        int n = 0;
        for (const QString &c : calls)
            if (c.startsWith(prefix))
                ++n;
        return n;
    }

    void parse_focusalone()
    {
        const HyprDispatch d = ::parseDispatch(QStringLiteral("focusalone address:0x1a2b"));
        QCOMPARE(int(d.kind), int(HyprDispatch::FocusAlone));
        QCOMPARE(qulonglong(d.window), 0x1a2bull);
        QCOMPARE(int(::parseDispatch(QStringLiteral("focusalone")).kind), int(HyprDispatch::Unknown));
        QCOMPARE(int(::parseDispatch(QStringLiteral("focusalone address:0xzz")).kind), int(HyprDispatch::Unknown));
    }

    void tiling_off_by_default_in_tests()
    {
        QTest::failOnWarning(QRegularExpression(QStringLiteral(".*")));
        auto b = backend(twoWindows(), kCode);
        QTest::qWait(100);
        QVERIFY(m_fake->calls.isEmpty());
        QVERIFY(windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        // Desligado: devolve false, sem aviso.
        QVERIFY(!b->dispatch(QStringLiteral("togglefloating address:0x1a2b")));
        QVERIFY(!b->dispatch(QStringLiteral("focusalone address:0x1a2b")));
        QTest::qWait(50);
        QVERIFY(m_fake->calls.isEmpty());
    }

    void allowed_tiles_and_floating_field_false()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_COMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), 2);
        QTRY_VERIFY(!windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        QVERIFY(!windowByHwnd(b.get(), kNote).value(QStringLiteral("floating")).toBool());
    }

    void togglefloating_dispatch_flips_floating()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_VERIFY(!windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        QVERIFY(b->dispatch(QStringLiteral("togglefloating address:0x1a2b")));
        QTRY_VERIFY(windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        QVERIFY(!windowByHwnd(b.get(), kNote).value(QStringLiteral("floating")).toBool());
        // Sem endereço = a ativa (kCode): volta a encaixar.
        QVERIFY(b->dispatch(QStringLiteral("togglefloating")));
        QTRY_VERIFY(!windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        QVERIFY(!b->dispatch(QStringLiteral("togglefloating address:0xdead")));
    }

    void focusalone_minimizes_others_and_focuses()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kNote);
        QTRY_COMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), 2);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("focusalone address:0x1a2b")));
        QVERIFY(m_fake->calls.isEmpty()); // nunca dentro do handler
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("minimize 0x3c4d")));
        const int f = int(m_fake->calls.indexOf(QStringLiteral("focus 0x1a2b")));
        QVERIFY(f >= 0);
        QVERIFY(f < m_fake->calls.indexOf(QStringLiteral("minimize 0x3c4d")));
        QVERIFY(!m_fake->calls.contains(QStringLiteral("minimize 0x1a2b")));
    }

    void focusalone_on_minimized_minimizes_tiled_others()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kNote);
        QTRY_COMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), 2);
        m_fake->windows[0].minimized = true; // kCode sai da árvore
        QVERIFY(rescan(b.get()));
        QTRY_VERIFY(windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("focusalone address:0x1a2b")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("minimize 0x3c4d")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("focus 0x1a2b")));
        QVERIFY(!m_fake->calls.contains(QStringLiteral("minimize 0x1a2b")));
    }

    void invalid_border_color_is_ignored()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_COMPARE(countCalls(m_fake->calls, QStringLiteral("frame ")), 2);
        m_fake->calls.clear();
        QVERIFY(b->setProperty("tilingActiveBorder", QColor()));
        QVERIFY(b->setProperty("tilingInactiveBorder", QColor()));
        QVERIFY(m_fake->calls.isEmpty());
        QCOMPARE(b->property("tilingActiveBorder").value<QColor>(), QColor(0x89, 0xb4, 0xfa));
    }

    void desktop_switch_triggers_relayout()
    {
        HyprBackend::setTilingAllowed(true);
        auto f = std::make_unique<FakeWindowSystem>();
        f->fg = kCode;
        f->workAreas.insert(QStringLiteral("FAKE-1"), QRect(0, 0, 1920, 1040));
        f->ownHwnds = {kOwn};
        m_fake = f.get();
        auto d = std::make_unique<FakeVirtualDesktopSystem>();
        d->desktops = FakeVirtualDesktopSystem::makeDesktops(2);
        d->current = d->desktops.at(0).id;
        m_vd = d.get();
        HyprBackend::setSystemsForTest(std::move(f), std::move(d));
        auto b = std::make_unique<HyprBackend>(nullptr);
        QTRY_COMPARE(b->workspaces().size(), 2);
        // Janelas só da área 2, que não é a atual: nada é encaixado.
        QList<WindowInfo> wins = twoWindows();
        wins[0].desktopId = did(1);
        wins[1].desktopId = did(1);
        m_fake->windows = wins;
        QVERIFY(rescan(b.get()));
        QTest::qWait(100);
        QCOMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), 0);
        m_vd->current = did(1);
        m_vd->emitChanged();
        // As janelas já estavam na tela: deslizam (um place por passo de 16 ms, 150 ms no total).
        QTRY_VERIFY(countCalls(m_fake->calls, QStringLiteral("place ")) >= 2);
        QTest::qWait(300); // a animação termina e o timer para
        const int after = countCalls(m_fake->calls, QStringLiteral("place "));
        QTest::qWait(100);
        QCOMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), after);
    }

    void disabling_resets_frames_once()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_COMPARE(countCalls(m_fake->calls, QStringLiteral("frame ")), 2);
        m_fake->calls.clear();
        HyprBackend::setTilingAllowed(false);
        QCOMPARE(countCalls(m_fake->calls, QStringLiteral("resetframe ")), 2);
        QTest::qWait(100);
        b.reset(); // o destrutor não repete
        QCOMPARE(countCalls(m_fake->calls, QStringLiteral("resetframe ")), 2);
        QCOMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), 0);
    }

    void colors_from_qml_reach_frames()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_COMPARE(countCalls(m_fake->calls, QStringLiteral("frame ")), 2);
        m_fake->calls.clear();
        QVERIFY(b->setProperty("tilingActiveBorder", QColor(QStringLiteral("#112233"))));
        QVERIFY(b->setProperty("tilingInactiveBorder", QColor(QStringLiteral("#445566"))));
        QVERIFY(m_fake->calls.contains(QStringLiteral("frame 0x1a2b #112233")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("frame 0x3c4d #445566")));
        QCOMPARE(b->property("tilingActiveBorder").value<QColor>(), QColor(QStringLiteral("#112233")));
    }

    void rules_file_disabled_turns_tiling_off()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("tiling-rules.json"));
        const auto write = [&](const QByteArray &json) {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(json);
        };
        write("{\"enabled\": false, \"float\": []}");
        HyprBackend::setTilingRulesPathForTest(path);
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTest::qWait(150);
        QCOMPARE(countCalls(m_fake->calls, QStringLiteral("place ")), 0);
        QVERIFY(windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        // Liga pelo arquivo (o watcher avisa).
        write("{\"enabled\": true, \"float\": []}");
        QTRY_COMPARE_WITH_TIMEOUT(countCalls(m_fake->calls, QStringLiteral("place ")), 2, 8000);
        QTRY_VERIFY(!windowByHwnd(b.get(), kCode).value(QStringLiteral("floating")).toBool());
        // Desliga de novo: devolve as bordas.
        m_fake->calls.clear();
        write("{\"enabled\": false, \"float\": []}");
        QTRY_COMPARE_WITH_TIMEOUT(countCalls(m_fake->calls, QStringLiteral("resetframe ")), 2, 8000);
    }

    // O estado da opacidade fica em <pasta das regras>/state/; sem arquivo de regras, nada em disco.
    void opacity_state_lives_next_to_rules_file()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("opacity 0x3c4d 230")));
        // A gravação é adiada (~400 ms) para não escrever em cada transição.
        QTRY_VERIFY(QFile::exists(dir.filePath(QStringLiteral("state/tiling-opacity.json"))));
        b.reset(); // saída normal: volta a opaco e apaga o arquivo
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("state/tiling-opacity.json"))));
    }

    void dispatchMinimize()
    {
        auto b = backend(twoWindows(), kNote);
        QVERIFY(b->dispatch(QStringLiteral("minimizewindow address:0x1a2b")));
        QVERIFY(m_fake->calls.isEmpty());
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("minimize 0x1a2b")}));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("desconhecido")));
        QVERIFY(!b->dispatch(QStringLiteral("minimizewindow")));
    }

    void staleHwndIsRefused()
    {
        auto b = backend(twoWindows(), kCode);
        // Entre a varredura e a ação: 0x1a2b foi fechado e o HWND reaproveitado por outro
        // processo; 0x3c4d sumiu.
        m_fake->livePid.insert(kCode, 4242);
        m_fake->vanished.insert(kNote);
        QVERIFY(b->dispatch(QStringLiteral("killwindow address:0x1a2b")));
        QVERIFY(b->dispatch(QStringLiteral("focuswindow address:0x3c4d")));
        QVERIFY(b->dispatch(QStringLiteral("pin address:0x1a2b")));
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("refused close 0x1a2b"), QStringLiteral("refused focus 0x3c4d"),
                                                 QStringLiteral("refused topmost 0x1a2b")}));
    }

    void stillSameWindow_data()
    {
        QTest::addColumn<bool>("exists");
        QTest::addColumn<bool>("visible");
        QTest::addColumn<uint>("pid");
        QTest::addColumn<QString>("cls");
        QTest::addColumn<bool>("expected");
        QTest::newRow("igual") << true << true << 10u << "Chrome_WidgetWin_1" << true;
        QTest::newRow("sumiu") << false << false << 0u << "" << false;
        QTest::newRow("escondida") << true << false << 10u << "Chrome_WidgetWin_1" << false;
        QTest::newRow("outro processo") << true << true << 11u << "Chrome_WidgetWin_1" << false;
        QTest::newRow("outra classe") << true << true << 10u << "Notepad" << false;
        QTest::newRow("próprio processo") << true << true << 99u << "Chrome_WidgetWin_1" << false;
    }

    void stillSameWindow()
    {
        QFETCH(bool, exists);
        QFETCH(bool, visible);
        QFETCH(uint, pid);
        QFETCH(QString, cls);
        QFETCH(bool, expected);
        WindowInfo snap = win(kCode, QStringLiteral("t"), QStringLiteral("chrome"));
        snap.pid = 10;
        snap.windowClass = QStringLiteral("Chrome_WidgetWin_1");
        if (pid == 99u)
            snap.pid = 99; // a varredura e o "agora" dizem 99 = o próprio processo
        QCOMPARE(::stillSameWindow(snap, exists, visible, pid, cls, 99u), expected);
    }

    void outer_rect_adds_invisible_border()
    {
        // Borda invisível de 7 px à esquerda, à direita e embaixo: o retângulo de SetWindowPos
        // cresce nelas para a parte visível cair em (10,10,800,600).
        const QRect outer = ::outerRectFor(QRect(10, 10, 800, 600), QRect(0, 0, 1016, 739), QRect(7, 0, 1002, 732));
        QCOMPARE(outer, QRect(3, 10, 814, 607));
    }

    void fade_steps_out_150ms()
    {
        const QList<quint8> s = ::fadeSteps(255, 0, 150, 16);
        QCOMPARE(s.size(), 9);
        QCOMPARE(s.last(), quint8(0));
        for (int i = 1; i < s.size(); ++i)
            QVERIFY(s[i] < s[i - 1]);
        QVERIFY(s.first() < 255);
    }

    void fade_steps_in()
    {
        const QList<quint8> s = ::fadeSteps(0, 255, 150, 16);
        QCOMPARE(s.size(), 9);
        QCOMPARE(s.last(), quint8(255));
        for (int i = 1; i < s.size(); ++i)
            QVERIFY(s[i] > s[i - 1]);
        QVERIFY(s.first() > 0);
    }

    void fade_steps_from_inactive_230()
    {
        const QList<quint8> s = ::fadeSteps(230, 0, 150, 16);
        QVERIFY(!s.isEmpty());
        QCOMPARE(s.last(), quint8(0));
        QVERIFY(s.first() < 230);
        for (int i = 1; i < s.size(); ++i)
            QVERIFY(s[i] < s[i - 1]);
    }

    // rcNormalPosition vem em coordenadas da área de trabalho: soma a origem dela para ter a tela.
    void workspace_to_screen_offsets_by_work_area()
    {
        QCOMPARE(::workspaceToScreen(QRect(100, 50, 800, 600), QRect(0, 40, 1920, 1040)), QRect(100, 90, 800, 600));
        QCOMPARE(::workspaceToScreen(QRect(-10, 0, 300, 200), QRect(1920, 0, 1920, 1080)), QRect(1910, 0, 300, 200));
        QCOMPARE(::workspaceToScreen(QRect(5, 5, 10, 10), QRect()), QRect(5, 5, 10, 10));
    }

    void fade_steps_equal_is_empty()
    {
        QVERIFY(::fadeSteps(200, 200, 150, 16).isEmpty());
    }

    // Partida: recupera o que um Tamashi anterior deixou no meio de um fade (arquivo ao lado do
    // estado de opacidade), mesmo com o tiling desligado.
    void backend_recovers_fades_at_start()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        auto b = backend(twoWindows(), kCode);
        const QString path = dir.filePath(QStringLiteral("state/fade-state.json"));
        const int a = m_fake->calls.indexOf(QStringLiteral("fadestate ") + path);
        const int r = m_fake->calls.indexOf(QStringLiteral("recoverfades ") + path);
        QVERIFY2(a >= 0 && r > a, qPrintable(m_fake->calls.join(QLatin1Char('|'))));
    }

    void iconic_stub_on_screen()
    {
        // Onde o Windows (com shell) põe a minimizada: tirinha de 160x28 em -32000.
        QVERIFY(!::iconicStubOnScreen(QRect(-32000, -32000, 160, 28)));
        // ptMin -32000 em coordenadas da área de trabalho (origem 10,48): ainda fora.
        QVERIFY(!::iconicStubOnScreen(QRect(-31990, -31952, 160, 28)));
        // A rodada de 25/11: tirinha no alto à esquerda, embaixo da barra.
        QVERIFY(::iconicStubOnScreen(QRect(20, 58, 160, 28)));
        // E a antiga, embaixo à esquerda.
        QVERIFY(::iconicStubOnScreen(QRect(0, 1412, 160, 28)));
        // Só metade pra fora (x negativo pequeno) ainda aparece.
        QVERIFY(::iconicStubOnScreen(QRect(-100, 500, 160, 28)));
    }

    void fake_records_place_frame_reset_restore()
    {
        FakeWindowSystem f;
        WindowInfo w = win(kCode, QStringLiteral("t"), QStringLiteral("code"));
        QVERIFY(f.place(w, QRect(10, 10, 1705, 1380)));
        f.setFrame(w, qRgb(0xab, 0x0c, 0xff));
        f.resetFrame(w);
        f.restore(w);
        QCOMPARE(f.calls,
                 (QStringList{QStringLiteral("place 0x1a2b 10,10 1705x1380"), QStringLiteral("frame 0x1a2b #ab0cff"),
                              QStringLiteral("resetframe 0x1a2b"), QStringLiteral("restore 0x1a2b")}));
        f.workAreas.insert(QStringLiteral("FAKE-1"), QRect(0, 0, 1920, 1040));
        f.cursor = QPoint(5, 6);
        QCOMPARE(f.workArea(QStringLiteral("FAKE-1")), QRect(0, 0, 1920, 1040));
        QVERIFY(!f.workArea(QStringLiteral("outro")).isValid());
        QCOMPARE(f.cursorPos(), QPoint(5, 6));
    }

    void fake_records_hide_show()
    {
        FakeWindowSystem f;
        WindowInfo w = win(kCode, QStringLiteral("t"), QStringLiteral("code"));
        f.hide(w);
        f.show(w);
        f.livePid.insert(kCode, 4242); // HWND reaproveitado: recusa, como o real
        f.hide(w);
        f.show(w);
        QCOMPARE(f.calls,
                 (QStringList{QStringLiteral("hide 0x1a2b"), QStringLiteral("show 0x1a2b"),
                              QStringLiteral("refused hide 0x1a2b"), QStringLiteral("refused show 0x1a2b")}));
    }

    void shell_hidden_listed_in_snapshot()
    {
        FakeWindowSystem f;
        WindowInfo a = win(kCode, QStringLiteral("a"), QStringLiteral("code"));
        WindowInfo b = win(kCode + 1, QStringLiteral("b"), QStringLiteral("other"));
        f.windows = {a};
        f.invisible = {b}; // existe mas não está visível: só entra na lista se estiver no conjunto
        QCOMPARE(f.snapshot().size(), 1);
        QVERIFY(!f.snapshot().first().shellHidden);
        f.setShellHidden({kCode + 1});
        const QList<WindowInfo> snap = f.snapshot();
        QCOMPARE(snap.size(), 2);
        QVERIFY(!snap.at(0).shellHidden);
        QCOMPARE(snap.at(1).hwnd, quintptr(kCode + 1));
        QVERIFY(snap.at(1).shellHidden);
        QCOMPARE(snap.at(1).title, QStringLiteral("b")); // os últimos dados conhecidos
        f.setShellHidden({});
        QCOMPARE(f.snapshot().size(), 1);
    }

    void place_refused_for_reused_hwnd()
    {
        FakeWindowSystem f;
        WindowInfo w = win(kCode, QStringLiteral("t"), QStringLiteral("code"));
        f.livePid.insert(kCode, 4242);
        QVERIFY(!f.place(w, QRect(0, 0, 10, 10)));
        QCOMPARE(f.calls, (QStringList{QStringLiteral("refused place 0x1a2b")}));
        f.calls.clear();
        f.livePid.clear();
        f.refusePlace.insert(kCode);
        QVERIFY(!f.place(w, QRect(0, 0, 10, 10)));
        QCOMPARE(f.calls, (QStringList{QStringLiteral("refused place 0x1a2b")}));
    }

    void fake_move_size_callback_fires()
    {
        FakeWindowSystem f;
        QList<QPair<quintptr, bool>> got;
        f.startEvents([] {}, [&](quintptr h, bool started) { got << qMakePair(h, started); });
        f.emitMoveSize(0x1a2b, true);
        f.emitMoveSize(0x1a2b, false);
        QCOMPARE(got.size(), 2);
        QCOMPARE(got.at(0), qMakePair(quintptr(0x1a2b), true));
        QCOMPARE(got.at(1), qMakePair(quintptr(0x1a2b), false));
        f.stopEvents();
        f.emitMoveSize(1, true); // sem callback: não faz nada
        QCOMPARE(got.size(), 2);
    }

    void isGameExe_matches_path_ignoring_case_and_slashes()
    {
        const QSet<QString> games{gameExeKey(QStringLiteral("F:\\Steam\\Path of Exile 2\\PathOfExileSteam.exe"))};
        QVERIFY(isGameExe(QStringLiteral("f:/steam/path of exile 2/pathofexilesteam.EXE"), games));
        QVERIFY(!isGameExe(QStringLiteral("F:/outro/PathOfExileSteam.exe"), games));
        QVERIFY(!isGameExe(QString(), games));
    }

    void isFullscreenRect_data()
    {
        QTest::addColumn<QRect>("frame");
        QTest::addColumn<bool>("zoomed");
        QTest::addColumn<bool>("caption");
        QTest::addColumn<bool>("expected");
        const QRect mon(0, 0, 1920, 1080);
        QTest::newRow("tela cheia sem barra de título") << mon << false << false << true;
        QTest::newRow("maximizada com título cobrindo (barra sem reserva)") << mon << true << true << false;
        QTest::newRow("maximizada sem título") << mon << true << false << true;
        QTest::newRow("maior que o monitor, sem título") << QRect(-8, -8, 1936, 1096) << false << false << true;
        QTest::newRow("menor") << QRect(0, 0, 1920, 1040) << false << false << false;
        QTest::newRow("janela comum") << QRect(100, 100, 800, 600) << false << true << false;
    }

    void isFullscreenRect()
    {
        QFETCH(QRect, frame);
        QFETCH(bool, zoomed);
        QFETCH(bool, caption);
        QFETCH(bool, expected);
        QCOMPARE(::isFullscreenRect(frame, QRect(0, 0, 1920, 1080), zoomed, caption), expected);
    }

    void killwindowNeverTouchesOwnOrShellWindows()
    {
        QList<WindowInfo> wins = twoWindows();
        wins << win(kOwn, QStringLiteral("Tamashi"), QStringLiteral("tamashi2"))
             << win(kDesk, QStringLiteral("Program Manager"), QStringLiteral("explorer"));
        auto b = backend(wins, kOwn);
        QVERIFY(!b->dispatch(QStringLiteral("killwindow address:0x5e6f")));
        QVERIFY(!b->dispatch(QStringLiteral("killwindow address:0x7a8b")));
        QVERIFY(!b->dispatch(QStringLiteral("focuswindow address:0x5e6f")));
        QVERIFY(!b->dispatch(QStringLiteral("pin address:0x7a8b")));
        // Foco no v2 sem ativa anterior: killwindow sem endereço não tem alvo.
        QVERIFY(!b->dispatch(QStringLiteral("killwindow")));
        QTest::qWait(50);
        QVERIFY(m_fake->calls.isEmpty());
    }

    void dispatchIgnoresUnknownAddress()
    {
        auto b = backend(twoWindows(), kCode);
        QVERIFY(!b->dispatch(QStringLiteral("killwindow address:0xdead")));
        QVERIFY(!b->dispatch(QStringLiteral("focuswindow address:0xbeef")));
        QVERIFY(!b->dispatch(QStringLiteral("pin address:0x1")));
        QTest::qWait(50);
        QVERIFY(m_fake->calls.isEmpty());
    }

    void unsupportedDispatchReturnsFalse()
    {
        auto b = backend(twoWindows(), kCode);
        // togglefloating (tiling desligado) recusa sem aviso.
        QVERIFY(!b->dispatch(QStringLiteral("togglefloating address:0x1a2b")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("togglespecialworkspace")));
        QVERIFY(!b->dispatch(QStringLiteral("togglespecialworkspace special")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("dpms")));
        QVERIFY(!b->dispatch(QStringLiteral("dpms off")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("workspace 2")));
        QVERIFY(!b->dispatch(QStringLiteral("workspace 2")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("workspace r\\+1")));
        QVERIFY(!b->dispatch(QStringLiteral("workspace r+1")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("movetoworkspace")));
        QVERIFY(!b->dispatch(QStringLiteral("movetoworkspace 2,address:0x1a2b")));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("lixo")));
        QVERIFY(!b->dispatch(QStringLiteral("lixo")));
        QTest::qWait(50);
        QVERIFY(m_fake->calls.isEmpty());
    }

    void pinTogglesTopmost()
    {
        auto b = backend(twoWindows(), kCode);
        QVERIFY(b->dispatch(QStringLiteral("pin address:0x1a2b")));
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("topmost 0x1a2b 1")}));
        m_fake->windows[0].topmost = true;
        QVERIFY(rescan(b.get()));
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("pin")));
        QTRY_COMPARE(m_fake->calls, (QStringList{QStringLiteral("topmost 0x1a2b 0")}));
    }

    void qmlToplevelsAndActive()
    {
        auto f = std::make_unique<FakeWindowSystem>();
        f->windows = twoWindows();
        f->fg = kCode;
        FakeWindowSystem *fake = f.get();
        HyprBackend::setSystemsForTest(std::move(f));
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData(R"(
            import QtQml
            import Quickshell.Hyprland
            QtObject {
                property int count: Hyprland.toplevels.values.length
                property string activeTitle: Hyprland.activeToplevel?.title ?? ""
                property string activeClass: Hyprland.activeToplevel?.lastIpcObject.class ?? ""
                property string activeIpcAddress: Hyprland.activeToplevel?.lastIpcObject.address ?? ""
                property string activeAddress: Hyprland.activeToplevel?.address ?? ""
                property bool activated: Hyprland.activeToplevel?.activated ?? false
                property int wsCount: Hyprland.focusedWorkspace?.toplevels.values.length ?? -1
                property int wsWindows: Hyprland.focusedWorkspace?.lastIpcObject.windows ?? -1
                property string wsLast: Hyprland.focusedWorkspace?.lastIpcObject.lastwindow ?? ""
                property bool sameWs: Hyprland.activeToplevel?.workspace === Hyprland.focusedWorkspace
                property var firstTl: null
                property int rawEvents: 0
                property var conn: Connections {
                    target: Hyprland
                    function onRawEvent(event) { rawEvents++; }
                }
                function kill(): bool { return Hyprland.dispatch("killwindow address:0x" + Hyprland.activeToplevel.address); }
            }
        )", QUrl(QStringLiteral("qrc:/tst_hyprland.qml")));
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QTRY_COMPARE(o->property("count").toInt(), 2);
        QTRY_COMPARE(o->property("activeTitle").toString(), QStringLiteral("main.cpp - Code"));
        QCOMPARE(o->property("activeClass").toString(), QStringLiteral("code"));
        QCOMPARE(o->property("activeAddress").toString(), QStringLiteral("1a2b"));
        QCOMPARE(o->property("activeIpcAddress").toString(), QStringLiteral("0x1a2b"));
        QVERIFY(o->property("activated").toBool());
        QCOMPARE(o->property("wsCount").toInt(), 2);
        QCOMPARE(o->property("wsWindows").toInt(), 2);
        QCOMPARE(o->property("wsLast").toString(), QStringLiteral("0x1a2b"));
        QVERIFY(o->property("sameWs").toBool());

        // O mesmo objeto por endereço entre varreduras; a que saiu some do modelo.
        QObject *tlCode = nullptr;
        {
            QQmlComponent g(&engine);
            g.setData("import Quickshell.Hyprland\nimport QtQml\nQtObject { property var t: Hyprland.toplevels.values[0] }",
                      QUrl(QStringLiteral("qrc:/tst_hyprland_get.qml")));
            std::unique_ptr<QObject> go(g.create());
            QVERIFY2(go, qPrintable(g.errorString()));
            tlCode = go->property("t").value<QObject *>();
        }
        QVERIFY(tlCode);
        QPointer<QObject> guard(tlCode);
        QSignalSpy ipcSpy(tlCode, SIGNAL(lastIpcObjectChanged()));
        fake->windows[1].title = QStringLiteral("mudou");
        fake->emitChanged();
        QTest::qWait(300);
        QVERIFY(guard);
        QCOMPARE(ipcSpy.size(), 0); // só a outra janela mudou: nada de reatribuir esta
        QCOMPARE(o->property("count").toInt(), 2);

        fake->fg = kNote;
        fake->emitChanged();
        QTRY_COMPARE(o->property("activeTitle").toString(), QStringLiteral("mudou"));
        QVERIFY(o->property("rawEvents").toInt() >= 1);

        fake->windows.removeFirst();
        fake->emitChanged();
        QTRY_COMPARE(o->property("count").toInt(), 1);
        QTRY_COMPARE(o->property("wsCount").toInt(), 1);
        QTRY_VERIFY(!guard); // destruído (adiado)

        bool ok = false;
        QMetaObject::invokeMethod(o.get(), "kill", Q_RETURN_ARG(bool, ok));
        QVERIFY(ok);
        QTRY_COMPARE(fake->calls, (QStringList{QStringLiteral("close 0x3c4d")}));
    }
    // ---- Áreas próprias do Tamashi (takeover: tiling permitido e a API de áreas do Windows
    // indisponível, que é o padrão do IVirtualDesktopSystem falso) ----

    static QString hiddenFile(const QTemporaryDir &dir)
    {
        return dir.filePath(QStringLiteral("state/hidden-windows.json"));
    }

    void takeover_workspaces_start_at_1()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1}));
        QCOMPARE(b->activeWorkspace(), 1);
        QCOMPARE(windowByHwnd(b.get(), kCode).value(QStringLiteral("workspace")).toInt(), 1);
        QCOMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 1);
    }

    void workspace_dispatch_hides_and_shows()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_VERIFY(countCalls(m_fake->calls, QStringLiteral("place ")) >= 2);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_COMPARE(b->activeWorkspace(), 2);
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x1a2b")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("hide 0x3c4d")));
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1, 2}));
        // Escondidas continuam na lista, com a área delas.
        QCOMPARE(b->windows().size(), 2);
        QCOMPARE(windowByHwnd(b.get(), kCode).value(QStringLiteral("workspace")).toInt(), 1);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace 1")));
        QTRY_COMPARE(b->activeWorkspace(), 1);
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("show 0x1a2b")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("show 0x3c4d")));
        // Área 2 vazia e não atual: some.
        QTRY_COMPARE(workspaceIds(b.get()), (QList<int>{1}));
    }

    void relative_workspace_dispatch()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QVERIFY(b->dispatch(QStringLiteral("workspace r+1")));
        QTRY_COMPARE(b->activeWorkspace(), 2);
        QVERIFY(b->dispatch(QStringLiteral("workspace r-1")));
        QTRY_COMPARE(b->activeWorkspace(), 1);
        QTest::qWait(100);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace r-1"))); // preso em 1
        QTest::qWait(150);
        QCOMPARE(b->activeWorkspace(), 1);
        QVERIFY(m_fake->calls.filter(QStringLiteral("hide ")).isEmpty());
    }

    void movetoworkspace_hides_window()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x3c4d")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x3c4d")));
        QVERIFY(!m_fake->calls.contains(QStringLiteral("hide 0x1a2b")));
        QCOMPARE(b->activeWorkspace(), 1);
        QTRY_COMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 2);
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1, 2}));
        // Janela desconhecida: recusada.
        QVERIFY(!b->dispatch(QStringLiteral("movetoworkspace 2,address:0xdead")));
    }

    void switch_lays_out_new_workspace_only()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_VERIFY(countCalls(m_fake->calls, QStringLiteral("place ")) >= 2);
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x3c4d")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x3c4d")));
        QTest::qWait(400); // a animação do kCode (agora sozinho) acaba
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("show 0x3c4d")));
        QTRY_VERIFY(!m_fake->calls.filter(QStringLiteral("place 0x3c4d")).isEmpty());
        QTest::qWait(300);
        QVERIFY(m_fake->calls.contains(QStringLiteral("hide 0x1a2b")));
        QVERIFY2(m_fake->calls.filter(QStringLiteral("place 0x1a2b")).isEmpty(), qPrintable(m_fake->calls.join('\n')));
    }

    void minimized_stays_minimized_across_switch()
    {
        HyprBackend::setTilingAllowed(true);
        QList<WindowInfo> wins = twoWindows();
        wins[1].minimized = true;
        auto b = backend(wins, kCode);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_COMPARE(b->activeWorkspace(), 2);
        QVERIFY(b->dispatch(QStringLiteral("workspace 1")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("show 0x3c4d")));
        QTest::qWait(300);
        QVERIFY(windowByHwnd(b.get(), kNote).value(QStringLiteral("hidden")).toBool());
        QVERIFY(!m_fake->calls.contains(QStringLiteral("restore 0x3c4d")));
        QVERIFY(m_fake->calls.filter(QStringLiteral("place 0x3c4d")).isEmpty());
    }

    void disallow_shows_all_hidden()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_VERIFY(QFile::exists(hiddenFile(dir)));
        m_fake->calls.clear();
        HyprBackend::setTilingAllowed(false);
        QVERIFY(m_fake->calls.contains(QStringLiteral("show 0x1a2b")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("show 0x3c4d")));
        QVERIFY(!QFile::exists(hiddenFile(dir)));
        // O destrutor também mostra tudo e apaga o arquivo.
        HyprBackend::setTilingAllowed(true);
        QVERIFY(rescan(b.get()));
        QVERIFY(b->dispatch(QStringLiteral("workspace 3")));
        QTRY_VERIFY(QFile::exists(hiddenFile(dir)));
        b.reset();
        QVERIFY(!QFile::exists(hiddenFile(dir)));
    }

    // Write-ahead: no instante do hide o arquivo já está no disco, citando a janela.
    void hidden_file_written_before_hide()
    {
        struct Probe : FakeWindowSystem
        {
            QString path;
            QStringList seen; // "<hwnd> <arquivo existia> <arquivo citava a janela>"
            void hide(const WindowInfo &w) override
            {
                QFile f(path);
                const bool ex = f.exists() && f.open(QIODevice::ReadOnly);
                const bool has = ex && f.readAll().contains(qPrintable(QStringLiteral("0x") + QString::number(qulonglong(w.hwnd), 16)));
                seen << QStringLiteral("%1 %2 %3").arg(w.hwnd, 0, 16).arg(ex).arg(has);
                FakeWindowSystem::hide(w);
            }
        };
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        HyprBackend::setTilingAllowed(true);
        auto f = std::make_unique<Probe>();
        f->path = hiddenFile(dir);
        f->windows = twoWindows();
        f->fg = kCode;
        f->workAreas.insert(QStringLiteral("FAKE-1"), QRect(0, 0, 1920, 1040));
        f->ownHwnds = {kOwn};
        Probe *probe = f.get();
        m_fake = f.get();
        HyprBackend::setSystemsForTest(std::move(f));
        auto b = std::make_unique<HyprBackend>(nullptr);
        QSignalSpy spy(b.get(), &HyprBackend::snapshotApplied);
        QVERIFY(spy.wait(5000) || !spy.isEmpty());
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_COMPARE(probe->seen.size(), 2);
        for (const QString &s : std::as_const(probe->seen))
            QVERIFY2(s.endsWith(QLatin1String(" 1 1")), qPrintable(s));
    }

    // Trocou de área e voltou (ou saiu do modo) entre o dispatch e o hide/show físico: nada
    // pode ficar escondido nem ser escondido depois.
    void leave_own_mode_between_dispatch_and_switch_shows_all()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        // (a) o modelo muda no dispatch; sai e volta ao modo antes do singleShot: ele não esconde.
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        HyprBackend::setTilingAllowed(false);
        HyprBackend::setTilingAllowed(true);
        m_fake->calls.clear();
        QTest::qWait(300);
        QVERIFY2(m_fake->calls.filter(QStringLiteral("hide ")).isEmpty(), qPrintable(m_fake->calls.join(QLatin1Char(0x0a))));
        QVERIFY(!QFile::exists(hiddenFile(dir)));
        // (b) escondidas de verdade (arquivo cita as duas); o modelo já voltou à 1 no dispatch,
        // mas o show físico ainda não rodou: sair do modo mostra as duas pelo arquivo.
        QVERIFY(rescan(b.get()));
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_VERIFY(QFile::exists(hiddenFile(dir)));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x1a2b")));
        QTest::qWait(100);
        QVERIFY(b->dispatch(QStringLiteral("workspace 1"))); // modelo: nada escondido
        m_fake->calls.clear();
        HyprBackend::setTilingAllowed(false);
        QVERIFY(m_fake->calls.contains(QStringLiteral("show 0x1a2b")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("show 0x3c4d")));
        QVERIFY(!QFile::exists(hiddenFile(dir)));
    }

    // O foco depois do show espera (show assíncrono) e nunca vai a uma janela minimizada.
    void switch_focuses_non_minimized_after_delay()
    {
        HyprBackend::setTilingAllowed(true);
        QList<WindowInfo> wins = twoWindows();
        wins[1].minimized = true;
        wins << win(0x9a9a, QStringLiteral("x"), QStringLiteral("xterm"));
        auto b = backend(wins, kCode);
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x3c4d")));
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x9a9a")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x9a9a")));
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("focus 0x9a9a")));
        QVERIFY(m_fake->calls.indexOf(QStringLiteral("focus 0x9a9a")) > m_fake->calls.indexOf(QStringLiteral("show 0x9a9a")));
        QVERIFY(!m_fake->calls.contains(QStringLiteral("focus 0x3c4d"))); // minimizada: nunca
    }

    // Janela recém-mostrada ainda invisível na varredura (show assíncrono): segue na lista.
    void just_shown_window_not_treated_as_closed()
    {
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x3c4d")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x3c4d")));
        // Fisicamente escondida: existe, mas fora de `windows` (só entra com setShellHidden).
        const WindowInfo note = m_fake->windows.at(1);
        m_fake->setWindows({m_fake->windows.at(0)});
        m_fake->invisible = {note};
        QVERIFY(rescan(b.get()));
        QCOMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 2);
        // Troca pra área 2: o show é assíncrono; a varredura seguinte ainda a vê invisível.
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("show 0x3c4d")));
        QVERIFY(rescan(b.get()));
        QCOMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 2); // não virou "nova" na atual
        QCOMPARE(b->windows().size(), 2);
        // Passada a carência, a janela (agora visível) segue na área 2.
        m_fake->invisible.clear();
        m_fake->setWindows({m_fake->windows.at(0), note});
        QTest::qWait(450);
        QVERIFY(rescan(b.get()));
        QCOMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 2);
        QCOMPARE(b->windows().size(), 2);
    }

    // Escondida noutra área e o próprio app se mostra de novo (Discord pela bandeja, notificação):
    // vem pra área atual, sai da lista de escondidas (o tiling volta a valer) e some ao trocar.
    void window_shown_by_app_joins_current_workspace()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        m_fake->onlyInvisibleShellHidden = true;
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x3c4d")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x3c4d")));
        // Ainda visível logo depois do hide (assíncrono): segue na área 2.
        QVERIFY(rescan(b.get()));
        QCOMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 2);
        // O hide aconteceu: invisível.
        const WindowInfo note = m_fake->windows.at(1);
        m_fake->setWindows({m_fake->windows.at(0)});
        m_fake->invisible = {note};
        QTest::qWait(HyprBackend::kHideGraceMs + 100);
        QVERIFY(rescan(b.get()));
        QCOMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 2);
        // O app se mostrou sozinho (visível, bem depois do hide): vem pra área 1.
        m_fake->invisible.clear();
        m_fake->setWindows({m_fake->windows.at(0), note});
        QVERIFY(rescan(b.get()));
        QTRY_COMPARE(windowByHwnd(b.get(), kNote).value(QStringLiteral("workspace")).toInt(), 1);
        m_fake->calls.clear();
        QVERIFY(b->dispatch(QStringLiteral("workspace 2")));
        QTRY_VERIFY(m_fake->calls.contains(QStringLiteral("hide 0x3c4d")));
    }

    // Janela fechada enquanto escondida: sai do modelo e do arquivo, sem erro.
    void closed_hidden_window_forgotten()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        HyprBackend::setTilingRulesPathForTest(dir.filePath(QStringLiteral("tiling-rules.json")));
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QVERIFY(b->dispatch(QStringLiteral("movetoworkspace 2,address:0x3c4d")));
        QTRY_VERIFY(QFile::exists(hiddenFile(dir)));
        m_fake->setWindows({win(kCode, QStringLiteral("main.cpp - Code"), QStringLiteral("code"))});
        QVERIFY(rescan(b.get()));
        QTRY_COMPARE(b->windows().size(), 1);
        QTRY_VERIFY(!QFile::exists(hiddenFile(dir)));
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1}));
    }

    // Sem takeover (tiling não permitido) o dispatch de áreas segue o caminho de antes.
    void no_takeover_no_own_workspaces()
    {
        auto b = backend(twoWindows(), kCode);
        QVERIFY(!b->dispatch(QStringLiteral("workspace 2"))); // API do Windows indisponível
        QTest::qWait(100);
        QVERIFY(m_fake->calls.filter(QStringLiteral("hide ")).isEmpty());
    }

    // Modo Explorer: tiling ligado, áreas próprias não. Mesmo sem a API de áreas do
    // Windows, nada é escondido; as janelas são organizadas.
    void explorer_mode_tiles_without_own_workspaces()
    {
        HyprBackend::setOwnWorkspacesAllowed(false);
        HyprBackend::setTilingAllowed(true);
        auto b = backend(twoWindows(), kCode);
        QTRY_VERIFY(countCalls(m_fake->calls, QStringLiteral("place ")) >= 2);
        QVERIFY(!b->dispatch(QStringLiteral("workspace 2")));
        QTest::qWait(100);
        QVERIFY(m_fake->calls.filter(QStringLiteral("hide ")).isEmpty());
        QCOMPARE(workspaceIds(b.get()), (QList<int>{1}));
    }
};

QTEST_MAIN(TstHyprland)
#include "tst_hyprland.moc"
