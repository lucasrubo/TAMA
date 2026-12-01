// TamashiWorkspaces: modelo puro das áreas próprias (sem janelas reais).
#include <QtTest>

#include "tamashiworkspaces.h"

class TstTamashiWorkspaces : public QObject
{
    Q_OBJECT

private slots:
    void new_windows_join_current()
    {
        TamashiWorkspaces w;
        w.sync({1, 2}, true);
        w.switchTo(3);
        w.sync({1, 2, 5}, false);
        QCOMPARE(w.workspaceOf(5), 3);
        QCOMPARE(w.workspaceOf(1), 1);
        QCOMPARE(w.workspaceOf(99), 0);
    }

    void first_scan_goes_to_1()
    {
        TamashiWorkspaces w;
        w.sync({1, 2, 3}, true);
        QCOMPARE(w.workspaceOf(1), 1);
        QCOMPARE(w.workspaceOf(3), 1);
        QCOMPARE(w.current(), 1);
        QVERIFY(w.hidden().isEmpty());
    }

    void switch_hides_old_shows_new()
    {
        TamashiWorkspaces w;
        w.sync({1, 2}, true);
        w.switchTo(2);
        w.sync({1, 2, 3}, false); // 3 nasce na área 2
        const WsSwitch s = w.switchTo(1);
        QCOMPARE(s.hide, QList<quintptr>{3});
        QCOMPARE(s.show, (QList<quintptr>{1, 2}));
        QCOMPARE(w.hidden(), QSet<quintptr>{3});
        QVERIFY(w.switchTo(1).hide.isEmpty() && w.switchTo(1).show.isEmpty());
    }

    void switch_focuses_last_focused()
    {
        TamashiWorkspaces w;
        w.sync({1, 2, 3}, true);
        w.noteFocus(2);
        w.switchTo(2);
        QCOMPARE(w.switchTo(1).focus, quintptr(2));
        w.noteFocus(3);
        w.switchTo(2);
        QCOMPARE(w.switchTo(1).focus, quintptr(3));
        QCOMPARE(w.switchTo(4).focus, quintptr(0)); // vazia
    }

    void empty_workspace_vanishes_after_leaving()
    {
        TamashiWorkspaces w;
        w.sync({1}, true);
        w.switchTo(4);
        QCOMPARE(w.existing(), (QList<int>{1, 4})); // a atual existe mesmo vazia
        w.switchTo(1);
        QCOMPARE(w.existing(), QList<int>{1});
    }

    void move_window_hides_if_other_ws()
    {
        TamashiWorkspaces w;
        w.sync({1, 2}, true);
        WsSwitch s = w.moveWindow(2, 3);
        QCOMPARE(s.hide, QList<quintptr>{2});
        QVERIFY(s.show.isEmpty());
        QCOMPARE(w.workspaceOf(2), 3);
        QCOMPARE(w.hidden(), QSet<quintptr>{2});
        s = w.moveWindow(2, 1); // volta pra atual: mostra
        QCOMPARE(s.show, QList<quintptr>{2});
        QVERIFY(w.hidden().isEmpty());
        QVERIFY(w.moveWindow(77, 2).hide.isEmpty()); // desconhecida
    }

    void move_between_hidden_workspaces_does_not_hide_again()
    {
        TamashiWorkspaces w;
        w.sync({1, 2}, true);
        w.moveWindow(2, 3); // escondida (área 3)
        const WsSwitch s = w.moveWindow(2, 4); // de uma escondida pra outra
        QVERIFY(s.hide.isEmpty());
        QVERIFY(s.show.isEmpty());
        QCOMPARE(w.workspaceOf(2), 4);
        QCOMPARE(w.hidden(), QSet<quintptr>{2});
    }

    void closed_hidden_window_forgotten()
    {
        TamashiWorkspaces w;
        w.sync({1, 2}, true);
        w.noteFocus(2);
        w.moveWindow(2, 3);
        w.sync({1}, false);
        QCOMPARE(w.workspaceOf(2), 0);
        QVERIFY(w.hidden().isEmpty());
        QCOMPARE(w.existing(), QList<int>{1});
        QCOMPARE(w.switchTo(3).focus, quintptr(0));
    }

    void clamp_1_to_10()
    {
        TamashiWorkspaces w;
        w.sync({1}, true);
        w.switchTo(0);
        QCOMPARE(w.current(), 1);
        w.switchTo(99);
        QCOMPARE(w.current(), 10);
        w.switchTo(-5);
        QCOMPARE(w.current(), 1);
        w.moveWindow(1, 50);
        QCOMPARE(w.workspaceOf(1), 10);
    }
};

QTEST_MAIN(TstTamashiWorkspaces)
#include "tst_tamashiworkspaces.moc"
