// Regras de tiling: janelas soltas (floats) e tiling-rules.json.
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include "tilingrules.h"

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_HyprlandPlugin)

static WindowInfo normalWin()
{
    WindowInfo w;
    w.hwnd = 1;
    w.title = QStringLiteral("Documento - Bloco de Notas");
    w.exePath = QStringLiteral("C:/Windows/System32/notepad.exe");
    w.windowClass = QStringLiteral("Notepad");
    return w;
}

class TstTilingRules : public QObject
{
    Q_OBJECT
private slots:
    void defaults_float_calculator()
    {
        const TilingRulesData d = defaultTilingRules();
        QVERIFY(d.enabled);
        QCOMPARE(d.floats.size(), 5);
        WindowInfo w = normalWin();
        w.exePath = QStringLiteral("C:/Program Files/WindowsApps/x/CalculatorApp.exe");
        QVERIFY(!shouldTile(w, d, false));
        w.exePath = QStringLiteral("C:/Windows/System32/Taskmgr.exe");
        QVERIFY(!shouldTile(w, d, false));
    }

    void parse_inactive_opacity_and_opaque()
    {
        bool ok = false;
        TilingRulesData d = parseTilingRules("{}", &ok);
        QVERIFY(ok);
        QCOMPARE(d.inactiveOpacity, 0.9);
        QVERIFY(d.opaque.isEmpty());
        d = parseTilingRules("{\"inactiveOpacity\": 0.7, \"opaque\": [{\"exe\": \"vlc.exe\"}, {}]}", &ok);
        QVERIFY(ok);
        QCOMPARE(d.inactiveOpacity, 0.7);
        QCOMPARE(d.opaque.size(), 1); // regra vazia é descartada
        QCOMPARE(d.opaque.first().exe, QStringLiteral("vlc.exe"));
        QCOMPARE(parseTilingRules("{\"inactiveOpacity\": 1.0}", &ok).inactiveOpacity, 1.0);
        QCOMPARE(parseTilingRules("{\"inactiveOpacity\": 5}", &ok).inactiveOpacity, 0.9); // fora de 0..1
        QCOMPARE(parseTilingRules("{\"inactiveOpacity\": \"x\"}", &ok).inactiveOpacity, 0.9);
    }

    void title_rule_is_substring_case_insensitive()
    {
        WindowInfo w = normalWin();
        w.title = QStringLiteral("Picture-in-picture \u2013 Firefox");
        QVERIFY(!shouldTile(w, defaultTilingRules(), false));
        TilingRule r;
        r.title = QStringLiteral("PICTURE-IN-PICTURE");
        QVERIFY(ruleMatches(r, w));
        r.title = QStringLiteral("outra coisa");
        QVERIFY(!ruleMatches(r, w));
    }

    void exe_rule_ignores_case_and_path()
    {
        WindowInfo w = normalWin();
        TilingRule r;
        r.exe = QStringLiteral("NOTEPAD.EXE");
        QVERIFY(ruleMatches(r, w));
        w.exePath = QStringLiteral("C:\\Windows\\notepad.exe");
        QVERIFY(ruleMatches(r, w));
        r.exe = QStringLiteral("windows");
        QVERIFY(!ruleMatches(r, w));
        r.exe = QStringLiteral("notepad.exe");
        r.cls = QStringLiteral("Outra");
        QVERIFY(!ruleMatches(r, w)); // todos os campos preenchidos precisam bater
        r.cls = QStringLiteral("Notepad");
        QVERIFY(ruleMatches(r, w));
        QVERIFY(!ruleMatches(TilingRule(), w)); // regra vazia não confere
    }

    void invalid_json_gives_defaults_and_not_ok()
    {
        bool ok = true;
        const TilingRulesData d = parseTilingRules("{ nao eh json", &ok);
        QVERIFY(!ok);
        QVERIFY(d.enabled);
        QCOMPARE(d.floats.size(), defaultTilingRules().floats.size());
        ok = false;
        const TilingRulesData e = parseTilingRules(
            R"({"enabled": true, "float": [{"exe": "a.exe", "class": "K", "title": "t"}]})", &ok);
        QVERIFY(ok);
        QCOMPARE(e.floats.size(), 1);
        QCOMPARE(e.floats[0].exe, QStringLiteral("a.exe"));
        QCOMPARE(e.floats[0].cls, QStringLiteral("K"));
        QCOMPARE(e.floats[0].title, QStringLiteral("t"));
    }

