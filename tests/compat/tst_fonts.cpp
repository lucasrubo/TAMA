// Fontes padrão do Caelestia embutidas em assets/fonts: as três famílias carregam pelo
// mesmo código do exe (v2::loadBundledFonts) e a ligadura de ícone vira um glifo.
#include "v2/fonts.h"

#include <QFontDatabase>
#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QtTest>

class tst_fonts : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { m_loaded = v2::loadBundledFonts(QStringLiteral(TAMASHI_FONTS_DIR)); }

    void familiesAvailable()
    {
        QVERIFY2(m_loaded >= 3, qPrintable(QStringLiteral("carregou %1 fontes").arg(m_loaded)));
        const QStringList families = QFontDatabase::families();
        QVERIFY(families.contains(QStringLiteral("Material Symbols Rounded")));
        QVERIFY(families.contains(QStringLiteral("CaskaydiaCove NF")));
        QVERIFY(families.contains(QStringLiteral("Rubik")));
    }

    void missingDirIsNotFatal() { QCOMPARE(v2::loadBundledFonts(QStringLiteral("Z:/nao/existe")), 0); }

    void iconLigature()
    {
        QQmlEngine engine;
        QQmlComponent comp(&engine);
        comp.setData(R"(
            import QtQuick
            Item {
                property real icon: a.implicitWidth
                property real plain: b.implicitWidth
                Text { id: a; font.family: "Material Symbols Rounded"; text: "desktop_windows" }
                Text { id: b; font.family: "Rubik"; text: "desktop_windows" }
            })", QUrl());
        std::unique_ptr<QObject> obj(comp.create());
        QVERIFY2(obj, qPrintable(comp.errorString()));
        const qreal icon = obj->property("icon").toReal();
        const qreal plain = obj->property("plain").toReal();
        QVERIFY(plain > 0);
        QVERIFY2(icon < plain / 2, qPrintable(QStringLiteral("icon %1 plain %2").arg(icon).arg(plain)));
    }

private:
    int m_loaded = 0;
};

QTEST_MAIN(tst_fonts)
#include "tst_fonts.moc"
