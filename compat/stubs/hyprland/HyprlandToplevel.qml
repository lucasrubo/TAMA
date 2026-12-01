import QtQml

// `HyprlandToplevel` (Quickshell.Hyprland): uma janela do Windows. Criado e preenchido pelo
// Hyprland.qml a partir do HyprBackend: `address` = HWND em hex sem "0x"; `lastIpcObject`
// = o mapa do IPC do Hyprland (address com "0x", class, title, at, size, fullscreen...).
QtObject {
    property string address
    property QtObject handle: null
    property QtObject wayland: null
    property string title
    property HyprlandWorkspace workspace: null
    property HyprlandMonitor monitor: null
    property var lastIpcObject: ({})
    property bool activated: false
    property bool urgent: false
}
