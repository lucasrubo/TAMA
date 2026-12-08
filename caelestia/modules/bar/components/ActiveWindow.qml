pragma ComponentBehavior: Bound

import QtQuick
import Quickshell
import Caelestia.Config
import Caelestia.I18n
import qs.components
import qs.services
import qs.utils
import qs.modules.claude

Item {
    id: root

    required property var bar
    required property Brightness.Monitor monitor
    property color colour: Colours.palette.m3primary

    // Tamashi v2: enquanto o Claude Code trabalha (ou espera você), este espaço é dele: o
    // fantasma do TAMA em degradê laranja/amarelo/verde (trabalhando/esperando/pronto) no lugar do ícone e uma barra de progresso no lugar do título (contexto %
    // ou limite, Config > Claude). Hover = status (popout "claude", Bar.qml); clique = abre o chat.
    readonly property bool claude: Claude.inBar
    // Com o fantasma do topo na barra, é ele que desce até aqui (OsIcon.walking); o daqui só
    // aparece sem ele (logo desligado ou ícone da distro).
    readonly property bool ghostWalks: SysInfo.isDefaultLogo && bar.children.some(c => c.entryId === "logo")
    // A barrinha espera o fantasma do topo chegar (OsIcon.arrived) e some quando ele sobe.
    readonly property bool ghostHere: !ghostWalks || (bar.children.find(c => c.entryId === "logo")?.item?.arrived ?? false)
    readonly property real claudeBarHeight: Claude.progress >= 0 ? 4 : 0

    readonly property string windowTitle: {
        const title = Hypr.activeToplevel?.title;
        if (!title)
            return Tr.trCtx("Desktop", "shown when no window is focused");
        if (Config.bar.activeWindow.compact) {
            // Tamashi v2: no Windows o título nem sempre termina com o nome do app
            // ("GitHub - repo: descrição" sobrava como "repo: descrição"). O compacto mostra o
            // nome do app pelo menu Iniciar (a classe é o exe ou o AUMID, igual ao startupClass).
            const cls = String(Hypr.activeToplevel?.lastIpcObject?.class ?? "");
            const appName = DesktopEntries.heuristicLookup(cls)?.name;
            if (appName)
                return appName;
            // " - " (standard hyphen), " — " (em dash), " – " (en dash)
            const parts = title.split(/\s+[\-\u2013\u2014]\s+/);
            if (parts.length > 1)
                return parts[parts.length - 1].trim();
            if (cls && !cls.includes("!"))
                return cls.charAt(0).toUpperCase() + cls.slice(1);
        }
        return title;
    }

    readonly property int maxHeight: {
        const otherModules = bar.children.filter(c => c.entryId && c.item !== this && c.entryId !== "spacer");
        const otherHeight = otherModules.reduce((acc, curr) => acc + (curr.item.nonAnimHeight ?? curr.height), 0);
        // Length - 2 cause repeater counts as a child
        return bar.height - otherHeight - bar.spacing * (bar.children.length - 1) - bar.vPadding * 2;
    }
    property Title current: text1

    clip: true
    implicitWidth: Math.max(icon.implicitWidth, current.implicitHeight)
    implicitHeight: claude ? icon.implicitHeight + (claudeBarHeight > 0 ? claudeBarHeight + Tokens.spacing.small : 0) : icon.implicitHeight + current.implicitWidth + current.anchors.topMargin

    MouseArea {
        anchors.fill: parent
        enabled: root.claude
        cursorShape: root.claude ? Qt.PointingHandCursor : Qt.ArrowCursor
        onClicked: Claude.openChat(Claude.sessionId)
    }

    // Tamashi v2: a aba ativa não abre popout (nem clique nem hover), fora o do Claude enquanto
    // ele ocupa este espaço. A lista de janelas foi para o hover das workspaces
    // (bar.workspaces.windowsOnHover). Ver caelestia/PATCHES.md.

    // Tamashi v2: o ícone do próprio app (o da barra do Windows, pelo HWND), pequeno; sem
    // janela ativa fica o ícone de área de trabalho (ver caelestia/PATCHES.md).
    Item {
        id: icon

        readonly property string address: String(Hypr.activeToplevel?.lastIpcObject.address ?? "")

        anchors.horizontalCenter: parent.horizontalCenter
        implicitWidth: fallback.implicitWidth
        implicitHeight: fallback.implicitHeight

        // O fantasma do TAMA na cor do que está rodando (Claude.ghostColours)
        Logo {
            anchors.centerIn: parent
            implicitWidth: 22
            implicitHeight: 26
            meshColours: Claude.ghostColours
            meshSpeed: Claude.status === "working" ? 3 : 1
            visible: opacity > 0
            opacity: root.claude && !root.ghostWalks ? 1 : 0

            Behavior on opacity {
                Anim {
                    type: Anim.DefaultEffects
                }
            }
        }

        MaterialIcon {
            id: fallback

            anchors.centerIn: parent
            visible: !appIcon.visible && !root.claude
            animate: true
            text: "desktop_windows"
            color: root.colour
        }

        Image {
            id: appIcon

            anchors.centerIn: parent
            width: 18
            height: 18
            source: icon.address ? `image://appicon/${parseInt(icon.address.replace("0x", ""), 16)}` : ""
            sourceSize: Qt.size(64, 64)
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            smooth: true
            mipmap: true
            retainWhileLoading: true // troca de janela sem piscar o ícone genérico
            visible: !root.claude && !!icon.address && (status === Image.Ready || status === Image.Loading)
        }
    }

    // Barra de progresso horizontal do Claude embaixo do fantasma (enche da esquerda pra direita)
    StyledRect {
        id: claudeBar

        anchors.horizontalCenter: icon.horizontalCenter
        anchors.top: icon.bottom
        anchors.topMargin: Tokens.spacing.small
        implicitWidth: 22
        implicitHeight: 4
        visible: root.ghostHere && opacity > 0 // some na hora quando o fantasma sobe
        opacity: root.claude && Claude.progress >= 0 && root.ghostHere ? 1 : 0
        radius: Tokens.rounding.full
        color: Qt.alpha(Claude.tint, 0.25)

        StyledRect {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            implicitWidth: parent.width * Math.max(0, Math.min(1, Claude.progress))
            radius: parent.radius
            color: Claude.cfg.barProgress !== "tasks" && Claude.progress > 0.85 ? Colours.palette.m3error : Claude.tint

            Behavior on implicitWidth {
                Anim {}
            }
        }

        // Aparece suave quando o fantasma chega
        Behavior on opacity {
            Anim {
                type: Anim.DefaultEffects
            }
        }
    }

    Title {
        id: text1
    }

    Title {
        id: text2
    }

    TextMetrics {
        id: metrics

        text: root.windowTitle
        font: root.Tokens.font.body.builders.small.letterSpacing(1.4).build()
        elide: Qt.ElideRight
        elideWidth: root.maxHeight - icon.height

        onTextChanged: {
            const next = root.current === text1 ? text2 : text1;
            next.text = elidedText;
            root.current = next;
        }
        onElideWidthChanged: root.current.text = elidedText
    }

    Behavior on implicitHeight {
        Anim {}
    }

    component Title: StyledText {
        id: text

        anchors.horizontalCenter: icon.horizontalCenter
        anchors.top: icon.bottom
        anchors.topMargin: Tokens.spacing.small

        font: metrics.font
        color: root.colour
        opacity: root.current === this && !root.claude ? 1 : 0
        horizontalAlignment: Text.AlignLeft

        transform: [
            Translate {
                x: root.Config.bar.activeWindow.inverted ? -text.implicitWidth + text.implicitHeight : 0
            },
            Rotation {
                angle: root.Config.bar.activeWindow.inverted ? 270 : 90
                origin.x: text.implicitHeight / 2
                origin.y: text.implicitHeight / 2
            }
        ]

        width: implicitHeight
        height: implicitWidth

        Behavior on opacity {
            Anim {
                type: Anim.DefaultEffects
            }
        }
    }
}
