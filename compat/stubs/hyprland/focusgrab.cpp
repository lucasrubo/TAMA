#include "focusgrab.h"

#include <QSet>
#include <QWindow>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace {

QSet<HyprlandFocusGrab *> &activeGrabs()
{
    static QSet<HyprlandFocusGrab *> grabs;
    return grabs;
}

HHOOK g_hook = nullptr;

LRESULT CALLBACK mouseProc(int code, WPARAM wParam, LPARAM lParam)
{
    if (code == HC_ACTION
        && (wParam == WM_LBUTTONDOWN || wParam == WM_RBUTTONDOWN || wParam == WM_MBUTTONDOWN)) {
        const auto *info = reinterpret_cast<const MSLLHOOKSTRUCT *>(lParam);
        // Cópia: o conjunto pode mudar antes de a fila rodar.
        const auto grabs = activeGrabs().values();
        for (HyprlandFocusGrab *grab : grabs) {
            if (grab->containsScreenPoint(info->pt.x, info->pt.y))
                continue;
            QPointer<HyprlandFocusGrab> guard(grab);
            QMetaObject::invokeMethod(
                grab, [guard] {
                    if (guard)
                        guard->handleOutsideClick();
                },
                Qt::QueuedConnection);
        }
    }
    return CallNextHookEx(g_hook, code, wParam, lParam);
}

void updateHook()
{
    const bool want = !activeGrabs().isEmpty();
    if (want && !g_hook)
        g_hook = SetWindowsHookExW(WH_MOUSE_LL, mouseProc, GetModuleHandleW(nullptr), 0);
    else if (!want && g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    }
}

} // namespace

HyprlandFocusGrab::HyprlandFocusGrab(QObject *parent)
    : QObject(parent)
{
}

HyprlandFocusGrab::~HyprlandFocusGrab()
{
    activeGrabs().remove(this);
    updateHook();
}

void HyprlandFocusGrab::setActive(bool active)
{
    if (m_active == active)
        return;
    m_active = active;
    if (active)
        activeGrabs().insert(this);
    else
        activeGrabs().remove(this);
    updateHook();
    emit activeChanged();
}

bool HyprlandFocusGrab::containsScreenPoint(int x, int y) const
{
    const POINT pt{x, y};
    for (const QPointer<QObject> &obj : m_windows) {
        auto *win = qobject_cast<QWindow *>(obj.data());
        if (!win || !win->isVisible() || !win->handle())
            continue;
        const HWND hwnd = reinterpret_cast<HWND>(win->winId());
        RECT rc{};
        if (!IsWindowVisible(hwnd) || !GetWindowRect(hwnd, &rc) || !PtInRect(&rc, pt))
            continue;
        // Fora da máscara de entrada o PanelWindow deixa o clique passar (WS_EX_TRANSPARENT).
        if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT)
            continue;
        return true;
    }
    return false;
}

void HyprlandFocusGrab::handleOutsideClick()
{
    if (m_active)
        emit cleared();
}

QQmlListProperty<QObject> HyprlandFocusGrab::windows()
{
    return QQmlListProperty<QObject>(this, nullptr, &appendWindow, &windowCount, &windowAt, &clearWindows);
}

void HyprlandFocusGrab::appendWindow(QQmlListProperty<QObject> *list, QObject *w)
{
    auto *self = static_cast<HyprlandFocusGrab *>(list->object);
    self->m_windows << QPointer<QObject>(w);
    emit self->windowsChanged();
}

qsizetype HyprlandFocusGrab::windowCount(QQmlListProperty<QObject> *list)
{
    return static_cast<HyprlandFocusGrab *>(list->object)->m_windows.size();
}

QObject *HyprlandFocusGrab::windowAt(QQmlListProperty<QObject> *list, qsizetype i)
{
    return static_cast<HyprlandFocusGrab *>(list->object)->m_windows.value(i).data();
}

void HyprlandFocusGrab::clearWindows(QQmlListProperty<QObject> *list)
{
    auto *self = static_cast<HyprlandFocusGrab *>(list->object);
    self->m_windows.clear();
    emit self->windowsChanged();
}
