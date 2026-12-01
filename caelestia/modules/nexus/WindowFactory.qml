pragma Singleton

import QtQuick
import Quickshell
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.services
import qs.modules.nexus

Singleton {
    id: root

    function create(parent: Item, props: var): void {
        // Tamashi v2: as configurações abrem sempre embutidas na barra da tela ativa,
        // como o "Open settings" dos popouts (ver caelestia/PATCHES.md). A janela solta
        // fica só de reserva, se a barra não existir.
        const popouts = ShellState.componentsForActive()?.panels?.popouts;
        if (popouts && typeof popouts.detach === "function") {
            // Sem popout aberto (Quick toggles, launcher, atalho): sai do meio da altura da
            // barra, não de onde o último popout estava (vinha de baixo).
            if (!popouts.hasCurrent)
                popouts.currentCenter = (popouts.screen?.height ?? 0) / 2;
            popouts.detach("appearance");
            return;
        }
        nexusComp.createObject(parent ?? dummy, props);
    }

    QtObject {
        id: dummy
    }

    Component {
        id: nexusComp

        FloatingWindow {
            id: win

            color: Colours.tPalette.m3surface
            surfaceFormat.opaque: false

            onVisibleChanged: {
                if (!visible)
                    destroy();
            }

            implicitWidth: nexus.implicitWidth
            implicitHeight: nexus.implicitHeight

            minimumSize.width: contentItem.Tokens.sizes.nexus.minWidth
            minimumSize.height: contentItem.Tokens.sizes.nexus.minHeight

            contentItem.Config.screen: screen.name
            contentItem.Tokens.screen: screen.name

            title: Tr.tr("Nexus — %1").arg(PageRegistry.pages[nexus.nState.currentPageIdx].label)

            Nexus {
                id: nexus

                anchors.fill: parent
                nState.screen: win.screen
                nState.isWindow: true
                onClose: win.destroy()
            }

            Behavior on color {
                CAnim {}
            }
        }
    }
}
