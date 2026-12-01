// Carga do shell do Caelestia inteiro (build/qml/qs/shell.qml) com os módulos
// compat: Quickshell, Quickshell.Io/.Wayland, os stubs de compat/stubs/
// (Hyprland, Services.*, Bluetooth) e Quickshell.Widgets. Nenhum tipo pode faltar
// e nenhum binding pode lançar ReferenceError/TypeError durante a carga.
//
// Roda na plataforma offscreen: as PanelWindow não ganham HWND de verdade, então
// não há AppBar reservada (e o teste nunca mexe no registro do app aberto).
#include "core/quickshell.h"
#include "io/launchsystem.h"
#include "hyprland/windowsystem.h"
#include "hyprland/virtualdesktops.h"
#include "mpris/mediasystem.h"
#include "pipewire/audiosystem.h"
#include "toggles/togglesystem.h"
#include "v2/autostartsettings.h"
#include "v2/paths.h"

#include <QDir>
#include <QGuiApplication>
#include <QMutex>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QtTest>

#include <functional>
#include <memory>

#include "staticplugins.h"

namespace {

struct Message
{
    QString text;
    QString file; // QMessageLogContext::file (console.* do QML traz o .qml)
    int line = 0;
};

QMutex g_mutex;
QList<Message> g_messages;
QtMessageHandler g_previous = nullptr;

void capture(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
        QMutexLocker lock(&g_mutex);
        g_messages << Message{ msg, QString::fromUtf8(ctx.file), ctx.line };
    }
    if (g_previous)
        g_previous(type, ctx, msg);
}

// Local QML de origem da mensagem (no texto ou no contexto), se for do shell:
// build/qml/qs/..., qrc:/qt/qml/... (módulos compat/Caelestia) ou o import path.
QString qmlLocation(const Message &m)
{
    static const QRegularExpression re(QStringLiteral(
        R"(((?:file:///(?:[A-Za-z]:)?|qrc:/)[^\s:]*\.qml|[^\s:]*/qs/[^\s:]*\.qml)(:\d+(?::\d+)?)?)"));
    const QString importPath = QDir::fromNativeSeparators(qEnvironmentVariable("TAMASHI_QML_IMPORT_PATH"));
    const auto ours = [&](const QString &url) {
        return url.contains(QLatin1String("/qs/")) || url.startsWith(QLatin1String("qrc:/qt/qml/"))
            || (!importPath.isEmpty() && url.contains(importPath));
    };
    for (const QString &source : { m.text, m.file + (m.line > 0 ? QStringLiteral(":%1").arg(m.line) : QString()) }) {
        const QRegularExpressionMatch match = re.match(source);
        if (match.hasMatch() && ours(match.captured(1)))
            return match.captured(0);
    }
    return {};
}

// Erros de carga explícitos (valem mesmo sem local QML na mensagem).
bool matchesErrorPattern(const QString &msg)
{
    static const char *const patterns[] = {
        "is not a type", "is not installed", "ReferenceError", "TypeError", "unavailable",
        "non-existent property", "has no inline component type", "Invalid property assignment",
        "Non-existent attached object", "Cannot assign object of type", "Cannot override FINAL property",
        "Component is not ready", "failed to load component", "QObject::connect: Cannot connect",
    };
    for (const char *p : patterns)
        if (msg.contains(QLatin1String(p)))
            return true;
    return false;
}

