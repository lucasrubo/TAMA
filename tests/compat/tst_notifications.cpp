// Notificações do Windows no Quickshell.Services.Notifications: só o FakeNotificationSystem
// (nenhum teste constrói o real, que apagaria notificações e mexeria no registro).
#include "notifications.h"
#include "notifsystem.h"
#include "notifsystem_fake.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_NotificationsPlugin)

namespace {

WinNotification item(uint id, const QString &title, qint64 timeMs = 1000)
{
    WinNotification n;
    n.id = id;
    n.aumid = QStringLiteral("App.Test!App");
    n.app = QStringLiteral("Test");
    n.title = title;
    n.body = QStringLiteral("corpo");
    n.timeMs = timeMs;
    return n;
}

NotifSnapshot snap(QList<WinNotification> items, const QString &access = QStringLiteral("allowed"))
{
    NotifSnapshot s;
    s.items = std::move(items);
    s.access = access;
    return s;
}

} // namespace

class TstNotifications : public QObject
{
    Q_OBJECT

    FakeNotificationSystem *m_fake = nullptr;

    // Sistema novo com `initial` já no estado (entregue na próxima volta).
    void reset(const NotifSnapshot &initial)
    {
        auto fake = std::make_unique<FakeNotificationSystem>();
        fake->state = initial;
        m_fake = fake.get();
        NotifBackend::setSystemForTest(std::move(fake));
    }

private slots:
    void fromJson()
    {
        const NotifSnapshot s = notifSnapshotFromJson(
            R"({"items":[{"id":7,"aumid":"A!b","app":"A","title":"t","body":"b","timeMs":5},{"title":"sem id"}]})");
        QCOMPARE(s.access, QStringLiteral("allowed"));
        QCOMPARE(s.items.size(), 1);
        QCOMPARE(s.items[0].id, 7u);
        QCOMPARE(s.items[0].timeMs, 5);
        QCOMPARE(notifAppIcon(QString()), QString());
        QVERIFY(notifAppIcon(QStringLiteral("A!b")).startsWith(QStringLiteral("image://appicon/app/")));
    }

    void existingAreLastGenerationNewAreNot()
    {
        reset(snap({item(1, QStringLiteral("velha"))}));
        NotificationServer server;
        QList<QPointer<Notification>> got;
        connect(&server, &NotificationServer::notification, this, [&](Notification *n) { got << n; });
        QTRY_COMPARE(got.size(), 1);
        QVERIFY(got[0]->lastGeneration());
        QCOMPARE(got[0]->summary(), QStringLiteral("velha"));
        QCOMPARE(got[0]->time().toMSecsSinceEpoch(), 1000);
        QCOMPARE(server.access(), QStringLiteral("allowed"));

        m_fake->emitExternal(snap({item(2, QStringLiteral("nova"), 2000), item(1, QStringLiteral("velha"))}));
        QTRY_COMPARE(got.size(), 2);
        QVERIFY(!got[1]->lastGeneration());
        QCOMPARE(got[1]->id(), 2u);
        QCOMPARE(realNotificationSystemsCreated(), 0);
    }

    void dismissRemovesFromWindows()
    {
        reset(snap({item(1, QStringLiteral("a")), item(2, QStringLiteral("b"))}));
        NotificationServer server;
        QList<QPointer<Notification>> got;
        connect(&server, &NotificationServer::notification, this, [&](Notification *n) {
            n->setTracked(true);
            got << n;
        });
        QTRY_COMPARE(got.size(), 2);
        QCOMPARE(server.trackedNotifications()->values().size(), 2);

        Notification *one = got[0]->id() == 1 ? got[0] : got[1];
        QSignalSpy closed(one, &Notification::closed);
        one->dismiss();
        QCOMPARE(closed.size(), 1);
        QCOMPARE(closed[0][0].toInt(), 2); // Dismissed
        QVERIFY(m_fake->calls.contains(QStringLiteral("remove 1 App.Test!App")));
        QCOMPARE(server.trackedNotifications()->values().size(), 1);
        // Uma leitura atrasada que ainda traz a 1 não a ressuscita.
        m_fake->emitExternal(snap({item(1, QStringLiteral("a")), item(2, QStringLiteral("b"))}));
        QTest::qWait(20);
        QCOMPARE(got.size(), 2);
        QTRY_VERIFY(!got[0] || !got[1]); // a dispensada foi apagada (deleteLater)
    }

