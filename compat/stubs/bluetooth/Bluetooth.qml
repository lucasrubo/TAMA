pragma Singleton

import QtQml
import Quickshell

// Stub do singleton `Bluetooth` (Quickshell.Bluetooth): nenhum adaptador nem
// dispositivo. Backend real (Windows.Devices.Bluetooth) na fase 3.
Singleton {
    readonly property ObjectModel adapters: ObjectModel {}
    readonly property ObjectModel devices: ObjectModel {}
    readonly property BluetoothAdapter defaultAdapter: null
}
