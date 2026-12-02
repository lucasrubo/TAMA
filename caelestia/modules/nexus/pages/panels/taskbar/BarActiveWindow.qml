pragma ComponentBehavior: Bound

import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import qs.modules.nexus.common

PageBase {
    id: root

    title: Tr.tr("Active window")
    isSubPage: true

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        ToggleRow {
            first: true
            // Tamashi v2: a aba ativa é opcional (bar.activeWindow.show)
            text: Tr.trCtx("Show", "taskbar active window")
            subtext: Tr.tr("Show the active window title on the bar")
            checked: Config.bar.activeWindow.show
            onToggled: GlobalConfig.bar.activeWindow.show = checked
        }

        ToggleRow {
            enabled: Config.bar.activeWindow.show
            text: Tr.trCtx("Compact", "taskbar active window layout")
            checked: Config.bar.activeWindow.compact
            onToggled: GlobalConfig.bar.activeWindow.compact = checked
        }

        ToggleRow {
            text: Tr.trCtx("Inverted", "taskbar active window: swap the title and class order")
            checked: Config.bar.activeWindow.inverted
            onToggled: GlobalConfig.bar.activeWindow.inverted = checked
        }

        ToggleRow {
            text: Tr.tr("Show on hover")
            subtext: Tr.tr("Only show the active window title while hovering")
            checked: Config.bar.activeWindow.showOnHover
            onToggled: GlobalConfig.bar.activeWindow.showOnHover = checked
        }

        ToggleRow {
            last: true
            // Tamashi v2: só o hover na aba ativa (bar.popouts.activeWindow); o das workspaces
            // fica em Workspaces → "Windows on hover" (bar.workspaces.windowsOnHover)
            text: Tr.tr("Popout on hover")
            subtext: Tr.tr("Hovering the active window lists its workspace's open windows")
            checked: Config.bar.popouts.activeWindow
            onToggled: GlobalConfig.bar.popouts.activeWindow = checked
        }
    }
}
