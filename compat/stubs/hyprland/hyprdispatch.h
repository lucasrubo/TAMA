#pragma once

// Interpretação pura das strings de `Hyprland.dispatch` que o Caelestia manda.
#include <QString>
#include <QtGlobal>

struct HyprDispatch
{
    enum Kind {
        Unknown,
        Workspace,         // workspace N
        WorkspaceRelative, // workspace r+K / r-K (number = ±K)
        MoveToWorkspace,   // movetoworkspace N[,address:0x<hex>]
        FocusWindow,       // focuswindow address:0x<hex>
        KillWindow,        // killwindow address:0x<hex>
        MinimizeWindow,    // minimizewindow address:0x<hex>
        Pin,               // pin [address:0x<hex>]
        ToggleFloating,    // togglefloating [address:0x<hex>]
        ToggleSpecial,     // togglespecialworkspace <nome>
        Dpms,              // dpms on|off
        FocusAlone,        // focusalone address:0x<hex> (extensão: foca e minimiza as outras encaixadas)
        MoveWindow,        // movewindow l|r|u|d (a ativa; number = 0 esq, 1 dir, 2 cima, 3 baixo)
    } kind = Unknown;
    int number = 0;
    quintptr window = 0; // address:0x<hex>; 0 = janela ativa
    QString arg;         // o argumento como veio (sem espaços nas pontas)
};

HyprDispatch parseDispatch(const QString &request);
