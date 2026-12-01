#pragma once

// Atalhos globais do Caelestia no Windows: parser de combinações ("Win+K", "Ctrl+Alt+T",
// "Super") e o ChordMatcher, que copia o comportamento dos binds `global` do Hyprland.
// Puro: sem Win32 nem QObject, testável com eventos sintéticos (tst_shortcuts).
//
// Regras do matcher (ver KEYS.md):
//   - atalho com tecla normal: `pressed` quando a combinação completa é apertada (os
//     modificadores segurados batem exatamente), `released` quando a combinação se desfaz
//     (a tecla principal OU um modificador dela é solto, o que vier primeiro: uma vez só);
//   - atalho só de modificador ("Win" = SUPER + SUPER_L do Caelestia): `pressed` ao apertar,
//     `released` ao soltar; se qualquer outra tecla é apertada no meio, dispara na hora
//     `<nome>Interrupt` (pressed+released) e o `released` do atalho — o Caelestia usa
//     `launcherInterrupt` para não abrir o launcher — e a outra tecla segue para o Windows;
//   - modificador NUNCA é engolido, nem ao apertar nem ao soltar (um Win↑ engolido que não
//     voltasse deixaria o Win preso no Windows inteiro); a tecla principal de um atalho é
//     engolida nas duas pontas. Para o Windows não ver um Win/Alt "tocado sozinho" (Iniciar,
//     menu do app), a saída pede injectMask: o hook injeta E8↓ E8↑ (tecla sem uso) logo
//     depois da tecla principal engolida e do Win↓ do atalho só-Win. Se a injeção falhar, no
//     pior caso o Iniciar abre; nada fica preso;
//   - teclas soltas que o hook não viu (hook caiu, UAC, janela elevada): com
//     KeyEvent::physical o matcher ressincroniza o estado real (GetAsyncKeyState no hook) dos
//     modificadores antes de casar uma tecla e das teclas comuns ao apertar um modificador;
//     um Win↓ novo também esquece as teclas comuns "seguradas";
//   - Ctrl+Alt+Del, Win+L e Ctrl+Alt+Shift+E (atalho de emergência do watchdog)
//     (windowsReserved) nunca entram no mapa nem são engolidos; os dois primeiros zeram o
//     estado (a tela segura come os soltar), a emergência só passa.

#include <QList>
#include <QMap>
#include <QMultiMap>
#include <QPair>
#include <QString>
#include <QStringList>

#include <array>
#include <optional>
#include <vector>

namespace v2::keys {

enum Modifier : quint32 { ModWin = 0x1, ModCtrl = 0x2, ModAlt = 0x4, ModShift = 0x8 };

struct Chord { quint32 modifiers; quint32 vk; bool modifierOnly; };   // modifiers: bitmask Win/Ctrl/Alt/Shift
bool operator==(const Chord &a, const Chord &b);

// "Super+K"/"Win+K", "Ctrl+Alt+T", "Super" (só modificador). Modificadores: Super/Win,
// Ctrl/Control, Alt, Shift. Teclas: A-Z, 0-9, F1-F24, Space, Tab, Enter, Escape, Backspace,
// Delete, Insert, Home, End, PageUp, PageDown, Left/Right/Up/Down, Print, Minus, Equal,
// Comma, Period, Backslash. Sem diferenciar maiúsculas. Qualquer outra coisa: nullopt.
std::optional<Chord> parseChord(const QString &text);
QString chordToString(const Chord &c);

// Bit de modificador da tecla (VK_LWIN/RWIN, [LR]CONTROL, [LR]MENU, [LR]SHIFT); 0 se não for.
quint32 modifierOfVk(quint32 vk) noexcept;

// Estado físico das teclas (no hook: GetAsyncKeyState(vk) & 0x8000). noexcept e barato.
struct PhysicalKeys
{
    virtual bool down(quint32 vk) const noexcept = 0;

protected:
    ~PhysicalKeys() = default;
};

struct KeyEvent { quint32 vk; bool down; const PhysicalKeys *physical = nullptr; };
struct Output { bool swallow; QList<QPair<QString,bool>> fired; };     // (nome do atalho, pressed?)

// Saída do caminho rápido (callback do hook): sem alocação. `binding` indexa names().
struct FastOutput
{
    struct Fire { quint16 name; bool pressed; };
    bool swallow = false;
    bool injectMask = false; // injetar E8↓ E8↑ depois deste evento (ver acima)
    // Win↑ que fecha o atalho só-Win (launcher): o hook engole o Win↑ real e injeta
    // E8↓ E8↑ Win↑ (como o v1). Com o Explorer vivo, o E8 depois do Win↓ não bastava: o
    // Iniciar abria junto (modo Explorer, 2026-11-25).
    bool replaceWinUp = false;
    quint8 count = 0;
    Fire fired[8] {};
};

class ChordMatcher {
public:
    void setBindings(const QMap<QString, Chord> &byShortcut);          // chave: "caelestia:launcher"
    // Vários chords por atalho (o Caelestia liga mediaToggle a mais de uma tecla).
    void setBindings(const QMultiMap<QString, Chord> &byShortcut);
    Output feed(const KeyEvent &e);
    static bool windowsReserved(const Chord &c); // Ctrl+Alt+Del, Win+L, Ctrl+Alt+Shift+E (emergência): nunca engolir
    static bool emergencyHotkey(const Chord &c); // Ctrl+Alt+Shift+E (com ou sem Win): passa sem zerar o estado

