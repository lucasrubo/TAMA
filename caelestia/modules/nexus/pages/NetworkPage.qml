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

// Tamashi v2: a página de rede usa o WinToggles (rádio Wi-Fi, placas com fio e redes ao
// alcance do Windows) no lugar do Nmcli, que não existe no Windows. Ver caelestia/PATCHES.md.
PageBase {
    id: root

    readonly property bool wifiAvailable: WinToggles.available.wifi ?? false
    readonly property bool wifiOn: WinToggles.state.wifi ?? false
    readonly property var networks: [...WinToggles.networks].sort((a, b) => (b.connected - a.connected) || (a.wifi - b.wifi) || (b.bars - a.bars))

    function openUri(uri: string): void {
        Quickshell.execDetached(["xdg-open", uri]);
    }

    title: Tr.tr("Network")

    onVisibleChanged: {
        if (visible)
            WinToggles.refresh();
    }

    onWifiOnChanged: {
        if (wifiOn)
            wifiScanDelay.start();
    }

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        // Lê as redes ao abrir e de tempos em tempos enquanto a página está visível
        Timer {
            running: root.visible
            repeat: true
            triggeredOnStart: true
            interval: GlobalConfig.nexus.networkRescanInterval
            onTriggered: WinToggles.loadDevices(1, root.wifiOn)
        }

        // O rádio acabou de ligar: busca as redes de novo
        Timer {
            id: wifiScanDelay

            interval: 1500
            onTriggered: WinToggles.loadDevices(1, true)
        }

        Connections {
            target: WinToggles

            // Wi-Fi novo com senha: o Windows pede no painel de redes dele
            function onNeedsPassword(id: string): void {
                root.openUri("ms-availablenetworks:");
            }
        }

        ToggleRow {
            first: true
            visible: root.wifiAvailable
            text: Tr.tr("Wi-Fi")
            font: Tokens.font.body.medium
            horizontalPadding: Tokens.padding.largeIncreased
            checked: root.wifiOn
            onToggled: WinToggles.set("wifi", checked)
        }

        ItemList {
            id: networkList

            first: !root.wifiAvailable
            showList: true
            placeholderIcon: root.wifiAvailable && !root.wifiOn && WinToggles.ethernet === 0 ? "wifi_off" : "wifi_find"
            placeholderText: {
                if (WinToggles.loadingDevices)
                    return Tr.tr("Searching for networks...");
                if (root.wifiAvailable && !root.wifiOn && WinToggles.ethernet === 0)
                    return Tr.tr("Wi-Fi disabled");
                return Tr.tr("No networks found");
            }

            model: root.networks

            delegate: Item {
                id: network

                required property var modelData

                anchors.left: networkList.list.contentItem.left
                anchors.right: networkList.list.contentItem.right
                implicitHeight: networkLayout.implicitHeight + networkLayout.anchors.margins * 2

                StateLayer {
                    disabled: !network.modelData.canConnect
                    radius: Tokens.rounding.extraSmall
                    onClicked: WinToggles.connectDevice(1, network.modelData.id, !network.modelData.connected)
                }

                RowLayout {
                    id: networkLayout

                    anchors.fill: parent
                    anchors.margins: Tokens.padding.medium
                    anchors.leftMargin: Tokens.padding.largeIncreased
                    anchors.rightMargin: Tokens.padding.largeIncreased
                    spacing: Tokens.spacing.medium

                    StyledRect {
                        implicitWidth: implicitHeight
                        implicitHeight: networkIcon.implicitHeight + Tokens.padding.small * 2
                        radius: Tokens.rounding.full
                        color: network.modelData.connected ? Colours.palette.m3primary : Colours.palette.m3secondaryContainer

                        MaterialIcon {
                            id: networkIcon

                            anchors.centerIn: parent
                            text: {
                                const n = network.modelData;
                                if (!n.wifi)
                                    return "lan";
                                return n.bars >= 4 ? "network_wifi" : n.bars >= 3 ? "network_wifi_3_bar" : n.bars >= 2 ? "network_wifi_2_bar" : "network_wifi_1_bar";
                            }
                            color: network.modelData.connected ? Colours.palette.m3onPrimary : Colours.palette.m3onSecondaryContainer
                            fontStyle: Tokens.font.icon.medium
                            fill: network.modelData.connected ? 1 : 0
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0

                        StyledText {
                            Layout.fillWidth: true
                            text: network.modelData.name
                            font: Tokens.font.body.small
                            elide: Text.ElideRight
                        }

                        StyledText {
                            Layout.fillWidth: true
                            text: {
                                const n = network.modelData;
                                const state = n.connected ? Tr.trCtx("Connected", "network state") : n.wifi ? (n.secured ? Tr.tr("Secured") : Tr.tr("Open")) : Tr.trCtx("Disconnected", "network state");
                                return n.detail ? `${state} • ${n.detail}` : state;
                            }
                            color: network.modelData.connected ? Colours.palette.m3primary : Colours.palette.m3outline
                            font: Tokens.font.label.small
                            elide: Text.ElideRight
                        }
                    }

                    MaterialIcon {
                        visible: network.modelData.wifi && network.modelData.secured
                        text: "lock"
                        color: Colours.palette.m3outline
                        fontStyle: Tokens.font.icon.small
                    }
                }
            }
        }

        RowButton {
            icon: "refresh"
            text: Tr.tr("Refresh")
            disabled: WinToggles.loadingDevices
            onClicked: WinToggles.loadDevices(1, root.wifiOn)
        }

        RowButton {
            icon: "wifi_add"
            text: Tr.tr("Add network")
            subtext: Tr.tr("Opens the Windows network list")
            disabled: !root.wifiOn
            trailingIcon: "open_in_new"
            onClicked: root.openUri("ms-availablenetworks:")
        }

        RowButton {
            icon: "vpn_key"
            text: Tr.tr("VPN")
            subtext: Tr.tr("Opens the Windows VPN settings")
            trailingIcon: "open_in_new"
            onClicked: root.openUri("ms-settings:network-vpn")
        }

        RowButton {
            last: true
            icon: "settings"
            text: Tr.tr("Network settings")
            subtext: Tr.tr("Opens the Windows network settings")
            trailingIcon: "open_in_new"
            onClicked: root.openUri("ms-settings:network")
        }
    }
}
