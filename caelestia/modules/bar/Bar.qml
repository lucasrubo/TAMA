pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Quickshell
import Caelestia.Config
import Tamashi.Claude
import qs.components
import qs.services
import qs.modules.bar.components
import qs.modules.bar.popouts as BarPopouts
import qs.modules.bar.components.workspaces

ColumnLayout {
    id: root

    required property ShellScreen screen
    required property ScreenState screenState
    required property BarPopouts.Wrapper popouts
    required property bool fullscreen
    readonly property int vPadding: Tokens.padding.large

    function closeTray(): void {
        if (!Config.bar.tray.compact)
            return;

        for (let i = 0; i < repeater.count; i++) {
            const tray = (repeater.itemAt(i) as EntryWrapper)?.item as Tray;
            if (tray)
                tray.expanded = false;
        }
    }

    function checkPopout(y: real): void {
        const ch = childAt(width / 2, y) as EntryWrapper;

        if (ch?.entryId !== "tray")
            closeTray();

        // Tamashi v2: o card do Claude que abriu sozinho fica até ser respondido; passar o mouse
        // por outros itens da barra não troca o popout.
        if (popouts.pinned && popouts.currentName === "claude")
            return;

        if (!ch) {
            popouts.hasCurrent = false;
            return;
        }

        const id = ch.entryId;
        const top = ch.y;
        if (id === "statusIcons" && Config.bar.popouts.statusIcons) {
            const items = (ch.item as StatusIcons).items;
            const icon = items.childAt(items.width / 2, mapToItem(items, 0, y).y);
            if (icon?.name === "tray") {
                // Tamashi v2: passar o mouse na bandeja não abre popout; o menu do Tamashi
                // (clique direito, traymenuN) fica aberto.
                if (!popouts.currentName.startsWith("traymenu"))
                    popouts.hasCurrent = false;
            } else if (icon) {
                popouts.currentName = icon.name;
                popouts.currentCenter = Qt.binding(() => icon.mapToItem(root, 0, icon.implicitHeight / 2).y);
                popouts.hasCurrent = true;
            }
        } else if (id === "tray" && Config.bar.popouts.tray) {
            const tray = ch.item as Tray;
            if (!Config.bar.tray.compact || (tray.expanded && !tray.expandIcon.contains(mapToItem(tray.expandIcon, tray.implicitWidth / 2, y)))) {
                const index = Math.floor(((y - top - tray.padding * 2 + tray.spacing) / tray.layout.implicitHeight) * tray.items.count);
                const trayItem = tray.items.itemAt(index);
                if (trayItem) {
                    popouts.currentName = `traymenu${index}`;
                    popouts.currentCenter = Qt.binding(() => trayItem.mapToItem(root, 0, trayItem.implicitHeight / 2).y);
                    popouts.hasCurrent = true;
                } else {
                    popouts.hasCurrent = false;
                }
            } else {
                popouts.hasCurrent = false;
                tray.expanded = true;
            }
        } else if (id === "workspaces" && Config.bar.workspaces.windowsOnHover) {
            // Tamashi v2: o hover em qualquer ponto do grupo de workspaces (a pill inteira) mostra as
            // janelas da workspace ativa (o popout da aba ativa)
            const pill = ch.item as Workspaces;
            if ((Hypr.focusedWorkspace?.toplevels.values.length ?? 0) > 0) {
                // Centrado no grupo de workspaces inteiro (a pill), não só na workspace ativa
                popouts.currentName = "activewindow";
                popouts.currentCenter = Qt.binding(() => pill.mapToItem(root, 0, pill.height / 2).y);
                popouts.hasCurrent = true;
            } else {
                popouts.hasCurrent = false;
            }
        } else if (id === "activeWindow" && Claude.inBar) {
            // Tamashi v2: com o Claude no espaço da aba ativa, o hover mostra o que ele está
            // fazendo (ou o card que espera você)
            openClaude(false);
        } else if (id === "clock" && Config.bar.clock.calendarOnHover) {
            // Tamashi v2: o hover no relógio abre o calendário
            popouts.currentName = "calendar";
            popouts.currentCenter = Qt.binding(() => (ch.item as Item).mapToItem(root, 0, (ch.item as Item).implicitHeight / 2).y);
            popouts.hasCurrent = true;
        }
        // Tamashi v2: a aba ativa não abre popout (fora o do Claude, acima); a lista de janelas é
        // só do hover das workspaces
    }

    // Tamashi v2: popout do Claude centrado no espaço da aba ativa. pin = abriu sozinho com um
    // aviso (não fecha quando o mouse sai; ver PopoutState.pinned).
    function openClaude(pin: bool): bool {
        let slot = null;
        for (let i = 0; i < repeater.count; i++) {
            const w = repeater.itemAt(i) as EntryWrapper;
            if (w?.entryId === "activeWindow")
                slot = w.item;
        }
        if (!slot)
            return false;
        popouts.currentName = "claude";
        popouts.currentCenter = Qt.binding(() => slot.mapToItem(root, 0, slot.implicitHeight / 2).y);
        popouts.hasCurrent = true;
        if (pin)
            popouts.pinned = true;
        return true;
    }

    function handleWheel(y: real, angleDelta: point): void {
        const ch = childAt(width / 2, y) as EntryWrapper;
        if (ch?.entryId === "workspaces" && Config.bar.scrollActions.workspaces) {
            // Workspace scroll
            const mon = Hypr.monitorFor(screen);
            const specialWs = mon?.lastIpcObject.specialWorkspace.name;
            if (specialWs?.length > 0)
                Hypr.dispatch(Hypr.usingLua ? `hl.dsp.workspace.toggle_special("${specialWs.slice(8)}")` : `togglespecialworkspace ${specialWs.slice(8)}`);
            else if (angleDelta.y < 0 || mon.activeWorkspace?.id > 1)
                Hypr.dispatch(Hypr.usingLua ? `hl.dsp.focus({ workspace = "r${angleDelta.y > 0 ? "-" : "+"}1" })` : `workspace r${angleDelta.y > 0 ? "-" : "+"}1`);
        } else if (y < screen.height / 2 && Config.bar.scrollActions.volume) {
            // Volume scroll on top half
            if (angleDelta.y > 0)
                Audio.incrementVolume();
            else if (angleDelta.y < 0)
                Audio.decrementVolume();
        } else if (Config.bar.scrollActions.brightness) {
            // Brightness scroll on bottom half
            const monitor = Brightness.getMonitorForScreen(screen);
            if (angleDelta.y > 0)
                monitor.setBrightness(monitor.brightness + GlobalConfig.services.brightnessIncrement);
            else if (angleDelta.y < 0)
                monitor.setBrightness(monitor.brightness - GlobalConfig.services.brightnessIncrement);
        }
    }

    spacing: Tokens.spacing.medium

    // Tamashi v2: um aviso do Claude que espera você (permissão, pergunta, pronto) abre o card
    // sozinho, só na barra do monitor em foco e nunca com app em tela cheia nele. O ClaudeSessions
    // só cria o aviso quando ele deve abrir (Config > Claude); sem card na tela em 3 s, o hook
    // solta e o Claude pergunta no app como sempre.
    property real lastClaudeAlert: 0

    Connections {
        function onPendingChanged(): void {
            const p = ClaudeSessions.pending;
            if (!(p.id > 0)) {
                if (root.popouts.pinned && root.popouts.currentName === "claude") {
                    root.popouts.pinned = false;
                    root.popouts.hasCurrent = false;
                }
                return;
            }
            if (p.id === root.lastClaudeAlert)
                return;
            root.lastClaudeAlert = p.id;
            if (root.fullscreen || !Claude.inBar)
                return;
            const focused = Hypr.focusedMonitor?.name;
            if (focused && focused !== root.screen.name)
                return;
            // O espaço da aba ativa pode estar entrando na barra agora (aba ativa desligada)
            claudeRetry.tries = 0;
            claudeRetry.restart();
        }

        target: ClaudeSessions
    }

    Timer {
        id: claudeRetry

        property int tries

        interval: 50
        onTriggered: {
            if (!ClaudeSessions.pending.id || root.openClaude(true))
                return;
            if (++tries < 10)
                restart();
        }
    }

    Connections {
        function onHasCurrentChanged(): void {
            if (!root.popouts.hasCurrent)
                root.popouts.pinned = false;
        }

        function onCurrentNameChanged(): void {
            if (root.popouts.currentName !== "claude")
                root.popouts.pinned = false;
        }

        target: root.popouts
    }

    Repeater {
        id: repeater

        model: ScriptModel {
            // Tamashi v2: a bandeja mora dentro da pill de status (StatusIcons), não numa
            // entrada própria (ver caelestia/PATCHES.md).
            // O botão de desligar também saiu: mora no painel de volume/brilho (osd/Content.qml).
            // A aba ativa é opcional (bar.activeWindow.show); workspaces e relógio mudam de lugar
            // conforme bar.workspaces.alignment / bar.clock.alignment: topo (depois do logo),
            // centro (entre os dois espaços) ou base (depois do último espaço, antes dos ícones).
            values: {
                const conf = root.Config.bar;
                // Com a aba ativa desligada, o Claude ainda aparece nela enquanto trabalha.
                const list = conf.entries.values.filter(e => e.enabled && e.id !== "tray" && e.id !== "power" && (e.id !== "activeWindow" || conf.activeWindow.show || Claude.inBar));
                const moved = [
                    {
                        id: "workspaces",
                        align: conf.workspaces.alignment
                    },
                    {
                        id: "clock",
                        align: conf.clock.alignment
                    }
                ].map(m => {
                    const i = list.findIndex(e => e.id === m.id);
                    return i < 0 ? null : {
                        entry: list.splice(i, 1)[0],
                        align: m.align
                    };
                }).filter(m => m);

                const anchorOf = align => {
                    const spacers = list.reduce((acc, e, i) => e.id === "spacer" ? acc.concat(i) : acc, []);
                    if (align === "center" && spacers.length > 0)
                        return spacers[0] + 1;
                    if (align === "bottom" && spacers.length > 0)
                        return spacers[spacers.length - 1] + 1;
                    return list.length > 0 && list[0].id === "logo" ? 1 : 0;
                };
                const placed = {
                    top: 0,
                    center: 0,
                    bottom: 0
                };
                for (const m of moved) {
                    const align = ["top", "center", "bottom"].includes(m.align) ? m.align : "top";
                    list.splice(anchorOf(align) + placed[align], 0, m.entry);
                    placed[align]++;
                }
                return list;
            }
        }

        DelegateChooser {
            role: "id"

            DelegateChoice {
                roleValue: "spacer"
                delegate: EntryWrapper {
                    Layout.fillHeight: true
                }
            }
            DelegateChoice {
                roleValue: "logo"
                delegate: EntryWrapper {
                    id: logoEntry

                    z: 1 // o fantasma desce pela barra por cima dos outros itens (OsIcon.walking)
                    // e o espaço dele fecha junto, com o espaçamento (as workspaces sobem)
                    Layout.bottomMargin: -root.spacing * ((logoEntry.item as OsIcon)?.collapse ?? 0)

                    OsIcon {
                        objectName: "taskbarLogo"
                        bar: root
                    }
                }
            }
            DelegateChoice {
                roleValue: "workspaces"
                delegate: EntryWrapper {
                    Workspaces {
                        objectName: "taskbarWorkspaces"
                        screen: root.screen
                        fullscreen: root.fullscreen
                    }
                }
            }
            DelegateChoice {
                roleValue: "activeWindow"
                delegate: EntryWrapper {
                    ActiveWindow {
                        objectName: "taskbarActiveWindow"
                        bar: root
                        monitor: Brightness.getMonitorForScreen(root.screen)
                    }
                }
            }
            DelegateChoice {
                roleValue: "tray"
                delegate: EntryWrapper {
                    Tray {
                        objectName: "taskbarTray"
                    }
                }
            }
            DelegateChoice {
                roleValue: "clock"
                delegate: EntryWrapper {
                    Clock {
                        objectName: "taskbarClock"
                    }
                }
            }
            DelegateChoice {
                roleValue: "statusIcons"
                delegate: EntryWrapper {
                    StatusIcons {
                        objectName: "taskbarStatusIcons"
                    }
                }
            }
            DelegateChoice {
                roleValue: "power"
                delegate: EntryWrapper {
                    Power {
                        objectName: "taskbarPowerButton"
                        screenState: root.screenState
                    }
                }
            }
        }
    }

    component EntryWrapper: Item {
        required property var modelData
        required property int index
        default property Item item
        readonly property string entryId: modelData.id

        Layout.topMargin: index === 0 ? root.vPadding : 0
        Layout.bottomMargin: index === repeater.count - 1 ? root.vPadding : 0
        Layout.alignment: Qt.AlignHCenter

        implicitWidth: item?.implicitWidth ?? 0
        implicitHeight: item?.implicitHeight ?? 0

        children: item
    }
}
