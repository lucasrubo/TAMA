// Controles rápidos do Windows (Tamashi.Toggles / WinToggles): só o FakeToggleSystem e
// funções puras. Nenhum teste constrói o real (ele ligaria e desligaria Wi-Fi, luz noturna...).
#include "togglesystem.h"
#include "togglesystem_fake.h"
#include "wintoggles.h"

#include <QQmlComponent>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Tamashi_TogglesPlugin)

namespace {

// Blob real da luz noturna DESLIGADA (lido de um Windows 11 26300).
QByteArray nightOff()
{
    return QByteArray::fromHex("434201000A0201002A06B2C897C6062A2B0E1343420100D00A02C614C8ACF4C9EA9E89EE0100000000");
}

ToggleSnapshot snap(std::initializer_list<std::pair<QString, bool>> on)
{
    ToggleSnapshot s;
    for (const auto &[k, v] : on) {
        s.on.insert(k, v);
        s.available.insert(k);
    }
    s.projection = 3;
    s.displays = 2;
    return s;
}

} // namespace

class TstToggles : public QObject
{
    Q_OBJECT

    FakeToggleSystem *m_fake = nullptr;

    void reset(const ToggleSnapshot &initial, int pendingMs = 4000)
    {
        auto fake = std::make_unique<FakeToggleSystem>();
        fake->state = initial;
        m_fake = fake.get();
        WinToggles::setPendingMsForTest(pendingMs);
        WinToggles::setSystemForTest(std::move(fake));
        QTRY_VERIFY(WinToggles::instance()->ready());
    }

private slots:
    void initTestCase()
    {
        qputenv("TAMASHI2_TESTING", "1");
    }

    void nightLightBlob()
    {
        const QByteArray off = nightOff();
        QCOMPARE(nightLightState(off), 0);

        const QByteArray on = nightLightWithState(off, true, 0);
        QCOMPARE(nightLightState(on), 1);
        QCOMPARE(on.size(), off.size() + 2);
        QCOMPARE(uchar(on.at(18)), uchar(0x15));
        QCOMPARE(on.mid(23, 2), QByteArray("\x10\x00", 2));
        // O resto do bloco interno fica igual, só deslocado.
        QCOMPARE(on.mid(25), off.mid(23));
        // Carimbo andou para frente (só o 1º byte do varint, sem estouro aqui).
        QCOMPARE(uchar(on.at(10)), uchar(off.at(10) + 1));
        QCOMPARE(on.mid(11, 4), off.mid(11, 4));

        const QByteArray back = nightLightWithState(on, false, 0);
        QCOMPARE(nightLightState(back), 0);
        QCOMPARE(back.size(), off.size());
        QCOMPARE(back.mid(15), off.mid(15));
        QCOMPARE(uchar(back.at(10)), uchar(off.at(10) + 2));

        // Carimbo com "agora" maior: vira agora, em 5 bytes (4 com bit de continuação).
        const quint64 now = 1800000000;
        const QByteArray stamped = nightLightWithState(off, false, now);
        quint64 v = 0;
        for (int i = 4; i >= 0; --i)
            v = (v << 7) | (uchar(stamped.at(10 + i)) & 0x7F);
        QCOMPARE(v, now);
        for (int i = 10; i < 14; ++i)
            QVERIFY(uchar(stamped.at(i)) & 0x80);
        QVERIFY(!(uchar(stamped.at(14)) & 0x80));
    }

    void nightLightUnknownFormat()
    {
        QCOMPARE(nightLightState({}), -1);
        QCOMPARE(nightLightState(QByteArray(40, '\0')), -1);
        QByteArray broken = nightOff();
        broken[16] = 0x00; // sem 2A 2B 0E
        QCOMPARE(nightLightState(broken), -1);
        QVERIFY(nightLightWithState(broken, true, 0).isEmpty());
        QByteArray shortInner = nightOff();
        shortInner[18] = char(0x7F); // bloco interno maior que o blob
        QCOMPARE(nightLightState(shortInner), -1);
    }

    void fromJson()
    {
        const ToggleSnapshot s = toggleSnapshotFromJson(
            R"({"on":{"wifi":true,"bluetooth":false},"projection":2,"displays":3})");
        QCOMPARE(s.on.value("wifi"), true);
        QCOMPARE(s.on.value("bluetooth"), false);
        QVERIFY(s.available.contains("wifi"));
        QVERIFY(s.available.contains("bluetooth"));
        QCOMPARE(s.projection, 2);
        QCOMPARE(s.displays, 3);

        const ToggleSnapshot t = toggleSnapshotFromJson(R"({"on":{"wifi":true},"available":[]})");
        QVERIFY(t.available.isEmpty());
    }

    void createIsFakeInTests()
    {
        auto sys = IToggleSystem::create();
        QVERIFY(dynamic_cast<FakeToggleSystem *>(sys.get()));
        QCOMPARE(realToggleSystemsCreated(), 0);
    }

    void initialState()
    {
        reset(snap({{"wifi", true}, {"bluetooth", false}, {"nightLight", true}}));
        WinToggles *t = WinToggles::instance();
        QCOMPARE(t->isOn("wifi"), true);
        QCOMPARE(t->isOn("bluetooth"), false);
        QCOMPARE(t->isOn("nightLight"), true);
        QCOMPARE(t->isAvailable("wifi"), true);
        QCOMPARE(t->isAvailable("hotspot"), false);
        QCOMPARE(t->isOn("hotspot"), false);
        QCOMPARE(t->projection(), 3);
        QCOMPARE(t->displayCount(), 2);
        // Toda chave conhecida aparece no mapa (o QML lê state[chave] sem undefined).
        for (const QString &k : togglekeys::all())
            QVERIFY2(t->state().contains(k), qPrintable(k));
    }

