import QtQml

// Stub de `PamContext` (Quickshell.Services.Pam). Só o lock do Caelestia usa, e
// ele não é carregado no v2 (o bloqueio é o do Windows); start() falha na hora.
QtObject {
    property bool active: false
    property string config: "login"
    property string configDirectory: "/etc/pam.d"
    property string user: ""
    readonly property string message: ""
    readonly property bool messageIsError: false
    readonly property bool responseRequired: false
    readonly property bool responseVisible: false

    signal completed(result: int)
    signal error(error: int)
    signal pamMessage

    function start(): bool {
        error(PamError.StartFailed);
        return false;
    }

    function abort(): void {
        active = false;
    }

    function respond(response: string): void {
    }
}
