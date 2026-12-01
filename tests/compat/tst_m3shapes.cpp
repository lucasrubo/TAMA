// Módulo QML M3Shapes (thirdparty/m3shapes, upstream soramanew/m3shapes) compilado
// pelo compat/m3shapes.cmake: o MaterialShape faz morph de verdade entre as formas
// e todas as formas do enum carregam sem aviso.
//
// A animação do morph (QPropertyAnimation em morphProgress) é dirigida por um
// QAnimationDriver com relógio manual: nada de esperar tempo real.
#include <QAbstractAnimation>
#include <QEasingCurve>
#include <QGuiApplication>
#include <QMetaEnum>
#include <QMutex>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <memory>

Q_IMPORT_QML_PLUGIN(M3ShapesPlugin)

namespace {

// Relógio das animações controlado pelo teste: advanceBy(ms) avança exatamente ms.
class ManualDriver : public QAnimationDriver
{
public:
    qint64 elapsed() const override { return m_ms; }
    void advanceBy(qint64 ms)
    {
        m_ms += ms;
        advance();
    }

private:
    qint64 m_ms = 0;
};

QMutex g_mutex;
QStringList g_warnings;
QtMessageHandler g_previous = nullptr;

void capture(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
        QMutexLocker lock(&g_mutex);
        g_warnings << msg;
    }
    if (g_previous)
        g_previous(type, ctx, msg);
}

struct WarningCapture
{
    WarningCapture()
    {
        g_warnings.clear();
        g_previous = qInstallMessageHandler(capture);
    }
    ~WarningCapture()
    {
        qInstallMessageHandler(g_previous);
        g_previous = nullptr;
    }
};

// Valores do enum MaterialShapeItem::Shape do upstream (include/m3shapes/qml/
// materialshapeitem.hpp), sem Custom (= -1, exige customShape).
const char *const kShapes[] = {
    "Circle", "Square", "Slanted", "Arch", "Fan", "Arrow", "SemiCircle", "Oval", "Pill",
    "Triangle", "Diamond", "ClamShell", "Pentagon", "Gem", "Sunny", "VerySunny",
    "Cookie4Sided", "Cookie6Sided", "Cookie7Sided", "Cookie9Sided", "Cookie12Sided",
    "Ghostish", "Clover4Leaf", "Clover8Leaf", "Burst", "SoftBurst", "Boom", "SoftBoom",
    "Flower", "Puffy", "PuffyDiamond", "PixelCircle", "PixelTriangle", "Bun", "Heart",
};

std::unique_ptr<QQuickItem> createShape(QQmlEngine &engine, const QByteArray &body, QString *error)
{
    QQmlComponent c(&engine);
    c.setData("import QtQuick\nimport M3Shapes\nMaterialShape {\n  width: 100; height: 100\n" + body + "\n}\n",
              QUrl(QStringLiteral("file:///tst_m3shapes/shape.qml")));
    std::unique_ptr<QObject> obj(c.create());
    if (!obj) {
        *error = c.errorString();
        return {};
    }
    auto *item = qobject_cast<QQuickItem *>(obj.get());
    if (!item) {
        *error = QStringLiteral("MaterialShape não é QQuickItem");
        return {};
    }
    obj.release();
    return std::unique_ptr<QQuickItem>(item);
}

// Assinatura da geometria: distância do centro à borda em 16 direções.
QList<qreal> signature(QQuickItem *item, bool *ok)
{
    QList<qreal> out;
    *ok = true;
    for (int i = 0; i < 16; ++i) {
        qreal d = 0;
        if (!QMetaObject::invokeMethod(item, "distanceAtAngle", Q_RETURN_ARG(qreal, d), Q_ARG(qreal, i * 22.5))) {
            *ok = false;
            return {};
        }
        out << d;
    }
    return out;
}

bool sameSignature(const QList<qreal> &a, const QList<qreal> &b)
{
    if (a.size() != b.size())
        return false;
    for (qsizetype i = 0; i < a.size(); ++i)
        if (std::abs(a[i] - b[i]) > 0.5)
            return false;
    return true;
}

QString describe(const QList<qreal> &s)
{
    QStringList parts;
    for (qreal v : s)
        parts << QString::number(v, 'f', 2);
    return parts.join(QLatin1Char(' '));
}

} // namespace