    void toggleGoesToSystem()
    {
        reset(snap({{"wifi", true}, {"bluetooth", false}}));
        WinToggles *t = WinToggles::instance();
        QSignalSpy spy(t, &WinToggles::changed);
        t->toggle("wifi");
        QCOMPARE(t->isOn("wifi"), false); // na hora
        QVERIFY(spy.count() >= 1);
        QCOMPARE(m_fake->calls.last(), QStringLiteral("set wifi 0"));
        QTRY_COMPARE(m_fake->state.on.value("wifi"), false);
        QCOMPARE(t->isOn("wifi"), false);

        t->set("bluetooth", true);
        QCOMPARE(m_fake->calls.last(), QStringLiteral("set bluetooth 1"));
        QTRY_COMPARE(t->isOn("bluetooth"), true);
    }

    void unknownKeyIgnored()
    {
        reset(snap({{"wifi", true}}));
        const int before = m_fake->calls.size();
        WinToggles::instance()->toggle("mic");
        WinToggles::instance()->toggle("gameMode");
        QCOMPARE(m_fake->calls.size(), before);
    }

    void pendingHoldsAgainstStaleRead()
    {
        reset(snap({{"hotspot", false}, {"wifi", true}}), 60000);
        m_fake->applySets = false; // o Windows ainda não mudou
        WinToggles *t = WinToggles::instance();
        t->toggle("wifi");
        QCOMPARE(t->isOn("wifi"), false);
        // Leitura velha (wifi ainda ligado) não desfaz o botão.
        m_fake->emitExternal(m_fake->state);
        QTest::qWait(20);
        QCOMPARE(t->isOn("wifi"), false);
        // O Windows confirma: pendência sai; depois disso, mudança de fora vale.
        ToggleSnapshot s = m_fake->state;
        s.on["wifi"] = false;
        m_fake->emitExternal(s);
        QTest::qWait(20);
        s.on["wifi"] = true;
        m_fake->emitExternal(s);
        QTRY_COMPARE(t->isOn("wifi"), true);
    }

    void pendingExpires()
    {
        reset(snap({{"nightLight", false}}), 0);
        m_fake->applySets = false; // o pedido falhou no Windows
        WinToggles *t = WinToggles::instance();
        t->toggle("nightLight");
        QCOMPARE(t->isOn("nightLight"), true);
        m_fake->emitExternal(m_fake->state);
        QTRY_COMPARE(t->isOn("nightLight"), false); // volta ao real
    }

    void externalChangeIsLive()
    {
        reset(snap({{"bluetooth", false}}));
        WinToggles *t = WinToggles::instance();
        QSignalSpy spy(t, &WinToggles::changed);
        ToggleSnapshot s = m_fake->state;
        s.on["bluetooth"] = true;
        m_fake->emitExternal(s);
        QTRY_COMPARE(t->isOn("bluetooth"), true);
        QCOMPARE(spy.count(), 1);
        // Mesmo estado de novo: sem changed.
        m_fake->emitExternal(s);
        QTest::qWait(20);
        QCOMPARE(spy.count(), 1);
    }

    void airplaneTurnsRadiosOff()
    {
        reset(snap({{"wifi", true}, {"bluetooth", true}, {"airplane", false}}));
        WinToggles *t = WinToggles::instance();
        t->toggle("airplane");
        QCOMPARE(t->isOn("airplane"), true);
        QCOMPARE(t->isOn("wifi"), false);
        QCOMPARE(t->isOn("bluetooth"), false);
        QTRY_COMPARE(m_fake->state.on.value("wifi"), false);
    }

    void projection()
    {
        reset(snap({}));
        WinToggles *t = WinToggles::instance();
        t->setProjection(2);
        QCOMPARE(t->projection(), 2);
        QCOMPARE(m_fake->calls.last(), QStringLiteral("projection 2"));
        QTRY_COMPARE(m_fake->state.projection, 2);
        const int before = m_fake->calls.size();
        t->setProjection(0);
        t->setProjection(9);
        QCOMPARE(m_fake->calls.size(), before);
    }

    void qmlSingleton()
    {
        reset(snap({{"wifi", true}, {"liveCaptions", false}}));
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData(R"(
            import QtQuick
            import Tamashi.Toggles
            QtObject {
                property bool wifi: WinToggles.state.wifi ?? false
                property bool captions: WinToggles.state.liveCaptions ?? false
                property bool hasHotspot: WinToggles.available.hotspot ?? false
                function flip() { WinToggles.toggle("liveCaptions") }
            }
        )", QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QCOMPARE(o->property("wifi").toBool(), true);
        QCOMPARE(o->property("captions").toBool(), false);
        QCOMPARE(o->property("hasHotspot").toBool(), false);
        QMetaObject::invokeMethod(o.get(), "flip");
        QCOMPARE(o->property("captions").toBool(), true);
        QCOMPARE(m_fake->calls.last(), QStringLiteral("set liveCaptions 1"));
    }

    void cleanupTestCase()
    {
        QCOMPARE(realToggleSystemsCreated(), 0);
    }
};

QTEST_MAIN(TstToggles)
#include "tst_toggles.moc"
