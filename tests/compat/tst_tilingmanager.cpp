// TilingManager: varreduras falsas → chamadas place/frame/resetframe do FakeWindowSystem.
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <cmath>

#include "tilingmanager.h"
#include "windowsystem_fake.h"

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_HyprlandPlugin)

namespace {

constexpr QRgb kActive = 0x89b4fa, kInactive = 0x6c7086;
const QString D1 = QStringLiteral("D1"), D2 = QStringLiteral("D2");

WindowInfo mk(quintptr hwnd, QRect rect = QRect(100, 100, 800, 600), const QString &desktop = D1)
{
    WindowInfo w;
    w.hwnd = hwnd;
    w.title = QStringLiteral("janela %1").arg(hwnd);
    w.exePath = QStringLiteral("C:/apps/app%1.exe").arg(hwnd);
    w.pid = 500 + quint32(hwnd);
    w.windowClass = QStringLiteral("Cls");
    w.rect = rect;
    w.monitor = QStringLiteral("M1");
    w.desktopId = desktop;
    return w;
}

QString hx(quintptr h)
{
    return QStringLiteral("0x") + QString::number(qulonglong(h), 16);
}

QString placeStr(quintptr h, const QRect &r)
{
    return QStringLiteral("place %1 %2,%3 %4x%5").arg(hx(h)).arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}

QString frameStr(quintptr h, QRgb c)
{
    return QStringLiteral("frame %1 #%2").arg(hx(h), QString::number(c & 0xffffff, 16).rightJustified(6, QLatin1Char('0')));
}

// A chamada fala desse HWND? (evita casar "0x1" com "3420x1380")
bool mentions(const QString &call, quintptr h)
{
    return call.contains(QLatin1Char(' ') + hx(h) + QLatin1Char(' ')) || call.endsWith(QLatin1Char(' ') + hx(h));
}

// Simula o sistema: cada "place" pedido vira o rect da janela na varredura seguinte.
void settle(QList<WindowInfo> &snap, const QStringList &calls)
{
    for (const QString &c : calls) {
        if (!c.startsWith(QLatin1String("place ")))
            continue;
        const QStringList p = c.split(QLatin1Char(' '));
        const quintptr h = quintptr(p[1].mid(2).toULongLong(nullptr, 16));
        const QStringList xy = p[2].split(QLatin1Char(','));
        const QStringList wh = p[3].split(QLatin1Char('x'));
        for (WindowInfo &w : snap)
            if (w.hwnd == h)
                w.rect = QRect(xy[0].toInt(), xy[1].toInt(), wh[0].toInt(), wh[1].toInt());
    }
}

const QRect full(10, 50, 3420, 1380);
const QRect left(10, 50, 1705, 1380), right(1725, 50, 1705, 1380);

} // namespace

class TstTilingManager : public QObject
{
    Q_OBJECT

    std::shared_ptr<FakeWindowSystem> sys;
    std::unique_ptr<TilingManager> m;

private slots:
    void init()
    {
        sys = std::make_shared<FakeWindowSystem>();
        sys->workAreas[QStringLiteral("M1")] = QRect(0, 40, 3440, 1400);
        TilingRulesData rules = defaultTilingRules();
        rules.inactiveOpacity = 1.0; // a opacidade tem testes próprios (makeOpacity)
        m = std::make_unique<TilingManager>(sys, rules);
        m->setColors(kActive, kInactive);
        m->setAnimationMs(0); // os testes de animação ligam de novo
    }

    // Aplica a varredura, devolve as chamadas novas e acomoda os rects pedidos na própria lista.
    QStringList step(QList<WindowInfo> &snap, quintptr focused, const QString &desk = D1)
    {
        sys->calls.clear();
        m->apply(snap, desk, focused);
        const QStringList c = sys->calls;
        settle(snap, c);
        return c;
    }

    // Manager com a opacidade padrão (0,9) e, se pedido, arquivo de estado.
    void makeOpacity(TilingRulesData rules = defaultTilingRules(), const QString &statePath = {})
    {
        m = std::make_unique<TilingManager>(sys, rules, statePath);
        m->setColors(kActive, kInactive);
        m->setAnimationMs(0);
    }

    static QStringList opacityCalls(const QStringList &calls)
    {
        return calls.filter(QStringLiteral("opacity "));
    }

    void inactive_windows_get_230_active_255()
    {
        makeOpacity();
        QList<WindowInfo> s{mk(1)};
        // a ativa já nasce opaca: nenhum pedido
        QVERIFY(opacityCalls(step(s, 1)).isEmpty());
        s.prepend(mk(2));
        const QStringList c = step(s, 2);
        QCOMPARE(opacityCalls(c), (QStringList{QStringLiteral("opacity 0x1 230")}));
        QVERIFY(opacityCalls(step(s, 2)).isEmpty()); // só quando muda
    }

    void focus_change_swaps_opacity()
    {
        makeOpacity();
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        const QStringList c = opacityCalls(step(s, 1));
        QCOMPARE(c.size(), 2);
        QVERIFY(c.contains(QStringLiteral("opacity 0x1 255")));
        QVERIFY(c.contains(QStringLiteral("opacity 0x2 230")));
    }

    void opaque_rule_keeps_255()
    {
        TilingRulesData r = defaultTilingRules();
        r.opaque << TilingRule{QStringLiteral("app1.exe"), {}, {}};
        makeOpacity(r);
        QList<WindowInfo> s{mk(2), mk(1)};
        QVERIFY(opacityCalls(step(s, 2)).isEmpty()); // 1 é opaca por regra, 2 está em foco
        QVERIFY(opacityCalls(step(s, 2)).isEmpty());
    }

    void inactive_opacity_1_disables()
    {
        TilingRulesData r = defaultTilingRules();
        r.inactiveOpacity = 1.0;
        makeOpacity(r);
        QList<WindowInfo> s{mk(2), mk(1)};
        QVERIFY(opacityCalls(step(s, 2)).isEmpty());
        QVERIFY(opacityCalls(step(s, 1)).isEmpty());
    }