class TstM3Shapes : public QObject
{
    Q_OBJECT

private slots:
    // Circle -> Square: no meio da animação a geometria é intermediária (dois quadros
    // diferentes entre si, do inicial e do final) e no fim é a do Square.
    void morphs()
    {
        ManualDriver driver;
        driver.install();

        QQmlEngine engine;
        QString error;
        auto item = createShape(engine, "  shape: MaterialShape.Circle\n  animationDuration: 400", &error);
        QVERIFY2(item, qPrintable(error));
        // Linear: progresso proporcional ao tempo (o padrão do upstream passa de 1).
        QVERIFY(item->setProperty("animationEasing", QEasingCurve(QEasingCurve::Linear)));

        // Geometria amostrada por distanceAtAngle(); ok fica false se faltar o método.
        bool ok = true, sampled = false;
        const auto sample = [&] {
            const QList<qreal> s = signature(item.get(), &sampled);
            ok = ok && sampled;
            return s;
        };
        const QList<qreal> initial = sample();

        QVERIFY(item->setProperty("shape", item->property("shape").toInt() + 1)); // Square
        // QAnimationTimer e QUnifiedTimer ligam o driver por eventos enfileirados.
        QTRY_VERIFY_WITH_TIMEOUT(driver.isRunning(), 1000);
        driver.advanceBy(0);

        driver.advanceBy(100);
        const float p1 = item->property("morphProgress").toFloat();
        const QList<qreal> frame1 = sample();

        driver.advanceBy(100);
        const float p2 = item->property("morphProgress").toFloat();
        const QList<qreal> frame2 = sample();

        for (int i = 0; i < 4; ++i)
            driver.advanceBy(100);
        QCoreApplication::processEvents();
        const float pEnd = item->property("morphProgress").toFloat();
        const QList<qreal> final = sample();

        qInfo().noquote() << "progresso:" << p1 << p2 << pEnd;
        qInfo().noquote() << "inicial:" << describe(initial);
        qInfo().noquote() << "quadro 1:" << describe(frame1);
        qInfo().noquote() << "quadro 2:" << describe(frame2);
        qInfo().noquote() << "final:   " << describe(final);

        QVERIFY2(p1 > 0.0f && p1 < 1.0f, qPrintable(QStringLiteral("morphProgress no quadro 1 = %1").arg(p1)));
        QVERIFY2(p2 > p1 && p2 < 1.0f, qPrintable(QStringLiteral("morphProgress no quadro 2 = %1").arg(p2)));
        QCOMPARE(pEnd, 1.0f);
        QVERIFY2(ok, "MaterialShape sem distanceAtAngle()");
        QVERIFY2(!sameSignature(initial, final), "Circle e Square com a mesma geometria");
        QVERIFY2(!sameSignature(frame1, initial) && !sameSignature(frame1, final), "quadro 1 não é intermediário");
        QVERIFY2(!sameSignature(frame2, initial) && !sameSignature(frame2, final), "quadro 2 não é intermediário");
        QVERIFY2(!sameSignature(frame1, frame2), "quadros 1 e 2 iguais");
    }

    void allShapesLoad_data()
    {
        QTest::addColumn<QString>("name");
        for (const char *name : kShapes)
            QTest::newRow(name) << QString::fromLatin1(name);
    }

    // Cada forma do enum instancia sem aviso e produz um path não vazio.
    void allShapesLoad()
    {
        QFETCH(QString, name);
        QQmlEngine engine;
        WarningCapture warnings;
        QString error;
        auto item = createShape(engine, "  shape: MaterialShape." + name.toLatin1(), &error);
        QVERIFY2(item, qPrintable(error));

        const QMetaEnum shapes = item->metaObject()->enumerator(item->metaObject()->indexOfEnumerator("Shape"));
        QVERIFY2(shapes.isValid(), "enum Shape não está no metaobjeto");
        bool known = false;
        QCOMPARE(item->property("shape").toInt(), shapes.keyToValue(name.toLatin1().constData(), &known));
        QVERIFY(known);

        QRectF bounds;
        QVERIFY2(QMetaObject::invokeMethod(item.get(), "pathBounds", Q_RETURN_ARG(QRectF, bounds)),
                 "MaterialShape sem pathBounds()");
        QVERIFY2(bounds.width() > 10 && bounds.height() > 10, qPrintable(name));
        item.reset();
        QVERIFY2(g_warnings.isEmpty(), qPrintable(g_warnings.join(QLatin1Char('\n'))));
    }

    // A lista do teste cobre o enum inteiro do upstream (salvo Custom).
    void shapeListComplete()
    {
        QQmlEngine engine;
        QString error;
        auto item = createShape(engine, {}, &error);
        QVERIFY2(item, qPrintable(error));
        const QMetaEnum shapes = item->metaObject()->enumerator(item->metaObject()->indexOfEnumerator("Shape"));
        QVERIFY2(shapes.isValid(), "enum Shape não está no metaobjeto");
        QStringList missing;
        for (int i = 0; i < shapes.keyCount(); ++i) {
            const QLatin1String key(shapes.key(i));
            if (key != QLatin1String("Custom")
                && std::none_of(std::begin(kShapes), std::end(kShapes), [&](const char *s) { return key == QLatin1String(s); }))
                missing << key;
        }
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join(QLatin1String(", "))));
        QCOMPARE(shapes.keyCount(), int(std::size(kShapes)) + 1);
    }
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    TstM3Shapes t;
    return QTest::qExec(&t, argc, argv);
}

#include "tst_m3shapes.moc"
