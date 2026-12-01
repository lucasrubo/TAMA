import QtQml

// `BluetoothDevice` (Quickshell.Bluetooth).
QtObject {
    readonly property string dbusPath: ""
    readonly property string address: ""
    readonly property string deviceName: ""
    property string name
    readonly property QtObject adapter: null
    property bool connected: false
    readonly property bool paired: false
    readonly property bool bonded: false
    readonly property bool pairing: false
    property bool trusted: false
    property bool blocked: false
    property bool wakeAllowed: false
    readonly property int state: BluetoothDeviceState.Disconnected
    readonly property real battery: 0
    readonly property bool batteryAvailable: false
    readonly property string icon: ""

    function connect(): void {
    }

    function disconnect(): void {
    }

    function pair(): void {
    }

    function cancelPair(): void {
    }

    function forget(): void {
    }
}
