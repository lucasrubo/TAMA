// Atalhos globais do Caelestia (compat/shortcuts/): parser, ChordMatcher, o caminho do
// callback do hook (HookCore, com relógio injetado), o GlobalShortcut em QML e o mapa
// caelestia-keys.json. Nenhum teste instala o hook real, exceto realHookSmoke, que só
// roda com TST_SHORTCUTS_HOOK=1 e liga um único chord inofensivo (Ctrl+Alt+Shift+F11).
#include "shortcuts/chord.h"
#include "shortcuts/globalshortcut.h"
#include "shortcuts/keyboardhook.h"

#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QtTest>

#include <type_traits>

#include <QtQml/qqmlextensionplugin.h>

#include <windows.h>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_HyprlandPlugin)

using KChord = v2::keys::Chord; // "Chord" sozinho colide com a função Chord() do wingdi.h
using v2::keys::ChordMatcher;
using v2::keys::FastOutput;
using v2::keys::HookCore;
using v2::keys::HookDecision;
using v2::keys::DrainReport;
using v2::keys::PhysicalKeys;
using v2::keys::KeyboardHook;
using v2::keys::KeyEvent;
using v2::keys::ModAlt;
using v2::keys::ModCtrl;
using v2::keys::ModWin;
using v2::keys::Output;
using v2::keys::ShortcutRegistry;
using v2::keys::RawKey;
using v2::keys::kOwnInjectionTag;
using v2::keys::kStallBudgetMs;
using v2::keys::parseChord;
using Fired = QList<QPair<QString, bool>>;

namespace {

const QString kX = QStringLiteral("caelestia:x");
const QString kLauncher = QStringLiteral("caelestia:launcher");

KChord chord(const char *text)
{
    const auto c = parseChord(QString::fromLatin1(text));
    if (!c)
        qFatal("chord inválido no teste: %s", text);
    return *c;
}

KeyEvent down(quint32 vk) { return {vk, true}; }
KeyEvent down(quint32 vk, const PhysicalKeys &p) { return {vk, true, &p}; }

struct FakePhysical final : PhysicalKeys
{
    std::array<bool, 256> keys {};
    bool down(quint32 vk) const noexcept override { return vk < 256 && keys[vk]; }
};

std::array<bool, 256> g_phys {};
bool fakePhysical(quint32 vk) noexcept { return vk < 256 && g_phys[vk]; }
KeyEvent up(quint32 vk) { return {vk, false}; }
KeyEvent up(quint32 vk, const PhysicalKeys &p) { return {vk, false, &p}; }

QMultiMap<QString, KChord> one(const QString &name, const char *text)
{
    QMultiMap<QString, KChord> m;
    m.insert(name, chord(text));
    return m;
}

} // namespace

class TestShortcuts : public QObject
{
    Q_OBJECT

private slots:
    void parseChordCases();
    void windowsReservedCtrlAltDel();
    void windowsReservedWinL();
    void emergencyHotkeyReserved();
    void wakeFailureRetriesAndCounts();
    void injectedEnvNeedsFakeOrFlag();
    void matcherPressRelease();
    void matcherModifierOnlyTap();
    void matcherModifierOnlyInterrupted();
    void matcherReleaseOutOfOrder();
    void matcherPassThrough();
    void registryWiresQml();
    void keysFileValid();
    void keysFileHasSuperLauncher();
    void hookCallbackIsFastPath();
    void killSwitchDisarmsWhenMainThreadStalls();
    void injectedIgnoredByDefault();
    void modifierUpNeverSwallowed();
    void maskRequestedAtRightMoments();
    void staleWinUpDoesNotSwallowTyping();
    void missedKeyUpLauncherStillWorks();
    void physicalModifiersResync();
    void altGrDoesNotMatchCtrlAlt();
    void mouseInterruptsLauncher();
    void deferredNeverBound();
    void setBindingsRefusedWhileLive();
    void hookPolicy();
    void hookThreadNeverLogs();
    void heldKeyThenWinNeverSwallowsItsUp();
    void missedSwallowedUpNeverSwallowsLaterUp();
    void upSwallowedOnlyForSwallowedDown();
    void realHookSmoke();
};

void TestShortcuts::parseChordCases()
{
    const auto superK = parseChord(QStringLiteral("Super+K"));
    QVERIFY(superK);
    QCOMPARE(superK->modifiers, quint32(ModWin));
    QCOMPARE(superK->vk, quint32('K'));
    QVERIFY(!superK->modifierOnly);

    const auto cat = parseChord(QStringLiteral("Ctrl+Alt+T"));
    QVERIFY(cat);
    QCOMPARE(cat->modifiers, quint32(ModCtrl | ModAlt));
    QCOMPARE(cat->vk, quint32('T'));
    QVERIFY(!cat->modifierOnly);

    const auto super = parseChord(QStringLiteral("Super"));
    QVERIFY(super);
    QCOMPARE(super->modifiers, quint32(ModWin));
    QVERIFY(super->modifierOnly);

    QVERIFY(!parseChord(QStringLiteral("Foo+K")));
    // Win e Super são o mesmo modificador; nome com espaço e caixa diferente também vale.
    QCOMPARE(*parseChord(QStringLiteral("win + k")), *superK);
    QCOMPARE(parseChord(QStringLiteral("Ctrl+Win+Space"))->vk, quint32(VK_SPACE));
    QVERIFY(!parseChord(QString()));
    QVERIFY(!parseChord(QStringLiteral("K+L")));
}

void TestShortcuts::windowsReservedCtrlAltDel()
{
    const KChord cad = chord("Ctrl+Alt+Delete");
    QVERIFY(ChordMatcher::windowsReserved(cad));
    ChordMatcher m;
    QMap<QString, KChord> map;
    map.insert(QStringLiteral("caelestia:session"), cad);
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("reservad")));
    m.setBindings(map);
    QCOMPARE(m.bindingCount(), 0);
    // Nunca engolido.
    QVERIFY(!m.feed(down(VK_LCONTROL)).swallow);
    QVERIFY(!m.feed(down(VK_LMENU)).swallow);
    const Output o = m.feed(down(VK_DELETE));
    QVERIFY(!o.swallow);
    QVERIFY(o.fired.isEmpty());
}

