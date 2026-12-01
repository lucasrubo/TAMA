pragma ComponentBehavior: Bound

import QtQuick
import Quickshell.Services.SystemTray
import Caelestia.Config
import QtQuick.Effects
import Quickshell.Widgets
import qs.services
import qs.utils

MouseArea {
    id: root

    required property SystemTrayItem modelData

    acceptedButtons: Qt.LeftButton | Qt.RightButton
    implicitWidth: Tokens.font.body.small.pointSize * 2
    implicitHeight: Tokens.font.body.small.pointSize * 2

    onClicked: event => {
        if (event.button === Qt.LeftButton) {
            modelData.activate();
            return;
        }
        // Tamashi v2: clique direito abre o menu do Tamashi (popout traymenuN da barra:
        // Abrir, Menu do app, Esconder ícone). Ver caelestia/PATCHES.md.
        const comps = ShellState.componentsForActive();
        const popouts = comps?.panels?.popouts;
        const shown = SystemTray.items.values.filter(i => i.status !== Status.Passive && !GlobalConfig.bar.tray.hiddenIcons.includes(i.id));
        const index = shown.indexOf(modelData);
        if (popouts && comps?.bar && index >= 0) {
            popouts.currentName = `traymenu${index}`;
            popouts.currentCenter = root.mapToItem(comps.bar, 0, root.implicitHeight / 2).y;
            popouts.hasCurrent = true;
        } else {
            modelData.secondaryActivate();
        }
    }

    // Tamashi v2: "Recolour" sem o ImageAnalyser do ColouredIcon (a cor dominante dos
    // ícones da bandeja do Windows não chegava e o efeito não aparecia): o ícone vira uma
    // silhueta na cor do tema. Ver caelestia/PATCHES.md.
    IconImage {
        id: icon

        anchors.fill: parent
        asynchronous: true
        source: Icons.getTrayIcon(root.modelData.id, root.modelData.icon)

        layer.enabled: GlobalConfig.bar.tray.recolour
        layer.effect: MultiEffect {
            brightness: 1
            colorization: 1
            colorizationColor: Colours.palette.m3secondary
        }
    }
}
