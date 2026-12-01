import QtQuick

// `ClippingWrapperRectangle` (Quickshell.Widgets): ClippingRectangle com um único filho e margens. O manager fica no contentItem (recortado), então o filho é o primeiro item do conteúdo.
ClippingRectangle {
    id: root

    property alias child: manager.child
    property alias margin: manager.margin
    property alias extraMargin: manager.extraMargin
    property alias topMargin: manager.topMargin
    property alias bottomMargin: manager.bottomMargin
    property alias leftMargin: manager.leftMargin
    property alias rightMargin: manager.rightMargin
    property alias resizeChild: manager.resizeChild

    implicitWidth: manager.implicitWidth
    implicitHeight: manager.implicitHeight

    MarginWrapperManager {
        id: manager
    }
}
