pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Update
import qs.components
import qs.services
import qs.modules.nexus.common

// Tamashi v2: atualizações pelos GitHub Releases (módulo Tamashi.Update). Nada instala sem a
// pessoa pedir: com "instalar automaticamente" desligado (padrão), a versão nova só aparece
// aqui, com as notas, e espera o clique. Ver caelestia/PATCHES.md.
PageBase {
    id: root

    readonly property bool busy: ["checking", "downloading", "installing"].includes(Updater.status)
    readonly property bool hasUpdate: Updater.status === "available" || (Updater.status === "error" && Updater.latestVersion !== "" && Updater.latestVersion !== Updater.currentVersion)

    title: Tr.tr("Updates")

    Component.onCompleted: {
        // Abrir a página já confere, se ainda não houve consulta nesta sessão
        if (Updater.status === "idle")
            Updater.check();
    }

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        // Estado
        ConnectedRect {
            Layout.fillWidth: true
            first: true
            last: true
            implicitHeight: hero.implicitHeight + Tokens.padding.extraLarge * 2

            ColumnLayout {
                id: hero

                anchors.centerIn: parent
                width: parent.width - Tokens.padding.largeIncreased * 2
                spacing: Tokens.spacing.small

                // O fantasma do TAMA (olha para o mouse); o estado fica no texto abaixo
                Logo {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 80
                    Layout.preferredHeight: 100
                }

                StyledText {
                    Layout.alignment: Qt.AlignHCenter
                    text: {
                        switch (Updater.status) {
                        case "checking":
                            return Tr.tr("Checking for updates…");
                        case "available":
                            return Tr.tr("TAMA %1 is available").arg(Updater.latestVersion);
                        case "downloading":
                            return Tr.tr("Downloading %1… %2%").arg(Updater.latestVersion).arg(Math.round(Updater.progress * 100));
                        case "installing":
                            return Tr.tr("Installing %1; TAMA will restart").arg(Updater.latestVersion);
                        case "error":
                            return Tr.tr("Update failed");
                        case "upToDate":
                            return Tr.tr("TAMA is up to date");
                        default:
                            return Tr.tr("TAMA %1").arg(Updater.currentVersion);
                        }
                    }
                    font: Tokens.font.title.medium
                }

                StyledText {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.fillWidth: true
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.WordWrap
                    color: Updater.status === "error" ? Colours.palette.m3error : Colours.palette.m3onSurfaceVariant
                    font: Tokens.font.body.small
                    text: {
                        if (Updater.status === "error")
                            return Updater.error;
                        const v = Tr.tr("Installed: v%1").arg(Updater.currentVersion);
                        return Updater.lastChecked ? Tr.tr("%1 · last checked %2").arg(v).arg(Updater.lastChecked) : v;
                    }
                }
            }
        }

        RowButton {
            Layout.topMargin: Tokens.spacing.medium
            first: true
            last: !root.hasUpdate
            icon: "refresh"
            text: Tr.tr("Check for updates")
            disabled: root.busy
            onClicked: Updater.check()
        }

        RowButton {
            visible: root.hasUpdate
            last: true
            icon: "download"
            text: Updater.status === "error" ? Tr.tr("Try again: install %1").arg(Updater.latestVersion) : Tr.tr("Install %1 now").arg(Updater.latestVersion)
            subtext: Tr.tr("Downloads the installer, checks its SHA-256 and restarts TAMA")
            disabled: root.busy
            onClicked: Updater.install()
        }

        // Notas da versão que vai vir (o corpo do Release no GitHub)
        SectionHeader {
            visible: Updater.notes !== ""
            text: root.hasUpdate ? Tr.tr("What's new in %1").arg(Updater.latestVersion) : Tr.tr("Release notes (%1)").arg(Updater.latestVersion)
        }

        ConnectedRect {
            visible: Updater.notes !== ""
            Layout.fillWidth: true
            first: true
            last: true
            implicitHeight: notes.implicitHeight + Tokens.padding.large * 2

            StyledText {
                id: notes

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Tokens.padding.largeIncreased
                // Uma mudança por linha no Release: vira uma lista
                text: Updater.notes.split("\n").map(l => l.trim()).filter(l => l).map(l => l.startsWith("-") || l.startsWith("*") ? l : `- ${l}`).join("\n")
                textFormat: Text.MarkdownText
                wrapMode: Text.WordWrap
                font: Tokens.font.body.small
            }
        }

        // Opções
        SectionHeader {
            text: Tr.tr("Options")
        }

        ToggleRow {
            first: true
            text: Tr.tr("Check for updates automatically")
            subtext: Tr.tr("Every 6 hours; nothing is installed without your OK")
            checked: Updater.autoCheck
            onToggled: Updater.autoCheck = checked
        }

        ToggleRow {
            last: true
            text: Tr.tr("Install updates automatically")
            subtext: Tr.tr("Off: new versions wait here until you install them")
            enabled: Updater.autoCheck
            checked: Updater.autoInstall
            onToggled: Updater.autoInstall = checked
        }
    }
}
