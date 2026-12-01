// Area picker no Windows: ScreencopyView e as rotas `hyprctl cursorpos -j` / `wl-copy` de
// imagem, sempre com o FakeScreenshotSystem (nunca lê a tela nem o clipboard real).
#include "io/commandrouter.h"
#include "wayland/screencopyview.h"
#include "wayland/screenshotsystem.h"
#include "wayland/screenshotsystem_fake.h"

#include <QGuiApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QScreen>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_WaylandPlugin)

class TestScreencopy : public QObject
{
    Q_OBJECT

    FakeScreenshotSystem *fake = nullptr;

private slots:
    void init()
    {
        auto f = std::make_unique<FakeScreenshotSystem>();
        fake = f.get();
        IScreenshotSystem::setInstanceForTest(std::move(f));
    }

    void wlCopyPath_data()
    {
        QTest::addColumn<QStringList>("args");
        QTest::addColumn<QString>("path");
        QTest::newRow("aspas") << QStringList{"sh", "-c", R"(wl-copy --type image/png < "C:/a b/x.png")"}
                               << "C:/a b/x.png";
        QTest::newRow("upstream") << QStringList{"sh", "-c", "wl-copy --type image/png < /tmp/x.png"} << "/tmp/x.png";
        QTest::newRow("texto") << QStringList{"sh", "-c", "wl-copy hello"} << QString();
        QTest::newRow("outro") << QStringList{"wl-copy", "--type", "image/png"} << QString();
    }

    void wlCopyPath()
    {
        QFETCH(QStringList, args);
        QFETCH(QString, path);
        QCOMPARE(wlCopyImagePath(args), path);
    }

    void routesCursorAndClipboard()
    {
        // O Q_COREAPP_STARTUP_FUNCTION do screencopyview.cpp já instalou as rotas.
        fake->cursor = QPoint(120, -5);
        const RouteResult r = CommandRouter::route({"hyprctl", "cursorpos", "-j"});
        QVERIFY(r.handled);
        const QJsonObject o = QJsonDocument::fromJson(r.stdoutText.toUtf8()).object();
        QCOMPARE(o.value("x").toInt(), 120);
        QCOMPARE(o.value("y").toInt(), -5);

        const RouteResult c =
            CommandRouter::routeDetached({"sh", "-c", R"(wl-copy --type image/png < "C:/s/Screenshot 1.png")"});
        QVERIFY(c.handled);
        QCOMPARE(c.exitCode, 0);
        QCOMPARE(fake->copied, QStringList{"C:/s/Screenshot 1.png"});
        // wl-copy de imagem só pelo execDetached; pelo Process continua sem rota.
        QVERIFY(!CommandRouter::route({"sh", "-c", "wl-copy --type image/png < x.png"}).handled);
    }

    void viewCapturesScreen()
    {
        QQmlEngine engine;
        QQmlComponent comp(&engine);
        comp.setData(R"(
import QtQuick
import Quickshell.Wayland
ScreencopyView { captureSource: Qt.application.screens[0] }
)",
                     QUrl());
        std::unique_ptr<QObject> obj(comp.create());
        QVERIFY2(obj, qPrintable(comp.errorString()));
        auto *view = qobject_cast<ScreencopyView *>(obj.get());
        QVERIFY(view);
        QCOMPARE(fake->captures.size(), 1);
        QVERIFY(!fake->captures.first().isEmpty());
        QVERIFY(view->hasContent());
        QCOMPARE(view->sourceSize(), fake->captures.first().size());

        QSignalSpy spy(view, &ScreencopyView::sourceSizeChanged);
        view->captureFrame();
        QCOMPARE(fake->captures.size(), 2);
        QCOMPARE(spy.size(), 0);
    }

    void viewWithoutSourceStaysEmpty()
    {
        fake->failCapture = true;
        QQmlEngine engine;
        QQmlComponent comp(&engine);
        comp.setData("import Quickshell.Wayland\nScreencopyView {}", QUrl());
        std::unique_ptr<QObject> obj(comp.create());
        QVERIFY2(obj, qPrintable(comp.errorString()));
        QVERIFY(!qobject_cast<ScreencopyView *>(obj.get())->hasContent());
        QVERIFY(fake->captures.isEmpty());
    }

    void neverReal() { QCOMPARE(realScreenshotSystemsCreated(), 0); }
};

QTEST_MAIN(TestScreencopy)
#include "tst_screencopy.moc"
