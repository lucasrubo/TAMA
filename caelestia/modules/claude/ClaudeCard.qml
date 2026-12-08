pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Caelestia.Config
import Caelestia.I18n
import Tamashi.Claude
import qs.components
import qs.components.controls
import qs.services

// Tamashi v2: o card do Claude que espera você (vem do v1, qml/island/ClaudeCard.qml):
//  - permissão: o comando/arquivo e Permitir / Sempre permitir / Negar;
//  - pergunta: as opções em botões (uma ou várias) e "Outra resposta";
//  - pronto: o resumo da última resposta, um campo pra mandar a próxima instrução e "Abrir chat".
// Todo clique chama o ClaudeSessions fora do handler (Qt.callLater): a resposta troca o
// pending na hora e recriaria o delegate que está clicando. Ver caelestia/PATCHES.md.
ColumnLayout {
    id: root

    required property var pending
    // Digitando no campo: o popout pede o teclado (PopoutState.wantsKeyboard).
    property bool typing: false
    signal dismissed

    readonly property var cfg: ClaudeConfig.values
    readonly property string kind: pending.kind ?? ""
    readonly property var questions: pending.questions ?? []
    readonly property var question: questions[qi] ?? ({})
    readonly property var options: question.options ?? []
    readonly property bool multi: question.multiSelect === true

    // Pergunta atual, respostas das anteriores e as opções marcadas (multiSelect).
    property int qi: 0
    property var answers: []
    property var picked: []
    property real forId: 0

    readonly property real leftMs: {
        const hold = (pending.holdSec ?? 0) * 1000;
        const start = (pending.shownAt ?? 0) > 0 ? pending.shownAt : Claude.now;
        return Math.min(hold, start + hold - Claude.now);
    }

    readonly property string title: {
        if (kind === "done")
            return Tr.tr("Claude is done");
        if (kind === "question")
            return Tr.tr("Claude asks");
        const t = pending.tool ?? "";
        if (t === "Bash" || t === "PowerShell")
            return Tr.tr("Claude wants to run");
        if (["Edit", "Write", "MultiEdit", "NotebookEdit"].includes(t))
            return Tr.tr("Claude wants to edit");
        if (t === "Read")
            return Tr.tr("Claude wants to read");
        if (t === "WebFetch" || t === "WebSearch")
            return Tr.tr("Claude wants to access the web");
        return t ? Tr.tr("Claude wants to use %1").arg(t) : Tr.tr("Claude asks for permission");
    }

    // Linha de contexto (Config > Claude): o último pedido, o motivo, ou os dois.
    readonly property string contextMode: ["prompt", "reason", "both"].includes(cfg.context) ? cfg.context : "both"
    readonly property string promptLine: {
        const p = (pending.context?.prompt ?? "").replace(/\s+/g, " ").trim();
        return kind !== "done" && contextMode !== "reason" && p ? Tr.tr("For “%1”").arg(p) : "";
    }
    readonly property string reasonLine: kind === "permission" && contextMode !== "prompt" ? (pending.context?.reason ?? "").replace(/\s+/g, " ").trim() : ""

    function act(fn: var): void {
        const id = pending.id;
        if (!id)
            return;
        typing = false;
        dismissed();
        Qt.callLater(() => fn(id));
    }

    function permission(choice: string): void {
        act(id => ClaudeSessions.answerPermission(id, choice));
    }

    function openChat(): void {
        const sid = pending.sessionId;
        act(() => Claude.openChat(sid));
    }

    // Resposta da pergunta atual; a última manda todas.
    function answer(value: string): void {
        if (value === "")
            return;
        const next = answers.slice();
        next[qi] = value;
        answers = next;
        picked = [];
        input.text = "";
        if (qi < questions.length - 1) {
            Qt.callLater(() => root.qi = root.qi + 1);
            return;
        }
        act(id => ClaudeSessions.answerQuestion(id, next));
    }

    function togglePick(label: string): void {
        picked = picked.includes(label) ? picked.filter(l => l !== label) : picked.concat([label]);
    }

    // Enviar (botão ou Enter): o texto do campo; na de várias, junto das marcadas.
    function submit(): void {
        const t = input.text.trim();
        if (kind === "done") {
            if (t)
                act(id => ClaudeSessions.sendMessage(id, t));
            return;
        }
        if (kind === "question")
            answer(picked.concat(t ? [t] : []).join(", "));
    }

    onPendingChanged: {
        if ((pending.id ?? 0) === forId)
            return;
        forId = pending.id ?? 0;
        qi = 0;
        answers = [];
        picked = [];
        input.text = "";
        typing = false;
    }

    spacing: Tokens.spacing.small

    // Cabeçalho: asterisco, título, projeto e o tempo que falta
    RowLayout {
        Layout.fillWidth: true
        spacing: Tokens.spacing.small

        ClaudeGlyph {
            size: 16
            status: root.kind === "done" ? "done" : "idle"
            spin: false
        }

        StyledText {
            text: root.title
            font: Tokens.font.body.builders.medium.weight(Font.DemiBold).build()
        }

        StyledText {
            Layout.fillWidth: true
            text: [root.pending.title || root.pending.project || "", root.kind === "question" && root.questions.length > 1 ? Tr.tr("%1 of %2").arg(root.qi + 1).arg(root.questions.length) : "", (root.pending.queued ?? 0) > 0 ? `+${root.pending.queued}` : ""].filter(t => t).join("  ·  ")
            color: Colours.palette.m3onSurfaceVariant
            font: Tokens.font.body.small
            elide: Text.ElideRight
        }

        StyledText {
            text: Tr.tr("waiting %1").arg(Claude.clock(root.leftMs + 999))
            color: root.kind === "done" ? Colours.palette.m3onSurfaceVariant : Claude.tint
            font: Tokens.font.label.medium
        }
    }

    // Contexto: o pedido e/ou o motivo; na pergunta, a própria pergunta; no pronto, o resumo.
    StyledText {
        Layout.fillWidth: true
        visible: text !== ""
        text: root.promptLine
        color: Colours.palette.m3onSurfaceVariant
        font: Tokens.font.body.small
        elide: Text.ElideRight
    }

    StyledText {
        Layout.fillWidth: true
        visible: text !== ""
        text: root.reasonLine
        color: Colours.palette.m3onSurfaceVariant
        font: Tokens.font.body.small
        elide: Text.ElideRight
    }

    StyledText {
        Layout.fillWidth: true
        visible: root.kind === "question" && text !== ""
        text: root.question.question ?? ""
        wrapMode: Text.Wrap
        maximumLineCount: 3
        elide: Text.ElideRight
    }

    StyledText {
        Layout.fillWidth: true
        visible: root.kind === "done" && text !== ""
        text: (root.pending.summary ?? "").replace(/\s+/g, " ").trim()
        color: Colours.palette.m3onSurfaceVariant
        font: Tokens.font.body.small
        wrapMode: Text.Wrap
        maximumLineCount: 4
        elide: Text.ElideRight
    }

    // Permissão: o comando (ou o arquivo) num bloco monoespaçado
    StyledRect {
        Layout.fillWidth: true
        Layout.topMargin: Tokens.spacing.extraSmall
        visible: root.kind === "permission"
        implicitHeight: code.implicitHeight + Tokens.padding.medium * 2
        radius: Tokens.rounding.small
        color: Colours.tPalette.m3surfaceContainerHighest

        StyledText {
            id: code

            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            anchors.margins: Tokens.padding.medium
            text: root.pending.command || root.pending.file || root.pending.tool || ""
            font: Tokens.font.mono.small
            wrapMode: Text.WrapAnywhere
            maximumLineCount: 6
            elide: Text.ElideRight
        }
    }

    // Pergunta: uma opção por linha, com número (ou caixa, na de várias) e descrição
    Repeater {
        model: root.kind === "question" ? root.options : []

        StyledRect {
            id: opt

            required property var modelData
            required property int index
            readonly property bool on: root.picked.includes(modelData.label)

            Layout.fillWidth: true
            implicitHeight: Math.max(36, optRow.implicitHeight + Tokens.padding.small * 2)
            radius: Tokens.rounding.small
            color: on ? Qt.alpha(Claude.tint, 0.18) : Colours.tPalette.m3surfaceContainerHigh
            border.width: on ? 1 : 0
            border.color: Qt.alpha(Claude.tint, 0.6)

            StateLayer {
                radius: opt.radius
                onClicked: {
                    const label = opt.modelData.label ?? "";
                    if (root.multi)
                        root.togglePick(label);
                    else
                        root.answer(label);
                }
            }

            RowLayout {
                id: optRow

                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Tokens.padding.medium
                spacing: Tokens.spacing.medium

                Loader {
                    Layout.alignment: Qt.AlignTop
                    sourceComponent: root.multi ? boxIcon : numberText

                    Component {
                        id: boxIcon

                        MaterialIcon {
                            text: opt.on ? "check_box" : "check_box_outline_blank"
                            color: opt.on ? Claude.tint : Colours.palette.m3onSurfaceVariant
                        }
                    }

                    Component {
                        id: numberText

                        StyledText {
                            text: String(opt.index + 1)
                            color: Colours.palette.m3onSurfaceVariant
                            font: Tokens.font.mono.small
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0

                    StyledText {
                        Layout.fillWidth: true
                        text: opt.modelData.label ?? ""
                        elide: Text.ElideRight
                    }

                    StyledText {
                        Layout.fillWidth: true
                        visible: text !== ""
                        text: opt.modelData.description ?? ""
                        color: Colours.palette.m3onSurfaceVariant
                        font: Tokens.font.body.small
                        wrapMode: Text.Wrap
                        maximumLineCount: 2
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }

    // Pergunta e pronto: campo de texto + Enviar
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: Tokens.spacing.extraSmall
        visible: root.kind === "question" || root.kind === "done"
        spacing: Tokens.spacing.small

        StyledRect {
            Layout.fillWidth: true
            implicitHeight: 38
            radius: Tokens.rounding.full
            color: Colours.tPalette.m3surfaceContainerHigh
            border.width: 1
            border.color: input.activeFocus ? Qt.alpha(Claude.tint, 0.6) : "transparent"

            TextFieldBase {
                id: input

                anchors.fill: parent
                anchors.leftMargin: Tokens.padding.large
                anchors.rightMargin: Tokens.padding.large
                onAccepted: root.submit()
                Keys.onEscapePressed: {
                    root.typing = false;
                    focus = false;
                }
            }

            StyledText {
                anchors.left: input.left
                anchors.verticalCenter: parent.verticalCenter
                visible: input.text.length === 0
                text: root.kind === "done" ? Tr.tr("Reply to Claude…") : Tr.tr("Other answer…")
                color: Colours.palette.m3onSurfaceVariant
                font: Tokens.font.body.small
            }

            // Até o clique o popout não tem teclado: o clique pede (o app em uso não perde o
            // foco só porque o card abriu) e o campo fica com ele.
            MouseArea {
                anchors.fill: parent
                enabled: !root.typing
                cursorShape: Qt.IBeamCursor
                onClicked: {
                    root.typing = true;
                    Qt.callLater(() => input.forceActiveFocus());
                }
            }
        }

        TextButton {
            type: TextButton.Filled
            text: root.kind === "question" && root.qi < root.questions.length - 1 && input.text.trim() === "" ? Tr.tr("Next") : Tr.tr("Send")
            onClicked: root.submit()
        }
    }

    StyledText {
        visible: root.kind === "question" && root.multi
        text: Tr.tr("Pick one or more")
        color: Colours.palette.m3onSurfaceVariant
        font: Tokens.font.body.small
    }

    // Permissão: Permitir / Sempre permitir / Negar
    RowLayout {
        Layout.fillWidth: true
        Layout.topMargin: Tokens.spacing.small
        visible: root.kind === "permission"
        spacing: Tokens.spacing.small

        TextButton {
            Layout.fillWidth: true
            type: TextButton.Filled
            text: Tr.tr("Allow")
            onClicked: root.permission("allow")
        }

        TextButton {
            Layout.fillWidth: true
            visible: root.cfg.showAlways !== false
            type: TextButton.Tonal
            text: Tr.tr("Always allow")
            onClicked: root.permission("always")
        }

        TextButton {
            Layout.fillWidth: true
            type: TextButton.Tonal
            text: Tr.tr("Deny")
            onClicked: root.permission("deny")
        }
    }

    // Pronto: abrir a conversa
    TextButton {
        Layout.alignment: Qt.AlignRight
        visible: root.kind === "done" && root.cfg.showOpenChat !== false
        type: TextButton.Text
        text: Tr.tr("Open chat ↗")
        onClicked: root.openChat()
    }
}