    void invalid_file_warns_and_uses_defaults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("tiling-rules.json"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ nao eh json");
        f.close();
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("tiling-rules.json inválido")));
        TilingRules rules(path);
        QVERIFY(rules.data().enabled);
        QCOMPARE(rules.data().floats.size(), defaultTilingRules().floats.size());
    }

    void disabled_flag_parsed()
    {
        bool ok = false;
        const TilingRulesData d = parseTilingRules(R"({"enabled": false, "float": []})", &ok);
        QVERIFY(ok);
        QVERIFY(!d.enabled);
        QVERIFY(d.floats.isEmpty());
    }

    void fullscreen_topmost_fixed_popup_elevated_float()
    {
        const TilingRulesData none{true, {}};
        QVERIFY(shouldTile(normalWin(), none, false));
        WindowInfo w = normalWin();
        w.fullscreen = true;
        QVERIFY(!shouldTile(w, none, false));
        w = normalWin();
        w.topmost = true;
        QVERIFY(!shouldTile(w, none, false));
        w = normalWin();
        w.resizable = false;
        QVERIFY(!shouldTile(w, none, false));
        w = normalWin();
        w.hasCaption = false;
        QVERIFY(!shouldTile(w, none, false));
        w = normalWin();
        w.elevated = true;
        QVERIFY(!shouldTile(w, none, false));
        w = normalWin();
        w.game = true;
        QVERIFY(!shouldTile(w, none, false));
        QVERIFY(!shouldTile(normalWin(), none, true)); // solta pelo usuário
    }

    void normal_window_tiles()
    {
        QVERIFY(shouldTile(normalWin(), defaultTilingRules(), false));
    }

    void missing_file_is_created_with_defaults()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("sub/tiling-rules.json"));
        TilingRules rules(path);
        QVERIFY(QFile::exists(path));
        QCOMPARE(rules.data().floats.size(), defaultTilingRules().floats.size());
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        bool ok = false;
        parseTilingRules(f.readAll(), &ok);
        QVERIFY(ok);
    }

    void file_change_emits_changed()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("tiling-rules.json"));
        TilingRules rules(path);
        QSignalSpy spy(&rules, &TilingRules::changed);
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"enabled": false, "float": []})");
        }
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!rules.data().enabled, 2000);
        // troca atômica (salvar do editor): o caminho precisa continuar vigiado
        const QString tmp = path + QStringLiteral(".tmp");
        {
            QFile f(tmp);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"({"enabled": true, "float": []})");
        }
        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::rename(tmp, path));
        QTRY_VERIFY_WITH_TIMEOUT(rules.data().enabled, 5000);
        spy.clear();
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"enabled": false, "float": []})");
        }
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 5000);
        QVERIFY(!rules.data().enabled);
    }

    void atomic_replace_keeps_watching()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("tiling-rules.json"));
        TilingRules rules(path);
        QVERIFY(rules.data().enabled);
        QSignalSpy spy(&rules, &TilingRules::changed);
        // Troca atômica: o arquivo some e volta com outro conteúdo.
        const QString tmp = path + QStringLiteral(".tmp");
        {
            QFile f(tmp);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(R"({"enabled": false, "float": []})");
        }
        QVERIFY(QFile::remove(path));
        QVERIFY(QFile::rename(tmp, path));
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(!rules.data().enabled, 2000);
        // Arquivo vazio (salvamento pela metade) não zera para os padrões (enabled = true).
        spy.clear();
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        }
        QTest::qWait(60);
        QVERIFY(!rules.data().enabled);
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"enabled": false, "float": [{"exe": "x.exe"}]})");
        }
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(rules.data().floats.size(), 1, 2000);
        // Continua vigiado depois da troca.
        spy.clear();
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            f.write(R"({"enabled": true, "float": []})");
        }
        QTRY_VERIFY_WITH_TIMEOUT(spy.count() >= 1, 5000);
        QTRY_VERIFY_WITH_TIMEOUT(rules.data().enabled, 2000);
    }
};

QTEST_MAIN(TstTilingRules)
#include "tst_tilingrules.moc"
