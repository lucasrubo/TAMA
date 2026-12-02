// Motor dwindle do gerenciador de janelas: árvore pura, sem Win32.
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include "tiling.h"

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_HyprlandPlugin)

class TstTiling : public QObject
{
    Q_OBJECT
private slots:
    void one_window_fills_area()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        QCOMPARE(t.size(), 1);
        QCOMPARE(t.layout(area, 10).value(1), area);
    }

    void two_split_along_longer_side()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(1), QRect(10, 10, 1705, 1380));
        QCOMPARE(l.value(2), QRect(1725, 10, 1705, 1380));
        QCOMPARE(t.leaves(), (QList<quintptr>{1, 2}));
    }

    void third_splits_focused_leaf()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        t.insert(3, 2, area);
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(1), QRect(10, 10, 1705, 1380));
        QCOMPARE(l.value(2), QRect(1725, 10, 1705, 685));
        QCOMPARE(l.value(3), QRect(1725, 705, 1705, 685));
        QCOMPARE(l.value(3).top() - l.value(2).bottom() - 1, 10);
    }

    // Redimensionar pela borda: a divisão segue a borda nova e a vizinha se acomoda.
    void resize_right_edge_moves_divider()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        // A janela 1 (1705 de largura) foi alargada pra 2300.
        QVERIFY(t.resizeLeaf(1, QRect(10, 10, 2300, 1380), area, 10));
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(1), QRect(10, 10, 2300, 1380));
        QCOMPARE(l.value(2), QRect(2320, 10, 1110, 1380));
    }

    void resize_left_edge_of_second()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        // A borda esquerda da 2 foi puxada de 1725 pra 1200.
        QVERIFY(t.resizeLeaf(2, QRect(1200, 10, 2230, 1380), area, 10));
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(1), QRect(10, 10, 1180, 1380));
        QCOMPARE(l.value(2), QRect(1200, 10, 2230, 1380));
    }

    void resize_bottom_edge_of_stacked()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        t.insert(3, 2, area); // 2 em cima, 3 embaixo, à direita
        // A borda de baixo da 2 desceu de 695 pra 1000; a de cima e a largura não mudam.
        QVERIFY(t.resizeLeaf(2, QRect(1725, 10, 1705, 991), area, 10));
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(2), QRect(1725, 10, 1705, 991));
        QCOMPARE(l.value(3), QRect(1725, 1011, 1705, 379));
        QCOMPARE(l.value(1), QRect(10, 10, 1705, 1380)); // a coluna da esquerda fica
    }

    void resize_two_edges_at_once()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        t.insert(3, 2, area);
        // A 3 (embaixo à direita) puxada pelo canto de cima à esquerda.
        QVERIFY(t.resizeLeaf(3, QRect(1400, 500, 2030, 890), area, 10));
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(3), QRect(1400, 500, 2030, 890));
        QCOMPARE(l.value(1).right(), 1389); // divisor vertical seguiu a borda esquerda
        QCOMPARE(l.value(2).bottom(), 489); // e o horizontal, a de cima
    }

    void resize_clamps_ratio()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        QVERIFY(t.resizeLeaf(1, QRect(10, 10, 3400, 1380), area, 10));
        const auto l = t.layout(area, 10);
        QVERIFY(l.value(2).width() >= 300); // nunca menos de 10% pra vizinha
    }

    void resize_outer_edge_does_nothing()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        // A borda esquerda da 1 encosta na área: não há divisor ali.
        QVERIFY(!t.resizeLeaf(1, QRect(200, 10, 1515, 1380), area, 10));
        QCOMPARE(t.layout(area, 10).value(1), QRect(10, 10, 1705, 1380));
    }

    void ratio_survives_insert_elsewhere()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        QVERIFY(t.resizeLeaf(1, QRect(10, 10, 2300, 1380), area, 10));
        t.insert(3, 2, area); // divide a da direita
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(1).width(), 2300);
    }

    void insert_without_target_splits_last_inserted()
    {
        const QRect area(0, 0, 2000, 1000);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 0, area);
        t.insert(3, 99, area); // 99 não existe: divide a última inserida (2)
        QCOMPARE(t.leaves(), (QList<quintptr>{1, 2, 3}));
        const auto l = t.layout(area, 0);
        QCOMPARE(l.value(1), QRect(0, 0, 1000, 1000));
        QCOMPARE(l.value(2), QRect(1000, 0, 1000, 500));
        QCOMPARE(l.value(3), QRect(1000, 500, 1000, 500));
    }

    void remove_promotes_sibling()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        t.insert(3, 2, area);
        QVERIFY(t.remove(2));
        QVERIFY(!t.remove(2));
        QVERIFY(!t.contains(2));
        const auto l = t.layout(area, 10);
        QCOMPARE(l.value(1), QRect(10, 10, 1705, 1380));
        QCOMPARE(l.value(3), QRect(1725, 10, 1705, 1380));
        QVERIFY(t.remove(1));
        QCOMPARE(t.layout(area, 10).value(3), area);
        QVERIFY(t.remove(3));
        QCOMPARE(t.size(), 0);
        QVERIFY(t.layout(area, 10).isEmpty());
    }

    void swap_exchanges_rects()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        const auto before = t.layout(area, 10);
        QVERIFY(t.swap(1, 2));
        const auto after = t.layout(area, 10);
        QCOMPARE(after.value(1), before.value(2));
        QCOMPARE(after.value(2), before.value(1));
        QVERIFY(!t.swap(1, 42));
    }

    void eight_windows_no_overlap_and_inside_area()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        for (quintptr h = 1; h <= 8; ++h)
            t.insert(h, h - 1, area);
        const auto l = t.layout(area, 10);
        QCOMPARE(l.size(), 8);
        const auto rects = l.values();
        for (int i = 0; i < rects.size(); ++i) {
            QVERIFY(area.contains(rects[i]));
            QVERIFY(rects[i].width() > 0 && rects[i].height() > 0);
            for (int j = i + 1; j < rects.size(); ++j)
                QVERIFY(!rects[i].intersects(rects[j]));
        }
    }

    void insert_beside_left_puts_new_on_left()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        t.insert(2, 1, area); // 1 | 2
        QVERIFY(t.insertBeside(3, 2, DropSide::Left));
        const auto l = t.layout(area, 10);
        QCOMPARE(l.size(), 3);
        QVERIFY(l.value(3).right() < l.value(2).left());
        QCOMPARE(l.value(3).y(), l.value(2).y());
        QCOMPARE(l.value(3).height(), l.value(2).height());
        QCOMPARE(t.size(), 3);
        QVERIFY(!t.insertBeside(3, 2, DropSide::Left)); // já está na árvore
        QVERIFY(!t.insertBeside(4, 42, DropSide::Left)); // alvo inexistente
    }

    void insert_beside_top_stacks()
    {
        const QRect area(10, 10, 3420, 1380);
        DwindleTree t;
        t.insert(1, 0, area);
        QVERIFY(t.insertBeside(2, 1, DropSide::Top));
        auto l = t.layout(area, 10);
        QCOMPARE(l.value(2), QRect(10, 10, 3420, 685));
        QCOMPARE(l.value(1), QRect(10, 705, 3420, 685));
        DwindleTree u;
        u.insert(1, 0, area);
        QVERIFY(u.insertBeside(2, 1, DropSide::Bottom));
        l = u.layout(area, 10);
        QCOMPARE(l.value(1), QRect(10, 10, 3420, 685));
        QCOMPARE(l.value(2), QRect(10, 705, 3420, 685));
        DwindleTree v; // lado a lado mesmo num alvo largo e baixo: usa o lado pedido
        v.insert(1, 0, area);
        QVERIFY(v.insertBeside(2, 1, DropSide::Right));
        QCOMPARE(v.layout(area, 10).value(2).x(), 1725);
    }

    void drop_zone_center_is_none()
    {
        const QRect tile(0, 0, 1000, 800);
        QVERIFY(!dropZone(tile, QPoint(500, 400)).has_value());
        QVERIFY(!dropZone(tile, QPoint(310, 250)).has_value()); // 31% x 31%
        QVERIFY(!dropZone(tile, QPoint(690, 550)).has_value());
        // 26%: era miolo com a faixa de 25%, agora divide
        QCOMPARE(dropZone(tile, QPoint(260, 400)).value(), DropSide::Left);
    }

    void insert_at_edge_takes_full_side()
    {
        DwindleTree t;
        const QRect area(0, 0, 1000, 800);
        t.insert(1, 0, area);
        t.insert(2, 1, area); // 1 | 2
        QVERIFY(t.insertAtEdge(3, DropSide::Top));
        const QHash<quintptr, QRect> lay = t.layout(area, 10);
        QCOMPARE(lay.value(3), QRect(0, 0, 1000, 395)); // linha inteira em cima
        QVERIFY(lay.value(1).top() >= 405);              // o resto fica embaixo
        QVERIFY(lay.value(2).top() >= 405);
        QVERIFY(!t.insertAtEdge(3, DropSide::Left)); // já está
        DwindleTree empty;
        QVERIFY(empty.insertAtEdge(9, DropSide::Left));
        QCOMPARE(empty.layout(area, 10).value(9), area);
    }

    void replace_keeps_slot()
    {
        DwindleTree t;
        const QRect area(0, 0, 1000, 800);
        t.insert(1, 0, area);
        t.insert(2, 1, area);
        const QRect slot = t.layout(area, 10).value(2);
        QVERIFY(t.replace(2, 7));
        QVERIFY(!t.contains(2));
        QCOMPARE(t.layout(area, 10).value(7), slot);
        QVERIFY(!t.replace(2, 8)); // 2 já saiu
        QVERIFY(!t.replace(1, 7)); // 7 já está
    }

    void drop_zone_edges()
    {
        const QRect tile(0, 0, 1000, 800);
        QCOMPARE(dropZone(tile, QPoint(100, 400)).value(), DropSide::Left);
        QCOMPARE(dropZone(tile, QPoint(900, 400)).value(), DropSide::Right);
        QCOMPARE(dropZone(tile, QPoint(500, 50)).value(), DropSide::Top);
        QCOMPARE(dropZone(tile, QPoint(500, 750)).value(), DropSide::Bottom);
        // canto: vence o eixo proporcionalmente mais perto da borda
        QCOMPARE(dropZone(tile, QPoint(50, 150)).value(), DropSide::Left);  // 0.05 x 0.1875
        QCOMPARE(dropZone(tile, QPoint(200, 20)).value(), DropSide::Top);   // 0.2 x 0.025
    }

    void usable_area_shrinks_by_gap()
    {
        QCOMPARE(usableArea(QRect(0, 40, 3440, 1400), 10), QRect(10, 50, 3420, 1380));
    }
};

QTEST_MAIN(TstTiling)
#include "tst_tiling.moc"