// M1: Ctrl+Alt+Shift+E é o atalho de emergência do watchdog (RegisterHotKey): nenhum
// binding o pega e ele nunca é engolido (o hook vê a tecla antes do RegisterHotKey).
void TestShortcuts::emergencyHotkeyReserved()
{
    const KChord emergency = chord("Ctrl+Alt+Shift+E");
    QVERIFY(ChordMatcher::windowsReserved(emergency));
    QVERIFY(!ChordMatcher::windowsReserved(chord("Ctrl+Alt+E")));
    QVERIFY(!ChordMatcher::windowsReserved(chord("Ctrl+Shift+E")));
    QVERIFY(ChordMatcher::windowsReserved(chord("Ctrl+Alt+Shift+Super+E")));
    ChordMatcher m;
    QMap<QString, KChord> map;
    map.insert(QStringLiteral("caelestia:emergency"), emergency);
    map.insert(kX, chord("Ctrl+Alt+Shift+K"));
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("reservad.*emergência")));
    m.setBindings(map);
    QCOMPARE(m.bindingCount(), 1);
    QVERIFY(!m.feed(down(VK_LCONTROL)).swallow);
    QVERIFY(!m.feed(down(VK_LMENU)).swallow);
    QVERIFY(!m.feed(down(VK_LSHIFT)).swallow);
    const Output o = m.feed(down('E'));
    QVERIFY(!o.swallow);
    QVERIFY(o.fired.isEmpty());
    QVERIFY(!m.feed(up('E')).swallow);
    // Sem zerar o estado: o outro atalho com os mesmos modificadores segue funcionando.
    const Output k = m.feed(down('K'));
    QVERIFY(k.swallow);
    QCOMPARE(int(k.fired.size()), 1);
    QVERIFY(m.feed(up('K')).swallow);
    // E com K segurado (atalho ativo), o E também passa e não deixa nada preso.
    QVERIFY(m.feed(down('K')).swallow);
    QVERIFY(!m.feed(down('E')).swallow);
    QVERIFY(!m.feed(up('E')).swallow);
    QVERIFY(m.feed(up('K')).swallow);
}

// T9: PostMessageW do acordar falhou: o próximo disparo pede acordar de novo e o drain conta.
void TestShortcuts::wakeFailureRetriesAndCounts()
{
    HookCore core;
    core.setBindings(one(kX, "Super+K"));
    const auto key = [&](quint32 vk, bool d) { return core.process({vk, d, false, 0}, 0); };
    key(VK_LWIN, true);
    const HookDecision first = key('K', true);
    QVERIFY(first.wake);
    core.noteWakeFailure(); // o post falhou
    const HookDecision again = key('K', false); // released: novo disparo
    QVERIFY(again.wake); // tenta acordar de novo
    int delivered = 0;
    const DrainReport rep = core.drain([&](const QString &, bool) { ++delivered; }, 0);
    QCOMPARE(rep.wakeFailures, quint32(1));
    QCOMPARE(delivered, 2);
    QCOMPARE(core.drain([](const QString &, bool) {}, 0).wakeFailures, quint32(0));
}

// I7: TAMASHI2_ACCEPT_INJECTED_KEYS só vale com o sistema falso ou --shortcuts.
void TestShortcuts::injectedEnvNeedsFakeOrFlag()
{
    QVERIFY(!KeyboardHook::acceptInjected(true, false, false)); // produção comum: ignorada
    QVERIFY(KeyboardHook::acceptInjected(true, true, false));
    QVERIFY(KeyboardHook::acceptInjected(true, false, true));
    QVERIFY(!KeyboardHook::acceptInjected(false, true, true));
}

void TestShortcuts::windowsReservedWinL()
{
    const KChord winL = chord("Super+L");
    QVERIFY(ChordMatcher::windowsReserved(winL));
    QVERIFY(!ChordMatcher::windowsReserved(chord("Super+K")));
    ChordMatcher m;
    QMap<QString, KChord> map;
    map.insert(QStringLiteral("caelestia:lock"), winL);
    map.insert(kLauncher, chord("Super"));
    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("reservad")));
    m.setBindings(map);
    QCOMPARE(m.bindingCount(), 1);
    QCOMPARE(m.feed(down(VK_LWIN)).fired, Fired({{kLauncher, true}}));
    // Win+L: o L vai para o Windows (bloqueia), o launcher é interrompido e o estado zera
    // (a tela de bloqueio come o Win↑).
    const Output l = m.feed(down('L'));
    QVERIFY(!l.swallow);
    QVERIFY(l.fired.contains(QPair<QString, bool>(kLauncher, false)));
    // Depois do desbloqueio o Win↑ que chega (ou não) não dispara nada.
    const Output winUp = m.feed(up(VK_LWIN));
    QVERIFY(!winUp.swallow);
    QVERIFY(winUp.fired.isEmpty());
}

void TestShortcuts::matcherPressRelease()
{
    ChordMatcher m;
    m.setBindings(one(kX, "Super+K"));
    const Output winDown = m.feed(down(VK_LWIN));
    QVERIFY(!winDown.swallow); // o Windows precisa ver o Win↓
    QVERIFY(winDown.fired.isEmpty());

    const Output k = m.feed(down('K'));
    QCOMPARE(k.fired, Fired({{kX, true}}));
    QVERIFY(k.swallow);

    // Repetição da tecla segurada: engolida, nada dispara de novo.
    const Output repeat = m.feed(down('K'));
    QVERIFY(repeat.swallow);
    QVERIFY(repeat.fired.isEmpty());

    const Output kUp = m.feed(up('K'));
    QCOMPARE(kUp.fired, Fired({{kX, false}}));
    QVERIFY(kUp.swallow);

    // Win↑ NUNCA é engolido (a máscara E8 foi pedida no K↓; ver maskRequestedAtRightMoments).
    const Output winUp = m.feed(up(VK_LWIN));
    QVERIFY(!winUp.swallow);
    QVERIFY(winUp.fired.isEmpty());

    // Modificadores a mais não batem (o Hyprland compara exato).
    m.feed(down(VK_LWIN));
    m.feed(down(VK_LSHIFT));
    QVERIFY(m.feed(down('K')).fired.isEmpty());
}

void TestShortcuts::matcherModifierOnlyTap()
{
    ChordMatcher m;
    m.setBindings(one(kLauncher, "Super"));
    const Output d = m.feed(down(VK_LWIN));
    QCOMPARE(d.fired, Fired({{kLauncher, true}}));
    QVERIFY(!d.swallow);
    // Repetição do Win segurado não dispara nem interrompe.
    QVERIFY(m.feed(down(VK_LWIN)).fired.isEmpty());
    const Output u = m.feed(up(VK_LWIN));
    QCOMPARE(u.fired, Fired({{kLauncher, false}}));
    // O Win↑ do launcher é trocado por E8↓ E8↑ Win↑ injetados (o hook engole o real):
    // com o Explorer vivo a máscara do Win↓ não bastava (modo Explorer).
    QVERIFY(u.swallow);

    // O Win direito também é Super.
    QCOMPARE(m.feed(down(VK_RWIN)).fired, Fired({{kLauncher, true}}));
    QCOMPARE(m.feed(up(VK_RWIN)).fired, Fired({{kLauncher, false}}));
}

void TestShortcuts::matcherModifierOnlyInterrupted()
{
    ChordMatcher m;
    m.setBindings(one(kLauncher, "Super"));
    QCOMPARE(m.feed(down(VK_LWIN)).fired, Fired({{kLauncher, true}}));
    const Output e = m.feed(down('E'));
    QVERIFY(!e.swallow); // Win+E vai para o Windows
    // launcherInterrupt antes do released: o Caelestia marca a interrupção e o released não
    // abre o launcher.
    QCOMPARE(e.fired, Fired({{QStringLiteral("caelestia:launcherInterrupt"), true},
                             {QStringLiteral("caelestia:launcherInterrupt"), false},
                             {kLauncher, false}}));
    const Output eUp = m.feed(up('E'));
    QVERIFY(!eUp.swallow);
    QVERIFY(eUp.fired.isEmpty());
    const Output winUp = m.feed(up(VK_LWIN));
    QVERIFY(winUp.fired.isEmpty()); // released uma vez só
    QVERIFY(!winUp.swallow);        // o Windows viu Win+E: não abre o Iniciar
}

