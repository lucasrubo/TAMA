// Teste de carga do plugin C++ do Caelestia (caelestia/plugin) compilado no Windows:
// cada módulo QML precisa importar sem erro. Os plugins são estáticos (ver
// compat/caelestia-plugin.cmake); o import path aponta para build/qml, onde ficam
// os qmldir de build/qml/Caelestia/...
#include "imagecache.hpp"

#include <QDir>
#include <QGuiApplication>
#include <QImage>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(CaelestiaPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ConfigPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ComponentsPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ServicesPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_StatePlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_MultimediaPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ModelsPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_BlobsPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ImagesPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_ShadersPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_I18nPlugin)
Q_IMPORT_QML_PLUGIN(Caelestia_SettingsPlugin)

class TstPlugin : public QObject
{
    Q_OBJECT

    static QQmlEngine *newEngine()
    {
        auto *engine = new QQmlEngine;
        const QString importPath = qEnvironmentVariable("TAMASHI_QML_IMPORT_PATH");
        if (!importPath.isEmpty())
            engine->addImportPath(importPath);
        return engine;
    }

private slots:
    // No Windows o cache de imagens (.ktx) segue XDG_CACHE_HOME (patch em
    // caelestia/.../Multimedia/imagecache.cpp), como no Linux: o tamashi2 o põe em
    // %LOCALAPPDATA%\Tamashi2\cache. Primeiro teste: ImageCache lê a pasta na criação.
    void imageCacheFollowsXdgCacheHome()
    {
        using caelestia::shell::multimedia::ImageCache;
        // Pasta fixa ao lado do exe (o índice SQLite fica aberto até o fim do processo).
        const QString cacheHome = QCoreApplication::applicationDirPath() + QStringLiteral("/tst_plugin-xdg-cache");
        QDir(cacheHome).removeRecursively();
        qputenv("XDG_CACHE_HOME", QDir::toNativeSeparators(cacheHome).toUtf8());

        QImage image(64, 64, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::red);
        const QString key(64, u'b');
        ImageCache::instance()->store(key, image, ImageCache::bucketFor(image.size()), Qt::KeepAspectRatio);

        const QString expected = cacheHome + QStringLiteral("/caelestia/multimedia/image/") + key + QStringLiteral(".ktx");
        QTRY_VERIFY2_WITH_TIMEOUT(QFile::exists(expected), qPrintable(expected), 5000);
        QCOMPARE(ImageCache::instance()->lookup(key).toLocalFile(), expected);
        qunsetenv("XDG_CACHE_HOME");
    }
    void loads_data()
    {
        QTest::addColumn<QString>("uri");
        for (const char *uri : { "Caelestia", "Caelestia.Config", "Caelestia.Components", "Caelestia.Services",
                                 "Caelestia.State", "Caelestia.Multimedia", "Caelestia.Models", "Caelestia.Blobs",
                                 "Caelestia.Images", "Caelestia.Shaders", "Caelestia.I18n", "Caelestia.Settings" })
            QTest::newRow(uri) << QString::fromLatin1(uri);
    }

    void loads()
    {
        QFETCH(QString, uri);
        std::unique_ptr<QQmlEngine> engine(newEngine());
        QQmlComponent c(engine.get());
        c.setData(QStringLiteral("import QtQml\nimport %1\nQtObject {}\n").arg(uri).toUtf8(),
                  QUrl(QStringLiteral("file:///tst_plugin/inline.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
    }

    // Qalculator (stub do libqalculate): aritmética simples via QJSEngine.
    void qalculatorArithmetic()
    {
        std::unique_ptr<QQmlEngine> engine(newEngine());
        QQmlComponent c(engine.get());
        c.setData("import QtQml\nimport Caelestia\nQtObject {\n"
                  "  property string a: Qalculator.eval(\"(1 + 2) * 3 ^ 2 % 5\", false)\n"
                  "  property string b: Qalculator.eval(\"2.5 / 2\")\n"
                  "  property string bad: Qalculator.eval(\"sqrt(4) to hex\", false)\n"
                  "}\n",
                  QUrl(QStringLiteral("file:///tst_plugin/calc.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        QCOMPARE(obj->property("a").toString(), QStringLiteral("2"));
        QCOMPARE(obj->property("b").toString(), QStringLiteral("2.5 / 2 = 1.25"));
        QVERIFY(!obj->property("bad").toString().isEmpty());
    }

    // Stubs de Services (cava/aubio/logind): mesma API, valores neutros.
    void servicesStubs()
    {
        std::unique_ptr<QQmlEngine> engine(newEngine());
        QQmlComponent c(engine.get());
        c.setData("import QtQml\nimport Caelestia.Services\nQtObject {\n"
                  "  property CavaProvider cava: CavaProvider { bars: 4 }\n"
                  "  property BeatTracker beat: BeatTracker {}\n"
                  "  property bool handled: SessionManager.exec([\"systemctl\", \"poweroff\"])\n"
                  "}\n",
                  QUrl(QStringLiteral("file:///tst_plugin/services.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        auto *cava = obj->property("cava").value<QObject *>();
        QVERIFY(cava);
        QCOMPARE(cava->property("values").value<QList<double>>(), QList<double>(4, 0.0));
        auto *beat = obj->property("beat").value<QObject *>();
        QVERIFY(beat);
        QCOMPARE(beat->property("bpm").toDouble(), 120.0);
        QCOMPARE(obj->property("handled").toBool(), false);
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    TstPlugin t;
    return QTest::qExec(&t, argc, argv);
}

#include "tst_plugin.moc"
