import QtQuick
import QtQuick.Effects

// `ClippingRectangle` (Quickshell.Widgets): Rectangle que recorta o conteúdo no
// próprio formato arredondado. Os filhos vão para `contentItem`, renderizado numa
// layer e mascarado (MultiEffect) por um retângulo com os mesmos raios.
// contentInsideBorder (padrão): o conteúdo fica dentro da borda; contentUnderBorder:
// o conteúdo passa por baixo da borda, desenhada por cima.
Rectangle {
    id: root

    property bool contentUnderBorder: false
    property bool contentInsideBorder: !contentUnderBorder
    readonly property alias contentItem: content
    default property alias data: content.data

    readonly property real _inset: contentInsideBorder ? border.width : 0

    color: "transparent"

    Item {
        id: content

        anchors.fill: parent
        anchors.margins: root._inset

        layer.enabled: true
        layer.effect: MultiEffect {
            maskEnabled: true
            maskSource: shape
            maskThresholdMin: 0.5
            maskSpreadAtMin: 1
        }
    }

    Item {
        id: shape

        anchors.fill: content
        layer.enabled: true
        visible: false

        Rectangle {
            anchors.fill: parent
            antialiasing: true
            color: "black"
            topLeftRadius: Math.max(0, root.topLeftRadius - root._inset)
            topRightRadius: Math.max(0, root.topRightRadius - root._inset)
            bottomLeftRadius: Math.max(0, root.bottomLeftRadius - root._inset)
            bottomRightRadius: Math.max(0, root.bottomRightRadius - root._inset)
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: root.contentUnderBorder && root.border.width > 0
        color: "transparent"
        antialiasing: true
        border.width: root.border.width
        border.color: root.border.color
        border.pixelAligned: root.border.pixelAligned
        topLeftRadius: root.topLeftRadius
        topRightRadius: root.topRightRadius
        bottomLeftRadius: root.bottomLeftRadius
        bottomRightRadius: root.bottomRightRadius
    }
}
