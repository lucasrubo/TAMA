pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Services.SystemTray
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.services
import qs.modules.bar.components

// Tamashi v2: bandeja agrupada (opção "Compacto"). A barra mostra um ícone só; passar o
// mouse nele abre este popout com todos os itens (clique = abrir, direito = menu).
// Ver caelestia/PATCHES.md.
ColumnLayout {
    id: root

    readonly property var trayItems: SystemTray.items.values.filter(i => i.status !== Status.Passive && !GlobalConfig.bar.tray.hiddenIcons.includes(i.id))

    spacing: Tokens.spacing.small

    StyledText {
        Layout.alignment: Qt.AlignHCenter
        text: root.trayItems.length ? Tr.tr("Tray") : Tr.tr("No tray icons")
        color: Colours.palette.m3onSurfaceVariant
        font: Tokens.font.label.medium
    }

    GridLayout {
        Layout.alignment: Qt.AlignHCenter

        columns: Math.max(1, Math.min(root.trayItems.length, 4))
        rowSpacing: Tokens.spacing.small
        columnSpacing: Tokens.spacing.small

        Repeater {
            model: ScriptModel {
                values: root.trayItems
            }

            StyledRect {
                id: cell

                required property SystemTrayItem modelData

                implicitWidth: 32
                implicitHeight: 32
                radius: Tokens.rounding.full
                color: item.containsMouse ? Colours.palette.m3surfaceContainerHighest : "transparent"

                TrayItem {
                    id: item

                    anchors.centerIn: parent
                    implicitWidth: 18
                    implicitHeight: 18
                    hoverEnabled: true
                    modelData: cell.modelData
                }
            }
        }
    }
}