void TestShortcuts::matcherReleaseOutOfOrder()
{
    ChordMatcher m;
    m.setBindings(one(kX, "Super+K"));
    Fired all;
    bool winUpSwallowed = false, kUpSwallowed = false;
    const auto feed = [&](KeyEvent e) {
        const Output o = m.feed(e);
        all += o.fired;
        return o;
    };
    feed(down(VK_LWIN));
    QVERIFY(feed(down('K')).swallow);
    winUpSwallowed = feed(up(VK_LWIN)).swallow;  // Win solto antes do K
    kUpSwallowed = feed(up('K')).swallow;
    QCOMPARE(all, Fired({{kX, true}, {kX, false}}));
    QVERIFY(!winUpSwallowed); // modificador nunca é engolido
    QVERIFY(kUpSwallowed); // o K↓ foi engolido: o K↑ também

    // Nada preso: daqui em diante nada dispara nem é engolido.
    all.clear();
    QVERIFY(!feed(down('K')).swallow);
    QVERIFY(!feed(up('K')).swallow);
    QVERIFY(!feed(down(VK_LSHIFT)).swallow);
    QVERIFY(!feed(up(VK_LSHIFT)).swallow);
    QVERIFY(!feed(up(VK_LWIN)).swallow); // Win↑ perdido/repetido
    QVERIFY(all.isEmpty());
}

void TestShortcuts::matcherPassThrough()
{
    ChordMatcher m;
    QMultiMap<QString, KChord> map = one(kX, "Super+K");
    map.insert(kLauncher, chord("Super"));
    m.setBindings(map);
    for (quint32 vk : {quint32('A'), quint32(VK_SPACE), quint32(VK_F5)}) {
        QVERIFY(!m.feed(down(vk)).swallow);
        QVERIFY(m.feed(down(vk)).fired.isEmpty());
        const Output o = m.feed(up(vk));
        QVERIFY(!o.swallow);
        QVERIFY(o.fired.isEmpty());
    }
    // Ctrl+K não é Win+K.
    m.feed(down(VK_LCONTROL));
    const Output ck = m.feed(down('K'));
    QVERIFY(!ck.swallow);
    QVERIFY(ck.fired.isEmpty());
    m.feed(up('K'));
    m.feed(up(VK_LCONTROL));
    // Ctrl segurado + Win não é o "Super" sozinho.
    m.feed(down(VK_LCONTROL));
    QVERIFY(m.feed(down(VK_LWIN)).fired.isEmpty());
}

void TestShortcuts::registryWiresQml()
{
    ShortcutRegistry *reg = ShortcutRegistry::instance();
    reg->setBindings(one(kLauncher, "Super"));

    QQmlEngine engine;
    QQmlComponent c(&engine);
    c.setData(R"(
        import QtQml
        import Quickshell.Hyprland
        QtObject {
            property int presses: 0
            property int releases: 0
            property GlobalShortcut s: GlobalShortcut {
                appid: "caelestia"
                name: "launcher"
                onPressed: presses++
                onReleased: releases++
            }
            property GlobalShortcut other: GlobalShortcut { name: "launcher" }
        }
    )", QUrl(QStringLiteral("file:///tst_shortcuts/registry.qml")));
    std::unique_ptr<QObject> root(c.create());
    if (!root)
        qWarning() << c.errors();
    QVERIFY2(root, qPrintable(c.errorString()));
    QCOMPARE(reg->shortcuts(kLauncher).size(), 1); // o outro é "quickshell:launcher"

    reg->feed(down(VK_LWIN));
    QCOMPARE(root->property("presses").toInt(), 1);
    QCOMPARE(root->property("releases").toInt(), 0);
    reg->feed(up(VK_LWIN));
    QCOMPARE(root->property("releases").toInt(), 1);

    root.reset();
    QCOMPARE(reg->shortcuts(kLauncher).size(), 0); // destruído sai do registro
    reg->setBindings({});
}

