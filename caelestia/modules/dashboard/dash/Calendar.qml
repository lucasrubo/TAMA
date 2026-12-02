pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import M3Shapes
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.components.controls
import qs.components.effects
import qs.services

CustomMouseArea {
    id: root

    required property ScreenState screenState

    // Tamashi v2: eventos locais (CalendarEvents). Os dias com evento ganham um ponto; com
    // showEvents, clicar num dia escolhe o dia e a lista embaixo mostra, cria e apaga eventos.
    property bool showEvents: false
    property date selectedDate: new Date()

    property date currentDate: screenState.dashboardDate
    readonly property int currMonth: currentDate.getMonth()
    readonly property int currYear: currentDate.getFullYear()
    readonly property int nonAnimCurrMonth: screenState.dashboardDate.getMonth()
    readonly property int nonAnimCurrYear: screenState.dashboardDate.getFullYear()

    readonly property int animDirection: screenState.dashboardDate > currentDate ? -1 : 1
    property real animTranslate
    property real animOpacity: 1

    function onWheel(event: WheelEvent): void {
        if (event.angleDelta.y > 0)
            screenState.dashboardDate = new Date(nonAnimCurrYear, nonAnimCurrMonth - 1, 1);
        else if (event.angleDelta.y < 0)
            screenState.dashboardDate = new Date(nonAnimCurrYear, nonAnimCurrMonth + 1, 1);
    }

    anchors.left: parent.left
    anchors.right: parent.right
    implicitHeight: inner.implicitHeight + inner.anchors.margins * 2

    acceptedButtons: Qt.MiddleButton
    onClicked: root.screenState.dashboardDate = new Date()

    Anim {
        id: trOutAnim

        running: false
        target: root
        property: "animTranslate"
        to: root.Tokens.padding.extraLarge * root.animDirection
        type: Anim.FastSpatial
    }

    Behavior on currentDate {
        SequentialAnimation {
            ParallelAnimation {
                ScriptAction {
                    script: Qt.callLater(() => trOutAnim.start())
                }
                Anim {
                    target: root
                    property: "animOpacity"
                    to: 0
                    type: Anim.FastEffects
                }
            }
            ScriptAction {
                script: {
                    trOutAnim.complete();
                    root.animTranslate = root.Tokens.padding.extraLarge * -root.animDirection;
                }
            }
            PropertyAction {}
            ParallelAnimation {
                Anim {
                    target: root
                    property: "animTranslate"
                    to: 0
                    type: Anim.DefaultSpatial
                }
                Anim {
                    target: root
                    property: "animOpacity"
                    to: 1
                    type: Anim.DefaultEffects
                }
            }
        }
    }

    ColumnLayout {
        id: inner

        anchors.fill: parent
        anchors.margins: Tokens.padding.large
        spacing: Tokens.spacing.extraSmall

        RowLayout {
            id: monthNavigationRow

            Layout.fillWidth: true
            spacing: Tokens.spacing.extraSmall

            IconButton {
                isRound: true
                icon: "chevron_left"
                type: IconButton.Text
                font: Tokens.font.icon.builders.small.weight(Font.Bold).build()
                padding: Tokens.padding.small
                onClicked: root.screenState.dashboardDate = new Date(root.nonAnimCurrYear, root.nonAnimCurrMonth - 1, 1)
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                implicitWidth: monthYearDisplay.implicitWidth + Tokens.padding.large * 2
                implicitHeight: monthYearDisplay.implicitHeight + Tokens.padding.extraSmall * 2

                StateLayer {
                    color: Colours.palette.m3primary
                    radius: pressed ? Tokens.rounding.small : height / 2
                    disabled: {
                        const now = new Date();
                        return root.nonAnimCurrMonth === now.getMonth() && root.nonAnimCurrYear === now.getFullYear();
                    }
                    onClicked: root.screenState.dashboardDate = new Date()

                    Behavior on radius {
                        Anim {
                            type: Anim.DefaultEffects
                        }
                    }
                }

                StyledText {
                    id: monthYearDisplay

                    opacity: root.animOpacity
                    transform: Translate {
                        x: root.animTranslate
                    }

                    anchors.centerIn: parent
                    text: grid.title
                    color: Colours.palette.m3primary
                    font: Tokens.font.title.builders.small.capitalisation(Font.Capitalize).build()
                }
            }

            IconButton {
                isRound: true
                icon: "chevron_right"
                type: IconButton.Text
                font: Tokens.font.icon.builders.small.weight(Font.Bold).build()
                padding: Tokens.padding.small
                onClicked: root.screenState.dashboardDate = new Date(root.nonAnimCurrYear, root.nonAnimCurrMonth + 1, 1)
            }
        }

        DayOfWeekRow {
            id: daysRow

            Layout.fillWidth: true
            locale: grid.locale

            delegate: StyledText {
                required property var model

                horizontalAlignment: Text.AlignHCenter
                text: model.shortName
                font: Tokens.font.body.builders.small.weight(Font.Medium).build()
                color: (model.day === 0 || model.day === 6) ? Colours.palette.m3tertiary : Colours.palette.m3onSurface
            }
        }

        Item {
            Layout.fillWidth: true
            implicitHeight: grid.implicitHeight

            opacity: root.animOpacity
            transform: Translate {
                x: root.animTranslate
            }

            MonthGrid {
                id: grid

                month: root.currMonth
                year: root.currYear

                anchors.fill: parent

                spacing: 3
                locale: Tr.locale

                delegate: Item {
                    id: dayItem

                    required property var model
                    readonly property string key: CalendarEvents.keyFor(model.date)
                    readonly property bool hasEvents: CalendarEvents.events.some(e => e.date === key)
                    readonly property bool selected: root.showEvents && !model.today && key === CalendarEvents.keyFor(root.selectedDate)

                    implicitWidth: implicitHeight
                    implicitHeight: text.implicitHeight + Tokens.padding.small

                    // Tamashi v2: dia escolhido (o de hoje já tem o indicador)
                    StyledRect {
                        anchors.centerIn: parent
                        implicitWidth: Math.max(parent.width, parent.height)
                        implicitHeight: implicitWidth
                        radius: Tokens.rounding.full
                        color: "transparent"
                        border.width: 1
                        border.color: Colours.palette.m3primary
                        visible: dayItem.selected
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: root.showEvents
                        cursorShape: Qt.PointingHandCursor
                        onClicked: root.selectedDate = dayItem.model.date
                    }

                    // Tamashi v2: ponto nos dias com evento
                    StyledRect {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.bottom: parent.bottom
                        anchors.bottomMargin: -1
                        implicitWidth: 4
                        implicitHeight: 4
                        radius: Tokens.rounding.full
                        color: dayItem.model.today ? Colours.palette.m3onPrimary : Colours.palette.m3primary
                        visible: dayItem.hasEvents
                        opacity: dayItem.model.month === grid.month ? 1 : 0.4
                    }

                    StyledText {
                        id: text

                        anchors.centerIn: parent

                        horizontalAlignment: Text.AlignHCenter
                        text: grid.locale.toString(dayItem.model.day)
                        color: {
                            const dayOfWeek = dayItem.model.date.getDay();
                            if (dayOfWeek === 0 || dayOfWeek === 6)
                                return Colours.palette.m3tertiary;

                            return Colours.palette.m3onSurfaceVariant;
                        }
                        opacity: dayItem.model.today || dayItem.model.month === grid.month ? 1 : 0.4
                        font: Tokens.font.body.small
                    }
                }
            }

            MaterialShape {
                id: todayIndicator

                readonly property Item todayItem: grid.contentItem.children.find(c => c.model.today) ?? null
                property Item today

                onTodayItemChanged: {
                    if (todayItem)
                        today = todayItem;
                }

                x: today ? today.x + (today.width - implicitWidth) / 2 : 0
                y: today ? today.y - Tokens.padding.extraSmall - 1 : 0

                implicitSize: today ? Math.max(today.implicitWidth, today.implicitHeight) + Tokens.padding.extraSmall * 2 : 0
                shape: MaterialShape.Sunny

                clip: true
                color: Colours.palette.m3primary

                opacity: todayItem ? 1 : 0

                Colouriser {
                    x: -todayIndicator.x
                    y: -todayIndicator.y

                    implicitWidth: grid.width
                    implicitHeight: grid.height

                    source: grid
                    sourceColor: Colours.palette.m3onSurface
                    colorizationColor: Colours.palette.m3onPrimary
                }
            }
        }

        // Tamashi v2: eventos do dia escolhido (CalendarEvents)
        Loader {
            Layout.fillWidth: true
            Layout.topMargin: Tokens.spacing.small
            active: root.showEvents
            visible: active

            sourceComponent: ColumnLayout {
                id: eventsColumn

                spacing: Tokens.spacing.small

                readonly property var dayEvents: {
                    CalendarEvents.events; // reavalia quando a lista muda
                    return CalendarEvents.eventsOn(root.selectedDate);
                }

                function addEvent(): void {
                    if (!titleField.text.trim())
                        return;
                    CalendarEvents.add(root.selectedDate, timeField.valid ? timeField.text : "", titleField.text);
                    titleField.text = "";
                    timeField.text = "";
                }

                StyledRect {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Colours.palette.m3outlineVariant
                }

                StyledText {
                    Layout.fillWidth: true
                    text: root.selectedDate.toLocaleDateString(Tr.locale, "dddd, d MMMM")
                    color: Colours.palette.m3primary
                    font: Tokens.font.body.builders.small.weight(Font.Medium).capitalisation(Font.Capitalize).build()
                    elide: Text.ElideRight
                }

                StyledText {
                    Layout.fillWidth: true
                    visible: eventsColumn.dayEvents.length === 0
                    text: Tr.tr("No events")
                    color: Colours.palette.m3outline
                    font: Tokens.font.body.small
                }

                Repeater {
                    model: eventsColumn.dayEvents

                    RowLayout {
                        id: eventRow

                        required property var modelData

                        Layout.fillWidth: true
                        spacing: Tokens.spacing.small

                        StyledText {
                            text: eventRow.modelData.time || Tr.trCtx("All day", "calendar event without a time")
                            color: Colours.palette.m3tertiary
                            font: Tokens.font.label.small
                        }

                        StyledText {
                            Layout.fillWidth: true
                            text: eventRow.modelData.title
                            font: Tokens.font.body.small
                            elide: Text.ElideRight
                        }

                        IconButton {
                            icon: "delete"
                            type: IconButton.Text
                            padding: Tokens.padding.extraSmall
                            onClicked: CalendarEvents.remove(eventRow.modelData.id)
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Tokens.spacing.small

                    StyledTextField {
                        id: timeField

                        Layout.preferredWidth: 72
                        verticalPadding: Tokens.padding.small
                        horizontalPadding: Tokens.padding.medium
                        placeholderText: "HH:mm"
                        validate: /^([01]?\d|2[0-3]):[0-5]\d$/
                        isError: !valid
                        onAccepted: titleField.forceActiveFocus()
                    }

                    StyledTextField {
                        id: titleField

                        Layout.fillWidth: true
                        verticalPadding: Tokens.padding.small
                        horizontalPadding: Tokens.padding.medium
                        placeholderText: Tr.tr("New event")
                        onAccepted: eventsColumn.addEvent()
                    }

                    IconButton {
                        icon: "add"
                        type: IconButton.Tonal
                        disabled: !titleField.text.trim()
                        onClicked: eventsColumn.addEvent()
                    }
                }
            }
        }
    }
}
