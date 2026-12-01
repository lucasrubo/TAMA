import QtQml

// `QsMenuEntry` (Quickshell): item de menu. Sem backend de menus ainda (fase 3).
QsMenuHandle {
    property bool enabled: true
    property string text
    property string icon
    property bool isSeparator: false
    property int buttonType: QsMenuButtonType.None
    property int checkState: Qt.Unchecked
    property bool hasChildren: false

    signal triggered

    function display(parentWindow: QtObject, relativeX: int, relativeY: int): void {
    }
}