void TestShortcuts::keysFileValid()
{
    QFile f(ShortcutRegistry::defaultKeysPath());
    QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(f.fileName()));
    const QByteArray json = f.readAll();
    // O embutido é o mesmo arquivo do repositório.
    QFile src(QStringLiteral(TAMASHI_SOURCE_DIR "/compat/shortcuts/caelestia-keys.json"));
    QVERIFY(src.open(QIODevice::ReadOnly));
    QCOMPARE(json, src.readAll());

    const QJsonArray entries = QJsonDocument::fromJson(json).object().value(u"bindings").toArray();
    QVERIFY(!entries.isEmpty());

    // Nomes declarados pelo shell: CustomShortcut/GlobalShortcut { ... name: "x" }.
    QSet<QString> declared;
    static const QRegularExpression re(
        QStringLiteral(R"((?:CustomShortcut|GlobalShortcut)\s*\{[^{}]*?\bname:\s*"([^"]+)\")"));
    QDirIterator it(QStringLiteral(TAMASHI_SOURCE_DIR "/caelestia"), {QStringLiteral("*.qml")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        QFile q(it.next());
        QVERIFY(q.open(QIODevice::ReadOnly));
        const QString text = QString::fromUtf8(q.readAll());
        for (auto m = re.globalMatch(text); m.hasNext();)
            declared.insert(m.next().captured(1));
    }
    QVERIFY2(declared.contains(QStringLiteral("launcher")), "regex não achou os CustomShortcut do shell");

    for (const QJsonValue &v : entries) {
        const QJsonObject e = v.toObject();
        const QString name = e.value(u"name").toString();
        const QString text = e.value(u"chord").toString();
        const auto c = parseChord(text);
        QVERIFY2(c, qPrintable(name + u" -> " + text));
        QVERIFY2(!ChordMatcher::windowsReserved(*c), qPrintable(name + u" é reservado"));
        QVERIFY2(declared.contains(name), qPrintable(u"sem CustomShortcut no shell: " + name));
    }

    QStringList errors, deferred;
    const auto map = ShortcutRegistry::parseKeysJson(json, &errors, &deferred);
    QVERIFY2(errors.isEmpty(), qPrintable(errors.join(u'\n')));
    int deferredEntries = 0;
    for (const QJsonValue &v : entries)
        deferredEntries += v.toObject().contains(u"deferred") ? 1 : 0;
    QCOMPARE(deferred.size(), deferredEntries);
    QCOMPARE(map.size(), entries.size() - deferredEntries);
    // Backends ainda stub: a tecla fica com o Windows (troca de idioma).
    for (const char *name : {"mediaToggle", "mediaNext", "mediaPrev", "mediaStop"})
        QVERIFY2(!map.contains(QStringLiteral("caelestia:") + QLatin1String(name)), name);
    // Win+Shift+S: o area picker do Caelestia (congelado), no lugar do Recorte do Windows
    // (sem o Explorer o Windows não atende a tecla).
    QVERIFY(!map.contains(QStringLiteral("caelestia:windowsScreenClip")));
    QVERIFY(map.value(QStringLiteral("caelestia:screenshotFreeze")) == chord("Shift+Win+S"));
    QVERIFY(map.value(QStringLiteral("caelestia:screenshot")) == chord("Alt+Shift+Win+S"));
    QVERIFY(!map.values().contains(chord("Ctrl+Win+Space")));
    QVERIFY(map.contains(QStringLiteral("caelestia:showall")));
    QVERIFY(map.contains(QStringLiteral("caelestia:sidebar")));
    QVERIFY(ShortcutRegistry::instance()->loadDefaultKeys());
    QCOMPARE(ShortcutRegistry::instance()->bindings(), map);
    ShortcutRegistry::instance()->setBindings({});
}

void TestShortcuts::keysFileHasSuperLauncher()
{
    QFile f(ShortcutRegistry::defaultKeysPath());
    QVERIFY(f.open(QIODevice::ReadOnly));
    const auto map = ShortcutRegistry::parseKeysJson(f.readAll());
    const QList<KChord> launcher = map.values(kLauncher);
    QVERIFY(!launcher.isEmpty());
    bool superOnly = false;
    for (const KChord &c : launcher)
        superOnly = superOnly || (c.modifierOnly && c.modifiers == ModWin);
    QVERIFY(superOnly);
}

void TestShortcuts::hookCallbackIsFastPath()
{
    HookCore core;
    QMultiMap<QString, KChord> map = one(kX, "Super+K");
    map.insert(kLauncher, chord("Super"));
    map.insert(QStringLiteral("caelestia:y"), chord("Ctrl+Alt+C"));
    core.setBindings(map);

    // Mistura: digitação comum, Win tocado, Win+K. A thread principal "consome" a cada 64.
    const RawKey seq[] = {
        {'A', true, false, 0}, {'A', false, false, 0},
        {VK_LWIN, true, false, 0}, {VK_LWIN, false, false, 0},
        {VK_LWIN, true, false, 0}, {'K', true, false, 0}, {'K', false, false, 0}, {VK_LWIN, false, false, 0},
        {VK_SPACE, true, false, 0}, {VK_SPACE, false, false, 0},
    };
    constexpr int kEvents = 100000;
    int fired = 0;
    qint64 worstNs = 0;
    QElapsedTimer total;
    total.start();
    for (int i = 0; i < kEvents; ++i) {
        QElapsedTimer one;
        one.start();
        const HookDecision d = core.process(seq[i % std::size(seq)], 1000);
        worstNs = qMax(worstNs, one.nsecsElapsed());
        Q_UNUSED(d);
        if (i % 64 == 63)
            fired += core.drain([](const QString &, bool) {}, 1000).delivered;
    }
    const qint64 totalNs = total.nsecsElapsed();
    const DrainReport last = core.drain([](const QString &, bool) {}, 1000);
    fired += last.delivered;
    QVERIFY(fired > 0);
    QCOMPARE(last.overflowed, 0u);
    QVERIFY(core.armed());
    // Guarda grosseira: média de poucos µs por evento (inclui o drain), nenhum perto do
    // LowLevelHooksTimeout.
    const double avgUs = double(totalNs) / kEvents / 1000.0;
    qInfo("process(): média %.3f us/evento, pior %.1f us", avgUs, worstNs / 1000.0);
    QVERIFY2(avgUs < 5.0, qPrintable(QString::number(avgUs)));
    QVERIFY2(worstNs < 50 * 1000 * 1000, qPrintable(QString::number(worstNs)));
    // O que entra e sai do callback é dado puro (nada de QString/QList/QObject).
    static_assert(std::is_trivially_copyable_v<RawKey>);
    static_assert(std::is_trivially_copyable_v<HookDecision>);
    static_assert(std::is_trivially_copyable_v<FastOutput>);
    static_assert(noexcept(core.process(RawKey {}, 0)));
    static_assert(noexcept(std::declval<ChordMatcher &>().feedFast(KeyEvent {})));
}

void TestShortcuts::killSwitchDisarmsWhenMainThreadStalls()
{
    HookCore core;
    core.setBindings(one(kX, "Super+K"));
    qint64 now = 10000;
    const auto key = [&](quint32 vk, bool d) { return core.process({vk, d, false, 0}, now); };

    QVERIFY(!key(VK_LWIN, true).swallow);
    const HookDecision k = key('K', true);
    QVERIFY(k.swallow);
    QVERIFY(k.wake); // primeiro disparo pendente: acorda a principal
    now += 500;
    QVERIFY(!key('K', false).wake); // já há um wake pendente
    // A thread principal não consome. Dentro do orçamento ainda engole.
    now += kStallBudgetMs - 600;
    QVERIFY(key('K', true).swallow);
    // Passou do orçamento: o próximo evento desarma e não engole nada.
    now += 200;
    const HookDecision t = key('K', false);
    QVERIFY(t.tripped);
    QVERIFY(!t.swallow);
    QVERIFY(!core.armed());
    // Desarmado: nada é engolido nem enfileirado, nem o Win↑ nem um Win+K novo.
    QVERIFY(!key(VK_LWIN, false).swallow);
    QVERIFY(!key(VK_LWIN, true).swallow);
    const HookDecision k2 = key('K', true);
    QVERIFY(!k2.swallow);
    QVERIFY(!k2.tripped); // só avisa uma vez
    key('K', false);
    key(VK_LWIN, false);

    // A principal volta: consome o que havia, recebe a hora da queda (ela loga, não a thread
    // do hook) e rearma (matcher zerado). O pressed de 10000 ficou velho: descartado; o
    // released e o pressed recente são entregues.
    Fired got;
    const DrainReport rep = core.drain([&](const QString &n, bool p) { got.append({n, p}); }, now);
    QVERIFY(rep.rearmed);
    QCOMPARE(rep.trippedAtMs, now);
    QCOMPARE(rep.stalePressesDropped, 1);
    QCOMPARE(got, Fired({{kX, false}, {kX, true}}));
    QVERIFY(core.armed());
    // A marca é consumida uma vez só.
    QCOMPARE(core.drain([](const QString &, bool) {}, now).trippedAtMs, qint64(-1));
    now += 10;
    key(VK_LWIN, true);
    QVERIFY(key('K', true).swallow);
    got.clear();
    core.drain([&](const QString &n, bool p) { got.append({n, p}); }, now);
    QCOMPARE(got, Fired({{kX, true}}));
}

void TestShortcuts::injectedIgnoredByDefault()
{
    QMultiMap<QString, KChord> map = one(kLauncher, "Super");
    map.insert(kX, chord("Super+K"));
    {
        HookCore core; // padrão: injetado não conta
        core.setBindings(map);
        QVERIFY(!core.process({VK_LWIN, true, true, 0}, 0).wake);
        const HookDecision k = core.process({'K', true, true, 0}, 0);
        QVERIFY(!k.swallow);
        QVERIFY(!k.wake);
        QCOMPARE(core.drain([](const QString &, bool) {}, 0).delivered, 0);
    }
    {
        HookCore core(true); // TAMASHI2_ACCEPT_INJECTED_KEYS=1
        core.setBindings(map);
        QVERIFY(core.process({VK_LWIN, true, true, 0}, 0).wake);
        QVERIFY(core.process({'K', true, true, 0}, 0).swallow);
        // O que o próprio hook injeta (máscara E8) nunca volta para o matcher.
        const HookDecision own = core.process({0xE8, true, true, kOwnInjectionTag}, 0);
        QVERIFY(!own.swallow);
        QVERIFY(!own.wake);
        Fired got;
        core.drain([&](const QString &n, bool p) { got.append({n, p}); }, 0);
        // launcher↓ no Win↓; no K↓: launcherInterrupt↓↑, launcher↑ e x↓.
        QCOMPARE(got.size(), 5);
        QCOMPARE(got.last(), (QPair<QString, bool>(kX, true)));
    }
    {
        HookCore core;
        core.setBindings(map);
        // Mesmo chord não injetado funciona.
        const HookDecision winDown = core.process({VK_LWIN, true, false, 0}, 0);
        QVERIFY(winDown.wake);
        QVERIFY(winDown.injectMask);
        QVERIFY(!winDown.swallow);
        const HookDecision winUp = core.process({VK_LWIN, false, false, 0}, 0);
        QVERIFY(winUp.swallow && winUp.replaceWinUp); // trocado por E8↓ E8↑ Win↑ injetados
    }
    // A variável de ambiente: sozinha não vale (I7); com o sistema falso ou --shortcuts, vale.
    qputenv("TAMASHI2_ACCEPT_INJECTED_KEYS", "1");
    QVERIFY(!KeyboardHook::acceptInjectedFromEnv());
    qputenv("TAMASHI2_SYSTEM", "log:");
    QVERIFY(KeyboardHook::acceptInjectedFromEnv());
    qunsetenv("TAMASHI2_SYSTEM");
    KeyboardHook::setShortcutsFlag(true);
    QVERIFY(KeyboardHook::acceptInjectedFromEnv());
    KeyboardHook::setShortcutsFlag(false);
    qunsetenv("TAMASHI2_ACCEPT_INJECTED_KEYS");
    QVERIFY(!KeyboardHook::acceptInjectedFromEnv());
}

void TestShortcuts::modifierUpNeverSwallowed()
{
    ChordMatcher m;
    QMultiMap<QString, KChord> map = one(kX, "Super+K");
    map.insert(kLauncher, chord("Super"));
    map.insert(QStringLiteral("caelestia:y"), chord("Ctrl+Alt+C"));
    map.insert(QStringLiteral("caelestia:z"), chord("Alt+Shift+Win+S"));
    m.setBindings(map);
    const quint32 pool[] = {VK_LWIN, VK_RWIN, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU,
                            VK_LSHIFT, VK_RSHIFT, 'K', 'C', 'S', 'E'};
    QRandomGenerator rng(20261117);
    FakePhysical phys;
    for (int i = 0; i < 50000; ++i) {
        const quint32 vk = pool[rng.bounded(int(std::size(pool)))];
        const bool d = rng.bounded(2) == 0;
        const bool withPhys = rng.bounded(2) == 0;
        phys.keys[vk] = d;
        const FastOutput o = m.feedFast(withPhys ? KeyEvent {vk, d, &phys} : KeyEvent {vk, d});
        if (v2::keys::modifierOfVk(vk))
            QVERIFY2(!o.swallow, qPrintable(QStringLiteral("evento %1: vk 0x%2 %3").arg(i).arg(vk, 0, 16).arg(d)));
    }
}

void TestShortcuts::maskRequestedAtRightMoments()
{
    ChordMatcher m;
    QMultiMap<QString, KChord> map = one(kX, "Super+K");
    map.insert(kLauncher, chord("Super"));
    map.insert(QStringLiteral("caelestia:y"), chord("Ctrl+Alt+C"));
    map.insert(QStringLiteral("caelestia:f"), chord("Ctrl+F1"));
    m.setBindings(map);
    // Win só (launcher): no Win↓ que dispara, não na repetição nem no Win↑.
    QVERIFY(m.feedFast(down(VK_LWIN)).injectMask);
    QVERIFY(!m.feedFast(down(VK_LWIN)).injectMask);
    // Win+K: no K↓ engolido; o K↑ e o Win↑ não.
    const FastOutput k = m.feedFast(down('K'));
    QVERIFY(k.swallow && k.injectMask);
    QVERIFY(!m.feedFast(up('K')).injectMask);
    QVERIFY(!m.feedFast(up(VK_LWIN)).injectMask);
    // Win+E (interrompe o launcher, passa): sem máscara além da do Win↓.
    m.feedFast(down(VK_LWIN));
    const FastOutput e = m.feedFast(down('E'));
    QVERIFY(!e.swallow && !e.injectMask);
    m.feedFast(up('E'));
    m.feedFast(up(VK_LWIN));
    // Com Alt: máscara (o Alt↑ sozinho abriria o menu do app).
    m.feedFast(down(VK_LCONTROL));
    m.feedFast(down(VK_LMENU));
    QVERIFY(m.feedFast(down('C')).injectMask);
    m.feedFast(up('C'));
    m.feedFast(up(VK_LMENU));
    // Só Ctrl: engole, sem máscara. Tecla comum: nada.
    const FastOutput f = m.feedFast(down(VK_F1));
    QVERIFY(f.swallow);
    QVERIFY(!f.injectMask);
    m.feedFast(up(VK_F1));
    m.feedFast(up(VK_LCONTROL));
    QVERIFY(!m.feedFast(down('Q')).injectMask);
}

void TestShortcuts::staleWinUpDoesNotSwallowTyping()
{
    ChordMatcher m;
    QMultiMap<QString, KChord> map = one(QStringLiteral("caelestia:sidebar"), "Super+N");
    map.insert(QStringLiteral("caelestia:media"), chord("Ctrl+Minus"));
    m.setBindings(map);
    FakePhysical phys;
    phys.keys[VK_LWIN] = true;
    m.feed(down(VK_LWIN, phys));
    phys.keys[VK_LWIN] = false; // o Win↑ não chegou ao hook (UAC, hook caído, injetado)
    const Output n = m.feed(down('N', phys));
    QVERIFY(!n.swallow);
    QVERIFY(n.fired.isEmpty());
    m.feed(up('N'));
    // Ctrl perdido: Minus continua sendo só Minus.
    m.feed(down(VK_LCONTROL, phys));
    const Output minus = m.feed(down(VK_OEM_MINUS, phys));
    QVERIFY(!minus.swallow);
    QVERIFY(minus.fired.isEmpty());
}

void TestShortcuts::missedKeyUpLauncherStillWorks()
{
    ChordMatcher m;
    m.setBindings(one(kLauncher, "Super"));
    m.feed(down('A')); // o A↑ nunca chega
    QCOMPARE(m.feed(down(VK_LWIN)).fired, Fired({{kLauncher, true}}));
    QCOMPARE(m.feed(up(VK_LWIN)).fired, Fired({{kLauncher, false}}));
    // Ctrl perdido também não trava o launcher (com o estado físico).
    FakePhysical phys;
    m.feed(down(VK_LCONTROL, phys)); // o Ctrl↑ nunca chega; fisicamente já está solto
    QCOMPARE(m.feed(down(VK_LWIN, phys)).fired, Fired({{kLauncher, true}}));
    QCOMPARE(m.feed(up(VK_LWIN)).fired, Fired({{kLauncher, false}}));
}

void TestShortcuts::physicalModifiersResync()
{
    ChordMatcher m;
    m.setBindings(one(kX, "Super+K"));
    FakePhysical phys;
    phys.keys[VK_RWIN] = true; // segurado antes de o hook ver o ↓
    const Output k = m.feed(down('K', phys));
    QCOMPARE(k.fired, Fired({{kX, true}}));
    QVERIFY(k.swallow);
    QCOMPARE(m.feed(up('K')).fired, Fired({{kX, false}}));
    // Tecla comum perdida: ao apertar um modificador o estado físico a solta, e o "Super"
    // sozinho volta a valer.
    ChordMatcher l;
    l.setBindings(one(kLauncher, "Super"));
    FakePhysical none;
    l.feed(down('B')); // o B↑ nunca chega
    QVERIFY(l.feed(down(VK_LSHIFT, none)).fired.isEmpty());
    l.feed(up(VK_LSHIFT));
    QCOMPARE(l.feed(down(VK_LWIN, none)).fired, Fired({{kLauncher, true}}));
}

void TestShortcuts::altGrDoesNotMatchCtrlAlt()
{
    g_phys.fill(false);
    HookCore core(false, &fakePhysical);
    core.setBindings(one(QStringLiteral("caelestia:clearNotifs"), "Ctrl+Alt+C"));
    // AltGr (ABNT2): LCtrl sintético (scan 0x21D) + RAlt; o GetAsyncKeyState vê o LCtrl.
    g_phys[VK_LCONTROL] = true;
    QVERIFY(!core.process({VK_LCONTROL, true, false, 0, v2::keys::kAltGrFakeCtrlScan}, 0).swallow);
    g_phys[VK_RMENU] = true;
    QVERIFY(!core.process({VK_RMENU, true, false, 0, 0x38}, 0).swallow);
    const HookDecision c = core.process({'C', true, false, 0, 0x2E}, 0);
    QVERIFY(!c.swallow);
    QVERIFY(!c.wake);
    core.process({'C', false, false, 0, 0x2E}, 0);
    g_phys[VK_RMENU] = false;
    core.process({VK_RMENU, false, false, 0, 0x38}, 0);
    g_phys[VK_LCONTROL] = false;
    core.process({VK_LCONTROL, false, false, 0, v2::keys::kAltGrFakeCtrlScan}, 0);
    // Ctrl+Alt de verdade continua valendo.
    g_phys[VK_LCONTROL] = true;
    core.process({VK_LCONTROL, true, false, 0, 0x1D}, 0);
    g_phys[VK_LMENU] = true;
    core.process({VK_LMENU, true, false, 0, 0x38}, 0);
    QVERIFY(core.process({'C', true, false, 0, 0x2E}, 0).swallow);
    g_phys.fill(false);
}

void TestShortcuts::mouseInterruptsLauncher()
{
    ShortcutRegistry *reg = ShortcutRegistry::instance();
    QQmlEngine engine;
    QQmlComponent c(&engine);
    // A lógica do caelestia/daemons/Shortcuts.qml (launcher + launcherInterrupt).
    c.setData(R"(
        import QtQml
        import Quickshell.Hyprland
        QtObject {
            id: root
            property bool interrupted
            property int toggles: 0
            property GlobalShortcut launcher: GlobalShortcut {
                appid: "caelestia"; name: "launcher"
                onPressed: root.interrupted = false
                onReleased: { if (!root.interrupted) root.toggles++; root.interrupted = false }
            }
            property GlobalShortcut interrupt: GlobalShortcut {
                appid: "caelestia"; name: "launcherInterrupt"
                onPressed: root.interrupted = true
            }
        }
    )", QUrl(QStringLiteral("file:///tst_shortcuts/mouse.qml")));
    std::unique_ptr<QObject> root(c.create());
    QVERIFY2(root, qPrintable(c.errorString()));

    HookCore core;
    core.setBindings(one(kLauncher, "Super"));
    Fired got;
    const auto sink = [&](const QString &n, bool p) {
        got.append({n, p});
        reg->dispatch(n, p);
    };
    // Win+clique: interrompe antes do released, o launcher não abre.
    core.process({VK_LWIN, true, false, 0}, 0);
    QVERIFY(!core.processMouse(false, 1).swallow);
    core.process({VK_LWIN, false, false, 0}, 2);
    core.drain(sink, 3);
    QCOMPARE(got, Fired({{kLauncher, true},
                         {QStringLiteral("caelestia:launcherInterrupt"), true},
                         {QStringLiteral("caelestia:launcherInterrupt"), false},
                         {kLauncher, false}}));
    QCOMPARE(root->property("toggles").toInt(), 0);
    // Win tocado sozinho: abre. Clique sem Win: nada.
    got.clear();
    core.process({VK_LWIN, true, false, 0}, 10);
    core.process({VK_LWIN, false, false, 0}, 11);
    core.processMouse(false, 12);
    core.drain(sink, 13);
    QCOMPARE(got, Fired({{kLauncher, true}, {kLauncher, false}}));
    QCOMPARE(root->property("toggles").toInt(), 1);
    // Clique injetado não conta por padrão.
    got.clear();
    core.process({VK_LWIN, true, false, 0}, 20);
    core.processMouse(true, 21);
    core.process({VK_LWIN, false, false, 0}, 22);
    core.drain(sink, 23);
    QCOMPARE(got, Fired({{kLauncher, true}, {kLauncher, false}}));
}

void TestShortcuts::deferredNeverBound()
{
    const QByteArray json = R"({"bindings": [
        {"name": "screenshotFreeze", "chord": "Shift+Win+S", "deferred": "fase 5"},
        {"name": "mediaToggle", "chord": "Ctrl+Win+Space", "deferred": "fase 3"},
        {"name": "sidebar", "chord": "Win+N"}
    ]})";
    QStringList errors, deferred;
    const auto map = ShortcutRegistry::parseKeysJson(json, &errors, &deferred);
    QVERIFY(errors.isEmpty());
    QCOMPARE(deferred.size(), 2);
    QCOMPARE(map.size(), 1);
    ChordMatcher m;
    m.setBindings(map);
    m.feed(down(VK_LWIN));
    m.feed(down(VK_LSHIFT));
    const Output s = m.feed(down('S'));
    QVERIFY(!s.swallow); // Win+Shift+S vai para o Recorte do Windows
    QVERIFY(s.fired.isEmpty());
    m.feed(up('S'));
    m.feed(up(VK_LSHIFT));
    m.feed(up(VK_LWIN));
    m.feed(down(VK_LCONTROL));
    m.feed(down(VK_LWIN));
    QVERIFY(!m.feed(down(VK_SPACE)).swallow); // troca de idioma do Windows
    m.feed(up(VK_SPACE));
    m.feed(up(VK_LWIN));
    m.feed(up(VK_LCONTROL));
    m.feed(down(VK_LWIN));
    const Output n = m.feed(down('N'));
    QVERIFY(n.swallow);
    QCOMPARE(n.fired, Fired({{QStringLiteral("caelestia:sidebar"), true}}));
}

