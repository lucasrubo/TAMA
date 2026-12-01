import QtQml

// `UPowerDevice` (Quickshell.Services.UPower). Valores neutros: nada presente.
QtObject {
    readonly property int type: UPowerDeviceType.Unknown
    readonly property bool powerSupply: false
    readonly property real energy: 0
    readonly property real energyCapacity: 0
    readonly property real changeRate: 0
    readonly property real timeToEmpty: 0
    readonly property real timeToFull: 0
    readonly property real percentage: 0
    readonly property bool isPresent: false
    readonly property int state: UPowerDeviceState.Unknown
    readonly property real healthPercentage: 0
    readonly property bool healthSupported: false
    readonly property string iconName: ""
    readonly property bool isLaptopBattery: false
    readonly property string nativePath: ""
    readonly property string model: ""
    readonly property bool ready: false
}
