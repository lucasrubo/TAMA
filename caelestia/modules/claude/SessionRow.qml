pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Claude
import qs.components
import qs.services

// Tamashi v2: uma sessão do Claude Code (lista "Agora" do v1, qml/tabs/ClaudeSessionList.qml):
// asterisco com o status, nome (o do /rename ou o projeto), a atividade (na cor do Claude quando
// espera você), contexto %, o tempo (do turno enquanto roda, "há 3 min" depois) e as tarefas em
// segundo plano (comandos e subagentes). Clicar abre o chat da sessão. Ver caelestia/PATCHES.md.
ColumnLayout {
    id: root

    required property var session
    property bool showContext: ClaudeConfig.values.listContext !== false
    property bool showTime: ClaudeConfig.values.listTime !== false
    property bool showBackground: ClaudeConfig.values.listBackground !== false

    readonly property string status: Claude.hasPending && Claude.pending.sessionId === session.id && Claude.pending.kind !== "done" ? "waiting" : session.status
    readonly property bool running: status === "working" || status === "waiting"

    function ago(ms: real): string {
        const min = Math.floor(Math.max(0, Claude.now - ms) / 60000);
        if (min < 1)
            return Tr.tr("just now");
        if (min < 60)
            return Tr.tr("%1 min ago").arg(min);
        const h = Math.floor(min / 60);
        if (h < 24)
            return Tr.tr("%1 h ago").arg(h);
        return Tr.tr("%1 d ago").arg(Math.floor(h / 24));
    }

    function statusText(): string {
        switch (status) {
        case "waiting":
            return session.activity || Tr.tr("Waiting for you");
        case "working":
            return session.activity || Tr.tr("Working");
        case "done":
            return Tr.tr("Done");
        default:
            return Tr.tr("Idle");
        }
    }

    spacing: Tokens.spacing.extraSmall

    StyledRect {
        Layout.fillWidth: true
        implicitHeight: row.implicitHeight + Tokens.padding.small * 2
        radius: Tokens.rounding.small
        color: "transparent"

        StateLayer {
            radius: parent.radius
            onClicked: Claude.openChat(root.session.id)
        }

        RowLayout {
            id: row

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: Tokens.padding.small
            spacing: Tokens.spacing.medium

            // Forma do Material que se transforma conforme o status (StatusShape.qml)
            StatusShape {
                size: 12
                status: root.status
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                StyledText {
                    Layout.fillWidth: true
                    text: root.session.title || root.session.project || ""
                    font: Tokens.font.body.builders.medium.weight(Font.Medium).build()
                    elide: Text.ElideRight
                }

                StyledText {
                    Layout.fillWidth: true
                    text: root.statusText()
                    color: root.status === "waiting" ? Claude.tint : Colours.palette.m3onSurfaceVariant
                    font: Tokens.font.body.small
                    elide: Text.ElideRight
                }
            }

            // Com lista de tarefas: quanto dela está concluído; sem lista: o contexto usado.
            StyledText {
                readonly property bool tasks: (root.session.tasksTotal ?? 0) > 0

                visible: tasks || (root.showContext && (root.session.contextRatio ?? 0) > 0)
                text: `${Math.round(Claude.taskRatio(root.session) * 100)}%`
                color: !tasks && (root.session.contextRatio ?? 0) > 0.85 ? Colours.palette.m3error : Colours.palette.m3onSurfaceVariant
                font: Tokens.font.label.medium
            }

            StyledText {
                visible: root.showTime
                text: root.running ? Claude.clock(Claude.now - root.session.turnStartedAt) : root.ago(root.session.doneAt || root.session.turnStartedAt)
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.label.medium
            }
        }
    }

    // Tarefas em segundo plano: comandos (run_in_background) e subagentes
    Repeater {
        model: root.showBackground ? (root.session.background ?? []) : []

        RowLayout {
            id: task

            required property var modelData

            Layout.fillWidth: true
            Layout.leftMargin: Tokens.padding.small + 12 + Tokens.spacing.medium
            Layout.rightMargin: Tokens.padding.small
            spacing: Tokens.spacing.small

            MaterialIcon {
                text: task.modelData.agent ? "smart_toy" : "terminal"
                color: Colours.palette.m3onSurfaceVariant
            }

            StyledText {
                Layout.fillWidth: true
                text: task.modelData.label ?? ""
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.body.small
                elide: Text.ElideRight
            }

            StyledText {
                visible: root.showContext && (task.modelData.contextRatio ?? 0) > 0
                text: `${Math.round((task.modelData.contextRatio ?? 0) * 100)}%`
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.label.small
            }

            StyledText {
                visible: root.showTime
                text: Claude.clock(Claude.now - (task.modelData.startedAt ?? Claude.now))
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.label.small
            }
        }
    }
}