void TestShortcuts::setBindingsRefusedWhileLive()
{
    HookCore core;
    QVERIFY(core.setBindings(one(kX, "Super+K")));
    core.setLive(true);
    QVERIFY(!core.setBindings(one(kLauncher, "Super")));
    QCOMPARE(core.names(), QStringList({kX}));
    core.setLive(false);
    QVERIFY(core.setBindings(one(kLauncher, "Super")));
}

void TestShortcuts::hookPolicy()
{
    using v2::keys::hookWanted;
    QVERIFY(!hookWanted(false, false)); // Explorer vivo, sem flag: fase 1, sem hook
    QVERIFY(hookWanted(true, false));   // takeover ligado
    QVERIFY(hookWanted(false, true));   // --shortcuts
    QVERIFY(hookWanted(true, true));
}

void TestShortcuts::hookThreadNeverLogs()
{
    QFile f(QStringLiteral(TAMASHI_SOURCE_DIR "/compat/shortcuts/keyboardhook.cpp"));
    QVERIFY(f.open(QIODevice::ReadOnly));
    const QString src = QString::fromUtf8(f.readAll());
    const qsizetype begin = src.indexOf(QStringLiteral("// [thread-do-hook]"));
    const qsizetype end = src.indexOf(QStringLiteral("// [/thread-do-hook]"));
    QVERIFY(begin >= 0 && end > begin);
    const QString region = src.mid(begin, end - begin);
    QVERIFY(region.contains(QStringLiteral("keyboardProc")));
    QVERIFY(region.contains(QStringLiteral("mouseProc")));
    QVERIFY(region.contains(QStringLiteral("hookThreadMain")));
    static const QRegularExpression logging(QStringLiteral(
        R"(\bq(Warning|Info|Debug|Critical|Fatal)\b|QDebug|QMessageLogger|printf|std::c(out|err)|OutputDebugString|QFile|QMutex)"));
    const QRegularExpressionMatch hit = logging.match(region);
    QVERIFY2(!hit.hasMatch(), qPrintable(hit.captured(0)));
    // Nem fora do callback a thread do hook usa o Qt para acordar a principal (o postEvent
    // pega a trava da fila de eventos): só PostMessageW.
    static const QRegularExpression qtPost(QStringLiteral(R"(invokeMethod|QMetaObject|postEvent|QCoreApplication|QTimer)"));
    const QRegularExpressionMatch post = qtPost.match(region);
    QVERIFY2(!post.hasMatch(), qPrintable(post.captured(0)));
    QVERIFY(region.contains(QStringLiteral("PostMessageW")));
    // Os callbacks do hook ficam dentro da região; fora dela só a janela da thread principal.
    const QString outside = src.left(begin) + src.mid(end);
    static const QRegularExpression cb(QStringLiteral(R"(CALLBACK\s+(\w+))"));
    for (auto it = cb.globalMatch(outside); it.hasNext();) {
        const QString name = it.next().captured(1);
        QCOMPARE(name, QStringLiteral("wakeWindowProc"));
    }
}

