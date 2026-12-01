pragma Singleton

import QtQml
import Quickshell

// Stub do singleton `UPower` (Quickshell.Services.UPower): sem bateria, na
// tomada. Backend real (GetSystemPowerStatus) na fase 3.
Singleton {
    readonly property UPowerDevice displayDevice: UPowerDevice {}
    readonly property ObjectModel devices: ObjectModel {}
    readonly property bool onBattery: false
}
