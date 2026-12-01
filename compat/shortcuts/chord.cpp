#include "chord.h"

#include <QDebug>

#include <windows.h>

namespace v2::keys {

bool operator==(const Chord &a, const Chord &b)
{
    return a.modifiers == b.modifiers && a.vk == b.vk && a.modifierOnly == b.modifierOnly;
}

namespace {

struct Named { const char *name; quint32 vk; };
constexpr Named kNamedKeys[] = {
    {"space", VK_SPACE}, {"tab", VK_TAB}, {"enter", VK_RETURN}, {"return", VK_RETURN},
    {"escape", VK_ESCAPE}, {"esc", VK_ESCAPE}, {"backspace", VK_BACK}, {"delete", VK_DELETE},
    {"del", VK_DELETE}, {"insert", VK_INSERT}, {"home", VK_HOME}, {"end", VK_END},
    {"pageup", VK_PRIOR}, {"page_up", VK_PRIOR}, {"pagedown", VK_NEXT}, {"page_down", VK_NEXT},
    {"left", VK_LEFT}, {"right", VK_RIGHT}, {"up", VK_UP}, {"down", VK_DOWN},
    {"print", VK_SNAPSHOT}, {"minus", VK_OEM_MINUS}, {"equal", VK_OEM_PLUS}, {"comma", VK_OEM_COMMA},
    {"period", VK_OEM_PERIOD}, {"backslash", VK_OEM_5},
};

quint32 modifierByName(const QString &n)
{
    if (n == u"super" || n == u"win")
        return ModWin;
    if (n == u"ctrl" || n == u"control")
        return ModCtrl;
    if (n == u"alt")
        return ModAlt;
    if (n == u"shift")
        return ModShift;
    return 0;
}

quint32 keyByName(const QString &n)
{
    if (n.size() == 1) {
        const char16_t c = n.at(0).toUpper().unicode();
        if ((c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9'))
            return c;
        return 0;
    }
    if (n.size() <= 3 && n.startsWith(u'f')) {
        bool ok = false;
        const int f = n.mid(1).toInt(&ok);
        if (ok && f >= 1 && f <= 24 && !n.mid(1).startsWith(u'0'))
            return VK_F1 + quint32(f - 1);
        return 0;
    }
    for (const Named &k : kNamedKeys)
        if (n == QLatin1String(k.name))
            return k.vk;
    return 0;
}

} // namespace

std::optional<Chord> parseChord(const QString &text)
{
    const QStringList parts = text.split(u'+');
    Chord c {0, 0, false};
    for (const QString &raw : parts) {
        const QString p = raw.trimmed().toLower();
        if (p.isEmpty())
            return std::nullopt;
        if (const quint32 m = modifierByName(p)) {
            c.modifiers |= m;
            continue;
        }
        if (c.vk != 0)
            return std::nullopt; // uma tecla só
        c.vk = keyByName(p);
        if (c.vk == 0)
            return std::nullopt;
    }
    if (c.modifiers == 0 && c.vk == 0)
        return std::nullopt;
    c.modifierOnly = c.vk == 0;
    return c;
}

QString chordToString(const Chord &c)
{
    QStringList parts;
    if (c.modifiers & ModCtrl) parts << QStringLiteral("Ctrl");
    if (c.modifiers & ModAlt) parts << QStringLiteral("Alt");
    if (c.modifiers & ModShift) parts << QStringLiteral("Shift");
    if (c.modifiers & ModWin) parts << QStringLiteral("Win");
    if (!c.modifierOnly) {
        QString key;
        if ((c.vk >= 'A' && c.vk <= 'Z') || (c.vk >= '0' && c.vk <= '9'))
            key = QChar(char16_t(c.vk));
        else if (c.vk >= VK_F1 && c.vk <= VK_F24)
            key = QStringLiteral("F%1").arg(c.vk - VK_F1 + 1);
        else
            for (const Named &k : kNamedKeys)
                if (k.vk == c.vk) {
                    key = QString::fromLatin1(k.name);
                    key[0] = key[0].toUpper();
                    break;
                }
        parts << (key.isEmpty() ? QStringLiteral("0x%1").arg(c.vk, 2, 16, QLatin1Char('0')) : key);
    }
    return parts.join(u'+');
}

quint32 modifierOfVk(quint32 vk) noexcept
{
    switch (vk) {
    case VK_LWIN: case VK_RWIN: return ModWin;
    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL: return ModCtrl;
    case VK_MENU: case VK_LMENU: case VK_RMENU: return ModAlt;
    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT: return ModShift;
    default: return 0;
    }
}

bool ChordMatcher::windowsReserved(const Chord &c)
{
    if (c.modifierOnly)
        return false;
    // Win+L bloqueia (com ou sem outros modificadores); Ctrl+Alt+Del é a SAS.
    if ((c.modifiers & ModWin) && c.vk == 'L')
        return true;
    if ((c.modifiers & (ModCtrl | ModAlt)) == (ModCtrl | ModAlt) && c.vk == VK_DELETE)
        return true;
    // Ctrl+Alt+Shift+E: o atalho de emergência do watchdog (RegisterHotKey). O hook vê a
    // tecla antes do RegisterHotKey; engolida, a emergência não dispararia.
    return emergencyHotkey(c);
}

bool ChordMatcher::emergencyHotkey(const Chord &c)
{
    return !c.modifierOnly && (c.modifiers & (ModCtrl | ModAlt | ModShift)) == (ModCtrl | ModAlt | ModShift)
        && c.vk == 'E';
}

void ChordMatcher::setBindings(const QMap<QString, Chord> &byShortcut)
{
    QMultiMap<QString, Chord> multi;
    for (auto it = byShortcut.cbegin(); it != byShortcut.cend(); ++it)
        multi.insert(it.key(), it.value());
    setBindings(multi);
}

void ChordMatcher::setBindings(const QMultiMap<QString, Chord> &byShortcut)
{
    m_bindings.clear();
    m_names.clear();
    reset();
    const auto nameIndex = [this](const QString &n) {
        qsizetype i = m_names.indexOf(n);
        if (i < 0) {
            m_names << n;
            i = m_names.size() - 1;
        }
        return quint16(i);
    };
    for (auto it = byShortcut.cbegin(); it != byShortcut.cend(); ++it) {
        const Chord &c = it.value();
        if (windowsReserved(c)) {
            qWarning().noquote() << "atalhos:" << it.key() << "=" << chordToString(c)
                                 << "é reservado (Windows ou emergência do watchdog); ignorado";
            continue;
        }
        if (c.modifiers == 0 && (c.modifierOnly || c.vk == 0)) {
            qWarning().noquote() << "atalhos:" << it.key() << "sem tecla; ignorado";
            continue;
        }
        if (c.vk > 0xFF) {
            qWarning().noquote() << "atalhos:" << it.key() << "tecla fora do intervalo; ignorado";
            continue;
        }
        Binding b {c, nameIndex(it.key()), -1};
        if (c.modifierOnly)
            b.interrupt = qint16(nameIndex(it.key() + QStringLiteral("Interrupt")));
        m_bindings.push_back(b);
    }
}

void ChordMatcher::reset() noexcept
{
    m_held.fill(false);
    m_swallowedDown.fill(false); // um ↑ depois disto passa (no pior caso, ↑ órfão: inofensivo)
    // m_passedDown fica: o Windows continua vendo essas teclas apertadas.
    m_active = -1;
    m_activeVk = 0;
    m_activeModOnly = -1;
}

namespace {
constexpr quint32 kModifierVks[] = {VK_LWIN, VK_RWIN, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU,
                                    VK_LSHIFT, VK_RSHIFT};
constexpr quint32 kGenericModifierVks[] = {VK_CONTROL, VK_MENU, VK_SHIFT};
} // namespace

quint32 ChordMatcher::heldModifiers() const noexcept
{
    quint32 mods = 0;
    for (quint32 vk : kModifierVks)
        if (m_held[vk])
            mods |= modifierOfVk(vk);
    for (quint32 vk : kGenericModifierVks)
        if (m_held[vk])
            mods |= modifierOfVk(vk);
    return mods;
}

void ChordMatcher::syncModifiers(const PhysicalKeys &p, quint32 exceptVk) noexcept
{
    for (quint32 vk : kModifierVks)
        if (vk != exceptVk)
            m_held[vk] = p.down(vk);
    for (quint32 vk : kGenericModifierVks)
        if (vk != exceptVk)
            m_held[vk] = false; // o hook LL só entrega os L/R
}

bool ChordMatcher::nonModifierHeld() const noexcept
{
    // Tecla engolida segurada não conta: nunca é esquecida, e um ↑ dela perdido não pode
    // travar o launcher.
    for (quint32 vk = 0; vk < 256; ++vk)
        if (m_held[vk] && !modifierOfVk(vk) && !m_swallowedDown[vk])
            return true;
    return false;
}

void ChordMatcher::fire(FastOutput &o, quint16 name, bool pressed) const noexcept
{
    if (o.count < std::size(o.fired))
        o.fired[o.count++] = {name, pressed};
}

void ChordMatcher::releaseActive(FastOutput &o) noexcept
{
    if (m_active < 0)
        return;
    fire(o, m_bindings[size_t(m_active)].name, false);
    m_active = -1; // m_swallowedDown da tecla fica: o ↑ dela ainda é engolido
}

void ChordMatcher::interruptModifierOnly(FastOutput &o) noexcept
{
    if (m_activeModOnly < 0)
        return;
    const Binding &b = m_bindings[size_t(m_activeModOnly)];
    if (b.interrupt >= 0) {
        fire(o, quint16(b.interrupt), true);
        fire(o, quint16(b.interrupt), false);
    }
    fire(o, b.name, false);
    m_activeModOnly = -1;
}

void ChordMatcher::forgetKey(quint32 vk) noexcept
{
    if (m_swallowedDown[vk])
        return; // engolida: ↓ e ↑ ficam juntos
    m_held[vk] = false;
}

FastOutput ChordMatcher::interruptFast() noexcept
{
    FastOutput o;
    interruptModifierOnly(o);
    return o;
}

FastOutput ChordMatcher::feedFast(const KeyEvent &e) noexcept
{
    FastOutput o;
    if (e.vk == 0 || e.vk > 0xFF)
        return o;
    const quint32 vk = e.vk;
    const quint32 mod = modifierOfVk(vk);

    if (e.down) {
        const bool repeat = m_held[vk];
        m_held[vk] = true;
        if (repeat) {
            // Repetição da tecla segurada: nada novo dispara; engolida se o ↓ foi (nunca
            // um modificador: esses nunca entram em m_swallowedDown).
            o.swallow = m_swallowedDown[vk] && !m_passedDown[vk] && !(e.physical && e.physical->down(vk));
            if (!o.swallow && !mod) {
                m_swallowedDown[vk] = false;
                m_passedDown[vk] = true;
            }
            return o;
        }
        // Qualquer outra tecla com o só-modificador ativo: interrompe (launcherInterrupt).
        interruptModifierOnly(o);

        if (mod) {
            // Tecla comum "segurada" que fisicamente está solta: soltar perdido (some). Sem
            // estado físico (só testes), um Win↓ novo esquece todas.
            if (e.physical) {
                syncModifiers(*e.physical, vk);
                for (quint32 k = 0; k < 256; ++k)
                    if (m_held[k] && !modifierOfVk(k) && !e.physical->down(k))
                        forgetKey(k);
            } else if (mod == ModWin) {
                for (quint32 k = 0; k < 256; ++k)
                    if (m_held[k] && !modifierOfVk(k))
                        forgetKey(k);
            }
            // Modificador apertado: nunca engolido. Pode começar um atalho só de modificador.
            const quint32 mods = heldModifiers();
            if (!nonModifierHeld()) {
                for (size_t i = 0; i < m_bindings.size(); ++i) {
                    const Binding &b = m_bindings[i];
                    if (b.chord.modifierOnly && b.chord.modifiers == mods && (b.chord.modifiers & mod)) {
                        fire(o, b.name, true);
                        m_activeModOnly = int(i);
                        o.injectMask = (b.chord.modifiers & (ModWin | ModAlt)) != 0;
                        break;
                    }
                }
            }
            return o;
        }

        if (e.physical)
            syncModifiers(*e.physical, 0);
        const quint32 mods = heldModifiers();

        // Ctrl+Alt+Shift+E (emergência do watchdog): sempre passa, sem mexer no resto do
        // estado (não há tela segura comendo os soltar). Nenhum binding o tem (setBindings).
        if (emergencyHotkey(Chord {mods, vk, false})) {
            m_swallowedDown[vk] = false;
            m_passedDown[vk] = true;
            return o;
        }

        // Ctrl+Alt+Del / Win+L: passa e zera (a tela segura come os soltar).
        if (windowsReserved(Chord {mods, vk, false})) {
            releaseActive(o);
            const FastOutput out = o;
            reset();
            return out;
        }

        // O Windows já acha a tecla apertada (um ↓ dela passou, ou o estado físico diz):
        // não começa atalho, passa.
        if (m_passedDown[vk] || (e.physical && e.physical->down(vk))) {
            m_swallowedDown[vk] = false;
            m_passedDown[vk] = true;
            return o;
        }
        for (size_t i = 0; i < m_bindings.size(); ++i) {
            const Binding &b = m_bindings[i];
            if (!b.chord.modifierOnly && b.chord.vk == vk && b.chord.modifiers == mods) {
                releaseActive(o); // outro atalho com tecla ainda segurada
                fire(o, b.name, true);
                m_active = int(i);
                m_activeVk = vk;
                m_swallowedDown[vk] = true;
                o.swallow = true;
                o.injectMask = (mods & (ModWin | ModAlt)) != 0;
                return o;
            }
        }
        // Passa: o Windows vê o ↓.
        m_swallowedDown[vk] = false;
        m_passedDown[vk] = true;
        return o;
    }

    // Soltar.
    m_held[vk] = false;
    if (mod) {
        // Modificador solto: nunca engolido, fora o Win↑ do launcher (replaceWinUp).
        const quint32 mods = heldModifiers();
        if (m_activeModOnly >= 0) {
            const Binding &b = m_bindings[size_t(m_activeModOnly)];
            if ((b.chord.modifiers & mods) != b.chord.modifiers) {
                fire(o, b.name, false);
                m_activeModOnly = -1;
                // Único caso em que um modificador solto não passa: o Win↑ do launcher é
                // trocado por E8↓ E8↑ Win↑ injetados (o Windows vê o Win solto do mesmo jeito).
                if (mod == ModWin && (b.chord.modifiers & ModWin)) {
                    o.swallow = true;
                    o.replaceWinUp = true;
                }
            }
        }
        if (m_active >= 0) {
            const Binding &b = m_bindings[size_t(m_active)];
            if ((b.chord.modifiers & mods) != b.chord.modifiers)
                releaseActive(o); // modificador solto antes da tecla
        }
        return o;
    }

    if (m_active >= 0 && vk == m_activeVk)
        releaseActive(o);
    // Engolido só se o ↓ foi engolido, nenhum ↓ dela passou desde então e o Windows não a
    // vê apertada (veto do estado físico: cobre ↓ que o hook perdeu).
    o.swallow = m_swallowedDown[vk] && !m_passedDown[vk] && !(e.physical && e.physical->down(vk));
    m_swallowedDown[vk] = false;
    if (!o.swallow)
        m_passedDown[vk] = false; // o ↑ passou: o Windows vê a tecla solta
    return o;
}

Output ChordMatcher::feed(const KeyEvent &e)
{
    const FastOutput f = feedFast(e);
    Output o {f.swallow, {}};
    for (quint8 i = 0; i < f.count; ++i)
        o.fired.append({m_names.at(f.fired[i].name), f.fired[i].pressed});
    return o;
}

} // namespace v2::keys