// Avisos conhecidos e aceitos durante a carga (offscreen, sem backends da fase 3).
// `file` vazio = qualquer origem; senão o local QML ou o texto precisa contê-lo.
// `regex` (opcional): o texto também precisa casar com ela.
struct Allowed
{
    const char *text;
    const char *file;
    const char *reason;
    const char *regex = nullptr;
};
const Allowed kAllowlist[] = {
    { "[cmd] sem rota:", "", "CommandRouter: comando Linux sem rota no Windows (backends na fase 3)" },
    { "[FileView] falha ao ler /proc/", "", "arquivos do Linux lidos pelo SysInfo; não existem no Windows" },
    { "[FileView] falha ao ler /etc/os-release", "", "idem (SysInfo)" },
    { "[FileView] falha ao ler /usr/share/X11/xkb/rules/base.lst", "", "layouts XKB do Hypr.qml; não existem no Windows" },
    { "scheme.json erro 2", "", "esquema de cores ainda não gerado (caelestia CLI na fase 3)" },
    { "$HYPRLAND_INSTANCE_SIGNATURE is unset", "", "HyprExtras (plugin) sem Hyprland no Windows" },
    { "Unable to load cached cities", "", "cache de cidades do Weather ainda não existe" },
    // O fim da mensagem ("Unsupported image format") vem traduzido pelo Windows.
    { "QML QQuickImage: Error decoding: file:///", "Caelestia/Multimedia/Visual.qml",
      "offscreen roda o backend software do Qt Quick, que não lê as texturas KTX do cache de imagens (D3D11 lê)",
      R"(QML QQuickImage: Error decoding: file:///\S+/caelestia/multimedia/image/[0-9a-f]{64}\.ktx: )" },
    { "was read from an overlay layer", "", "aviso interno do caelestia.settings (upstream)" },
    { "toLocalFile: given url is not a local file", "", "CUtils recebe caminho Windows sem file:// (Paths, fase 3)" },
    { "QFontDatabase: Cannot find font directory", "", "plataforma offscreen não tem diretório de fontes" },
};

const Allowed *allowed(const Message &m, const QString &location);

// Erro de carga = padrão explícito ou qualquer aviso com local QML do shell, salvo
// se estiver na allowlist. Avisos sem origem QML (C++/plataforma) não contam.
bool isLoadError(const Message &m)
{
    const QString location = qmlLocation(m);
    if (!matchesErrorPattern(m.text) && location.isEmpty())
        return false;
    return !allowed(m, location);
}

const Allowed *allowed(const Message &m, const QString &location)
{
    for (const Allowed &a : kAllowlist) {
        if (!m.text.contains(QLatin1String(a.text)))
            continue;
        if (*a.file && !location.contains(QLatin1String(a.file)) && !m.text.contains(QLatin1String(a.file)))
            continue;
        if (a.regex && !QRegularExpression(QString::fromUtf8(a.regex)).match(m.text).hasMatch())
            continue;
        return &a;
    }
    return nullptr;
}

} // namespace

class TstStubs : public QObject
{
    Q_OBJECT

private slots:
    // O shell inteiro (Audio.qml, Players.qml, OSD, barra, dashboard) nunca constrói o
    // IAudioSystem nem o IMediaSystem reais.
    void cleanupTestCase()
    {
        QCOMPARE(realAudioSystemsCreated(), 0);
        QCOMPARE(realMediaSystemsCreated(), 0);
        // Os quick toggles nunca leem nem mexem nos controles reais do Windows.
        QCOMPARE(realToggleSystemsCreated(), 0);
    }

    // Config, cache, estado e runtime do Caelestia numa pasta temporária: o teste não
    // escreve no perfil do usuário (o tamashi2 usa %LOCALAPPDATA%\Tamashi2).
    void initTestCase()
    {
        QVERIFY(m_xdg.isValid());
        for (const char *var : { "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR" })
            qputenv(var, (m_xdg.path() + u'/' + QString::fromLatin1(var).toLower()).toUtf8());
        v2::makeXdgDirs(); // o plugin abre o SQLite em state/caelestia
        // Apps falsos (antes de qualquer engine): o AppDb recebe entradas e liga os sinais delas.
        qputenv("TAMASHI2_FAKE_APPS",
                R"([{"id":"fake.One!App","name":"Um"},{"id":"fake.Two!App","name":"Dois"}])");
        // Controles do Windows falsos (Tamashi.Toggles): Wi-Fi existe, hotspot não.
        markToggleTestProcess();
        qputenv("TAMASHI2_FAKE_TOGGLES",
                R"({"on":{"wifi":true,"airplane":false},"available":["wifi","airplane"]})");
    }