    void leaving_tiling_restores_opacity()
    {
        makeOpacity();
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2); // 1 fica translúcida
        // solta pelo usuário: volta a 255
        sys->calls.clear();
        m->toggleFloating(1);
        QVERIFY(sys->calls.contains(QStringLiteral("opacity 0x1 255")));
        // 2 sai, translúcida, ao fechar: nenhum trabalho pra HWND morto
        s = QList<WindowInfo>{mk(2), mk(1)};
        step(s, 1);
        s.removeFirst(); // o 2 fecha
        const QStringList c = step(s, 1);
        QVERIFY(opacityCalls(c).isEmpty());
        QVERIFY(!c.join(QLatin1Char(' ')).contains(QStringLiteral("0x2")));
    }

    void release_all_restores_opacity()
    {
        makeOpacity();
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        sys->calls.clear();
        m->releaseAll();
        QVERIFY(sys->calls.contains(QStringLiteral("opacity 0x1 255")));
        QVERIFY(!sys->calls.contains(QStringLiteral("opacity 0x2 255"))); // a ativa nunca foi tocada
    }

    void startup_restores_persisted_opacity()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString state = dir.filePath(QStringLiteral("state/tiling-opacity.json"));
        makeOpacity(defaultTilingRules(), state);
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        QVERIFY(QFile::exists(state)); // 1 translúcida: gravada
        {
            QFile f(state);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QByteArray j = f.readAll();
            QVERIFY(j.contains("\"pid\":501"));
            QVERIFY(j.contains("\"class\":\"Cls\""));
        }
        // "crash": o manager some sem releaseAll; outro nasce com o mesmo arquivo. O HWND 1 virou
        // outro processo (pid diferente) e o 7 é o mesmo: o 7 volta a 255, o 1 é recusado.
        {
            QFile f(state);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write("[{\"hwnd\":\"1\",\"pid\":501,\"class\":\"Cls\"},{\"hwnd\":\"7\",\"pid\":507,\"class\":\"Cls\"}]");
        }
        sys->calls.clear();
        sys->livePid.insert(1, 9999);
        makeOpacity(defaultTilingRules(), state);
        QVERIFY(sys->calls.contains(QStringLiteral("opacity 0x7 255")));
        QVERIFY(sys->calls.contains(QStringLiteral("refused opacity 0x1")));
        QVERIFY(!sys->calls.contains(QStringLiteral("opacity 0x1 255")));
        QVERIFY(!QFile::exists(state)); // limpo
    }

    void opacity_state_written_once_per_apply()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString state = dir.filePath(QStringLiteral("state/tiling-opacity.json"));
        makeOpacity(defaultTilingRules(), state);
        QList<WindowInfo> s{mk(3), mk(2), mk(1)};
        step(s, 3); // 2 e 1 viram translúcidas
        QCOMPARE(m->stateWrites(), 1);
        QVERIFY(QFile::exists(state));
        step(s, 3);
        QCOMPARE(m->stateWrites(), 1); // nada mudou: sem gravação
        step(s, 2); // troca de foco: 3 fica translúcida, 2 opaca
        QCOMPARE(m->stateWrites(), 2);

        // com scheduler: nenhuma gravação até o dono chamar flushOpacityState
        makeOpacity(defaultTilingRules(), dir.filePath(QStringLiteral("state/b.json")));
        int scheduled = 0;
        m->setStateScheduler([&scheduled] { ++scheduled; });
        QList<WindowInfo> s2{mk(3), mk(2), mk(1)};
        step(s2, 3);
        QCOMPARE(scheduled, 1);
        QCOMPARE(m->stateWrites(), 0);
        m->flushOpacityState();
        QCOMPARE(m->stateWrites(), 1);
        m->flushOpacityState(); // limpo: não regrava
        QCOMPARE(m->stateWrites(), 1);
        m->releaseAll(); // grava na hora, apaga o arquivo
        QVERIFY(!QFile::exists(dir.filePath(QStringLiteral("state/b.json"))));
    }

    void first_window_fills_usable_area()
    {
        QList<WindowInfo> s{mk(1)};
        QCOMPARE(step(s, 1), (QStringList{placeStr(1, full), frameStr(1, kActive)}));
        QVERIFY(m->isTiled(1));
    }

    void open_close_reflows()
    {
        QList<WindowInfo> s{mk(1)};
        step(s, 1);
        s.prepend(mk(2));
        const QStringList c = step(s, 2);
        QVERIFY(c.contains(placeStr(1, left)));
        QVERIFY(c.contains(placeStr(2, right)));
        QVERIFY(c.contains(frameStr(2, kActive)));
        QVERIFY(c.contains(frameStr(1, kInactive)));
        s.removeFirst(); // o 2 fecha
        QCOMPARE(step(s, 1), (QStringList{placeStr(1, full), frameStr(1, kActive)}));
        QVERIFY(!m->isTiled(2));
    }

    void minimize_removes_restore_reinserts()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        s[0].minimized = true;
        QCOMPARE(step(s, 1), (QStringList{placeStr(1, full), frameStr(1, kActive)}));
        QVERIFY(!m->isTiled(2));
        s[0].minimized = false;
        const QStringList c = step(s, 2);
        QVERIFY(m->isTiled(2));
        QVERIFY(c.contains(placeStr(1, left)));
        QVERIFY(c.contains(placeStr(2, right)));
    }

    void fullscreen_keeps_slot_and_returns_to_it()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 1); // 1 à esquerda, 2 à direita
        settle(s, {});
        // O Chrome primeiro tira a barra de título e a borda (ainda sem cobrir o monitor)...
        s[1].hasCaption = false;
        s[1].resizable = false;
        QStringList c = step(s, 1);
        QVERIFY(m->isTiled(1));
        for (const QString &call : std::as_const(c))
            QVERIFY2(!call.startsWith(QStringLiteral("place")), qPrintable(call));
        // ...e depois cobre o monitor: a vaga dele fica e o 2 não se mexe.
        s[1].fullscreen = true;
        s[1].rect = QRect(0, 0, 3440, 1440);
        c = step(s, 1);
        QVERIFY(m->isTiled(1));
        for (const QString &call : std::as_const(c))
            QVERIFY2(!call.startsWith(QStringLiteral("place")), qPrintable(call));
        // A borda sai (senão vira uma linha clara em volta do vídeo), uma vez só.
        QCOMPARE(c, (QStringList{QStringLiteral("resetframe 0x1")}));
        QVERIFY(step(s, 1).isEmpty());
        // Sai da tela cheia: volta para a esquerda, o 2 continua à direita.
        s[1].fullscreen = false;
        s[1].hasCaption = true;
        s[1].resizable = true;
        c = step(s, 1);
        QVERIFY(c.contains(placeStr(1, left)));
        QVERIFY(c.contains(frameStr(1, kActive))); // e a borda volta
        QVERIFY(!c.contains(placeStr(2, left)));
        QCOMPARE(m->tiledOn(D1, QStringLiteral("M1")), (QList<quintptr>{1, 2}));
    }

    // Jogo em tela cheia exclusiva (Path of Exile 2): ao abrir e a cada Alt+Tab a janela passa
    // um instante com barra de título e borda. Encaixar ali tirava o jogo da tela cheia.
    void game_is_never_touched_across_alt_tab()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        s[0].game = true;
        const auto untouched = [&](const QStringList &c) {
            return std::none_of(c.begin(), c.end(), [](const QString &call) { return mentions(call, 2); });
        };
        // Abrindo, ainda com barra: só tira a borda que um TAMA anterior possa ter deixado
        // (morto sem limpar); em tela cheia ela é uma linha clara em volta do jogo.
        QCOMPARE(step(s, 2).filter(QStringLiteral("0x2")), (QStringList{QStringLiteral("resetframe 0x2")}));
        s[0].fullscreen = true;
        s[0].hasCaption = s[0].resizable = false;
        s[0].rect = QRect(0, 0, 3440, 1440);
        QVERIFY(untouched(step(s, 2)));
        s[0].fullscreen = false;
        s[0].hasCaption = s[0].resizable = s[0].minimized = true;
        QVERIFY(untouched(step(s, 1)));
        s[0].minimized = false; // voltando: barra de título antes de cobrir o monitor
        QVERIFY(untouched(step(s, 2)));
        QVERIFY(!m->isTiled(2));
    }

    // Primeira vez que o jogo abre: o Windows só o registra como jogo depois. Solta e desfaz a borda.
    void window_found_to_be_a_game_leaves_the_tree()
    {
        QList<WindowInfo> s{mk(1)};
        step(s, 1);
        QVERIFY(m->isTiled(1));
        s[0].game = true;
        const QStringList c = step(s, 1);
        QVERIFY(!m->isTiled(1));
        QCOMPARE(c.filter(QStringLiteral("resetframe")).size(), 1);
        QVERIFY(c.filter(QStringLiteral("place")).isEmpty());
    }

    void unchanged_snapshot_is_noop()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        QVERIFY(step(s, 2).isEmpty());
        QVERIFY(step(s, 2).isEmpty());
    }

    void shell_hidden_window_never_refused()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        // Escondida pelo Tamashi: o place do real a recusaria (invisível); aqui nem é pedido.
        sys->refusePlace.insert(1);
        s[1].shellHidden = true;
        s[1].rect = QRect(0, 0, 10, 10); // longe do alvo: pediria um place
        const QStringList c = step(s, 2);
        for (const QString &x : c)
            QVERIFY2(!mentions(x, 1), qPrintable(x));
        QVERIFY(m->isTiled(1)); // segue na árvore: nunca "recusou"
        // Voltou a ficar visível (e a aceitar): é posicionada de novo.
        sys->refusePlace.clear();
        s[1].shellHidden = false;
        s[1].rect = QRect(0, 0, 10, 10);
        const QStringList c2 = step(s, 2);
        QVERIFY(c2.contains(placeStr(1, left)) || c2.contains(placeStr(1, right)));
        QVERIFY(m->isTiled(1));
    }

    void own_place_echo_is_noop()
    {
        QList<WindowInfo> s{mk(1)};
        step(s, 1);
        s[0].rect = full.adjusted(1, -2, 2, 0); // dentro de 2 px
        QVERIFY(step(s, 1).isEmpty());
    }

    void resisting_window_stops_after_two_tries()
    {
        QList<WindowInfo> s{mk(1, QRect(500, 500, 100, 100))};
        int places = 0;
        for (int i = 0; i < 6; ++i) {
            const QStringList c = step(s, 1);
            s[0].rect = QRect(500, 500, 100, 100); // a janela não cede
            for (const QString &x : c)
                if (x.startsWith(QLatin1String("place ")))
                    ++places;
        }
        QCOMPARE(places, 1 + TilingManager::kMaxPlaceTries);
        // Alvo novo: volta a tentar.
        s.prepend(mk(2));
        QVERIFY(step(s, 2).contains(placeStr(1, left)));
    }

    void float_rule_window_untouched()
    {
        WindowInfo calc = mk(1);
        calc.exePath = QStringLiteral("C:/Windows/System32/CalculatorApp.exe");
        QList<WindowInfo> s{calc};
        QVERIFY(step(s, 1).isEmpty());
        QVERIFY(!m->isTiled(1));
        s.append(mk(2));
        const QStringList c = step(s, 1);
        for (const QString &x : c)
            QVERIFY2(!mentions(x, 1), qPrintable(x));
        QVERIFY(c.contains(placeStr(2, full)));
    }

    void toggle_floating_resets_frame_and_reflows()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        sys->calls.clear();
        QCOMPARE(m->toggleFloating(2), true);
        QVERIFY(sys->calls.contains(QStringLiteral("resetframe 0x2")));
        QVERIFY(sys->calls.contains(placeStr(1, full)));
        QVERIFY(!m->isTiled(2));
        sys->calls.clear();
        QCOMPARE(m->toggleFloating(2), false);
        QVERIFY(m->isTiled(2));
        QVERIFY(sys->calls.contains(placeStr(2, right)));
        QVERIFY(sys->calls.contains(placeStr(1, left)));
    }

    void focus_alone_returns_other_tiled_only()
    {
        WindowInfo calc = mk(3);
        calc.exePath = QStringLiteral("C:/Windows/System32/CalculatorApp.exe");
        QList<WindowInfo> s{calc, mk(2), mk(1)};
        step(s, 1);
        QCOMPARE(m->focusAlone(1), (QList<quintptr>{2}));
        QCOMPARE(m->focusAlone(3), QList<quintptr>());
    }

    void zoomed_triggers_restore_and_focus_alone()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        s[0].zoomed = true;
        sys->calls.clear();
        const QList<quintptr> r = m->apply(s, D1, 2);
        QCOMPARE(r, (QList<quintptr>{1}));
        QVERIFY(sys->calls.contains(QStringLiteral("restore 0x2")));
        // Continuando maximizada, não repete.
        sys->calls.clear();
        QVERIFY(m->apply(s, D1, 2).isEmpty());
        QVERIFY(!sys->calls.contains(QStringLiteral("restore 0x2")));
    }

    void drag_onto_other_tile_swaps()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // a varredura seguinte já traz os rects acomodados
        sys->cursor = QPoint(2600, 700); // no miolo do tile do 2
        m->moveSizeStarted(1);
        m->moveSizeEnded(1);
        const QStringList c = step(s, 2); // a decisão sai na varredura seguinte
        QVERIFY(c.contains(placeStr(1, right)));
        QVERIFY(c.contains(placeStr(2, left)));
    }

    void border_resize_does_not_swap()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(2600, 700); // sobre o miolo do tile do 2
        m->moveSizeStarted(1);
        m->moveSizeEnded(1);
        s[1].rect = QRect(left.x(), left.y(), left.width() + 200, left.height()); // redimensionada pela borda
        const QStringList c = step(s, 2);
        // Não troca: o divisor segue a borda nova (1 mais larga, 2 encolhe).
        QVERIFY(!c.contains(placeStr(1, right)));
        QVERIFY(!c.contains(placeStr(2, left)));
        const QRect wide(left.x(), left.y(), left.width() + 200, left.height());
        const QRect narrow(wide.x() + wide.width() + 10, right.y(), right.width() - 200, right.height());
        QVERIFY(c.contains(placeStr(1, wide)));
        QVERIFY(c.contains(placeStr(2, narrow)));
    }

    // Segurando a borda: a vizinha acompanha a cada varredura, antes de soltar; a segurada
    // não recebe place (fica com o usuário).
    void live_border_resize_moves_neighbour()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        m->moveSizeStarted(1);
        s[1].rect = QRect(left.x(), left.y(), left.width() + 300, left.height());
        const QStringList c = step(s, 2);
        const QRect narrow(left.x() + left.width() + 300 + 10, right.y(), right.width() - 300, right.height());
        QVERIFY(c.contains(placeStr(2, narrow)));
        QVERIFY(c.filter(QStringLiteral("place 0x1 ")).isEmpty());
    }

    // O tamanho escolhido fica: abrir outra janela não volta pro meio a meio.
    void resized_split_survives_new_window()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        m->moveSizeStarted(1);
        m->moveSizeEnded(1);
        s[1].rect = QRect(left.x(), left.y(), left.width() + 200, left.height());
        step(s, 2);
        s[1].rect = QRect(left.x(), left.y(), left.width() + 200, left.height());
        s.prepend(mk(3));
        const QStringList c = step(s, 3);
        QVERIFY(c.filter(QStringLiteral("place 0x1 ")).isEmpty()); // a 1 continua com a largura nova
    }

    void first_seen_zoomed_is_restored_then_placed()
    {
        WindowInfo w = mk(1);
        w.zoomed = true;
        QList<WindowInfo> s{w};
        sys->calls.clear();
        const QList<quintptr> r = m->apply(s, D1, 1);
        QVERIFY(r.isEmpty());
        const int ir = int(sys->calls.indexOf(QStringLiteral("restore 0x1")));
        const int ip = int(sys->calls.indexOf(placeStr(1, full)));
        QVERIFY(ir >= 0);
        QVERIFY(ip > ir);
    }

    void new_window_splits_previously_focused_tile()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 1); // 1 à esquerda, 2 à direita; o foco fica no 1
        step(s, 1);
        s.prepend(mk(3));
        const QStringList c = step(s, 3); // a nova já é a ativa ao ser varrida
        for (const QString &x : c)
            QVERIFY2(!x.startsWith(QStringLiteral("place 0x2 ")), qPrintable(x));
        bool placed3 = false;
        for (const QString &x : c)
            placed3 = placed3 || x.startsWith(QStringLiteral("place 0x3 "));
        QVERIFY(placed3);
    }

    void drop_on_self_snaps_back()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(12, 700); // faixa da borda do próprio tile do 1
        m->moveSizeStarted(1);
        m->moveSizeEnded(1);
        QCOMPARE(step(s, 2), (QStringList{placeStr(1, left)}));
        QVERIFY(m->isTiled(1) && m->isTiled(2));
    }

    void drag_to_edge_builds_lucas_layout()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // 1 à esquerda, 2 à direita
        s.prepend(mk(3));
        step(s, 3); // o 3 divide o 2: 2 em cima, 3 embaixo, à direita
        step(s, 3);
        // Arrasta o 2 pra faixa de baixo do tile do 1: X e Y empilhadas à esquerda, 3 inteiro à direita.
        sys->cursor = QPoint(800, 1350);
        m->moveSizeStarted(2);
        m->moveSizeEnded(2);
        const QStringList c = step(s, 2);
        QVERIFY(c.contains(placeStr(1, QRect(10, 50, 1705, 685))));
        QVERIFY(c.contains(placeStr(2, QRect(10, 745, 1705, 685))));
        QVERIFY(c.contains(placeStr(3, right)));
    }

    void drag_to_empty_spot_snaps_back()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // a varredura seguinte já traz os rects acomodados
        sys->cursor = QPoint(-50, -50);
        m->moveSizeStarted(1);
        m->moveSizeEnded(1);
        QCOMPARE(step(s, 2), (QStringList{placeStr(1, left)}));
    }

    // --- Win+seta (moveDirection) ---

    void move_direction_swaps_with_neighbour()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // 1 à esquerda, 2 à direita
        sys->calls.clear();
        QVERIFY(m->moveDirection(1, DropSide::Right));
        QVERIFY(sys->calls.contains(placeStr(1, right)));
        QVERIFY(sys->calls.contains(placeStr(2, left)));
        settle(s, sys->calls);
        QVERIFY(!m->moveDirection(1, DropSide::Right)); // já ocupa a borda inteira, sem outro monitor
        // Nada em cima: vira a linha de cima inteira, o 2 vai pra baixo.
        sys->calls.clear();
        QVERIFY(m->moveDirection(1, DropSide::Top));
        QVERIFY(sys->calls.contains(placeStr(1, QRect(10, 50, 3420, 685))));
        QVERIFY(sys->calls.contains(placeStr(2, QRect(10, 745, 3420, 685))));
    }

    // Empilhadas (cima/baixo): Win+← na de baixo põe as duas lado a lado.
    void move_direction_stacked_to_side_by_side()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        QVERIFY(m->moveDirection(2, DropSide::Bottom)); // 1 em cima, 2 embaixo
        settle(s, sys->calls);
        step(s, 2);
        sys->calls.clear();
        QVERIFY(m->moveDirection(2, DropSide::Left));
        QVERIFY(sys->calls.contains(placeStr(2, left)));
        QVERIFY(sys->calls.contains(placeStr(1, right)));
    }

    // O exemplo do Lucas: navegador em cima à esquerda, Claude embaixo à esquerda, Discord à
    // direita. Win+← no Claude: ele fica com a coluna da esquerda inteira, o resto à direita.
    void move_direction_edge_takes_full_column()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 1);
        step(s, 1); // 1 à esquerda, 2 à direita
        s.prepend(mk(3));
        step(s, 1); // o 3 divide o 1 (o foco): 1 em cima, 3 embaixo, à esquerda
        step(s, 3);
        sys->calls.clear();
        QVERIFY(m->moveDirection(3, DropSide::Left));
        QVERIFY(sys->calls.contains(placeStr(3, left)));
        // 1 e 2 dividem a metade da direita.
        bool placed1 = false, placed2 = false;
        for (const QString &c : std::as_const(sys->calls)) {
            placed1 = placed1 || (c.startsWith(QStringLiteral("place 0x1 ")) && c.contains(QStringLiteral(" 1725,")));
            placed2 = placed2 || c.startsWith(QStringLiteral("place 0x2 "));
        }
        QVERIFY2(placed1 && placed2, qPrintable(sys->calls.join(QLatin1String(" | "))));
        settle(s, sys->calls);
        // De novo: já ocupa a coluna inteira e não há outro monitor: nada.
        QVERIFY(!m->moveDirection(3, DropSide::Left));
    }

    void move_direction_vertical_with_three()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        s.prepend(mk(3));
        step(s, 3); // 2 em cima, 3 embaixo, à direita
        step(s, 3);
        const QRect topRight(1725, 50, 1705, 685), bottomRight(1725, 745, 1705, 685);
        sys->calls.clear();
        QVERIFY(m->moveDirection(3, DropSide::Top));
        QVERIFY(sys->calls.contains(placeStr(3, topRight)));
        QVERIFY(sys->calls.contains(placeStr(2, bottomRight)));
        settle(s, sys->calls);
        // Da direita pra esquerda: o 1 (altura toda) é a vizinha.
        sys->calls.clear();
        QVERIFY(m->moveDirection(3, DropSide::Left));
        QVERIFY(sys->calls.contains(placeStr(3, left)));
        QVERIFY(sys->calls.contains(placeStr(1, topRight)));
    }

    void move_direction_to_other_monitor()
    {
        sys->workAreas[QStringLiteral("M2")] = QRect(3440, 40, 1920, 1040);
        WindowInfo w3 = mk(3, QRect(3500, 100, 800, 600));
        w3.monitor = QStringLiteral("M2");
        QList<WindowInfo> s{w3, mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // M1: 1 à esquerda, 2 à direita; M2: só o 3
        sys->calls.clear();
        QVERIFY(m->moveDirection(2, DropSide::Right));
        // Entra no M2 pela esquerda do 3; o 1 fica com o M1 inteiro.
        QVERIFY(sys->calls.contains(placeStr(2, QRect(3450, 50, 945, 1020))));
        QVERIFY(sys->calls.contains(placeStr(3, QRect(4405, 50, 945, 1020))));
        QVERIFY(sys->calls.contains(placeStr(1, full)));
    }

    // --- preview do arrasto (a mesma decisão do soltar) ---

    void preview_split_matches_drop()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // 1 à esquerda, 2 à direita
        sys->cursor = QPoint(800, 700); // agarra o 1 no miolo
        m->moveSizeStarted(1);
        sys->cursor = QPoint(2577, 1350); // faixa de baixo do tile do 2
        const QRect bottom(10, 745, 3420, 685), top(10, 50, 3420, 685);
        sys->calls.clear();
        QCOMPARE(m->dropPreview(sys->cursor), bottom);
        // Ao vivo: o 2 já sobe para a metade de cima; a arrastada não recebe place.
        QVERIFY(sys->calls.contains(placeStr(2, top)));
        QVERIFY(sys->calls.filter(QStringLiteral("place 0x1 ")).isEmpty());
        settle(s, sys->calls);
        // De novo no mesmo lugar: nada muda.
        sys->calls.clear();
        m->dropPreview(sys->cursor);
        QVERIFY(sys->calls.filter(QStringLiteral("place ")).isEmpty());
        m->moveSizeEnded(1);
        const QStringList c = step(s, 2);
        QVERIFY(c.contains(placeStr(1, bottom)));
        QVERIFY(c.filter(QStringLiteral("place 0x2 ")).isEmpty()); // o 2 já estava no lugar
    }

    // As zonas seguem onde as janelas estão na tela; sobre o espaço que abriu, o plano fica.
    void preview_zones_follow_screen_and_hold_in_slot()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(800, 700);
        m->moveSizeStarted(1);
        sys->calls.clear();
        QCOMPARE(m->dropPreview(QPoint(2577, 740)), right); // miolo do 2: troca, o 2 vai pra esquerda
        QVERIFY(sys->calls.contains(placeStr(2, left)));
        settle(s, sys->calls);
        // Mesmo cursor, agora no espaço que abriu: continua "troca" (não vai e volta).
        sys->calls.clear();
        QCOMPARE(m->dropPreview(QPoint(2577, 740)), right);
        QVERIFY(sys->calls.filter(QStringLiteral("place ")).isEmpty());
        // Faixa da esquerda do 2, onde ele está agora: o 1 à esquerda dele, o 2 volta pra direita.
        QCOMPARE(m->dropPreview(QPoint(100, 700)), left);
        QVERIFY(sys->calls.contains(placeStr(2, right)));
        settle(s, sys->calls);
        // Soltar segue o último plano mostrado.
        sys->cursor = QPoint(100, 700);
        m->moveSizeEnded(1);
        const QStringList c = step(s, 2);
        QVERIFY(c.contains(placeStr(1, left)));
        QVERIFY(c.filter(QStringLiteral("place 0x2 ")).isEmpty());
    }

    void preview_swap_and_snap_back()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(800, 700);
        m->moveSizeStarted(1);
        QCOMPARE(m->dropPreview(QPoint(800, 700)), left);   // sobre a própria vaga
        QCOMPARE(m->dropPreview(QPoint(2577, 740)), right); // miolo do 2: troca
        QCOMPARE(m->dropPreview(QPoint(-50, -50)), left);   // fora de tudo: volta
        QCOMPARE(m->dropPreview(QPoint(800, 700)), left);   // de novo na vaga (o 2 voltou pra direita)
        m->moveSizeEnded(1);
        QVERIFY(!m->dropPreview(QPoint(2577, 740)).isValid()); // soltou: sem preview
    }

    void preview_hidden_when_grabbed_by_border()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(left.right() - 3, 700); // borda direita do 1: redimensionar
        m->moveSizeStarted(1);
        QVERIFY(!m->dropPreview(QPoint(2577, 740)).isValid());
    }

    // Miolo maior que a faixa antiga de 25%: perto (mas não colado) da borda já divide.
    void drop_at_30_percent_band_splits()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(800, 700);
        m->moveSizeStarted(1);
        // 28% da altura do tile do 2 a partir de cima: dividia? com 25% era troca
        const QPoint p(2577, 50 + int(1380 * 0.28));
        QCOMPARE(m->dropPreview(p), QRect(10, 50, 3420, 685));
    }

    // Arrastar para outro monitor: a janela fica na árvore dela durante o arrasto (os tiles não
    // se mexem embaixo do cursor) e, ao soltar, entra no tile sob o cursor no outro monitor.
    void drag_across_monitors_lands_under_cursor()
    {
        sys->workAreas[QStringLiteral("M2")] = QRect(3440, 40, 1920, 1040);
        WindowInfo w3 = mk(3, QRect(3500, 100, 800, 600));
        w3.monitor = QStringLiteral("M2");
        QList<WindowInfo> s{w3, mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // M1: 1 à esquerda, 2 à direita; M2: só o 3
        sys->cursor = QPoint(800, 700);
        m->moveSizeStarted(1);
        // No meio do arrasto a varredura já vê o 1 no M2: ninguém se mexe.
        s[2].monitor = QStringLiteral("M2");
        s[2].rect = QRect(4800, 300, 1705, 1380);
        const QStringList mid = step(s, 2);
        for (const QString &x : mid)
            QVERIFY2(!x.startsWith(QStringLiteral("place ")), qPrintable(x));
        sys->cursor = QPoint(5300, 560); // faixa da direita do tile do 3
        const QRect m2left(3450, 50, 945, 1020), m2right(4405, 50, 945, 1020);
        sys->calls.clear();
        QCOMPARE(m->dropPreview(sys->cursor), m2right);
        // Ao vivo: o 3 abre espaço no M2 e o 2 ocupa o M1 inteiro.
        QVERIFY(sys->calls.contains(placeStr(3, m2left)));
        QVERIFY(sys->calls.contains(placeStr(2, full)));
        settle(s, sys->calls);
        m->moveSizeEnded(1);
        const QStringList c = step(s, 2);
        QVERIFY(c.contains(placeStr(1, m2right)));
        QVERIFY(c.filter(QStringLiteral("place 0x3 ")).isEmpty());
        QVERIFY(c.filter(QStringLiteral("place 0x2 ")).isEmpty());
        // A varredura seguinte (já no M2) não tira o 1 do lugar.
        const QStringList after = step(s, 2);
        for (const QString &x : after)
            QVERIFY2(!mentions(x, 1) || !x.startsWith(QStringLiteral("place ")), qPrintable(x));
    }

    // Arrastar para um monitor sem nenhuma janela encaixada: não há tile sob o cursor, mas o
    // cursor está noutro monitor, então a janela vai para lá (ocupa a área toda). Antes voltava.
    void drag_to_empty_monitor_moves_there()
    {
        sys->workAreas[QStringLiteral("M2")] = QRect(3440, 40, 1920, 1040);
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        step(s, 2); // M1: 1 à esquerda, 2 à direita; M2 vazio
        sys->cursor = QPoint(800, 700);
        m->moveSizeStarted(1);
        s[1].monitor = QStringLiteral("M2");
        s[1].rect = QRect(4000, 300, 1705, 1380);
        step(s, 2);
        sys->cursor = QPoint(4400, 500);
        const QRect m2full(3450, 50, 1900, 1020);
        sys->calls.clear();
        QCOMPARE(m->dropPreview(sys->cursor), m2full);
        QVERIFY(sys->calls.contains(placeStr(2, full))); // o 2 já ocupa o M1 inteiro
        settle(s, sys->calls);
        m->moveSizeEnded(1);
        QVERIFY(step(s, 2).contains(placeStr(1, m2full)));
        QVERIFY(m->tiledOn(D1, QStringLiteral("M2")).contains(1));
        QVERIFY(!m->tiledOn(D1, QStringLiteral("M1")).contains(1));
        // Varreduras seguintes (já no M2, depois da carência): fica.
        for (int i = 0; i < 2; ++i)
            for (const QString &x : step(s, 2))
                QVERIFY2(!mentions(x, 1) || !x.startsWith(QStringLiteral("place ")), qPrintable(x));
    }

    // Soltar no vão de outro monitor que já tem janelas: entra na árvore daquele monitor.
    void drag_to_gap_on_other_monitor_joins_it()
    {
        sys->workAreas[QStringLiteral("M2")] = QRect(3440, 40, 1920, 1040);
        WindowInfo w3 = mk(3, QRect(3500, 100, 800, 600));
        w3.monitor = QStringLiteral("M2");
        QList<WindowInfo> s{w3, mk(2), mk(1)};
        step(s, 2);
        step(s, 2);
        sys->cursor = QPoint(800, 700);
        m->moveSizeStarted(1);
        sys->cursor = QPoint(3445, 45); // no gap externo do M2, fora do tile do 3
        QVERIFY(m->dropPreview(sys->cursor).isValid());
        m->moveSizeEnded(1);
        step(s, 2);
        QVERIFY(m->tiledOn(D1, QStringLiteral("M2")).contains(1));
        QVERIFY(m->tiledOn(D1, QStringLiteral("M2")).contains(3));
    }

    // --- animação (150 ms, ease-out cúbico) ---
    static QRect lerpRect(const QRect &a, const QRect &b, double t)
    {
        const double e = 1.0 - std::pow(1.0 - t, 3);
        auto mix = [e](int x, int y) { return qRound(x + (y - x) * e); };
        return QRect(mix(a.x(), b.x()), mix(a.y(), b.y()), mix(a.width(), b.width()), mix(a.height(), b.height()));
    }

    // Uma janela já na tela (1) e a abertura de outra (2): a 1 desliza de `full` até `left`.
    QList<WindowInfo> startSlide(qint64 &clock, QStringList &calls)
    {
        m->setAnimationMs(TilingManager::kAnimMs);
        m->setClock([&clock] { return clock; });
        QList<WindowInfo> s{mk(1)};
        step(s, 1);
        s.prepend(mk(2));
        calls = step(s, 2);
        return s;
    }

    void drag_started_mid_animation_is_drag_not_resize()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        clock = 75;
        m->tick(); // a janela 1 está no meio do deslize; a varredura ainda tem o rect antigo
        const QRect mid = lerpRect(full, left, 0.5);
        m->moveSizeStarted(1);
        s[1].rect = mid; // tamanho real que ela tinha ao ser agarrada
        sys->cursor = QPoint(2577, 740); // miolo do tile do 2
        m->moveSizeEnded(1);
        m->setAnimationMs(0);
        const QStringList r = step(s, 1);
        QVERIFY(r.contains(placeStr(1, right))); // trocou de lugar: não foi lida como redimensionar
        QVERIFY(r.contains(placeStr(2, left)));
    }

    // Minimizar no meio do deslize: nunca mais um place nela (no Windows, um place numa janela
    // minimizada a arrasta pro canto como tirinha).
    void minimized_mid_animation_gets_no_place()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        QVERIFY(m->animating());
        clock = 75;
        m->noteMinimizing(1); // o minimizar foi pedido; a varredura ainda não sabe
        sys->calls.clear();
        m->tick();
        for (const QString &x : std::as_const(sys->calls))
            QVERIFY2(!mentions(x, 1), qPrintable(x));
        // varredura atrasada (ainda não minimizada): também não mexe
        sys->calls.clear();
        m->apply(s, D1, 2);
        m->tick();
        for (const QString &x : std::as_const(sys->calls))
            QVERIFY2(!x.startsWith(QLatin1String("place ")) || !mentions(x, 1), qPrintable(x));
    }

    void tick_skips_minimized()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        clock = 75;
        s[1].minimized = true; // a varredura traz a janela 1 minimizada, no meio do deslize
        sys->calls.clear();
        m->apply(s, D1, 2);
        clock = 100;
        m->tick();
        clock = 150;
        m->tick();
        for (const QString &x : std::as_const(sys->calls))
            QVERIFY2(!x.startsWith(QLatin1String("place ")) || !mentions(x, 1), qPrintable(x));
    }

    void move_animates_over_150ms()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        QVERIFY(c.contains(placeStr(1, full))); // t=0: posição inicial
        QVERIFY(!c.contains(placeStr(1, left)));
        QVERIFY(m->animating());
        clock = 75;
        sys->calls.clear();
        m->tick();
        QVERIFY(sys->calls.contains(placeStr(1, lerpRect(full, left, 0.5))));
        QVERIFY(m->animating());
        clock = 150;
        sys->calls.clear();
        m->tick();
        QVERIFY(sys->calls.contains(placeStr(1, left)));
        QVERIFY(!m->animating());
        sys->calls.clear();
        m->tick();
        QVERIFY(sys->calls.isEmpty());
    }

    void new_window_not_animated()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        QVERIFY(c.contains(placeStr(2, right))); // a nova vai direto pro tile
        QCOMPARE(m->animating(), true);          // só por causa da 1
        clock = 150;
        m->tick();
        QVERIFY(!m->animating());
        QList<WindowInfo> only{mk(7)};
        TilingManager m2(sys, defaultTilingRules());
        m2.setClock([&clock] { return clock; });
        m2.apply(only, D1, 7);
        QVERIFY(!m2.animating());
    }

    void animation_steps_do_not_count_as_resist()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        for (int i = 1; i <= 5; ++i) { // varreduras com o eco intermediário, mais que kMaxPlaceTries
            clock = i * 20;
            sys->calls.clear();
            m->tick();
            settle(s, sys->calls);
            sys->calls.clear();
            m->apply(s, D1, 2);
            for (const QString &call : std::as_const(sys->calls))
                QVERIFY2(!(call.startsWith(QLatin1String("place ")) && mentions(call, 1)), qPrintable(call));
        }
        clock = 150;
        sys->calls.clear();
        m->tick();
        settle(s, sys->calls);
        QVERIFY(!m->animating());
        QVERIFY(step(s, 2).isEmpty()); // no alvo: nada a fazer
    }

    void retarget_mid_animation_starts_from_current()
    {
        qint64 clock = 0;
        QStringList c;
        QList<WindowInfo> s = startSlide(clock, c);
        clock = 75;
        sys->calls.clear();
        m->tick();
        const QRect mid = lerpRect(full, left, 0.5);
        settle(s, sys->calls);
        s.prepend(mk(3)); // abre outra janela dividindo a 1 (em foco): o alvo da 1 muda
        sys->calls.clear();
        m->apply(s, D1, 1);
        QVERIFY(sys->calls.contains(placeStr(1, mid))); // recomeça de onde estava
        QVERIFY(m->animating());
        clock = 75 + 149;
        m->tick();
        QVERIFY(m->animating());
        clock = 75 + 150;
        sys->calls.clear();
        m->tick();
        QVERIFY(!m->animating());
        bool exact = false;
        for (const QString &call : std::as_const(sys->calls))
            exact = exact || (call.startsWith(QLatin1String("place ")) && mentions(call, 1));
        QVERIFY(exact);
    }

    void no_place_during_move_size()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        m->moveSizeStarted(1);
        // Arrastada (mesmo tamanho; mudar de tamanho segurando é redimensionar pela borda).
        s[1].rect = QRect(900, 900, left.width(), left.height());
        QVERIFY(step(s, 2).isEmpty());
        s.prepend(mk(3));
        const QStringList c = step(s, 3);
        for (const QString &x : c)
            QVERIFY2(!x.startsWith(QStringLiteral("place 0x1 ")), qPrintable(x));
        QVERIFY(c.contains(QStringLiteral("frame 0x3 #89b4fa")));
    }

    void desktop_switch_applies_new_tree_only()
    {
        QList<WindowInfo> s{mk(3, QRect(0, 0, 500, 500), D2), mk(1), mk(2, QRect(0, 0, 500, 500), D2)};
        QStringList c = step(s, 1, D1);
        QVERIFY(c.contains(placeStr(1, full)));
        for (const QString &x : c)
            QVERIFY2(!x.contains(QStringLiteral("0x2")) && !x.contains(QStringLiteral("0x3")), qPrintable(x));
        c = step(s, 3, D2);
        // entram em ordem inversa da varredura: 2 primeiro, 3 divide a última inserida
        QVERIFY(c.contains(placeStr(2, left)));
        QVERIFY(c.contains(placeStr(3, right)));
        for (const QString &x : c)
            QVERIFY2(!mentions(x, 1), qPrintable(x));
        // Voltando: nada mudou na primeira árvore.
        QVERIFY(step(s, 1, D1).filter(QStringLiteral("place")).isEmpty());
    }

    void cloaked_never_touched()
    {
        QList<WindowInfo> s{mk(2, QRect(0, 0, 500, 500), D2), mk(1)};
        for (int i = 0; i < 3; ++i) {
            const QStringList c = step(s, 1);
            for (const QString &x : c)
                QVERIFY2(!x.contains(QStringLiteral("0x2")), qPrintable(x));
        }
        QVERIFY(!m->isTiled(0x99));
    }

    void focus_change_recolors_two_windows()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        QCOMPARE(step(s, 1), (QStringList{frameStr(1, kActive), frameStr(2, kInactive)}));
    }

    void refused_place_floats_window()
    {
        sys->refusePlace.insert(1);
        QList<WindowInfo> s{mk(1)};
        QCOMPARE(step(s, 1), (QStringList{QStringLiteral("refused place 0x1"), QStringLiteral("resetframe 0x1")}));
        QVERIFY(!m->isTiled(1));
        s.prepend(mk(2));
        const QStringList c = step(s, 2);
        QVERIFY(!c.contains(QStringLiteral("refused place 0x1")));
        QVERIFY(c.contains(placeStr(2, full)));
    }

    void release_all_resets_and_goes_inert()
    {
        QList<WindowInfo> s{mk(2), mk(1)};
        step(s, 2);
        sys->calls.clear();
        m->releaseAll();
        QCOMPARE(sys->calls.size(), 2);
        QVERIFY(sys->calls.contains(QStringLiteral("resetframe 0x1")));
        QVERIFY(sys->calls.contains(QStringLiteral("resetframe 0x2")));
        s.prepend(mk(3));
        QVERIFY(step(s, 3).isEmpty());
        QVERIFY(m->apply(s, D1, 3).isEmpty());
        m->setColors(1, 2);
        QVERIFY(sys->calls.isEmpty());
    }
};

QTEST_MAIN(TstTilingManager)
#include "tst_tilingmanager.moc"
