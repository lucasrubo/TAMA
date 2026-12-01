// Bandeja do Windows no Quickshell.Services.SystemTray: protocolo puro e o modelo, sem host
// real (processo de teste: TAMASHI2_TESTING).
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQmlListReference>
#include <QtTest>

#include <cstring>

#include "systemtray.h"
#include "traywire.h"

namespace {

// ShellTrayData montado à mão: cabeçalho (assinatura, NIM_*) + NOTIFYICONDATA32 (956 bytes).
QByteArray wire(quint32 msg, quint32 hwnd, quint32 uid, quint32 flags, const QString &tip = {},
                quint32 callback = 0, quint32 hIcon = 0, quint32 state = 0, quint32 version = 0,
                const QByteArray &guid = {}, int nidSize = 956)
{
    QByteArray b(8 + 956, '\0');
    auto put = [&](int off, quint32 v) { std::memcpy(b.data() + off, &v, 4); };
    put(0, traywire::kSignature);
    put(4, msg);
    const int n = 8;
    put(n + 0, quint32(nidSize));
    put(n + 4, hwnd);
    put(n + 8, uid);
    put(n + 12, flags);
    put(n + 16, callback);
    put(n + 20, hIcon);
    std::memcpy(b.data() + n + 24, tip.utf16(), size_t(qMin<qsizetype>(tip.size(), 127)) * 2);
    put(n + 280, state);
    put(n + 284, state);
    put(n + 800, version);
    if (!guid.isEmpty())
        std::memcpy(b.data() + n + 936, guid.constData(), 16);
    b.truncate(8 + nidSize);
    return b;
}

std::optional<TrayEvent> parse(const QByteArray &b, quintptr dwData = 1)
{
    return parseTrayCopyData(dwData, b.constData(), quint32(b.size()));
}

QImage solid()
{
    QImage img(16, 16, QImage::Format_ARGB32);
    img.fill(Qt::red);
    return img;
}

} // namespace

class TestSystemTray : public QObject
{
    Q_OBJECT

private slots:
    void parseAddBasic()
    {
        const auto e = parse(wire(0, 0x1234, 7, traywire::kNifMessage | traywire::kNifTip | traywire::kNifIcon,
                                  QStringLiteral("Discord"), 0x8001, 0x99));
        QVERIFY(e);
        QCOMPARE(e->kind, TrayEvent::Add);
        QCOMPARE(e->owner, 0x1234u);
        QCOMPARE(e->uid, 7u);
        QCOMPARE(e->callback, 0x8001u);
        QCOMPARE(e->hIcon, 0x99u);
        QCOMPARE(e->tip, QStringLiteral("Discord"));
        QVERIFY(e->guid.isEmpty());
    }

    void parseGuidKey()
    {
        QByteArray g(16, '\0');
        g[0] = 0x11;
        g[15] = 0x22;
        const auto e = parse(wire(1, 5, 1, traywire::kNifGuid, {}, 0, 0, 0, 0, g));
        QVERIFY(e);
        QVERIFY(!e->guid.isEmpty());
        QCOMPARE(trayKey(5, 1, e->guid), e->guid);
        QCOMPARE(trayKey(5, 1, QString()), QStringLiteral("5:1"));
    }

    void parseShortNidDoesNotOverrun()
    {
        // NOTIFYICONDATA antigo (só até o hIcon) e GUID pedido sem espaço para ele.
        const auto e = parse(wire(0, 9, 2, traywire::kNifGuid | traywire::kNifTip, QStringLiteral("x"), 0, 0, 0,
                                  0, {}, 24));
        QVERIFY(e);
        QVERIFY(e->guid.isEmpty());
        QVERIFY(e->tip.isEmpty()); // o texto ficou fora do buffer
        QVERIFY(!parse(wire(0, 9, 2, 0, {}, 0, 0, 0, 0, {}, 12))); // curto demais
    }

    void parseRejectsOthers()
    {
        QByteArray b = wire(0, 1, 1, 0);
        QVERIFY(!parse(b, 0)); // AppBar
        QVERIFY(!parse(b, 3)); // GetRect
        b[0] = 0;
        QVERIFY(!parse(b)); // assinatura
        QVERIFY(!parse(wire(9, 1, 1, 0))); // NIM_* desconhecido
        QVERIFY(!parseTrayCopyData(1, nullptr, 100));
    }

    void parseSetVersionAndHidden()
    {
        const auto v = parse(wire(4, 1, 1, 0, {}, 0, 0, 0, 4));
        QVERIFY(v);
        QCOMPARE(v->kind, TrayEvent::SetVersion);
        QCOMPARE(v->version, 4u);
        const auto h = parse(wire(1, 1, 1, traywire::kNifState, {}, 0, 0, 1));
        QVERIFY(h && h->hidden);
    }

