pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Claude
import qs.components
import qs.components.controls
import qs.services
import qs.modules.nexus.common
import qs.modules.claude

// Tamashi v2: Config > Claude (vem do v1, qml/config/ClaudeSettings.qml). Instala os hooks do
// Claude Code no ~/.claude/settings.json (com cópia em settings.json.tama-bak) e guarda as opções
// em <state>/claude.json (ClaudeConfig, módulo Tamashi.Claude). Ver caelestia/PATCHES.md.
PageBase {
    id: root

    readonly property var cfg: ClaudeConfig.values

    // Projetos vistos agora e os já escondidos, sem repetir
    readonly property var projects: {
        const seen = ClaudeSessions.sessions.map(s => s.project).filter(p => p);
        const all = seen.concat(cfg.hiddenProjects ?? []);
        return all.filter((p, i) => all.findIndex(q => q.toLowerCase() === p.toLowerCase()) === i).sort();
    }

    function hidden(project: string): bool {
        return (cfg.hiddenProjects ?? []).some(p => p.toLowerCase() === project.toLowerCase());
    }

    function setHidden(project: string, hide: bool): void {
        const list = (cfg.hiddenProjects ?? []).filter(p => p.toLowerCase() !== project.toLowerCase());
        ClaudeConfig.set("hiddenProjects", hide ? list.concat([project]) : list);
    }

    readonly property list<MenuItem> alertItems: [
        MenuItem {
            text: Tr.tr("Open the card")
            value: "open"
        },
        MenuItem {
            text: Tr.tr("Only on the bar")
            value: "pulse"
        },
        MenuItem {
            text: Tr.tr("Off")
            value: "off"
        }
    ]

    readonly property list<MenuItem> holdItems: [
        MenuItem {
            text: Tr.tr("Off")
            value: 0
        },
        MenuItem {
            text: Tr.tr("10 s")
            value: 10
        },
        MenuItem {
            text: Tr.tr("20 s")
            value: 20
        },
        MenuItem {
            text: Tr.tr("30 s")
            value: 30
        },
        MenuItem {
            text: Tr.tr("1 min")
            value: 60
        },
        MenuItem {
            text: Tr.tr("2 min")
            value: 120
        }
    ]

    readonly property list<MenuItem> progressItems: [
        MenuItem {
            text: Tr.tr("Task progress")
            value: "tasks"
        },
        MenuItem {
            text: Tr.tr("Context")
            value: "context"
        },
        MenuItem {
            text: Tr.tr("5-hour limit")
            value: "session"
        },
        MenuItem {
            text: Tr.tr("Weekly limit")
            value: "week"
        },
        MenuItem {
            text: Tr.tr("None")
            value: "none"
        }
    ]

    readonly property list<MenuItem> contextItems: [
        MenuItem {
            text: Tr.tr("Both")
            value: "both"
        },
        MenuItem {
            text: Tr.tr("Your request")
            value: "prompt"
        },
        MenuItem {
            text: Tr.tr("Claude's reason")
            value: "reason"
        }
    ]

    readonly property list<MenuItem> colourItems: [
        MenuItem {
            text: Tr.tr("Claude orange")
            value: "claude"
        },
        MenuItem {
            text: Tr.tr("Theme colour")
            value: "theme"
        }
    ]

    title: Tr.tr("Claude")

    Component.onCompleted: ClaudeSessions.refreshInstallState()

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        // Integração
        ConnectedRect {
            Layout.fillWidth: true
            first: true
            last: true
            implicitHeight: hero.implicitHeight + Tokens.padding.extraLarge * 2

            ColumnLayout {
                id: hero

                anchors.centerIn: parent
                width: parent.width - Tokens.padding.largeIncreased * 2
                spacing: Tokens.spacing.small

                ClaudeGlyph {
                    Layout.alignment: Qt.AlignHCenter
                    size: 56
                    status: Claude.status === "idle" ? "working" : Claude.status
                    spin: false
                }

                StyledText {
                    Layout.alignment: Qt.AlignHCenter
                    text: {
                        switch (ClaudeSessions.installState) {
                        case ClaudeSessions.Installed:
                            return Tr.tr("Claude Code integration installed");
                        case ClaudeSessions.Outdated:
                            return Tr.tr("Claude Code integration outdated");
                        default:
                            return Tr.tr("Claude Code integration not installed");
                        }
                    }
                    font: Tokens.font.title.medium
                }

                StyledText {
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: ClaudeSessions.installError ? Colours.palette.m3error : Colours.palette.m3onSurfaceVariant
                    font: Tokens.font.body.small
                    text: ClaudeSessions.installError || Tr.tr("Adds TAMA hooks to ~/.claude/settings.json (a copy goes to settings.json.tama-bak). Your other hooks and status line stay as they are. Works with Claude Code in the terminal and in the Code tab of Claude Desktop.")
                }
            }
        }

        RowButton {
            Layout.topMargin: Tokens.spacing.medium
            first: true
            last: ClaudeSessions.installState === ClaudeSessions.Missing
            icon: ClaudeSessions.installState === ClaudeSessions.Outdated ? "upgrade" : "download"
            text: ClaudeSessions.installState === ClaudeSessions.Installed ? Tr.tr("Reinstall the integration") : ClaudeSessions.installState === ClaudeSessions.Outdated ? Tr.tr("Update the integration") : Tr.tr("Install the integration")
            subtext: ClaudeSessions.installState === ClaudeSessions.Outdated ? Tr.tr("Also replaces the hooks of the old Tamashi") : ""
            onClicked: ClaudeSessions.install()
        }

        RowButton {
            visible: ClaudeSessions.installState !== ClaudeSessions.Missing
            last: true
            icon: "link_off"
            text: Tr.tr("Remove the integration")
            subtext: Tr.tr("Takes only the TAMA hooks out of ~/.claude/settings.json")
            onClicked: ClaudeSessions.uninstall()
        }

        // Barra
        SectionHeader {
            text: Tr.tr("Bar")
        }

        ToggleRow {
            first: true
            text: Tr.tr("Claude in the active window slot")
            subtext: Tr.tr("Spinning while it works; hover for status, click to open the chat")
            checked: root.cfg.bar !== false
            onToggled: ClaudeConfig.set("bar", checked)
        }

        SelectRow {
            last: true
            label: Tr.tr("Progress bar")
            subtext: Tr.tr("What the bar under the icon shows (task progress falls back to the context without a task list)")
            menuItems: root.progressItems
            active: root.progressItems.find(i => i.value === root.cfg.barProgress) ?? root.progressItems[0]
            onSelected: item => ClaudeConfig.set("barProgress", item.value)
        }

        // Avisos
        SectionHeader {
            text: Tr.tr("When Claude needs you")
        }

        SelectRow {
            first: true
            label: Tr.tr("Permission request")
            menuItems: root.alertItems
            active: root.alertItems.find(i => i.value === root.cfg.alertPermission) ?? root.alertItems[0]
            onSelected: item => ClaudeConfig.set("alertPermission", item.value)
        }

        SelectRow {
            label: Tr.tr("Question")
            menuItems: root.alertItems
            active: root.alertItems.find(i => i.value === root.cfg.alertQuestion) ?? root.alertItems[0]
            onSelected: item => ClaudeConfig.set("alertQuestion", item.value)
        }

        SelectRow {
            label: Tr.tr("Claude is done")
            subtext: Tr.tr("With the card open you can send the next instruction")
            menuItems: root.alertItems
            active: root.alertItems.find(i => i.value === root.cfg.alertDone) ?? root.alertItems[0]
            onSelected: item => ClaudeConfig.set("alertDone", item.value)
        }

        SelectRow {
            label: Tr.tr("Hold permission and question")
            subtext: Tr.tr("Afterwards Claude asks in its own window as usual")
            menuItems: root.holdItems
            active: root.holdItems.find(i => i.value === root.cfg.holdAsk) ?? root.holdItems[2]
            onSelected: item => ClaudeConfig.set("holdAsk", item.value)
        }

        SelectRow {
            label: Tr.tr("Hold the done card")
            subtext: Tr.tr("Off: only a notice, no quick reply")
            menuItems: root.holdItems
            active: root.holdItems.find(i => i.value === root.cfg.holdDone) ?? root.holdItems[3]
            onSelected: item => ClaudeConfig.set("holdDone", item.value)
        }

        SelectRow {
            label: Tr.tr("Context on the card")
            menuItems: root.contextItems
            active: root.contextItems.find(i => i.value === root.cfg.context) ?? root.contextItems[0]
            onSelected: item => ClaudeConfig.set("context", item.value)
        }

        ToggleRow {
            text: Tr.tr("“Always allow” button")
            checked: root.cfg.showAlways !== false
            onToggled: ClaudeConfig.set("showAlways", checked)
        }

        ToggleRow {
            text: Tr.tr("“Open chat” on the done card")
            checked: root.cfg.showOpenChat !== false
            onToggled: ClaudeConfig.set("showOpenChat", checked)
        }

        ToggleRow {
            text: Tr.tr("Sound")
            subtext: Tr.tr("System sound when Claude needs you")
            checked: root.cfg.sound === true
            onToggled: ClaudeConfig.set("sound", checked)
        }

        ToggleRow {
            text: Tr.tr("Quiet with a fullscreen app")
            subtext: Tr.tr("Nothing opens over games and videos")
            checked: root.cfg.quiet !== false
            onToggled: ClaudeConfig.set("quiet", checked)
        }

        ToggleRow {
            last: true
            text: Tr.tr("Answer Claude Desktop sessions too (experimental)")
            subtext: Tr.tr("Off: Code tab sessions show up but answers stay in the app")
            checked: root.cfg.interactiveDesktop === true
            onToggled: ClaudeConfig.set("interactiveDesktop", checked)
        }

        // Uso
        SectionHeader {
            text: Tr.tr("Usage")
        }

        ToggleRow {
            first: true
            text: Tr.tr("Plan limits (5 hours and week)")
            subtext: Tr.tr("Uses the Claude login on this PC (~/.claude/.credentials.json); the token only goes to Anthropic")
            checked: root.cfg.limits !== false
            onToggled: ClaudeConfig.set("limits", checked)
        }

        SelectRow {
            label: Tr.tr("Colour")
            menuItems: root.colourItems
            active: root.colourItems.find(i => i.value === root.cfg.color) ?? root.colourItems[0]
            onSelected: item => ClaudeConfig.set("color", item.value)
        }

        ToggleRow {
            text: Tr.tr("Sessions on the dashboard")
            checked: root.cfg.listSessions !== false
            onToggled: ClaudeConfig.set("listSessions", checked)
        }

        ToggleRow {
            text: Tr.tr("Context %")
            checked: root.cfg.listContext !== false
            onToggled: ClaudeConfig.set("listContext", checked)
        }

        ToggleRow {
            text: Tr.tr("Time")
            checked: root.cfg.listTime !== false
            onToggled: ClaudeConfig.set("listTime", checked)
        }

        ToggleRow {
            last: true
            text: Tr.tr("Background tasks")
            subtext: Tr.tr("Background commands and subagents under each session")
            checked: root.cfg.listBackground !== false
            onToggled: ClaudeConfig.set("listBackground", checked)
        }

        // Projetos escondidos
        SectionHeader {
            text: Tr.tr("Hidden projects")
        }

        StyledText {
            Layout.leftMargin: Tokens.padding.largeIncreased
            visible: root.projects.length === 0
            text: Tr.tr("No project seen yet")
            color: Colours.palette.m3onSurfaceVariant
            font: Tokens.font.body.small
        }

        Repeater {
            model: root.projects

            ToggleRow {
                required property string modelData
                required property int index

                first: index === 0
                last: index === root.projects.length - 1
                text: Tr.tr("Hide %1").arg(modelData)
                subtext: Tr.tr("Nothing from this project shows up or opens by itself")
                checked: root.hidden(modelData)
                onToggled: root.setHidden(modelData, checked)
            }
        }
    }
}
