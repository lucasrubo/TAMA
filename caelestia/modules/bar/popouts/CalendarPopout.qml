import QtQuick
import Quickshell
import Caelestia.Config
import qs.services
import qs.modules.dashboard.dash

// Tamashi v2: o calendário do dashboard num popout da barra (hover no relógio,
// bar.clock.calendarOnHover). Usa o ScreenState da tela, então o mês aberto é o mesmo do
// dashboard. Só pede o teclado com o balão de evento aberto (popouts.wantsKeyboard): abrir no
// hover não rouba o foco do app em uso. Ver caelestia/PATCHES.md.
Item {
    id: root

    required property PopoutState popouts
    readonly property bool shown: popouts.hasCurrent && popouts.currentName === "calendar"

    implicitWidth: Tokens.sizes.dashboard.userWidth
    implicitHeight: calendar.implicitHeight

    // Sempre abre no mês atual
    Component.onCompleted: {
        const state = ShellState.forScreen(QsWindow.window?.screen);
        if (state)
            state.dashboardDate = new Date();
    }
    Component.onDestruction: popouts.wantsKeyboard = false

    // Saiu da tela (mouse foi embora, outro popout): o balão fecha e o teclado é devolvido.
    onShownChanged: {
        if (!shown)
            calendar.bubbleOpen = false;
    }

    Calendar {
        id: calendar

        screenState: ShellState.forScreen(QsWindow.window?.screen)
        showEvents: true
        onBubbleOpenChanged: root.popouts.wantsKeyboard = bubbleOpen && root.shown
    }
}
