import QtQuick
import QtQuick.Layouts
import Quickshell.Io
import Caelestia
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Update
import qs.components
import qs.services
import qs.utils
import qs.modules.nexus.common

PageBase {
    id: root

    // Plugin support is not wired up yet; always 0 for now
    readonly property int pluginCount: 0

    property string quickshellVersion
    property string cliVersion

    title: Tr.tr("About")

    ColumnLayout {
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.top: parent.top
        width: root.cappedWidth
        spacing: Tokens.spacing.extraSmall / 2

        // e.g. "Quickshell 0.3.0 (revision ...)"
        Process {
            running: true
            command: ["quickshell", "--version"]
            stdout: StdioCollector {
                onStreamFinished: root.quickshellVersion = text.trim().split(" ")[1] ?? ""
            }
        }

        // Parsed from the caelestia CLI's package listing; the sh wrapper avoids a
        // warning when the (optional) CLI isn't installed
        Process {
            running: true
            command: ["sh", "-c", "caelestia --version 2>/dev/null"]
            stdout: StdioCollector {
                onStreamFinished: {
                    const m = text.match(/caelestia-cli\S*\s+(\d+(?:\.\d+)*)/);
                    root.cliVersion = m ? m[1] : "";
                }
            }
        }

        // Hero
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

                // Tamashi v2: o fantasma (Logo) e o nome "Tama" (ver caelestia/PATCHES.md).
                Logo {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.preferredWidth: 104
                    Layout.preferredHeight: 130
                }

                StyledText {
                    Layout.alignment: Qt.AlignHCenter
                    Layout.topMargin: Tokens.spacing.small
                    text: "Tama"
                    font: Tokens.font.headline.builders.large.width(110).build()
                }

                StyledText {
                    Layout.alignment: Qt.AlignHCenter
                    text: CUtils.version ? `v${CUtils.version}` : "…"
                    color: Colours.palette.m3onSurfaceVariant
                    font: Tokens.font.body.medium
                }
            }
        }

        // Tamashi v2: atualizações pelos GitHub Releases (Tamashi.Update; ver caelestia/PATCHES.md)
        SectionHeader {
            text: Tr.tr("Updates")
        }

        RowButton {
            first: true
            icon: {
                switch (Updater.status) {
                case "available":
                    return "download";
                case "downloading":
                case "installing":
                case "checking":
                    return "progress_activity";
                case "error":
                    return "error";
                default:
                    return "update";
                }
            }
            text: {
                switch (Updater.status) {
                case "checking":
                    return Tr.tr("Checking for updates…");
                case "upToDate":
                    return Tr.tr("TAMA is up to date");
                case "available":
                    return Tr.tr("Version %1 is available").arg(Updater.latestVersion);
                case "downloading":
                    return Tr.tr("Downloading %1… %2%").arg(Updater.latestVersion).arg(Math.round(Updater.progress * 100));
                case "installing":
                    return Tr.tr("Installing %1; TAMA will restart").arg(Updater.latestVersion);
                case "error":
                    return Tr.tr("Update failed");
                default:
                    return Tr.tr("Check for updates");
                }
            }
            subtext: {
                if (Updater.status === "error")
                    return Updater.error;
                if (Updater.status === "available")
                    return Tr.tr("Click to download and install");
                const v = `v${Updater.currentVersion}`;
                return Updater.lastChecked ? Tr.tr("%1 · last checked %2").arg(v).arg(Updater.lastChecked) : v;
            }
            trailingIcon: Updater.status === "available" ? "chevron_right" : ""
            disabled: ["checking", "downloading", "installing"].includes(Updater.status)
            onClicked: {
                if (Updater.status === "available" || (Updater.status === "error" && Updater.latestVersion))
                    Updater.install();
                else
                    Updater.check();
            }
        }

        ToggleRow {
            text: Tr.tr("Check for updates automatically")
            subtext: Tr.tr("Every 6 hours, from GitHub Releases")
            checked: Updater.autoCheck
            onToggled: Updater.autoCheck = checked
        }

        ToggleRow {
            last: true
            text: Tr.tr("Install updates automatically")
            subtext: Tr.tr("TAMA restarts by itself when a new version is installed")
            enabled: Updater.autoCheck
            checked: Updater.autoInstall
            onToggled: Updater.autoInstall = checked
        }

        // System
        SectionHeader {
            text: Tr.tr("System")
        }

        InfoRow {
            first: true
            label: Tr.tr("Hostname")
            value: SysInfo.hostname
        }

        InfoRow {
            label: Tr.trCtx("Device", "system model name")
            value: SysInfo.device
        }

        InfoRow {
            label: Tr.tr("Distro")
            value: SysInfo.osPrettyName || SysInfo.osName
        }

        InfoRow {
            label: Tr.tr("Kernel")
            value: SysInfo.kernel
        }

        InfoRow {
            last: true
            // TRANSLATORS: BIOS or UEFI firmware version
            label: Tr.tr("Firmware")
            value: SysInfo.firmware
        }

        // Software
        SectionHeader {
            text: Tr.tr("Software")
        }

        InfoRow {
            first: true
            label: Tr.trCtx("Shell", "the caelestia shell itself, not a unix shell")
            value: CUtils.version || "…"
        }

        InfoRow {
            label: Tr.trCtx("CLI", "the caelestia command line tool")
            value: root.cliVersion || "…"
        }

        InfoRow {
            label: "Quickshell"
            value: root.quickshellVersion || "…"
        }

        InfoRow {
            last: true
            label: "Qt"
            value: CUtils.qtVersion || "…"
        }

        // Plugins
        SectionHeader {
            text: Tr.tr("Plugins")
        }

        InfoRow {
            first: true
            last: true
            label: Tr.tr("Loaded plugins")
            value: root.pluginCount.toString()
        }
    }
}
