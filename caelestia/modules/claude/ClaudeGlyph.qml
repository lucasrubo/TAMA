import QtQuick
import qs.components
import qs.services

// Tamashi v2: o asterisco do Claude (✻) girando enquanto ele trabalha (1 volta a cada 1,6 s),
// um ponto amarelo pulsando quando espera você e um check verde quando termina. Desenhado a partir
// do centro exato (o caractere da fonte fica fora do centro e o giro bamboleia). Vem do v1
// (qml/island/ClaudeGlyph.qml). Ver caelestia/PATCHES.md.
Item {
    id: root

    property string status: "working" // working | waiting | done | idle
    property color tint: Claude.tint
    property real size: 16
    property bool spin: true

    readonly property bool starOn: status === "working" || status === "idle"

    implicitWidth: size
    implicitHeight: size

    Item {
        id: star

        anchors.centerIn: parent
        width: root.size
        height: root.size
        visible: opacity > 0
        opacity: root.starOn ? 1 : 0

        Canvas {
            id: petals

            anchors.fill: parent
            antialiasing: true
            onPaint: {
                const ctx = getContext("2d");
                ctx.reset();
                const c = width / 2, r = width / 2;
                // Ponta: uma bolinha de raio b no fim de um cabo que afina até o centro.
                const b = r * 0.2, cy = -r + b, a = 0.45;
                ctx.fillStyle = root.tint;
                for (let k = 0; k < 8; ++k) {
                    ctx.save();
                    ctx.translate(c, c);
                    ctx.rotate(k * Math.PI / 4);
                    ctx.beginPath();
                    // Gota: fina no centro, gordinha e redonda na ponta.
                    ctx.moveTo(0, -r * 0.08);
                    ctx.quadraticCurveTo(b * 0.25, -r * 0.4, b * Math.cos(a), cy + b * Math.sin(a));
                    ctx.arc(0, cy, b, a, Math.PI - a, true);
                    ctx.quadraticCurveTo(-b * 0.25, -r * 0.4, 0, -r * 0.08);
                    ctx.fill();
                    ctx.restore();
                }
            }

            Connections {
                function onTintChanged(): void {
                    petals.requestPaint();
                }

                function onSizeChanged(): void {
                    petals.requestPaint();
                }

                target: root
            }
        }

        RotationAnimator on rotation {
            from: 0
            to: 360
            duration: 1600
            loops: Animation.Infinite
            running: root.spin && root.status === "working" && star.visible
        }

        Behavior on opacity {
            Anim {
                type: Anim.DefaultEffects
            }
        }
    }

    // Esperando você: ponto amarelo pulsando
    Rectangle {
        anchors.centerIn: parent
        width: root.size * 0.6
        height: width
        radius: width / 2
        color: "#f5c84b"
        visible: opacity > 0
        opacity: root.status === "waiting" ? 1 : 0

        SequentialAnimation on scale {
            running: root.status === "waiting"
            loops: Animation.Infinite

            NumberAnimation {
                from: 0.8
                to: 1.1
                duration: 700
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                from: 1.1
                to: 0.8
                duration: 700
                easing.type: Easing.InOutSine
            }
        }

        Behavior on opacity {
            Anim {
                type: Anim.DefaultEffects
            }
        }
    }

    // Pronto: check verde
    Rectangle {
        anchors.centerIn: parent
        width: root.size
        height: width
        radius: width / 2
        color: "#3ccf6e"
        visible: opacity > 0
        opacity: root.status === "done" ? 1 : 0

        MaterialIcon {
            anchors.centerIn: parent
            text: "check"
            color: "#0e0e12"
        }

        Behavior on opacity {
            Anim {
                type: Anim.DefaultEffects
            }
        }
    }
}
