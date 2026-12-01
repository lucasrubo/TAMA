pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Quickshell
import Tamashi.Toggles
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.components.controls
import qs.services
import qs.modules.nexus.common

// Tamashi v2: a página de Bluetooth usa o WinToggles (rádio e aparelhos pareados do Windows)
// no lugar do Quickshell.Bluetooth, que no Windows é um stub sem adaptador. Parear abre o
// assistente do Windows. Ver caelestia/PATCHES.md.
PageBase {
    id: root

    // Rádio controlável (API de rádio); sem ela, só sabemos que há adaptador
    readonly property bool radioAvailable: WinToggles.available.bluetooth ?? false
    readonly property bool hasAdapter: radioAvailable || WinToggles.bluetoothAdapter
    readonly property bool btEnabled: radioAvailable ? (WinToggles.state.bluetooth ?? false) : WinToggles.bluetoothAdapter
    readonly property var devices: [...WinToggles.bluetoothDevices].sort((a, b) => (b.connected - a.connected) || a.name.localeCompare(b.name))

    function openUri(uri: string): void {
        Quickshell.execDetached(["xdg-open", uri]);
    }

    title: Tr.tr("Connected devices")

    onVisibleChanged: {
        if (visible)
            WinToggles.refresh();
    }

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        // Lê os aparelhos ao abrir e de tempos em tempos enquanto a página está visível
        Timer {
            running: root.visible && root.btEnabled
            repeat: true
            triggeredOnStart: true
            interval: 10000
            onTriggered: WinToggles.loadDevices(0)
        }

        ToggleRow {
            first: true
            text: Tr.tr("Bluetooth")
            subtext: root.hasAdapter ? "" : Tr.tr("No Bluetooth adapter found")
            font: Tokens.font.body.medium
            horizontalPadding: Tokens.padding.largeIncreased
            disabled: !root.radioAvailable
            checked: root.btEnabled
            onToggled: WinToggles.set("bluetooth", checked)
        }

        ItemList {
            id: savedList

            showList: root.btEnabled
            placeholderIcon: root.btEnabled ? "devices_other" : "bluetooth_disabled"
            placeholderText: {
                if (!root.btEnabled)
                    return Tr.tr("Bluetooth disabled");
                if (WinToggles.loadingDevices)
                    return Tr.tr("Searching for devices...");
                return Tr.tr("No saved devices");
            }

            model: root.devices

            delegate: Item {
                id: device

                required property var modelData

                anchors.left: savedList.list.contentItem.left
                anchors.right: savedList.list.contentItem.right
                implicitHeight: deviceLayout.implicitHeight + deviceLayout.anchors.margins * 2

                StateLayer {
                    disabled: !device.modelData.canConnect
                    radius: Tokens.rounding.extraSmall
                    onClicked: WinToggles.connectDevice(0, device.modelData.id, !device.modelData.connected)
                }

                RowLayout {
                    id: deviceLayout

                    anchors.fill: parent
                    anchors.margins: Tokens.padding.medium
                    anchors.leftMargin: Tokens.padding.largeIncreased
                    anchors.rightMargin: Tokens.padding.largeIncreased
                    spacing: Tokens.spacing.medium

                    StyledRect {
                        implicitWidth: implicitHeight
                        implicitHeight: deviceIcon.implicitHeight + Tokens.padding.small * 2
                        radius: Tokens.rounding.full
                        color: device.modelData.connected ? Colours.palette.m3primary : Colours.palette.m3secondaryContainer

                        MaterialIcon {
                            id: deviceIcon

                            anchors.centerIn: parent
                            text: device.modelData.canConnect ? "headphones" : "bluetooth"
                            color: device.modelData.connected ? Colours.palette.m3onPrimary : Colours.palette.m3onSecondaryContainer
                            fontStyle: Tokens.font.icon.medium
                            fill: device.modelData.connected ? 1 : 0
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0

                        StyledText {
                            Layout.fillWidth: true
                            text: device.modelData.name || Tr.trCtx("Unknown", "unknown bluetooth device")
                            font: Tokens.font.body.small
                            elide: Text.ElideRight
                        }

                        StyledText {
                            Layout.fillWidth: true
                            text: {
                                const d = device.modelData;
                                const state = d.connected ? Tr.trCtx("Connected", "bluetooth device state") : Tr.trCtx("Saved", "bluetooth device state");
                                return d.detail ? `${state} • ${d.detail}` : state;
                            }
                            color: device.modelData.connected ? Colours.palette.m3primary : Colours.palette.m3outline
                            font: Tokens.font.label.small
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }

        RowButton {
            icon: "refresh"
            text: Tr.tr("Refresh")
            disabled: !root.btEnabled || WinToggles.loadingDevices
            onClicked: WinToggles.loadDevices(0)
        }

        RowButton {
            icon: "add"
            text: Tr.tr("Pair new device")
            subtext: Tr.tr("Opens the Windows pairing wizard")
            disabled: !root.btEnabled
            trailingIcon: "open_in_new"
            onClicked: Quickshell.execDetached(["C:\\Windows\\System32\\DevicePairingWizard.exe"])
        }

        RowButton {
            last: true
            icon: "settings"
            text: Tr.tr("Bluetooth settings")
            subtext: Tr.tr("Opens the Windows Bluetooth settings")
            trailingIcon: "open_in_new"
            onClicked: root.openUri("ms-settings:bluetooth")
        }
    }
}
