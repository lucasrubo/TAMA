pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Claude
import qs.components
import qs.components.controls
import qs.services
import qs.modules.claude

// Tamashi v2: popout do Claude no espaço da aba ativa. Com um aviso que espera você (permissão,
// pergunta, pronto) mostra o card pra responder; senão, o que ele está fazendo: a sessão ao vivo,
// a atividade, o tempo do turno, o contexto e as tarefas em segundo plano. O aviso abre sozinho
// (Bar.qml) e fica preso (PopoutState.pinned) até ser respondido. Ver caelestia/PATCHES.md.
Item {
    id: root

    required property PopoutState popouts

    readonly property bool shown: popouts.hasCurrent && popouts.currentName === "claude"
    readonly property var running: ClaudeSessions.sessions.filter(s => !s.hidden && (s.status === "working" || s.status === "waiting"))

    implicitWidth: 400
    implicitHeight: layout.implicitHeight

    // O aviso só conta como "mostrado" (começa o tempo dele) quando o card está na tela.
    function markShown(): void {
        if (shown && Claude.hasPending && (Claude.pending.shownAt ?? 0) === 0)
            ClaudeSessions.shown(Claude.pending.id);
    }

    onShownChanged: {
        markShown();
        if (!shown)
            popouts.wantsKeyboard = false;
    }
    Component.onCompleted: markShown()
    Component.onDestruction: popouts.wantsKeyboard = false

    Connections {
        function onPendingChanged(): void {
            root.markShown();
        }

        target: ClaudeSessions
    }

    ColumnLayout {
        id: layout

        anchors.left: parent.left
        anchors.right: parent.right
        spacing: Tokens.spacing.small

        ClaudeCard {
            Layout.fillWidth: true
            visible: Claude.hasPending
            pending: Claude.pending
            onTypingChanged: root.popouts.wantsKeyboard = typing && root.shown
            onDismissed: {
                root.popouts.wantsKeyboard = false;
                root.popouts.pinned = false;
            }
        }

        // Sem aviso: o que está rodando agora
        RowLayout {
            Layout.fillWidth: true
            visible: !Claude.hasPending
            spacing: Tokens.spacing.small

            // O asterisco do Claude girando enquanto ele trabalha (na barra fica o fantasma do TAMA)
            ClaudeGlyph {
                size: 16
                status: Claude.status
            }

            StyledText {
                Layout.fillWidth: true
                text: root.running.length > 1 ? Tr.tr("Claude · %1 sessions").arg(root.running.length) : Tr.tr("Claude")
                font: Tokens.font.body.builders.medium.weight(Font.DemiBold).build()
            }

            StyledText {
                visible: ClaudeUsage.hasLimits
                text: Tr.tr("5 h: %1%").arg(Math.round(ClaudeUsage.session * 100))
                color: ClaudeUsage.session > 0.85 ? Colours.palette.m3error : Colours.palette.m3onSurfaceVariant
                font: Tokens.font.label.medium
            }
        }

        Repeater {
            model: Claude.hasPending ? [] : (root.running.length > 0 ? root.running : (Claude.session.id ? [Claude.session] : []))

            SessionRow {
                required property var modelData

                Layout.fillWidth: true
                session: modelData
                showContext: true
                showTime: true
                showBackground: true
            }
        }

        StyledText {
            visible: !Claude.hasPending && root.running.length === 0 && !Claude.session.id
            text: Tr.tr("Nothing running")
            color: Colours.palette.m3onSurfaceVariant
            font: Tokens.font.body.small
        }

        StyledText {
            Layout.fillWidth: true
            visible: !Claude.hasPending
            text: Tr.tr("Click the icon on the bar to open the chat")
            color: Colours.palette.m3outline
            font: Tokens.font.label.small
            horizontalAlignment: Text.AlignRight
        }
    }
}
