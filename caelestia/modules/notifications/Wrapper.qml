import QtQuick
import qs.components

Item {
    id: root

    required property ScreenState screenState
    required property Item sidebarPanel
    property alias osdPanel: content.osdPanel
    property alias sessionPanel: content.sessionPanel
    property alias utilitiesPanel: content.utilitiesPanel

    visible: height > 0
    anchors.topMargin: -5
    // Tamashi: no meio do topo, só a largura dos popups (no Caelestia acompanhava a sidebar).
    implicitWidth: content.implicitWidth
    // Tamashi: o Content começa 5 px abaixo (topMargin), então a altura soma esses 5 px; sem
    // isso a lista ficava 5 px mais baixa que o cartão e cortava o fundo.
    implicitHeight: content.implicitHeight > 0 ? content.implicitHeight - anchors.topMargin : 0

    Content {
        id: content

        anchors.topMargin: -root.anchors.topMargin
        screenState: root.screenState
    }
}
