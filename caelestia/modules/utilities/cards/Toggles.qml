pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import Quickshell
import Tamashi.Toggles
import Caelestia.Components
import Caelestia.Config
import Caelestia.I18n
import Caelestia.State
import qs.components
import qs.components.controls
import qs.services
import qs.modules.nexus
import qs.modules.bar.popouts as BarPopouts

StyledRect {
    id: root

    required property ScreenState screenState
    required property BarPopouts.Wrapper popouts

    // Tamashi v2: o que existe neste PC, como texto. O WinToggles avisa "mudou" a cada leitura
    // (2 s); a lista abaixo só depende desta chave, que só muda quando o conjunto de botões
    // muda: antes, cada aviso recriava todos os botões e o painel abria embolado.
    readonly property string presentKey: {
        if (!WinToggles.ready)
            return "";
        const a = ["ready"];
        if (WinToggles.available.wifi ?? false)
            a.push("wifi");
        if (WinToggles.ethernet > 0)
            a.push("ethernet");
        if ((WinToggles.available.bluetooth ?? false) || WinToggles.bluetoothAdapter)
            a.push("bluetooth");
        if (WinToggles.keyboards.length > 0)
            a.push("keyboard");
        for (const id of root.hideWhenMissing)
            if (WinToggles.available[id] ?? false)
                a.push("has:" + id);
        return a.join(",");
    }

    readonly property var quickToggles: {
        const seenIds = new Set();
        const present = root.presentKey.split(",");
        // Antes da primeira leitura nada aparece (senão os botões chegavam depois e embolavam)
        if (!present.includes("ready"))
            return [];

        // Tamashi v2: rede, Bluetooth e teclado na frente, botões com seta (ver caelestia/PATCHES.md)
        const extras = ["wifi", "ethernet", "bluetooth", "keyboard"].filter(id => present.includes(id)).map(id => ({ id: id }));

        return extras.concat(Config.utilities.quickToggles.values.filter(item => {
            if (!item.enabled || seenIds.has(item.id))
                return false;

            // Tamashi v2: sem microfone nem game mode nos quick toggles (ver caelestia/PATCHES.md)
            if (item.id === "mic" || item.id === "gameMode" || item.id === "wallpaperPlaying")
                return false;

            // Tamashi v2: Wi-Fi e Bluetooth já estão nos extras (com seta)
            if (item.id === "wifi" || item.id === "bluetooth")
                return false;

            // Tamashi v2: controle do Windows que não existe neste PC (sem placa Wi-Fi, sem
            // hotspot...) some, como nas Configurações rápidas
            if (root.hideWhenMissing.includes(item.id) && !present.includes("has:" + item.id))
                return false;

            // TODO: hide wallpaper playing toggle if wallpaper is live

            if (item.id === "vpn")
                return GlobalConfig.utilities.vpn.selectedProvider.length > 0;

            seenIds.add(item.id);
            return true;
        }));
    }
    // Tamashi v2: linhas de até 5 botões (eram no máximo 2 linhas), mais a sublista aberta por
    // Acessibilidade ou Dispositivo de vídeo
    readonly property var hideWhenMissing: ["wifi", "bluetooth", "hotspot", "nightLight"]
    readonly property int perRow: Math.max(1, Math.ceil(quickToggles.length / Math.max(1, Math.ceil(quickToggles.length / 5))))
    readonly property var rows: {
        // O passo é calculado aqui (nunca 0): com o perRow de fora, a lista nova podia chegar
        // antes dele e o laço somava 0 para sempre.
        const n = quickToggles.length;
        const step = Math.max(1, Math.ceil(n / Math.max(1, Math.ceil(n / 5))));
        const out = [];
        for (let i = 0; i < n; i += step)
            out.push(quickToggles.slice(i, i + step));
        return out;
    }
    property string expanded: ""

    // Tamashi v2: abre/fecha uma sublista; as de rede e Bluetooth leem os itens ao abrir
    function toggleList(name: string): void {
        root.expanded = root.expanded === name ? "" : name;
        if (root.expanded === "network")
            WinToggles.loadDevices(1, WinToggles.available.wifi ?? false);
        else if (root.expanded === "bluetooth")
            WinToggles.loadDevices(0);
    }

    // Tamashi v2: abre um painel/página do Windows e fecha o painel de utilitários
    function openUri(uri: string): void {
        if (root.screenState)
            root.screenState.utilities = false;
        Quickshell.execDetached(["xdg-open", uri]);
    }

    onVisibleChanged: {
        if (visible)
            WinToggles.refresh();
    }
    Component.onCompleted: WinToggles.refresh()

    implicitHeight: layout.implicitHeight + Tokens.padding.extraLargeIncreased

    radius: Tokens.rounding.large
    color: Colours.tPalette.m3surfaceContainer

    ColumnLayout {
        id: layout

        anchors.fill: parent
        anchors.margins: Tokens.padding.large
        spacing: Tokens.spacing.medium

        StyledText {
            text: "Controles" // Tamashi v2: título em português (ver caelestia/PATCHES.md)
            font: Tokens.font.body.medium
        }

        // Tamashi v2: redes (placa com fio e Wi-Fi ao alcance): clicar num Wi-Fi conecta ou
        // desconecta; o que pede senha abre o painel de redes do Windows
        Flow {
            objectName: "togglesNetwork"
            Layout.fillWidth: true
            visible: root.expanded === "network"
            spacing: Tokens.spacing.small

            Repeater {
                model: WinToggles.networks

                SubToggle {
                    required property var modelData

                    icon: modelData.wifi ? (modelData.bars >= 3 ? "wifi" : modelData.bars >= 2 ? "wifi_2_bar" : "wifi_1_bar") : "lan"
                    text: modelData.detail ? `${modelData.name} · ${modelData.detail}` : modelData.name
                    checked: modelData.connected
                    onClicked: {
                        if (modelData.canConnect)
                            WinToggles.connectDevice(1, modelData.id, !modelData.connected);
                        internalChecked = Qt.binding(() => checked);
                    }
                }
            }
            StyledText {
                visible: WinToggles.loadingDevices && WinToggles.networks.length === 0
                text: "Procurando redes…"
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.body.small
            }
            SubToggle {
                icon: "refresh"
                text: "Atualizar"
                isToggle: false
                onClicked: WinToggles.loadDevices(1, true)
            }
            SubToggle {
                icon: "settings"
                text: "Configurações de rede"
                isToggle: false
                onClicked: root.openUri("ms-settings:network")
            }
        }

        // Tamashi v2: aparelhos Bluetooth pareados (fone/caixa conectam e desconectam aqui)
        Flow {
            objectName: "togglesBluetooth"
            Layout.fillWidth: true
            visible: root.expanded === "bluetooth"
            spacing: Tokens.spacing.small

            Repeater {
                model: WinToggles.bluetoothDevices

                SubToggle {
                    required property var modelData

                    icon: modelData.canConnect ? "headphones" : "bluetooth"
                    text: modelData.name
                    checked: modelData.connected
                    onClicked: {
                        if (modelData.canConnect)
                            WinToggles.connectDevice(0, modelData.id, !modelData.connected);
                        internalChecked = Qt.binding(() => checked);
                    }
                }
            }
            StyledText {
                visible: WinToggles.loadingDevices && WinToggles.bluetoothDevices.length === 0
                text: "Procurando dispositivos…"
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.body.small
            }
            SubToggle {
                icon: "add"
                text: "Adicionar dispositivo"
                isToggle: false
                onClicked: {
                    if (root.screenState)
                        root.screenState.utilities = false;
                    Quickshell.execDetached(["C:\\Windows\\System32\\DevicePairingWizard.exe"]);
                }
            }
            SubToggle {
                icon: "settings"
                text: "Configurações de Bluetooth"
                isToggle: false
                onClicked: root.openUri("ms-settings:bluetooth")
            }
        }

        Connections {
            target: WinToggles

            // Wi-Fi novo com senha: o Windows pede no painel de redes dele
            function onNeedsPassword(id: string): void {
                root.openUri("ms-availablenetworks:");
            }
        }

        // Tamashi v2: layouts de teclado instalados (como o seletor de idioma do Windows)
        Flow {
            objectName: "togglesKeyboard"
            Layout.fillWidth: true
            visible: root.expanded === "keyboard"
            spacing: Tokens.spacing.small

            Repeater {
                model: WinToggles.keyboards

                SubToggle {
                    required property var modelData

                    icon: "keyboard"
                    text: modelData.name
                    checked: modelData.id === WinToggles.keyboard
                    onClicked: {
                        WinToggles.setKeyboard(modelData.id);
                        internalChecked = Qt.binding(() => checked);
                    }
                }
            }
            SubToggle {
                icon: "settings"
                text: "Configurações de idioma"
                isToggle: false
                onClicked: root.openUri("ms-settings:keyboard")
            }
        }

        Repeater {
            model: root.rows

            QuickToggleRow {
                required property var modelData

                model: modelData
            }
        }

        // Tamashi v2: sublista de Acessibilidade (como a do Windows)
        Flow {
            objectName: "togglesAccessibility"
            Layout.fillWidth: true
            visible: root.expanded === "accessibility"
            spacing: Tokens.spacing.small

            SubToggle {
                icon: "zoom_in"
                text: Tr.tr("Magnifier")
                checked: WinToggles.state.magnifier ?? false
                onClicked: WinToggles.toggle("magnifier")
            }
            SubToggle {
                icon: "filter_b_and_w"
                text: Tr.tr("Color filters")
                checked: WinToggles.state.colorFilter ?? false
                onClicked: WinToggles.toggle("colorFilter")
            }
            SubToggle {
                icon: "record_voice_over"
                text: Tr.tr("Narrator")
                checked: WinToggles.state.narrator ?? false
                onClicked: WinToggles.toggle("narrator")
            }
            SubToggle {
                icon: "closed_caption"
                text: Tr.tr("Live captions")
                checked: WinToggles.state.liveCaptions ?? false
                onClicked: WinToggles.toggle("liveCaptions")
            }
            SubToggle {
                icon: "keyboard"
                text: Tr.tr("Sticky keys")
                checked: WinToggles.state.stickyKeys ?? false
                onClicked: WinToggles.toggle("stickyKeys")
            }
        }

        // Tamashi v2: projeção (o mesmo do Win+P) e tela sem fio
        Flow {
            objectName: "togglesCast"
            Layout.fillWidth: true
            visible: root.expanded === "cast"
            spacing: Tokens.spacing.small

            ProjectionButton {
                mode: 1
                icon: "desktop_windows"
                text: Tr.tr("PC screen only")
            }
            ProjectionButton {
                mode: 2
                icon: "content_copy"
                text: Tr.tr("Duplicate")
            }
            ProjectionButton {
                mode: 3
                icon: "view_column"
                text: Tr.tr("Extend")
            }
            ProjectionButton {
                mode: 4
                icon: "tv"
                text: Tr.tr("Second screen only")
            }
            SubToggle {
                icon: "cast"
                text: Tr.tr("Wireless display")
                isToggle: false
                // Painel "Conectar" do Windows: é do shell do Windows (com o takeover não abre)
                onClicked: Quickshell.execDetached(["xdg-open", "ms-settings-connectabledevices:devicediscovery"])
            }
        }
    }

    component QuickToggleRow: ButtonRow {
        property alias model: repeater.model

        Layout.fillWidth: true
        spacing: Tokens.spacing.small

        Repeater {
            id: repeater

            delegate: DelegateChooser {
                role: "id"

                DelegateChoice {
                    roleValue: "wifi"
                    delegate: SplitToggle {
                        objectName: "toggle_wifi"
                        icon: checked ? "wifi" : "wifi_off"
                        tip: "Wi-Fi"
                        checked: WinToggles.state.wifi ?? false
                        onClicked: WinToggles.toggle("wifi")
                        onChevron: root.toggleList("network")
                    }
                }
                DelegateChoice {
                    roleValue: "ethernet"
                    delegate: SplitToggle {
                        objectName: "tile_ethernet"
                        icon: WinToggles.ethernet === 2 ? "lan" : "signal_disconnected"
                        tip: WinToggles.ethernet === 2 ? "Ethernet: conectado" : "Ethernet: sem conexão"
                        checked: WinToggles.ethernet === 2
                        onClicked: root.toggleList("network")
                        onChevron: root.toggleList("network")
                    }
                }
                DelegateChoice {
                    roleValue: "bluetooth"
                    delegate: SplitToggle {
                        readonly property bool radio: WinToggles.available.bluetooth ?? false

                        objectName: "toggle_bluetooth"
                        icon: checked || !radio ? "bluetooth" : "bluetooth_disabled"
                        tip: "Bluetooth"
                        checked: radio && (WinToggles.state.bluetooth ?? false)
                        onClicked: radio ? WinToggles.toggle("bluetooth") : root.toggleList("bluetooth")
                        onChevron: root.toggleList("bluetooth")
                    }
                }
                DelegateChoice {
                    roleValue: "keyboard"
                    delegate: SplitToggle {
                        objectName: "tile_keyboard"
                        icon: "keyboard"
                        tip: WinToggles.keyboardName || "Teclado"
                        checked: root.expanded === "keyboard"
                        onClicked: {
                            if (WinToggles.keyboards.length > 1)
                                WinToggles.nextKeyboard();
                            else
                                root.toggleList("keyboard");
                        }
                        onChevron: root.toggleList("keyboard")
                    }
                }
                DelegateChoice {
                    roleValue: "airplane"
                    delegate: WinToggle {
                        key: "airplane"
                        icon: "flight"
                        tip: Tr.tr("Airplane mode")
                    }
                }
                DelegateChoice {
                    roleValue: "energySaver"
                    delegate: WinToggle {
                        key: "energySaver"
                        icon: "energy_savings_leaf"
                        tip: Tr.tr("Energy saver")
                    }
                }
                DelegateChoice {
                    roleValue: "nightLight"
                    delegate: WinToggle {
                        key: "nightLight"
                        icon: "nightlight"
                        tip: Tr.tr("Night light")
                    }
                }
                DelegateChoice {
                    roleValue: "accessibility"
                    delegate: ExpandToggle {
                        panel: "accessibility"
                        icon: "accessibility_new"
                        tip: Tr.tr("Accessibility")
                    }
                }
                DelegateChoice {
                    roleValue: "liveCaptions"
                    delegate: WinToggle {
                        key: "liveCaptions"
                        icon: "closed_caption"
                        tip: Tr.tr("Live captions")
                    }
                }
                DelegateChoice {
                    roleValue: "nearbyShare"
                    delegate: WinToggle {
                        key: "nearbyShare"
                        icon: "share"
                        tip: Tr.tr("Nearby sharing")
                    }
                }
                DelegateChoice {
                    roleValue: "cast"
                    delegate: ExpandToggle {
                        panel: "cast"
                        icon: "cast"
                        tip: Tr.tr("Project / cast")
                    }
                }
                DelegateChoice {
                    roleValue: "hotspot"
                    delegate: WinToggle {
                        key: "hotspot"
                        icon: "wifi_tethering"
                        tip: Tr.tr("Mobile hotspot")
                    }
                }
                DelegateChoice {
                    roleValue: "mic"
                    delegate: Toggle {
                        icon: "mic"
                        checked: !Audio.sourceMuted
                        onClicked: {
                            const audio = Audio.source?.audio;
                            if (audio)
                                audio.muted = !audio.muted;
                        }
                    }
                }
                DelegateChoice {
                    roleValue: "settings"
                    delegate: Toggle {
                        icon: "settings"
                        tip: Tr.tr("Settings")
                        inactiveOnColour: Colours.palette.m3onSurfaceVariant
                        isToggle: false
                        onClicked: {
                            root.screenState.utilities = false;
                            WindowFactory.create();
                        }
                    }
                }
                DelegateChoice {
                    roleValue: "gameMode"
                    delegate: Toggle {
                        icon: "gamepad"
                        checked: RuntimeState.gameMode
                        onClicked: RuntimeState.gameMode = !RuntimeState.gameMode
                    }
                }
                DelegateChoice {
                    roleValue: "wallpaperPlaying"
                    delegate: Toggle {
                        icon: "smart_display"
                        tip: Tr.tr("Wallpaper playing")
                        checked: PersistentState.wallpaperPlaying
                        onClicked: PersistentState.wallpaperPlaying = !PersistentState.wallpaperPlaying
                    }
                }
                DelegateChoice {
                    roleValue: "dnd"
                    delegate: Toggle {
                        icon: "notifications_off"
                        tip: Tr.tr("Do not disturb")
                        checked: PersistentState.doNotDisturb
                        onClicked: PersistentState.doNotDisturb = !PersistentState.doNotDisturb
                    }
                }
                DelegateChoice {
                    roleValue: "vpn"
                    delegate: Toggle {
                        icon: "vpn_key"
                        checked: VPN.connected && VPN.status.state !== "needs-auth" && VPN.status.state !== "error"
                        enabled: !VPN.connecting && !VPN.disconnecting
                        isToggle: VPN.status.state !== "needs-auth" && VPN.status.state !== "error"
                        inactiveOnColour: Colours.palette.m3onSurfaceVariant
                        onClicked: VPN.toggle()
                    }
                }
            }
        }
    }

    component Toggle: IconButton {
        property string tip // Tamashi v2: nome do controle ao passar o mouse

        inactiveColour: Colours.layer(Colours.palette.m3surfaceContainerHighest, 2)
        fillWidth: true
        isToggle: true
        isRound: true
        shapeMorph: true
        ToolTip.visible: hovered && tip.length > 0
        ToolTip.text: tip
        ToolTip.delay: 500
    }

    // Tamashi v2: controle do Windows (Tamashi.Toggles), estado ao vivo
    component WinToggle: Toggle {
        required property string key

        objectName: "toggle_" + key
        checked: WinToggles.state[key] ?? false
        onClicked: WinToggles.toggle(key)
    }

    // Tamashi v2: abre/fecha a sublista embaixo dos botões
    component ExpandToggle: Toggle {
        required property string panel

        objectName: "toggle_" + panel
        checked: root.expanded === panel
        onClicked: root.expanded = root.expanded === panel ? "" : panel
    }

    // Tamashi v2: botão do tamanho dos redondos, com seta (Wi-Fi, Ethernet, Bluetooth, Teclado):
    // o ícone liga/desliga (ou troca), a seta abre a lista do Windows ou a sublista
    component SplitToggle: StyledRect {
        id: tile

        property string icon
        property string tip
        property bool checked
        readonly property color fg: checked ? Colours.palette.m3onPrimary : Colours.palette.m3onSurface

        signal clicked
        signal chevron

        property bool fillWidth: true // o ButtonRow reparte a largura por esta propriedade
        implicitWidth: 64
        implicitHeight: 44
        radius: height / 2
        color: checked ? Colours.palette.m3primary : Colours.layer(Colours.palette.m3surfaceContainerHighest, 2)

        Behavior on color {
            CAnim {}
        }

        // O StateLayer preenche o pai: cada área num Item próprio.
        Item {
            id: mainArea

            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.right: chevArea.left

            StateLayer {
                id: mainState

                radius: tile.radius
                topRightRadius: 0
                bottomRightRadius: 0
                color: tile.fg
                onClicked: tile.clicked()

                ToolTip.visible: containsMouse && tile.tip.length > 0
                ToolTip.text: tile.tip
                ToolTip.delay: 500
            }

            MaterialIcon {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: 3
                text: tile.icon
                color: tile.fg
                fill: tile.checked ? 1 : 0
                fontStyle: Tokens.font.icon.medium
            }
        }

        Item {
            id: chevArea

            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 24

            StateLayer {
                radius: tile.radius
                topLeftRadius: 0
                bottomLeftRadius: 0
                color: tile.fg
                onClicked: tile.chevron()
            }

            MaterialIcon {
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: -3
                text: "chevron_right"
                color: tile.fg
                fontStyle: Tokens.font.icon.small
            }
        }
    }

    // Tamashi v2: botão com nome das sublistas
    component SubToggle: IconTextButton {
        type: IconTextButton.Tonal
        isToggle: true
        inactiveColour: Colours.layer(Colours.palette.m3surfaceContainerHighest, 2)
    }

    component ProjectionButton: SubToggle {
        required property int mode

        disabled: WinToggles.displayCount < 2 && mode !== 1
        checked: WinToggles.projection === mode
        onClicked: {
            WinToggles.setProjection(mode);
            internalChecked = Qt.binding(() => checked);
        }
    }
}