    void goneFromWindowsExpires()
    {
        reset(snap({item(1, QStringLiteral("a"))}));
        NotificationServer server;
        QPointer<Notification> n;
        connect(&server, &NotificationServer::notification, this, [&](Notification *x) { n = x; });
        QTRY_VERIFY(n);
        QSignalSpy closed(n.data(), &Notification::closed);
        m_fake->emitExternal(snap({}));
        QTRY_COMPARE(closed.size(), 1);
        QCOMPARE(closed[0][0].toInt(), 1); // Expired
        QVERIFY(!m_fake->calls.contains(QStringLiteral("remove 1 App.Test!App")));
    }

    void deniedShowsNothingThenAllowedPrimes()
    {
        reset(snap({}, QStringLiteral("denied")));
        NotificationServer server;
        QList<QPointer<Notification>> got;
        connect(&server, &NotificationServer::notification, this, [&](Notification *n) { got << n; });
        QTRY_COMPARE(server.access(), QStringLiteral("denied"));
        m_fake->emitExternal(snap({item(3, QStringLiteral("x"))}));
        QTRY_COMPARE(got.size(), 1);
        QVERIFY(got[0]->lastGeneration()); // primeira leitura liberada: não é popup
    }

    void defaultActionOpensAndDismisses()
    {
        reset(snap({item(4, QStringLiteral("abrir"))}));
        NotificationServer server;
        QPointer<Notification> n;
        connect(&server, &NotificationServer::notification, this, [&](Notification *x) { n = x; });
        QTRY_VERIFY(n);
        QQmlListProperty<NotificationAction> actions = n->actions();
        QCOMPARE(actions.count(&actions), 1);
        NotificationAction *a = actions.at(&actions, 0);
        QCOMPARE(a->identifier(), QStringLiteral("default"));
        QSignalSpy closed(n.data(), &Notification::closed);
        a->invoke();
        QCOMPARE(closed.size(), 0); // só na próxima volta do laço
        QTRY_COMPARE(closed.size(), 1);
        QVERIFY(m_fake->calls.contains(QStringLiteral("open 4")));
        QVERIFY(m_fake->calls.contains(QStringLiteral("remove 4 App.Test!App")));
    }

    void qmlApi()
    {
        reset(snap({item(5, QStringLiteral("Olá"))}));
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\n"
                  "import Quickshell.Services.Notifications\n"
                  "QtObject {\n"
                  "  property var n: null\n"
                  "  property bool normal: NotificationUrgency.Normal === 1\n"
                  "  property bool dismissed: NotificationCloseReason.Dismissed === 2\n"
                  "  property NotificationServer server: NotificationServer {\n"
                  "    actionsSupported: true\n"
                  "    onNotification: notif => { notif.tracked = true; n = notif; }\n"
                  "  }\n"
                  "  readonly property string summary: n ? n.summary : ''\n"
                  "  readonly property string icon: n ? n.appIcon : ''\n"
                  "  readonly property int actions: n ? n.actions.length : -1\n"
                  "  readonly property string action: n ? n.actions[0].text : ''\n"
                  "  readonly property bool lastGen: n ? n.lastGeneration : false\n"
                  "  readonly property int tracked: server.trackedNotifications.values.length\n"
                  "}",
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QTRY_COMPARE(o->property("summary").toString(), QStringLiteral("Olá"));
        QVERIFY(o->property("normal").toBool());
        QVERIFY(o->property("dismissed").toBool());
        QVERIFY(o->property("icon").toString().startsWith(QStringLiteral("image://appicon/app/")));
        QCOMPARE(o->property("actions").toInt(), 1);
        QCOMPARE(o->property("action").toString(), QStringLiteral("Abrir"));
        QVERIFY(o->property("lastGen").toBool());
        QCOMPARE(o->property("tracked").toInt(), 1);
    }
};

QTEST_MAIN(TstNotifications)
#include "tst_notifications.moc"