    void modelAddModifyDelete()
    {
        TrayModel m;
        TrayEvent e = *parse(wire(0, 10, 1, traywire::kNifMessage | traywire::kNifIcon | traywire::kNifTip,
                                  QStringLiteral("A"), 0x400, 1));
        e.exe = QStringLiteral("Discord");
        QVERIFY(m.apply(e, solid()));
        QCOMPARE(m.items()->values().size(), 1);
        auto *item = qobject_cast<SystemTrayItem *>(m.items()->values().first());
        QVERIFY(item);
        QCOMPARE(item->id(), QStringLiteral("discord:1"));
        QCOMPARE(item->status(), 1);
        QVERIFY(item->icon().startsWith(QStringLiteral("image://qstray/")));
        QVERIFY(!m.image(item->key()).isNull());

        // NIM_ADD repetido (apps reenviam depois do TaskbarCreated): atualiza, não duplica.
        QSignalSpy changed(item, &SystemTrayItem::changed);
        const QString before = item->icon();
        QVERIFY(m.apply(*parse(wire(0, 10, 1, traywire::kNifIcon | traywire::kNifTip, QStringLiteral("B"), 0, 2)),
                        solid()));
        QCOMPARE(m.items()->values().size(), 1);
        QCOMPARE(item->tip(), QStringLiteral("B"));
        QVERIFY(item->icon() != before);
        QVERIFY(changed.count() >= 1);
        QCOMPARE(item->callback, 0x400u); // sem NIF_MESSAGE: o callback fica

        QVERIFY(!m.apply(*parse(wire(1, 99, 1, 0)))); // MODIFY de quem não existe
        QVERIFY(m.apply(*parse(wire(2, 10, 1, 0))));
        QCOMPARE(m.items()->values().size(), 0);
        QVERIFY(m.image(item->key()).isNull());
    }

    void modelPassiveWithoutImageOrHidden()
    {
        TrayModel m;
        QVERIFY(m.apply(*parse(wire(0, 1, 1, traywire::kNifTip, QStringLiteral("sem ícone")))));
        auto *item = qobject_cast<SystemTrayItem *>(m.items()->values().first());
        QCOMPARE(item->status(), 0);
        QVERIFY(item->icon().isEmpty());
        // Ícone ilegível (HICON do app já sumiu): segue sem imagem.
        QVERIFY(m.apply(*parse(wire(1, 1, 1, traywire::kNifIcon, {}, 0, 5)), QImage()));
        QCOMPARE(item->status(), 0);
        QVERIFY(m.apply(*parse(wire(1, 1, 1, traywire::kNifIcon, {}, 0, 5)), solid()));
        QCOMPARE(item->status(), 1);
        QVERIFY(m.apply(*parse(wire(1, 1, 1, traywire::kNifState, {}, 0, 0, 1))));
        QCOMPARE(item->status(), 0);
        // Sem NIF_STATE o escondido fica como estava.
        QVERIFY(m.apply(*parse(wire(1, 1, 1, traywire::kNifTip, QStringLiteral("t")))));
        QCOMPARE(item->status(), 0);
    }

    void clicksGoToClicker()
    {
        TrayModel m;
        QList<TrayClick> clicks;
        m.setClicker([&](const SystemTrayItem &, TrayClick b) { clicks << b; });
        QVERIFY(m.apply(*parse(wire(0, 1, 1, traywire::kNifIcon, {}, 0, 1)), solid()));
        auto *item = qobject_cast<SystemTrayItem *>(m.items()->values().first());
        item->activate();
        item->secondaryActivate();
        QCOMPARE(clicks, (QList<TrayClick>{TrayClick::Left, TrayClick::Right}));
    }

    void pruneDeadOwners()
    {
        TrayModel m;
        QVERIFY(m.apply(*parse(wire(0, 1, 1, 0))));
        QVERIFY(m.apply(*parse(wire(0, 2, 1, 0))));
        m.prune([](quint32 owner) { return owner == 1; });
        QCOMPARE(m.items()->values().size(), 1);
        m.clear();
        QCOMPARE(m.items()->values().size(), 0);
    }

    void tamashiMenuAndHide()
    {
        QQmlEngine engine;
        TrayModel m;
        m.engine = &engine;
        QVERIFY(m.apply(*parse(wire(0, 5, 1, traywire::kNifIcon, {}, 0, 1)), solid()));
        auto *item = qobject_cast<SystemTrayItem *>(m.items()->values().first());
        QVERIFY(item->property("hasMenu").toBool());
        QObject *menu = item->menu();
        QVERIFY(menu);
        QCOMPARE(QQmlListReference(menu, "entries").count(), 5);

        QSignalSpy hidden(&m, &TrayModel::userHiddenChanged);
        QCOMPARE(item->status(), 1);
        item->hideIcon();
        QCOMPARE(item->status(), 0);
        QCOMPARE(m.userHiddenCount(), 1);
        QCOMPARE(hidden.count(), 1);
        m.clearUserHidden();
        QCOMPARE(item->status(), 1);
        QCOMPARE(m.userHiddenCount(), 0);
    }

    void testProcessNeverCreatesRealHost()
    {
        QVERIFY(TrayModel::instance());
        QCOMPARE(realTrayHostsCreated(), 0);
        QVERIFY(TrayModel::instance()->items()->values().isEmpty());
    }

    void qmlSeesItems()
    {
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData(R"(
            import QtQml
            import Quickshell.Services.SystemTray
            QtObject {
                readonly property int shown: SystemTray.items.values.filter(i => i.status !== Status.Passive).length
            }
        )", QUrl(QStringLiteral("inline.qml")));
        TrayModel *m = TrayModel::instance();
        QVERIFY(m->apply(*parse(wire(0, 77, 1, traywire::kNifIcon, {}, 0, 1)), solid()));
        QVERIFY(m->apply(*parse(wire(0, 78, 1, 0))));
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QCOMPARE(o->property("shown").toInt(), 1);
        m->clear();
    }
};

QTEST_MAIN(TestSystemTray)
#include "tst_systemtray.moc"
