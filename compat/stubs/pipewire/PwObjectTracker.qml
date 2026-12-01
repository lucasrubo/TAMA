import QtQml

// `PwObjectTracker` (Quickshell.Services.Pipewire): mantém os objetos vivos
// (bound). No stub só guarda a lista.
QtObject {
    property list<QtObject> objects: []
}
