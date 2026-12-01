import QtQml

// Stub de `IdleInhibitor` (Quickshell.Wayland): ainda não impede a suspensão
// (backend com SetThreadExecutionState na fase 3).
QtObject {
    property bool enabled: false
    property QtObject window: null
}
