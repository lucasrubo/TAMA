import QtQuick
import QtQuick.Layouts
import Quickshell
import Quickshell.Services.Mpris
import Quickshell.Services.Pipewire
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.components.controls
import qs.services

Item {
    ColumnLayout {
        id: layout

        anchors.fill: parent
        anchors.leftMargin: Tokens.padding.medium
        spacing: Tokens.spacing.medium

        // Tamashi v2: aba de letras removida (ver caelestia/PATCHES.md);
        // fica só o seletor de player, embaixo como antes.
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true
        }

        // Tamashi v2: seletor da saída de áudio (fone, monitor...), junto do player
        // (ver caelestia/PATCHES.md).
        SplitButton {
            id: sinkBtn

            Layout.alignment: Qt.AlignHCenter

            type: SplitButton.Tonal
            disabled: !Audio.sinks.length
            active: menuItems.find(m => m.modelData === Audio.sink) ?? menuItems[0] ?? null
            menu.onItemSelected: item => Audio.setAudioSink((item as SinkItem).modelData)

            menuItems: sinkList.instances
            fallbackIcon: "volume_off"
            fallbackText: Tr.trCtx("No outputs", "no audio output devices")

            minLeftWidth: layout.width - expandBtn.implicitWidth - spacing
            label.Layout.maximumWidth: minLeftWidth - iconLabel.implicitWidth - textRow.spacing - textRow.anchors.horizontalCenterOffset / 2 - horizontalPadding * 2
            label.elide: Text.ElideRight

            stateLayer.disabled: true
            menuOnTop: true

            Variants {
                id: sinkList

                model: Audio.sinks

                SinkItem {}
            }
        }

        SplitButton {
            Layout.alignment: Qt.AlignHCenter

            type: SplitButton.Tonal
            disabled: !Players.list.length
            active: menuItems.find(m => m.modelData === Players.active) ?? menuItems[0] ?? null
            menu.onItemSelected: item => Players.manualActive = (item as PlayerItem).modelData

            menuItems: playerList.instances
            fallbackIcon: "music_off"
            fallbackText: Tr.trCtx("No players", "no media players active")

            minLeftWidth: layout.width - expandBtn.implicitWidth - spacing
            label.Layout.maximumWidth: minLeftWidth - iconLabel.implicitWidth - textRow.spacing - textRow.anchors.horizontalCenterOffset / 2 - horizontalPadding * 2
            label.elide: Text.ElideRight

            stateLayer.disabled: true
            menuOnTop: true

            Variants {
                id: playerList

                model: Players.list

                PlayerItem {}
            }
        }
    }

    component SinkItem: MenuItem {
        required property PwNode modelData

        icon: modelData === Audio.sink ? "check" : ""
        text: modelData.description || modelData.nickname || modelData.name
        activeIcon: "headphones"
    }

    component PlayerItem: MenuItem {
        required property MprisPlayer modelData

        icon: modelData === Players.active ? "check" : ""
        text: Players.getIdentity(modelData)
        activeIcon: "animated_images"
    }
}
