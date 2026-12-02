pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import qs.components.controls
import qs.modules.nexus.common

PageBase {
    id: root

    title: Tr.tr("Clock")
    isSubPage: true

    // Tamashi v2: onde o relógio fica na barra (bar.clock.alignment)
    readonly property list<MenuItem> alignItems: [
        MenuItem {
            text: Tr.trCtx("Top", "bar clock position")
            value: "top"
        },
        MenuItem {
            text: Tr.trCtx("Center", "bar clock position")
            value: "center"
        },
        MenuItem {
            text: Tr.trCtx("Bottom", "bar clock position")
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
            label: Tr.trCtx("Position", "bar clock")
            subtext: Tr.tr("Where the clock sits on the bar")
            menuItems: root.alignItems
            active: root.alignItems.find(i => i.value === Config.bar.clock.alignment) ?? root.alignItems[2]
            onSelected: item => GlobalConfig.bar.clock.alignment = item.value
        }

        ToggleRow {
            text: Tr.trCtx("Background", "taskbar clock: draw a background behind the clock")
            checked: Config.bar.clock.background
            onToggled: GlobalConfig.bar.clock.background = checked
        }

        ToggleRow {
            text: Tr.tr("Show date")
            checked: Config.bar.clock.showDate
            onToggled: GlobalConfig.bar.clock.showDate = checked
        }

        ToggleRow {
            text: Tr.tr("Show icon")
            checked: Config.bar.clock.showIcon
            onToggled: GlobalConfig.bar.clock.showIcon = checked
        }

        ToggleRow {
            text: Tr.tr("Show seconds")
            checked: Config.bar.clock.showSeconds
            onToggled: GlobalConfig.bar.clock.showSeconds = checked
        }

        ToggleRow {
            last: true
            // Tamashi v2: bar.clock.calendarOnHover
            text: Tr.tr("Calendar on hover")
            subtext: Tr.tr("Hovering the clock shows the calendar")
            checked: Config.bar.clock.calendarOnHover
            onToggled: GlobalConfig.bar.clock.calendarOnHover = checked
        }
    }
}
