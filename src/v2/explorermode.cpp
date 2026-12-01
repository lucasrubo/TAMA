#include "v2/explorermode.h"

#include "v2/system.h"

#include <QCoreApplication>
#include <QDebug>
#include <QTimer>

#include <vector>

#include <windows.h>

namespace v2::explorermode {

namespace {

bool g_active = false;
HWINEVENTHOOK g_hook = nullptr;
QTimer *g_poll = nullptr;

// Barras do Explorer: Shell_TrayWnd / Shell_SecondaryTrayWnd de OUTRO processo (a bandeja
// do v2 também tem uma Shell_TrayWnd, que não é escondida aqui).
std::vector<HWND> explorerTaskbars()
{
    std::vector<HWND> out;
    const DWORD self = GetCurrentProcessId();
    for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        HWND h = nullptr;
        while ((h = FindWindowExW(nullptr, h, cls, nullptr))) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid != self)
                out.push_back(h);
        }
    }
    return out;
}

bool isExplorerTaskbar(HWND hwnd)
{
    for (HWND h : explorerTaskbars())
        if (h == hwnd)
            return true;
    return false;
}

void hideAll()
{
    for (HWND h : explorerTaskbars())
        if (IsWindowVisible(h))
            ShowWindowAsync(h, SW_HIDE);
}

void CALLBACK onShow(HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD)
{
    if (!g_active || idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd)
        return;
    // O Explorer mostrou a barra (Win, mouse na borda, reinício): esconde de novo, fora do callback.
    if (isExplorerTaskbar(hwnd))
        QMetaObject::invokeMethod(QCoreApplication::instance(), [] { hideAll(); }, Qt::QueuedConnection);
}

} // namespace

void start()
{
    if (g_active || sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        return;
    g_active = true;
    hideAll();
    g_hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, onShow, 0, 0,
                             WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    // Reserva: Explorer reiniciado (barra nova) ou evento perdido.
    g_poll = new QTimer(QCoreApplication::instance());
    QObject::connect(g_poll, &QTimer::timeout, [] { hideAll(); });
    g_poll->start(2000);
    qInfo("modo Explorer: barra do Windows escondida (o Explorer segue rodando)");
}

void stop()
{
    if (!g_active)
        return;
    g_active = false;
    if (g_hook) {
        UnhookWinEvent(g_hook);
        g_hook = nullptr;
    }
    if (g_poll) {
        g_poll->stop();
        g_poll->deleteLater();
        g_poll = nullptr;
    }
    showExplorerTaskbars();
    qInfo("modo Explorer: barra do Windows de volta");
}

void showExplorerTaskbars()
{
    if (sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        return;
    for (HWND h : explorerTaskbars())
        ShowWindowAsync(h, SW_SHOWNA);
}

bool active()
{
    return g_active;
}

} // namespace v2::explorermode