    // ScriptModel aplica só a diferença: o item que continua não é removido/reinserido.
    void scriptModelDiff()
    {
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\nimport Quickshell\nScriptModel { values: [\"a\", \"b\", \"c\"] }\n",
                  QUrl(QStringLiteral("file:///tst_stubs/model.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        auto *model = qobject_cast<QAbstractItemModel *>(obj.get());
        QVERIFY(model);
        int removed = 0, inserted = 0, moved = 0;
        connect(model, &QAbstractItemModel::rowsRemoved, this, [&] { ++removed; });
        connect(model, &QAbstractItemModel::rowsInserted, this, [&] { ++inserted; });
        connect(model, &QAbstractItemModel::rowsMoved, this, [&] { ++moved; });
        obj->setProperty("values", QVariantList{ QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("d") });
        QCOMPARE(removed, 1); // b
        QCOMPARE(moved, 1);   // c para o início
        QCOMPARE(inserted, 1); // d
        QCOMPARE(model->rowCount(), 3);
        const int role = model->roleNames().key("modelData");
        QCOMPARE(model->data(model->index(0, 0), role).toString(), QStringLiteral("c"));
        QCOMPARE(model->data(model->index(2, 0), role).toString(), QStringLiteral("d"));
    }

    // WrapperItem/WrapperRectangle: tamanho implícito = filho + margens; filho
    // posicionado nas margens e esticado (resizeChild) ou centralizado.
    void wrapperLayout()
    {
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQuick\nimport Quickshell.Widgets\nItem {\n"
                  "  property alias w: w; property alias r: r\n"
                  "  WrapperItem { id: w; margin: 4; leftMargin: 10; Item { implicitWidth: 20; implicitHeight: 8 } }\n"
                  "  WrapperRectangle { id: r; width: 100; height: 50; margin: 5; resizeChild: false\n"
                  "    Item { implicitWidth: 20; implicitHeight: 10 } }\n"
                  "}\n",
                  QUrl(QStringLiteral("file:///tst_stubs/wrapper.qml")));
        std::unique_ptr<QObject> obj(c.create());
        QVERIFY2(obj, qPrintable(c.errorString()));
        auto *w = obj->property("w").value<QQuickItem *>();
        QVERIFY(w);
        QCOMPARE(w->implicitWidth(), 34.0); // 10 + 20 + 4
        QCOMPARE(w->implicitHeight(), 16.0);
        QQuickItem *child = w->childItems().value(0);
        QVERIFY(child);
        QCOMPARE(child->x(), 10.0);
        QCOMPARE(child->width(), 20.0);
        auto *r = obj->property("r").value<QQuickItem *>();
        QQuickItem *rc = r->childItems().value(0);
        QVERIFY(rc);
        QCOMPARE(rc->width(), 20.0);
        QCOMPARE(rc->x(), 40.0); // 5 + (90 - 20) / 2
        QCOMPARE(rc->y(), 20.0); // 5 + (40 - 10) / 2
    }

    // O filtro de erros: qualquer aviso com local QML do shell reprova (salvo allowlist),
    // e os padrões explícitos reprovam mesmo sem local.
    void loadErrorFilter_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<QString>("file");
        QTest::addColumn<bool>("error");
        const QString qs = QStringLiteral("file:///E:/x/build/qml/qs/");
        QTest::newRow("inline component") << qs + "modules/background/Background.qml:31:9: Type ShellState has no inline component type called ComponentRef" << QString() << true;
        QTest::newRow("located, unknown text") << qs + "modules/bar/Bar.qml:12:5: something odd" << QString() << true;
        QTest::newRow("qrc module") << QStringLiteral("qrc:/qt/qml/Quickshell/Widgets/IconImage.qml:7: oops") << QString() << true;
        QTest::newRow("console.warn context") << QStringLiteral("algo deu errado") << qs + "services/Audio.qml" << true;
        QTest::newRow("pattern without location") << QStringLiteral("QQmlComponent: Component is not ready") << QString() << true;
        QTest::newRow("invalid assignment") << QStringLiteral("Invalid property assignment: int expected") << QString() << true;
        QTest::newRow("allowlisted") << qs + "utils/Other.qml:23:5: was read from an overlay layer" << QString() << false;
        QTest::newRow("SysInfo undefined não é mais permitido") << qs + "utils/SysInfo.qml:24:5: Unable to assign [undefined] to QString" << QString() << true;
        QTest::newRow("C++ warning") << QStringLiteral("QFontDatabase: Cannot find font directory") << QString() << false;
        const QString visual = QStringLiteral("qrc:/qt/qml/Caelestia/Multimedia/Visual.qml:45:5: QML QQuickImage: Error decoding: ");
        const QString ktx = QStringLiteral("file:///C:/T/cache/caelestia/multimedia/image/") + QString(64, u'a') + QStringLiteral(".ktx: ");
        QTest::newRow("ktx cache, Visual.qml") << visual + ktx + "Unsupported image format" << QString() << false;
        QTest::newRow("ktx fora do cache") << visual + "file:///C:/T/foto.ktx: Unsupported image format" << QString() << true;
        QTest::newRow("ktx, outro arquivo") << qs + "modules/X.qml:1:1: QML QQuickImage: Error decoding: " + ktx + "x" << QString() << true;
        QTest::newRow("png no cache") << visual + QString(ktx).replace(".ktx", ".png") + "Unsupported image format" << QString() << true;
    }

    void loadErrorFilter()
    {
        QFETCH(QString, text);
        QFETCH(QString, file);
        QFETCH(bool, error);
        QCOMPARE(isLoadError(Message{ text, file, 0 }), error);
    }

    void shellLoads()
    {
        const QString importPath = qEnvironmentVariable("TAMASHI_QML_IMPORT_PATH");
        QVERIFY2(!importPath.isEmpty(), "TAMASHI_QML_IMPORT_PATH não definido");
        const QString shellDir = QDir(importPath).filePath(QStringLiteral("qs"));
        const QString shellQml = QDir(shellDir).filePath(QStringLiteral("shell.qml"));
        QVERIFY2(QFile::exists(shellQml), qPrintable(shellQml));
        QuickshellGlobal::setDefaultShellDir(shellDir);

        g_messages.clear();
        g_previous = qInstallMessageHandler(capture);
        int roots = 0;
        int windows = 0;
        {
            QQmlApplicationEngine engine;
            engine.addImportPath(importPath);
            engine.load(QUrl::fromLocalFile(shellQml));
            roots = engine.rootObjects().size();
            // Loaders assíncronos, Timers e LazyLoaders terminam depois do load().
            QTest::qWait(3000);
            // Background + Drawers criam janelas por tela: prova de que o shell subiu.
            for (QWindow *w : QGuiApplication::topLevelWindows())
                if (qobject_cast<QQuickWindow *>(w))
                    ++windows;
            // Fecha tudo antes da engine morrer (nenhuma janela sobra).
            for (QWindow *w : QGuiApplication::topLevelWindows())
                w->close();
            QTest::qWait(100);
        }
        qInstallMessageHandler(g_previous);
        g_previous = nullptr;

        QStringList errors;
        int tolerated = 0;
        for (const Message &m : std::as_const(g_messages)) {
            const QString location = qmlLocation(m);
            if (isLoadError(m))
                errors << QStringLiteral("[%1] %2").arg(location.isEmpty() ? QStringLiteral("sem local") : location, m.text);
            else if (!location.isEmpty())
                ++tolerated;
        }
        if (!errors.isEmpty() || roots == 0 || windows == 0) {
            qInfo().noquote() << "---- todas as mensagens (" << g_messages.size() << ") ----";
            for (const Message &m : std::as_const(g_messages)) {
                const Allowed *a = allowed(m, qmlLocation(m));
                qInfo().noquote() << m.text << (a ? QStringLiteral("  (aceito: %1)").arg(QLatin1String(a->reason)) : QString());
            }
            qInfo().noquote() << "---- erros de carga (" << errors.size() << ") ----";
            for (const QString &e : std::as_const(errors))
                qInfo().noquote() << e;
        }
        QVERIFY2(roots > 0, "engine.rootObjects() vazio");
        QVERIFY2(windows > 0, "nenhuma janela do shell foi criada");
        qInfo().noquote() << "janelas do shell:" << windows << "| avisos:" << g_messages.size()
                          << "| com local QML aceitos pela allowlist:" << tolerated;
        QVERIFY2(errors.isEmpty(), qPrintable(QStringLiteral("%1 erro(s) de carga").arg(errors.size())));
        // O shell inteiro (launcher, Icons.getAppIcon) nunca enumera o Iniciar real num teste.
        QCOMPARE(realLaunchSystemsCreated(), 0);
        QVERIFY(ILaunchSystem::instance().startMenuFolders().isEmpty());
        // Nem lê as janelas reais (Hyprland.qml → HyprBackend → IWindowSystem falso).
        QCOMPARE(realWindowSystemsCreated(), 0);
        // Nem mexe nas áreas de trabalho virtuais reais (HyprBackend → IVirtualDesktopSystem falso).
        QCOMPARE(realVirtualDesktopSystemsCreated(), 0);
    }

    // Card de quick toggles (modules/utilities/cards/Toggles.qml) com os controles do Windows:
    // carrega sem erro, mostra o que existe, esconde o que falta e deixa mic/gameMode de fora.
    void togglesCard()
    {
        const QString importPath = qEnvironmentVariable("TAMASHI_QML_IMPORT_PATH");
        const QString shellDir = QDir(importPath).filePath(QStringLiteral("qs"));
        QuickshellGlobal::setDefaultShellDir(shellDir);
        QQmlApplicationEngine engine;
        engine.addImportPath(importPath);
        // Pelo módulo qs (como o Content.qml usa), com as propriedades obrigatórias nulas.
        QQmlComponent c(&engine);
        c.setData(R"(import qs.modules.utilities.cards
Toggles { screenState: null; popouts: null }
)",
                  QUrl::fromLocalFile(QDir(shellDir).filePath(QStringLiteral("tst_toggles_card.qml"))));
        QVERIFY2(c.isReady(), qPrintable(c.errorString()));
        std::unique_ptr<QObject> card(c.create());
        QVERIFY2(card, qPrintable(c.errorString()));
        // Delegates de Repeater só são filhos pela árvore de itens (parentItem).
        std::function<QQuickItem *(QQuickItem *, const QString &)> search = [&search](QQuickItem *item, const QString &name) -> QQuickItem * {
            if (item->objectName() == name)
                return item;
            for (QQuickItem *child : item->childItems())
                if (QQuickItem *found = search(child, name))
                    return found;
            return nullptr;
        };
        auto *root = qobject_cast<QQuickItem *>(card.get());
        QVERIFY(root);
        auto find = [&](const char *name) { return search(root, QString::fromLatin1(name)); };
        QTRY_VERIFY(find("toggle_wifi"));
        QTRY_VERIFY(find("toggle_wifi")->property("checked").toBool());
        QVERIFY(find("toggle_airplane"));
        QVERIFY(!find("toggle_airplane")->property("checked").toBool());
        QVERIFY(find("toggle_accessibility"));
        QVERIFY(find("toggle_cast"));
        QVERIFY(find("toggle_energySaver"));
        QVERIFY(!find("toggle_hotspot"));     // não existe neste "PC"
        QVERIFY(!find("toggle_nightLight"));  // idem
        const QVariantList ids = card->property("quickToggles").toList();
        for (const QVariant &v : ids) {
            QString id = v.toMap().value(QStringLiteral("id")).toString();
            if (const QObject *o = v.value<QObject *>())
                id = o->property("id").toString();
            QVERIFY(!id.isEmpty());
            QVERIFY2(id != u"mic" && id != u"gameMode", qPrintable(id));
        }
        QVERIFY(!find("togglesAccessibility")->isVisible());
        QCOMPARE(realToggleSystemsCreated(), 0);
    }

private:
    QTemporaryDir m_xdg;
};

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    v2::registerAutostartQml(); // Tamashi.Autostart (ServicesPage), como no main
    TstStubs t;
    return QTest::qExec(&t, argc, argv);
}

#include "tst_stubs.moc"
