import QtQuick
import M3Shapes
import Caelestia.Config
import qs.components
import qs.services

// Tamashi v2: o status de uma sessão do Claude numa forma do Material que se transforma, como as
// workspaces da barra e vazada (só o contorno): losango de borda branca trabalhando, quadrado
// amarelo esperando você, círculo verde quando termina e losango apagado parada.
// Ver caelestia/PATCHES.md.
Item {
    id: root

    property string status: "working" // working | waiting | done | idle
    property real size: 12

    readonly property color colour: {
        switch (status) {
        case "waiting":
            return "#f5c84b";
        case "done":
            return "#3ccf6e";
        case "idle":
            return Colours.layer(Colours.palette.m3outlineVariant, 2);
        default:
            return "#ffffff";
        }
    }

    implicitWidth: size
    implicitHeight: size

    MaterialShape {
        anchors.centerIn: parent
        implicitSize: root.size
        color: "transparent"
        strokeColor: root.colour
        strokeWidth: 1.5
        shape: {
            switch (root.status) {
            case "waiting":
                return MaterialShape.Square;
            case "done":
                return MaterialShape.Circle;
            default:
                return MaterialShape.Diamond;
            }
        }

        animationEasing: Tokens.anim.expressiveDefaultSpatial
        animationDuration: Tokens.anim.durations.expressiveDefaultSpatial

        Behavior on strokeColor {
            CAnim {}
        }
    }
}