void TestShortcuts::heldKeyThenWinNeverSwallowsItsUp()
{
    // Caso A: K↓ passa, o usuário segura K e aperta Win; a repetição do K não pode virar
    // Win+K engolido, senão o K↑ seria engolido e o K ficaria preso no Windows.
    for (const bool withPhys : {false, true}) {
        ChordMatcher m;
        m.setBindings(one(kX, "Super+K"));
        FakePhysical phys; // visão do Windows
        const auto feed = [&](KeyEvent e) {
            if (withPhys)
                e.physical = &phys;
            return m.feed(e);
        };
        QVERIFY(!feed(down('K')).swallow);
        phys.keys['K'] = true;
        phys.keys[VK_LWIN] = true;
        feed(down(VK_LWIN));
        for (int i = 0; i < 3; ++i) {
            const Output r = feed(down('K')); // repetição automática
            QVERIFY2(!r.swallow, withPhys ? "com estado físico" : "sem estado físico");
            QVERIFY(r.fired.isEmpty());
        }
        const Output kUp = feed(up('K'));
        QVERIFY2(!kUp.swallow, withPhys ? "com estado físico" : "sem estado físico");
        phys.keys['K'] = false;
        // Depois disso Win+K volta a funcionar normalmente.
        const Output k2 = feed(down('K'));
        QVERIFY(k2.swallow);
        QVERIFY(feed(up('K')).swallow);
    }
}

