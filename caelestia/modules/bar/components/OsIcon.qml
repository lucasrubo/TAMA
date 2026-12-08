import QtQuick
import Caelestia.Config
import qs.components
import qs.components.effects
import qs.services
import qs.utils

Item {
    id: root

    // Tamashi v2: a barra (Bar.qml), para achar o espaço da aba ativa onde o Claude trabalha.
    property var bar

    // Tamashi v2: o fantasma desce pela barra até o espaço do Claude quando ele começa a
    // trabalhar (degradê laranja rápido, amarelo esperando você), gingando no caminho; quando
    // termina, sobe e fica verde até o clique, que abre o chat resolvido (Claude.resolvedSession).
    // Ver caelestia/PATCHES.md.
    readonly property Item claudeSlot: bar?.children.find(c => c.entryId === "activeWindow") ?? null
    readonly property bool walking: SysInfo.isDefaultLogo && Claude.inBar && Claude.status !== "done" && claudeSlot !== null
    readonly property bool resolved: !walking && Claude.resolvedSession !== ""
    // Centro do fantasma no espaço do Claude (o ícone fica no topo dele, 26 px) menos o nosso centro.
    readonly property real walkY: walking && parent ? claudeSlot.y + 13 - (parent.y + implicitHeight / 2) : 0

    // Chegou lá embaixo (a caminhada leva 1,4 s): só então a barrinha de progresso aparece
    // (ActiveWindow.qml); quando ele começa a subir, ela some na hora.
    property bool arrived: false

    onWalkingChanged: {
        arrived = false;
        if (walking)
            arriveTimer.restart();
        else
            arriveTimer.stop();
    }

    Timer {
        id: arriveTimer

        interval: 1400
        onTriggered: root.arrived = root.walking
    }

    // Tamashi v2: o fantasma (Logo) ocupa quase a largura da barra (ver caelestia/PATCHES.md).
    readonly property real size: SysInfo.isDefaultLogo ? Tokens.sizes.bar.innerWidth - 6 : Math.round(Tokens.font.body.large.pointSize * 1.2)
    // 0..1: o espaço do topo fecha enquanto o fantasma está lá embaixo e as workspaces sobem
    // (Bar.qml tira também o espaçamento do logo com isto).
    property real collapse: walking ? 1 : 0

    Behavior on collapse {
        NumberAnimation {
            duration: 1400
            easing.type: Easing.InOutSine
        }
    }

    implicitWidth: size
    implicitHeight: size * (1 - collapse)

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: {
            if (root.resolved) {
                Claude.openResolved();
                return;
            }
            const screenState = ShellState.forActive();
            screenState.launcher = !screenState.launcher;
        }
    }

    Loader {
        asynchronous: true
        anchors.centerIn: parent
        sourceComponent: SysInfo.isDefaultLogo ? caelestiaLogo : distroIcon
    }

    Component {
        id: caelestiaLogo

        Logo {
            id: ghost

            // Quanto ainda falta andar: enquanto anda, ginga de um lado pro outro.
            readonly property bool moving: Math.abs(walk.y - root.walkY) > 1

            implicitWidth: root.size
            implicitHeight: root.size
            meshColours: root.walking ? Claude.ghostColours : root.resolved ? Claude.doneColours : ["#FFB3D9", "#87CEEB", "#4A90E2", "#2C3E50", "#1A1A2E"]
            meshSpeed: root.walking && Claude.status === "working" ? 3 : 1
            scale: root.walking ? 26 / root.size : 1
            transform: Translate {
                id: walk

                y: root.walkY

                Behavior on y {
                    NumberAnimation {
                        duration: 1400
                        easing.type: Easing.InOutSine
                    }
                }
            }

            Behavior on scale {
                NumberAnimation {
                    duration: 1400
                    easing.type: Easing.InOutSine
                }
            }

            SequentialAnimation on rotation {
                running: ghost.moving
                loops: Animation.Infinite
                alwaysRunToEnd: true

                NumberAnimation {
                    to: 10
                    duration: 140
                    easing.type: Easing.InOutSine
                }
                NumberAnimation {
                    to: -10
                    duration: 280
                    easing.type: Easing.InOutSine
                }
                NumberAnimation {
                    to: 0
                    duration: 140
                    easing.type: Easing.InOutSine
                }
            }
        }
    }

    Component {
        id: distroIcon

        ColouredIcon {
            source: SysInfo.osLogo
            implicitSize: Math.round(Tokens.font.body.large.pointSize * 1.2)
            colour: Colours.palette.m3tertiary
        }
    }
}
