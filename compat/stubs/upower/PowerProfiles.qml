pragma Singleton

import QtQml
import Quickshell

// Stub do singleton `PowerProfiles` (Quickshell.Services.UPower): perfil
// Balanced, sem Performance. Backend real (planos de energia do Windows) na fase 3.
Singleton {
    property int profile: PowerProfile.Balanced
    readonly property bool hasPerformanceProfile: false
    readonly property int degradationReason: PerformanceDegradationReason.None
    readonly property list<var> holds: []
}
