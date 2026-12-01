import QtQuick

// `WrapperMouseArea` (Quickshell.Widgets): MouseArea com um único filho e margens (MarginWrapperManager).
MouseArea {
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
