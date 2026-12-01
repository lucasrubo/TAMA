pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import qs.components.controls
import qs.modules.nexus.common

PageBase {
    id: root

    title: Tr.tr("Workspaces")
    isSubPage: true

    // Tamashi v2: onde as workspaces ficam na barra (bar.workspaces.alignment)
    readonly property list<MenuItem> alignItems: [
        MenuItem {
            text: Tr.trCtx("Top", "bar workspaces position")
            value: "top"
        },
        MenuItem {
            text: Tr.trCtx("Center", "bar workspaces position")
            value: "center"
        },
        MenuItem {
            text: Tr.trCtx("Bottom", "bar workspaces position")
            value: "bottom"
        }
    ]

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        SelectRow {
            first: true
            label: Tr.trCtx("Position", "bar workspaces")
            subtext: Tr.tr("Where the workspaces sit on the bar")
            menuItems: root.alignItems
            active: root.alignItems.find(i => i.value === Config.bar.workspaces.alignment) ?? root.alignItems[1]
            onSelected: item => GlobalConfig.bar.workspaces.alignment = item.value
        }

        ToggleRow {
            text: Tr.trCtx("Background", "bar workspaces: draw the pill behind the workspaces")
            checked: Config.bar.workspaces.background
            onToggled: GlobalConfig.bar.workspaces.background = checked
        }

        ToggleRow {
            text: Tr.trCtx("Windows on hover", "bar workspaces")
            subtext: Tr.tr("Hovering the workspaces lists the active workspace's open windows")
            checked: Config.bar.workspaces.windowsOnHover
            onToggled: GlobalConfig.bar.workspaces.windowsOnHover = checked
        }

        StepperRow {
            // TRANSLATORS: the number of workspaces shown on the bar
            label: Tr.trCtx("Shown", "bar workspaces")
            subtext: Tr.tr("Number of workspaces displayed")
            value: Config.bar.workspaces.shown
            from: 1
            to: 20
            stepSize: 1
            onMoved: v => GlobalConfig.bar.workspaces.shown = v
        }

        ToggleRow {
            text: Tr.trCtx("Active indicator", "bar workspaces")
            checked: Config.bar.workspaces.activeIndicator
            onToggled: GlobalConfig.bar.workspaces.activeIndicator = checked
        }

        ToggleRow {
            text: Tr.trCtx("Active trail", "bar workspaces")
            checked: Config.bar.workspaces.activeTrail
            onToggled: GlobalConfig.bar.workspaces.activeTrail = checked
        }

        ToggleRow {
            text: Tr.trCtx("Occupied background", "bar workspaces")
            checked: Config.bar.workspaces.occupiedBg
            onToggled: GlobalConfig.bar.workspaces.occupiedBg = checked
        }

        ToggleRow {
            text: Tr.trCtx("Show unoccupied", "bar workspaces")
            subtext: Tr.tr("Show workspaces that are inactive and empty")
            checked: Config.bar.workspaces.showUnoccupied
            onToggled: GlobalConfig.bar.workspaces.showUnoccupied = checked
        }

        ToggleRow {
            text: Tr.trCtx("Per monitor", "bar workspaces")
            subtext: Tr.tr("Hide workspaces not on the current monitor")
            checked: Config.bar.workspaces.perMonitor
            onToggled: GlobalConfig.bar.workspaces.perMonitor = checked
        }

        ToggleRow {
            text: Tr.trCtx("Show windows", "bar workspaces")
            subtext: Tr.tr("Show icons of open windows on each workspace")
            checked: Config.bar.workspaces.showWindows
            onToggled: GlobalConfig.bar.workspaces.showWindows = checked
        }

        ToggleRow {
            text: Tr.trCtx("Windows on special workspaces", "bar workspaces")
            checked: Config.bar.workspaces.showWindowsOnSpecialWorkspaces
            onToggled: GlobalConfig.bar.workspaces.showWindowsOnSpecialWorkspaces = checked
        }

        StepperRow {
            last: true
            // TRANSLATORS: maximum number of window icons shown per workspace
            label: Tr.trCtx("Max window icons", "bar workspaces")
            value: Config.bar.workspaces.maxWindowIcons
            from: 0
            to: 20
            stepSize: 1
            onMoved: v => GlobalConfig.bar.workspaces.maxWindowIcons = v
        }
    }
}
