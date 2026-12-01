#include "tamashiworkspaces.h"

#include <algorithm>

int TamashiWorkspaces::clampId(int id)
{
    return std::clamp(id, 1, kMax);
}

QList<quintptr> TamashiWorkspaces::inWorkspace(int id) const
{
    QList<quintptr> out;
    for (quintptr h : m_order)
        if (m_ws.value(h) == id)
            out << h;
    return out;
}

void TamashiWorkspaces::sync(const QList<quintptr> &present, bool firstScan)
{
    const QSet<quintptr> now(present.begin(), present.end());
    // Fechadas (mesmo escondidas) saem do modelo.
    for (auto it = m_order.begin(); it != m_order.end();) {
        if (now.contains(*it)) {
            ++it;
            continue;
        }
        m_ws.remove(*it);
        it = m_order.erase(it);
    }
    for (auto it = m_lastFocus.begin(); it != m_lastFocus.end();) {
        if (m_ws.value(it.value()) == it.key())
            ++it;
        else
            it = m_lastFocus.erase(it);
    }
    for (quintptr h : present) {
        if (m_ws.contains(h))
            continue;
        m_ws.insert(h, firstScan ? 1 : m_cur);
        m_order << h;
    }
}

WsSwitch TamashiWorkspaces::switchTo(int id)
{
    WsSwitch r;
    id = clampId(id);
    if (id == m_cur)
        return r;
    r.hide = inWorkspace(m_cur);
    r.show = inWorkspace(id);
    const quintptr last = m_lastFocus.value(id, 0);
    r.focus = (last && r.show.contains(last)) ? last : (r.show.isEmpty() ? 0 : r.show.first());
    m_cur = id;
    return r;
}

WsSwitch TamashiWorkspaces::moveWindow(quintptr hwnd, int id)
{
    WsSwitch r;
    const auto it = m_ws.find(hwnd);
    if (it == m_ws.end())
        return r;
    id = clampId(id);
    const int old = it.value();
    if (old == id)
        return r;
    it.value() = id;
    if (m_lastFocus.value(old) == hwnd)
        m_lastFocus.remove(old);
    if (id != m_cur) {
        if (old == m_cur) // vinha da atual: esconde (de uma escondida pra outra, nada a fazer)
            r.hide << hwnd;
    } else {
        r.show << hwnd; // vinha de uma área escondida
    }
    return r;
}

void TamashiWorkspaces::noteFocus(quintptr hwnd)
{
    const auto it = m_ws.constFind(hwnd);
    if (it != m_ws.constEnd())
        m_lastFocus.insert(it.value(), hwnd);
}

int TamashiWorkspaces::workspaceOf(quintptr hwnd) const
{
    return m_ws.value(hwnd, 0);
}

QList<int> TamashiWorkspaces::existing() const
{
    QSet<int> ids{m_cur};
    for (auto it = m_ws.constBegin(); it != m_ws.constEnd(); ++it)
        ids.insert(it.value());
    QList<int> out(ids.begin(), ids.end());
    std::sort(out.begin(), out.end());
    return out;
}

QSet<quintptr> TamashiWorkspaces::hidden() const
{
    QSet<quintptr> out;
    for (auto it = m_ws.constBegin(); it != m_ws.constEnd(); ++it)
        if (it.value() != m_cur)
            out.insert(it.key());
    return out;
}
