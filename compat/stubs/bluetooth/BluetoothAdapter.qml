import QtQml
import Quickshell

// `BluetoothAdapter` (Quickshell.Bluetooth).
QtObject {
    readonly property string dbusPath: ""
    readonly property string adapterId: ""
    property string name
    property bool enabled: false
    readonly property int state: BluetoothAdapterState.Disabled
    property bool discoverable: false
    property int discoverableTimeout: 0
    property bool discovering: false
    property bool pairable: false
    property int pairableTimeout: 0
    readonly property ObjectModel devices: ObjectModel {}
}
