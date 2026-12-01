pragma ComponentBehavior: Bound

// Tamashi v2 (não existe no Caelestia): aba "Notificações" do dashboard. Lista Notifs.notClosed
// (vindas da Central do Windows): clique no cartão = ação (abrir o app), X = dispensar,
// "Limpar tudo" dispensa todas.
import QtQuick
import QtQuick.Layouts
import Quickshell
import Caelestia.Config
import Caelestia.I18n
import Caelestia.State
import qs.components
import qs.components.containers
import qs.components.controls
import qs.services

Item {
    id: root

    readonly property list<NotifData> notifs: Notifs.notClosed

    implicitWidth: 640
    implicitHeight: layout.implicitHeight

    ColumnLayout {
        id: layout

        anchors.left: parent.left
        anchors.right: parent.right
        spacing: Tokens.spacing.small

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Tokens.padding.large
            Layout.rightMargin: Tokens.padding.small
            spacing: Tokens.spacing.small

            StyledText {
                Layout.fillWidth: true
                text: root.notifs.length > 0 ? Tr.trN("%n notification", "%n notifications", root.notifs.length) : Tr.tr("Notifications")
                font: Tokens.font.body.builders.large.weight(Font.Medium).build()
            }

            IconButton {
                type: ButtonBase.Text
                icon: PersistentState.doNotDisturb ? "notifications_off" : "notifications_active"
                onClicked: PersistentState.doNotDisturb = !PersistentState.doNotDisturb
            }

            TextButton {
                visible: root.notifs.length > 0
                type: ButtonBase.Text
                text: Tr.tr("Clear all")
                onClicked: Qt.callLater(() => {
                    for (const n of Notifs.list.slice())
                        n.close();
                })
            }
        }

        StyledText {
            Layout.fillWidth: true
            Layout.topMargin: Tokens.spacing.large
            Layout.bottomMargin: Tokens.spacing.large
            visible: root.notifs.length === 0
            horizontalAlignment: Text.AlignHCenter
            text: Tr.tr("No notifications")
            color: Colours.palette.m3onSurfaceVariant
        }

        StyledFlickable {
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(list.implicitHeight, 480)
            visible: root.notifs.length > 0
            clip: true
            contentHeight: list.implicitHeight
            flickableDirection: Flickable.VerticalFlick

            ColumnLayout {
                id: list

                width: parent.width
                spacing: Tokens.spacing.small

                Repeater {
                    model: root.notifs

                    StyledRect {
                        id: card

                        required property NotifData modelData

                        Layout.fillWidth: true
                        implicitHeight: row.implicitHeight + Tokens.padding.medium * 2
                        radius: Tokens.rounding.large
                        color: Colours.tPalette.m3surfaceContainerHigh

                        StateLayer {
                            radius: card.radius
                            onClicked: {
                                const actions = card.modelData.actions;
                                if (actions.length > 0)
                                    actions[0].invoke();
                            }
                        }

                        RowLayout {
                            id: row

                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.top: parent.top
                            anchors.margins: Tokens.padding.medium
                            spacing: Tokens.spacing.medium

                            // Pede 64 px e reduz com mipmap (pedir no tamanho exibido vinha borrado).
                            Image {
                                Layout.alignment: Qt.AlignTop
                                Layout.preferredWidth: 24
                                Layout.preferredHeight: 24
                                Layout.topMargin: 2
                                source: card.modelData.appIcon ? Quickshell.iconPath(card.modelData.appIcon) : ""
                                sourceSize: Qt.size(64, 64)
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                                mipmap: true
                                asynchronous: true
                                visible: status === Image.Ready
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Tokens.spacing.small

                                    StyledText {
                                        Layout.fillWidth: true
                                        text: card.modelData.appName
                                        elide: Text.ElideRight
                                        color: Colours.palette.m3onSurfaceVariant
                                        font: Tokens.font.body.small
                                    }

                                    StyledText {
                                        text: card.modelData.timeStr
                                        color: Colours.palette.m3onSurfaceVariant
                                        font: Tokens.font.body.small
                                    }
                                }

                                StyledText {
                                    Layout.fillWidth: true
                                    text: card.modelData.summary
                                    elide: Text.ElideRight
                                    font: Tokens.font.body.builders.medium.weight(Font.Medium).build()
                                }

                                StyledText {
                                    Layout.fillWidth: true
                                    visible: text.length > 0
                                    text: card.modelData.body
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                    textFormat: Text.PlainText
                                    color: Colours.palette.m3onSurfaceVariant
                                    font: Tokens.font.body.small
                                }
                            }

                            IconButton {
                                Layout.alignment: Qt.AlignTop
                                type: ButtonBase.Text
                                icon: "close"
                                // Na próxima volta: fechar destrói este cartão.
                                onClicked: Qt.callLater(() => card.modelData.close())
                            }
                        }
                    }
                }
            }
        }
    }
}
