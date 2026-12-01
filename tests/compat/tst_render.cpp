// Itens do Caelestia que desenham com shader próprio (.qsb do qt_add_shaders) numa
// janela de verdade: plataforma windows, Qt Quick em Direct3D 11. Os .qsb precisam
// ter HLSL; só com GLSL o D3D11 não monta o pipeline e o item fica invisível.
//
// A janela é comum (Qt.Tool, sem botão na barra): nenhuma AppBar é reservada, e
// ela é destruída no fim do teste.
#include <QGuiApplication>
#include <QMutex>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QtTest>

#include <memory>

#include "staticplugins.h"

namespace {

QMutex g_mutex;
QStringList g_warnings;
QtMessageHandler g_previous = nullptr;

void capture(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (type == QtWarningMsg || type == QtCriticalMsg) {
        QMutexLocker lock(&g_mutex);
        g_warnings << msg;
    }
    if (g_previous)
        g_previous(type, ctx, msg);
}

// Blob (Caelestia.Blobs), RoundedMask (Caelestia.Components) e uma transição de
// Caelestia.Shaders num ShaderEffect, lado a lado, sobre fundo transparente.
const char kQml[] = R"(
import QtQuick
import Caelestia.Blobs
import Caelestia.Components
import Caelestia.Shaders

Window {
    x: 40; y: 40
    width: 330; height: 110
    color: "transparent"
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint

    BlobGroup { id: group; color: "#ff0000" }
    BlobRect { group: group; x: 10; y: 10; width: 90; height: 90; radius: 20 }

    Rectangle { id: green; width: 90; height: 90; color: "#00ff00" }
    ShaderEffectSource { id: greenSrc; sourceItem: green; hideSource: true }
    RoundedMask {
        x: 120; y: 10; width: 90; height: 90
        source: greenSrc
        topLeftRadius: 20; topRightRadius: 20; bottomLeftRadius: 20; bottomRightRadius: 20
    }

    Rectangle { id: blue; width: 90; height: 90; color: "#0000ff" }
    ShaderEffectSource { id: blueSrc; sourceItem: blue; hideSource: true }
    ShaderEffect {
        x: 230; y: 10; width: 90; height: 90
        property variant from: blueSrc
        property variant to: blueSrc
        property real progress: 0.5
        fragmentShader: Shaders.crossfade.url
    }
}
)";

bool isShaderWarning(const QString &msg)
{
    return msg.contains(QLatin1String("Failed to build graphics pipeline"), Qt::CaseInsensitive)
        || msg.contains(QLatin1String("shader"), Qt::CaseInsensitive)
        || msg.contains(QLatin1String("qsb"), Qt::CaseInsensitive);
}

} // namespace

class TstRender : public QObject
{
    Q_OBJECT

private slots:
    void shaderItemsRender()
    {
        QCOMPARE(QGuiApplication::platformName(), QStringLiteral("windows"));

        g_warnings.clear();
        QImage image;
        QSGRendererInterface::GraphicsApi api = QSGRendererInterface::Unknown;
        {
            // Devolve o handler anterior mesmo se um QVERIFY abaixo sair antes.
            g_previous = qInstallMessageHandler(capture);
            struct RestoreHandler
            {
                ~RestoreHandler()
                {
                    qInstallMessageHandler(g_previous);
                    g_previous = nullptr;
                }
            } restoreHandler;
            QQmlEngine engine;
            const QString importPath = qEnvironmentVariable("TAMASHI_QML_IMPORT_PATH");
            if (!importPath.isEmpty())
                engine.addImportPath(importPath);
            QQmlComponent c(&engine);
            c.setData(kQml, QUrl(QStringLiteral("file:///tst_render/render.qml")));
            std::unique_ptr<QObject> obj(c.create());
            QVERIFY2(obj, qPrintable(c.errorString()));
            auto *window = qobject_cast<QQuickWindow *>(obj.get());
            QVERIFY(window);
            window->show();
            QVERIFY(QTest::qWaitForWindowExposed(window));
            QTest::qWait(300); // ShaderEffectSource e o blob pedem um quadro a mais
            api = window->rendererInterface()->graphicsApi();
            image = window->grabWindow();
            window->hide();
        }

        QCOMPARE(api, QSGRendererInterface::Direct3D11);
        QVERIFY(!image.isNull());
        image = image.convertToFormat(QImage::Format_ARGB32);
        const qreal dpr = image.devicePixelRatio();
        const auto at = [&](int x, int y) { return QColor::fromRgba(image.pixel(qRound(x * dpr), qRound(y * dpr))); };

        QStringList shaderWarnings;
        for (const QString &w : std::as_const(g_warnings))
            if (isShaderWarning(w))
                shaderWarnings << w;
        shaderWarnings.removeDuplicates();
        QVERIFY2(shaderWarnings.isEmpty(), qPrintable(shaderWarnings.join(u'\n')));

        // Fora dos itens: transparente (prova de que a amostra abaixo não é o fundo).
        QCOMPARE(at(2, 2).alpha(), 0);

        const struct {
            const char *name;
            int x;
            QColor expected;
        } items[] = {
            { "BlobRect", 55, QColor(255, 0, 0) },
            { "RoundedMask", 165, QColor(0, 255, 0) },
            { "Shaders.crossfade", 275, QColor(0, 0, 255) },
        };
        for (const auto &item : items) {
            const QColor c = at(item.x, 55);
            const QString what = QStringLiteral("%1 em (%2,55): %3 alpha %4")
                                     .arg(QLatin1String(item.name)).arg(item.x).arg(c.name()).arg(c.alpha());
            QVERIFY2(c.alpha() > 200, qPrintable(what));
            QVERIFY2(qAbs(c.red() - item.expected.red()) < 40 && qAbs(c.green() - item.expected.green()) < 40
                         && qAbs(c.blue() - item.expected.blue()) < 40,
                     qPrintable(what));
        }
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    TstRender t;
    return QTest::qExec(&t, argc, argv);
}

#include "tst_render.moc"
