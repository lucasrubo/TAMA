pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Caelestia
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.components.filedialog
import qs.utils

Item {
    id: root

    required property ScreenState screenState
    // Tamashi v2: o seletor de arquivos do próprio Windows (CUtils.pickFile) e caminhos como
    // file:/// (Qt.resolvedUrl("C:/...") vira o esquema "c:" e a cópia falhava). `revision`
    // muda a cada troca para a foto recarregar (ver caelestia/PATCHES.md).
    readonly property QtObject facePicker: QtObject {
        id: faceObj

        property int revision: 0

        function open(): void {
            CUtils.pickFile(Tr.tr("Select a profile picture"), Tr.tr("Image files"), Images.validImageExtensions, Paths.pictures, url => {
                const path = CUtils.toLocalFile(url);
                if (CUtils.copyFile(url, `file:///${Paths.home}/.face`)) {
                    faceObj.revision++;
                    // TRANSLATORS: %1 = a file path
                    Quickshell.execDetached(["notify-send", "-a", "caelestia-shell", "-u", "low", "-h", `STRING:image-path:${path}`, Tr.tr("Profile picture changed"), Tr.tr("Profile picture changed to %1").arg(Paths.shortenHome(path))]);
                } else {
                    // TRANSLATORS: %1 = a file path
                    Quickshell.execDetached(["notify-send", "-a", "caelestia-shell", "-u", "critical", Tr.tr("Unable to change profile picture"), Tr.tr("Failed to change profile picture to %1").arg(Paths.shortenHome(path))]);
                }
            });
        }
    }

    readonly property real nonAnimHeight: (content.item as Content)?.nonAnimHeight ?? 0
    readonly property bool shouldBeActive: screenState.dashboard && Config.dashboard.enabled
    property real offsetScale: shouldBeActive ? 0 : 1

    visible: offsetScale < 1
    anchors.topMargin: (-implicitHeight - 5) * offsetScale
    implicitHeight: content.implicitHeight
    implicitWidth: content.implicitWidth || 854 // Hard coded fallback for first open
    opacity: 1 - offsetScale

    Behavior on offsetScale {
        Anim {}
    }

    Loader {
        id: content

        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom

        active: root.shouldBeActive || root.visible

        sourceComponent: Content {
            screenState: root.screenState
            facePicker: root.facePicker
        }
    }
}
