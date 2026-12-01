import QtQuick
import QtQuick.Layouts
import Quickshell.Widgets
import Caelestia.Config
import qs.components
import qs.services
import qs.utils

Item {
    id: root

    required property PopoutState popouts

    // Tamashi v2: endereço da linha do primeiro clique. O focuswindow do 1o clique pode reordenar
    // a lista antes do 2o, então o duplo clique usa o endereço capturado, não a linha sob o mouse.
    property string clickedAddress: ""

    readonly property var windows: Hypr.focusedWorkspace?.toplevels.values ?? []

    implicitWidth: windows.length > 0 ? Tokens.sizes.bar.windowPreviewSize : -Tokens.padding.extraLargeIncreased
    implicitHeight: child.implicitHeight

    Column {
        id: child

        anchors.centerIn: parent
        width: parent.width
        spacing: Tokens.spacing.small

        Repeater {
            model: root.windows

            StyledRect {
                id: row

                required property var modelData
                readonly property bool active: modelData.address === Hypr.activeToplevel?.address
                readonly property bool minimized: modelData.lastIpcObject.hidden ?? false

                width: child.width
                implicitHeight: rowLayout.implicitHeight + Tokens.padding.small * 2
                radius: Tokens.rounding.medium
                color: active ? Colours.palette.m3secondaryContainer : "transparent"

                StateLayer {
                    radius: row.radius
                    onClicked: {
                        root.clickedAddress = row.modelData.lastIpcObject.address;
                        Hypr.dispatch(`focuswindow address:${root.clickedAddress}`);
                    }
                    onDoubleClicked: {
                        const addr = root.clickedAddress || row.modelData.lastIpcObject.address;
                        root.clickedAddress = "";
                        Hypr.dispatch(`focusalone address:${addr}`);
                    }
                }

                // Botão do meio fecha a janela (como na barra do Windows); o direito alterna
                // flutuante/encaixada. O clique esquerdo passa para o StateLayer.
                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.MiddleButton | Qt.RightButton
                    onClicked: mouse => {
                        const addr = row.modelData.lastIpcObject.address;
                        if (mouse.button === Qt.MiddleButton)
                            Hypr.dispatch(`killwindow address:${addr}`);
                        else
                            Hypr.dispatch(`togglefloating address:${addr}`);
                    }
                }

                RowLayout {
                    id: rowLayout

                    anchors.fill: parent
                    anchors.leftMargin: Tokens.padding.small
                    anchors.rightMargin: Tokens.padding.small
                    spacing: Tokens.spacing.medium

                    // Tamashi v2: Image pedindo 64 px e reduzindo com mipmap (nítido); o
                    // IconImage pedia no tamanho exibido e o Windows devolvia ícone borrado.
                    Image {
                        asynchronous: true
                        Layout.alignment: Qt.AlignVCenter
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 20
                        sourceSize: Qt.size(64, 64)
                        fillMode: Image.PreserveAspectFit
                        smooth: true
                        mipmap: true
                        opacity: row.minimized ? 0.5 : 1
                        // Ícone da própria janela (o mesmo da barra do Windows), pelo HWND.
                        source: `image://appicon/${parseInt(String(row.modelData.lastIpcObject.address ?? "0").replace("0x", ""), 16)}`
                    }

                    StyledText {
                        id: titleText

                        Layout.fillWidth: true
                        text: row.modelData.title
                        font: Tokens.font.body.medium
                        color: row.active ? Colours.palette.m3onSecondaryContainer : (row.minimized ? Colours.palette.m3onSurfaceVariant : Colours.palette.m3onSurface)
                        elide: Text.ElideRight
                    }

                    Item {
                        implicitWidth: minIcon.implicitHeight + Tokens.padding.small
                        implicitHeight: minIcon.implicitHeight + Tokens.padding.small
                        visible: !row.minimized

                        Layout.alignment: Qt.AlignVCenter

                        StateLayer {
                            radius: Tokens.rounding.large
                            onClicked: Hypr.dispatch(`minimizewindow address:${row.modelData.lastIpcObject.address}`)
                        }

                        MaterialIcon {
                            id: minIcon

                            anchors.centerIn: parent
                            text: "minimize"
                            color: row.active ? Colours.palette.m3onSecondaryContainer : Colours.palette.m3onSurfaceVariant
                            fontStyle: Tokens.font.icon.large
                        }
                    }
                }
            }
        }
    }
}
