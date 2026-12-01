import QtQuick
import Caelestia.Config
import qs.components
import qs.components.effects
import qs.services
import qs.utils

Item {
    id: root

    // Tamashi v2: o fantasma (Logo) ocupa quase a largura da barra (ver caelestia/PATCHES.md).
    implicitWidth: SysInfo.isDefaultLogo ? Tokens.sizes.bar.innerWidth - 6 : Math.round(Tokens.font.body.large.pointSize * 1.2)
    implicitHeight: SysInfo.isDefaultLogo ? Tokens.sizes.bar.innerWidth - 6 : Math.round(Tokens.font.body.large.pointSize * 1.2)

    MouseArea {
        anchors.fill: parent
        cursorShape: Qt.PointingHandCursor
        onClicked: {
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
            implicitWidth: root.implicitWidth
            implicitHeight: root.implicitHeight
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
