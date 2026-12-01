import QtQml
import Quickshell

// `HyprlandWorkspace` (Quickshell.Hyprland). `monitor` é um HyprlandMonitor
// (declarado QtObject para não criar dependência circular entre os tipos).
IdentifiedObject {
    property string name
    property bool active: false
    property bool focused: false
    property bool urgent: false
    property bool hasFullscreen: false
    property QtObject monitor: null
    property var lastIpcObject: ({})
    readonly property ObjectModel toplevels: ObjectModel {}

    // Vai para a área de trabalho virtual deste workspace (o HyprBackend só enfileira o
    // pedido na thread das áreas; nada bloqueia dentro do handler que chamou).
    function activate(): void {
        Hyprland.dispatch("workspace " + id);
    }
}