void TestShortcuts::missedSwallowedUpNeverSwallowsLaterUp()
{
    // Caso B: Win+K engolido e o K↑ se perde. Nunca pode acontecer de um K comum depois
    // passar no ↓ e ter o ↑ engolido por causa do ↓ antigo.
    ChordMatcher m;
    m.setBindings(one(kX, "Super+K"));
    FakePhysical phys; // visão do Windows: o K engolido nunca esteve apertado para ele
    phys.keys[VK_LWIN] = true;
    m.feed(down(VK_LWIN, phys));
    QVERIFY(m.feed(down('K', phys)).swallow);
    // K↑ perdido. Win↑ chega.
    phys.keys[VK_LWIN] = false;
    const Output winUp = m.feed(up(VK_LWIN));
    QCOMPARE(winUp.fired, Fired({{kX, false}}));
    // Um modificador depois (com estado físico) não esquece a tecla engolida: o próximo K
    // comum é engolido nas duas pontas (o Windows nunca o vê; nada fica preso) e depois
    // tudo volta ao normal.
    phys.keys[VK_LSHIFT] = true;
    m.feed(down(VK_LSHIFT, phys));
    phys.keys[VK_LSHIFT] = false;
    m.feed(up(VK_LSHIFT, phys));
    const bool kDown = m.feed(down('K', phys)).swallow;
    const bool kUp = m.feed(up('K', phys)).swallow;
    QCOMPARE(kUp, kDown); // nunca ↓ passa e ↑ engolido
    QVERIFY(!m.feed(down('K', phys)).swallow);
    QVERIFY(!m.feed(up('K', phys)).swallow);
    // Sem estado físico, com um Win↓ novo no meio: idem.
    ChordMatcher n;
    n.setBindings(one(kX, "Super+K"));
    n.feed(down(VK_LWIN));
    QVERIFY(n.feed(down('K')).swallow); // K↑ perdido
    n.feed(up(VK_LWIN));
    n.feed(down(VK_LWIN));
    n.feed(up(VK_LWIN));
    const bool nDown = n.feed(down('K')).swallow;
    QCOMPARE(n.feed(up('K')).swallow, nDown);
    QVERIFY(!n.feed(down('K')).swallow);
    QVERIFY(!n.feed(up('K')).swallow);
}

