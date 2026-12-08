import QtQuick
import QtQuick.Shapes
import Caelestia
import qs.services

// Tamashi v2: o logo é um fantasminha com gradiente mesh animado (rosa pastel, azul céu,
// azul médio, cinza-azulado e azul bem escuro), que balança, pisca e olha para o mouse.
// Substitui o logo do Caelestia em todo lugar que usa `Logo` (ver caelestia/PATCHES.md).
Item {
    id: root

    readonly property real designWidth: 231
    readonly property real designHeight: 289

    // Mantidas por compatibilidade (User.qml e Fetch.qml as definem); o fantasma tem cores próprias.
    property color topColour: Colours.palette.m3primary
    property color bottomColour: Colours.palette.m3onSurface

    // As 5 cores do gradiente mesh, do mais claro ao mais escuro. Padrão: as do fantasma do TAMA;
    // o Claude na barra troca por laranja / amarelo / verde (ActiveWindow.qml). Troca animada.
    property list<color> meshColours: ["#FFB3D9", "#87CEEB", "#4A90E2", "#2C3E50", "#1A1A2E"]

    // Velocidade do gradiente (1 = normal); o Claude trabalhando na barra acelera.
    property real meshSpeed: 1

    readonly property bool animating: visible

    property real eyeX: 0
    property real eyeY: 0
    property real eyeRy: 30

    implicitWidth: designWidth
    implicitHeight: designHeight

    Behavior on eyeX {
        SpringAnimation {
            spring: 3
            damping: 0.35
        }
    }

    Behavior on eyeY {
        SpringAnimation {
            spring: 3
            damping: 0.35
        }
    }

    // Olhos seguem o cursor (posição global; o mouse quase nunca está sobre o logo).
    Timer {
        interval: 50
        repeat: true
        running: root.animating
        onTriggered: {
            const c = root.mapToGlobal(root.width / 2, root.height / 2);
            const p = CUtils.cursorPos();
            const k = 0.08;
            const m = 8;
            root.eyeX = Math.max(-m, Math.min(m, (p.x - c.x) * k));
            root.eyeY = Math.max(-m, Math.min(m, (p.y - c.y) * k));
        }
    }

    // Piscada a cada 3 s.
    SequentialAnimation {
        running: root.animating
        loops: Animation.Infinite

        PauseAnimation {
            duration: 2700
        }
        NumberAnimation {
            target: root
            property: "eyeRy"
            to: 3
            duration: 150
            easing.type: Easing.InOutSine
        }
        NumberAnimation {
            target: root
            property: "eyeRy"
            to: 30
            duration: 150
            easing.type: Easing.InOutSine
        }
    }

    Item {
        id: body

        anchors.centerIn: parent
        width: root.designWidth
        height: root.designHeight
        scale: Math.min(root.width / width, root.height / height) / 1.08 // cabe com o esticão

        property real bob: 0 // 0..1..0 em 2,8 s

        transform: [
            Scale {
                origin.x: body.width / 2
                origin.y: 0
                yScale: 1 + 0.08 * body.bob
            },
            Translate {
                y: -8 * body.bob
            }
        ]

        SequentialAnimation on bob {
            running: root.animating
            loops: Animation.Infinite

            NumberAnimation {
                from: 0
                to: 1
                duration: 1400
                easing.type: Easing.InOutSine
            }
            NumberAnimation {
                from: 1
                to: 0
                duration: 1400
                easing.type: Easing.InOutSine
            }
        }

        Shape {
            id: ghostShape

            anchors.fill: parent
            preferredRendererType: Shape.CurveRenderer

            ShapePath {
                fillColor: "white"
                strokeColor: "transparent"

                PathSvg {
                    path: "M230.809 115.385V249.411C230.809 269.923 214.985 287.282 194.495 288.411C184.544 288.949 175.364 285.718 168.26 280C159.746 273.154 147.769 273.461 139.178 280.23C132.638 285.384 124.381 288.462 115.379 288.462C106.377 288.462 98.1451 285.384 91.6055 280.23C82.912 273.385 70.9353 273.385 62.2415 280.23C55.7532 285.334 47.598 288.411 38.7246 288.462C17.4132 288.615 0 270.667 0 249.359V115.385C0 51.6667 51.6756 0 115.404 0C179.134 0 230.809 51.6667 230.809 115.385Z"
                }
            }
        }

        // A forma vira textura (máscara do shader); o layer de um item invisível às vezes
        // não era gerado e o corpo sumia.
        ShaderEffectSource {
            id: ghostMask

            anchors.fill: parent
            sourceItem: ghostShape
            hideSource: true
            visible: false
        }

        ShaderEffect {
            id: mesh

            anchors.fill: parent

            property var mask: ghostMask
            property real time: 0
            // rosa pastel, azul céu, azul médio, cinza-azulado escuro, azul bem escuro (padrão)
            property color c0: root.meshColours[0]
            property color c1: root.meshColours[1]
            property color c2: root.meshColours[2]
            property color c3: root.meshColours[3]
            property color c4: root.meshColours[4]

            Behavior on c0 {
                ColorAnimation {
                    duration: 400
                }
            }
            Behavior on c1 {
                ColorAnimation {
                    duration: 400
                }
            }
            Behavior on c2 {
                ColorAnimation {
                    duration: 400
                }
            }
            Behavior on c3 {
                ColorAnimation {
                    duration: 400
                }
            }
            Behavior on c4 {
                ColorAnimation {
                    duration: 400
                }
            }

            fragmentShader: "qrc:/shaders/mesh-gradient.frag.qsb"

            // Avança `time` a cada quadro na velocidade de meshSpeed (o Claude trabalhando acelera
            // sem dar salto no gradiente).
            FrameAnimation {
                running: root.animating
                onTriggered: mesh.time = (mesh.time + frameTime * root.meshSpeed) % 6283
            }
        }

        Repeater {
            model: [80, 150]

            Shape {
                id: eye

                required property real modelData

                anchors.fill: parent
                preferredRendererType: Shape.CurveRenderer

                ShapePath {
                    fillColor: "white"
                    strokeColor: "transparent"
                    startX: eye.modelData + root.eyeX + 20
                    startY: 120 + root.eyeY

                    PathAngleArc {
                        centerX: eye.modelData + root.eyeX
                        centerY: 120 + root.eyeY
                        radiusX: 20
                        radiusY: root.eyeRy
                        startAngle: 0
                        sweepAngle: 360
                    }
                }
            }
        }
    }
}
