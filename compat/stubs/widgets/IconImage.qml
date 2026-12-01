import QtQuick

// `IconImage` (Quickshell.Widgets): Image quadrada que carrega o ícone no tamanho
// exibido. `implicitSize` define largura e altura implícitas; `actualSize` é o
// lado efetivo (menor dimensão).
Item {
    id: root

    property real implicitSize: 0
    readonly property real actualSize: Math.min(width, height)
    property alias source: image.source
    property alias asynchronous: image.asynchronous
    property alias mipmap: image.mipmap
    property alias status: image.status
    readonly property alias backer: image

    implicitWidth: implicitSize
    implicitHeight: implicitSize

    Image {
        id: image

        anchors.fill: parent
        fillMode: Image.PreserveAspectFit
        smooth: root.smooth
        sourceSize.width: root.actualSize
        sourceSize.height: root.actualSize
    }
}
