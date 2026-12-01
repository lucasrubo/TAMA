// Updater (Tamashi.Update): comparação de versões e o singleton visível no QML. Nada de rede:
// TAMASHI2_TESTING desliga a consulta automática e nenhum check() é chamado.
#include "updater.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QTemporaryDir>
#include <QtQml/qqmlextensionplugin.h>

#include <memory>
#include <QtTest>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Tamashi_UpdatePlugin)

class TstUpdater : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase()
    {
        QVERIFY(m_state.isValid());
        qputenv("TAMASHI2_STATE_DIR", m_state.path().toLocal8Bit());
        qputenv("TAMASHI2_TESTING", "1");
    }

    void isNewer_data()
    {
        QTest::addColumn<QString>("tag");
        QTest::addColumn<QString>("current");
        QTest::addColumn<bool>("newer");
        QTest::newRow("patch") << "v2.1.2" << "2.1.1" << true;
        QTest::newRow("minor") << "2.2.0" << "2.1.9" << true;
        QTest::newRow("same") << "v2.1.1" << "2.1.1" << false;
        QTest::newRow("older") << "v2.0.9" << "2.1.0" << false;
        QTest::newRow("two digits") << "v2.10.0" << "2.9.0" << true;
        QTest::newRow("garbage") << "latest" << "2.1.1" << false;
    }

    void isNewer()
    {
        QFETCH(QString, tag);
        QFETCH(QString, current);
        QFETCH(bool, newer);
        QCOMPARE(Updater::isNewer(tag, current), newer);
    }

    void qmlSingletonAndSettings()
    {
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData(R"(
            import QtQuick
            import Tamashi.Update
            QtObject {
                property string status: Updater.status
                property string version: Updater.currentVersion
                property bool autoCheck: Updater.autoCheck
                function off() { Updater.autoCheck = false; Updater.autoInstall = true }
            }
        )", QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QCOMPARE(o->property("status").toString(), QStringLiteral("idle"));
        QVERIFY(!o->property("version").toString().isEmpty());
        QCOMPARE(o->property("autoCheck").toBool(), true);

        QMetaObject::invokeMethod(o.get(), "off");
        QFile f(m_state.path() + QStringLiteral("/update.json"));
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray json = f.readAll();
        QVERIFY(json.contains("\"autoCheck\": false"));
        QVERIFY(json.contains("\"autoInstall\": true"));
    }

private:
    QTemporaryDir m_state;
};

QTEST_MAIN(TstUpdater)
#include "tst_updater.moc"