    // Mesmo que feed(), sem alocar nem tocar em QString (o callback do hook usa este).
    FastOutput feedFast(const KeyEvent &e) noexcept;
    // Esquece teclas seguradas e atalhos ativos (sem disparar nada).
    void reset() noexcept;
    // Clique/roda do mouse (hook do mouse) ou outra interrupção externa: o atalho só de
    // modificador ativo dispara "<nome>Interrupt" e released, como se outra tecla viesse.
    FastOutput interruptFast() noexcept;
    // Nomes usados por FastOutput::Fire::name (atalhos e os "<nome>Interrupt").
    const QStringList &names() const { return m_names; }
    int bindingCount() const { return int(m_bindings.size()); }

private:
    struct Binding { Chord chord; quint16 name; qint16 interrupt; };

    quint32 heldModifiers() const noexcept;
    void syncModifiers(const PhysicalKeys &p, quint32 exceptVk) noexcept;
    bool nonModifierHeld() const noexcept;
    void fire(FastOutput &o, quint16 name, bool pressed) const noexcept;
    void releaseActive(FastOutput &o) noexcept;
    void interruptModifierOnly(FastOutput &o) noexcept;
    // Soltar perdido de uma tecla comum que PASSOU: deixa de contar como segurada. Teclas
    // engolidas nunca são esquecidas (ver m_swallowedDown).
    void forgetKey(quint32 vk) noexcept;

    std::vector<Binding> m_bindings;
    QStringList m_names;
    // Estado por tecla comum. Regra (tst_shortcuts::upSwallowedOnlyForSwallowedDown): o ↑ é
    // engolido se e só se o ↓ dessa tecla foi engolido e nenhum ↓ dela passou para o Windows
    // desde então (e o estado físico, quando há, não diz que o Windows a vê apertada).
    //   m_swallowedDown: o último ↓ foi engolido. Só um ↑ o limpa (ou reset()); a
    //     ressincronização nunca esquece uma tecla engolida (para o Windows ela sempre parece
    //     solta), então ↓ e ↑ dela são engolidos juntos ou passam juntos.
    //   m_passedDown: um ↓ passou e o ↑ ainda não ("o Windows acha que está apertada"). Só um
    //     ↑ que passa o limpa — nem a ressincronização nem reset(): GetAsyncKeyState pode vir
    //     zerado (UIPI) e mentir "solta". Enquanto vale, a tecla não começa atalho e o ↑ dela
    //     nunca é engolido; um ↑ perdido custa no máximo um atalho, e a próxima vez que a
    //     tecla passar nas duas pontas limpa.
    std::array<bool, 256> m_held {};
    std::array<bool, 256> m_swallowedDown {};
    std::array<bool, 256> m_passedDown {};
    int m_active = -1;        // atalho com tecla normal ativo
    quint32 m_activeVk = 0;
    int m_activeModOnly = -1; // atalho só de modificador ativo
};

} // namespace v2::keys
