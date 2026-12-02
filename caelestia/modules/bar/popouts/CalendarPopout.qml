import QtQuick
import Quickshell
import Caelestia.Config
import qs.services
import qs.modules.dashboard.dash

// Tamashi v2: o calendário do dashboard num popout da barra (hover no relógio,
// bar.clock.calendarOnHover). Usa o ScreenState da tela, então o mês aberto é o mesmo do
// dashboard. Ver caelestia/PATCHES.md.
Item {
    id: root

    implicitWidth: Tokens.sizes.dashboard.userWidth
    implicitHeight: calendar.implicitHeight

    // Sempre abre no mês atual
    Component.onCompleted: {
        const state = ShellState.forScreen(QsWindow.window?.screen);
        if (state)
            state.dashboardDate = new Date();
    }

    Calendar {
        id: calendar

        screenState: ShellState.forScreen(QsWindow.window?.screen)
        showEvents: true
    }
}
