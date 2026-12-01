import QtQml

// Stub de `IdleMonitor` (Quickshell.Wayland): nunca fica ocioso (backend com
// GetLastInputInfo na fase 3).
QtObject {
    property bool enabled: true
    property real timeout: 0
    property bool respectInhibitors: true
    readonly property bool isIdle: false
}
