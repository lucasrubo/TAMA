pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.services
import qs.modules.nexus.common

// Tamashi v2: escolha do esquema de cores entre os embutidos (SchemeCatalog). O clique
// grava o scheme.json e o shell inteiro troca na hora. Ver caelestia/PATCHES.md.
PageBase {
    id: root

    title: Tr.tr("Colours")
    isSubPage: true

    GridLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth

        columns: Math.max(1, Math.floor((width + columnSpacing) / (180 + columnSpacing)))
        rowSpacing: Tokens.spacing.medium
        columnSpacing: Tokens.spacing.medium

        Repeater {
            model: SchemeCatalog.schemes

            StyledRect {
                id: card

                required property var modelData
                readonly property var c: modelData.colours
                readonly property bool current: Colours.scheme === modelData.name

                Layout.fillWidth: true
                implicitHeight: 112

                radius: Tokens.rounding.large
                color: `#${c.surfaceContainer}`
                border.width: current ? 2 : 1
                border.color: current ? `#${c.primary}` : Qt.alpha(`#${c.outline}`, 0.4)

                StateLayer {
                    radius: card.radius
                    color: `#${card.c.onSurface}`
                    onClicked: Colours.setScheme(card.modelData.name)
                }

                Row {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.margins: Tokens.padding.large
                    spacing: -8

                    Repeater {
                        model: ["primary", "secondary", "tertiary", "surfaceContainerHighest"]

                        Rectangle {
                            required property string modelData

                            width: 32
                            height: 32
                            radius: 16
                            color: `#${card.c[modelData]}`
                            border.width: 2
                            border.color: `#${card.c.surfaceContainer}`
                        }
                    }
                }

                MaterialIcon {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: Tokens.padding.large
                    visible: card.current
                    text: "check_circle"
                    fill: 1
                    color: `#${card.c.primary}`
                }

                StyledText {
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.margins: Tokens.padding.large
                    text: card.modelData.label
                    color: `#${card.c.onSurface}`
                    font: Tokens.font.title.small
                }
            }
        }
    }
}
