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

        // Tamashi v2: "Show on hover" e "Popout on hover" saíram: a aba ativa não abre mais
        // popout; a lista de janelas fica em Workspaces → "Windows on hover"
        ToggleRow {
            last: true
            text: Tr.trCtx("Inverted", "taskbar active window: swap the title and class order")
            checked: Config.bar.activeWindow.inverted
            onToggled: GlobalConfig.bar.activeWindow.inverted = checked
        }
    }
}