void TestShortcuts::upSwallowedOnlyForSwallowedDown()
{
    // Invariante, com sequências aleatórias de ↓/↑/repetição, estado físico às vezes e
    // eventos que o hook perde (o Windows processa mesmo assim):
    //   - nunca engole o ↑ de uma tecla que o Windows vê apertada (tecla presa);
    //   - sem perdas e com estado físico sempre: nunca deixa passar um ↑ cujo ↓ foi
    //     engolido (↑ órfão), e no fim nenhuma tecla fica apertada para o Windows.
    const quint32 mods[] = {VK_LWIN, VK_RWIN, VK_LCONTROL, VK_LMENU, VK_LSHIFT};
    const quint32 keys[] = {'K', 'N', 'C', 'E', 'S'};
    QMultiMap<QString, KChord> map = one(kLauncher, "Super");
    map.insert(kX, chord("Super+K"));
    map.insert(QStringLiteral("caelestia:n"), chord("Super+N"));
    map.insert(QStringLiteral("caelestia:c"), chord("Ctrl+Alt+C"));
    map.insert(QStringLiteral("caelestia:s"), chord("Shift+Win+S"));
    ChordMatcher m;
    m.setBindings(map);
    QRandomGenerator rng(20261117);

    struct Win final : PhysicalKeys
    {
        std::array<bool, 256> real {};    // teclado de verdade
        std::array<bool, 256> windows {}; // o que o Windows acha (teclas comuns)
        bool down(quint32 vk) const noexcept override
        {
            return v2::keys::modifierOfVk(vk) ? real[vk] : windows[vk];
        }
    };

    struct Zero final : PhysicalKeys
    {
        bool down(quint32) const noexcept override { return false; } // UIPI: tudo "solto"
    } zero;

    constexpr int kSequences = 100000;
    for (int seq = 0; seq < kSequences; ++seq) {
        const int mode = seq % 3;
        const bool strict = mode == 0; // sem perdas, estado físico sempre e certo
        const bool lossyMode = mode == 1; // hook perde eventos; estado físico certo
        m.reset();
        Win w;
        const auto step = [&](quint32 vk, bool d, bool lost, bool withPhys) -> bool {
            const bool isMod = v2::keys::modifierOfVk(vk) != 0;
            w.real[vk] = d;
            if (lost) {
                if (!isMod)
                    w.windows[vk] = d; // o Windows processou sem o hook ver
                return true;
            }
            const PhysicalKeys *p = nullptr;
            if (withPhys)
                p = (mode == 2 && rng.bounded(2) == 0) ? static_cast<const PhysicalKeys *>(&zero) : &w;
            const FastOutput o = m.feedFast(KeyEvent {vk, d, p});
            // Modificador nunca engolido, fora o Win↑ do launcher trocado (o hook injeta o
            // Win↑ no lugar: o Windows o vê solto do mesmo jeito).
            if (isMod)
                return !o.swallow || (o.replaceWinUp && !d);
            if (d) {
                if (!o.swallow)
                    w.windows[vk] = true;
                return true;
            }
            if (o.swallow) {
                if (w.windows[vk])
                    return false; // ↑ engolido com o Windows vendo a tecla apertada: presa
            } else {
                if (strict && !w.windows[vk])
                    return false; // ↑ órfão sem perda nenhuma
                w.windows[vk] = false;
            }
            return true;
        };
        const int events = 4 + rng.bounded(12);
        for (int i = 0; i < events; ++i) {
            const bool pickMod = rng.bounded(2) == 0;
            const quint32 vk = pickMod ? mods[rng.bounded(int(std::size(mods)))]
                                       : keys[rng.bounded(int(std::size(keys)))];
            // Apertada: solta ou repete; solta: aperta.
            const bool d = w.real[vk] ? rng.bounded(3) == 0 : true;
            const bool lost = lossyMode && rng.bounded(12) == 0;
            const bool withPhys = mode != 2 || rng.bounded(3) != 0;
            QVERIFY2(step(vk, d, lost, withPhys),
                     qPrintable(QStringLiteral("seq %1 evento %2 vk 0x%3 %4").arg(seq).arg(i).arg(vk, 0, 16).arg(d)));
        }
        // Solta tudo (hook vendo, estado físico): nenhuma tecla fica apertada para o Windows.
        for (quint32 vk = 0; vk < 256; ++vk)
            if (w.real[vk])
                QVERIFY2(step(vk, false, false, true), qPrintable(QStringLiteral("seq %1 soltando 0x%2").arg(seq).arg(vk, 0, 16)));
        for (quint32 vk : keys)
            QVERIFY2(!w.windows[vk], qPrintable(QStringLiteral("seq %1: 0x%2 presa").arg(seq).arg(vk, 0, 16)));
    }
}

// Hook real, opcional (TST_SHORTCUTS_HOOK=1): só Ctrl+Alt+Shift+F11 no mapa, eventos
// injetados aceitos, e o hook sai no fim (também se o teste falhar).
void TestShortcuts::realHookSmoke()
{
    if (qEnvironmentVariableIntValue("TST_SHORTCUTS_HOOK") != 1)
        QSKIP("hook real só com TST_SHORTCUTS_HOOK=1");
    ShortcutRegistry *reg = ShortcutRegistry::instance();
    const QString id = QStringLiteral("tamashitest:smoke");
    reg->setBindings(one(id, "Ctrl+Alt+Shift+F11"));
    GlobalShortcut s;
    s.setAppid(QStringLiteral("tamashitest"));
    s.setName(QStringLiteral("smoke"));
    s.componentComplete();
    QSignalSpy pressed(&s, &GlobalShortcut::pressed);
    QSignalSpy released(&s, &GlobalShortcut::released);

    qputenv("TAMASHI2_ACCEPT_INJECTED_KEYS", "1");
    KeyboardHook::setShortcutsFlag(true); // I7: a variável só vale com --shortcuts ou sistema falso
    KeyboardHook hook(reg);
    KeyboardHook::setShortcutsFlag(false);
    qunsetenv("TAMASHI2_ACCEPT_INJECTED_KEYS");
    QVERIFY(hook.install());
    struct Guard { KeyboardHook &h; ~Guard() { h.uninstall(); } } guard{hook};

    // Tudo num SendInput só: os soltar vão junto com os apertar.
    const WORD seq[] = {VK_LCONTROL, VK_LMENU, VK_LSHIFT, VK_F11};
    INPUT in[8] {};
    for (int i = 0; i < 4; ++i) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = seq[i];
        in[7 - i].type = INPUT_KEYBOARD;
        in[7 - i].ki.wVk = seq[i];
        in[7 - i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    QCOMPARE(SendInput(8, in, sizeof(INPUT)), 8u);
    QTRY_COMPARE_WITH_TIMEOUT(pressed.size(), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(released.size(), 1, 3000);

    // Caminho de timeout do uninstall (forçado): hooks tirados pela principal, core vazado
    // de propósito (a thread desanexada ainda poderia estar num callback), sem crash.
    {
        KeyboardHook second(reg);
        QVERIFY(!second.install()); // já há um hook neste processo
    }
    hook.uninstall();
    QVERIFY(!hook.coreLeaked());
    QVERIFY(hook.install());
    KeyboardHook::forceUninstallTimeoutForTest(true);
    hook.uninstall();
    QVERIFY(!hook.installed());
    QVERIFY(hook.coreLeaked());
    QVERIFY(!hook.install()); // não reinstala sobre um core vazado
    // Outro objeto pode instalar de novo (o global foi liberado) e sai limpo.
    {
        KeyboardHook third(reg);
        QVERIFY(third.install());
        third.uninstall();
        QVERIFY(!third.coreLeaked());
    }
    reg->setBindings({});
}

QTEST_MAIN(TestShortcuts)
#include "tst_shortcuts.moc"
