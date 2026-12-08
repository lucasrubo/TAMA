pragma Singleton

import QtQuick
import Quickshell
import Tamashi.Claude

// Tamashi v2: estado do Claude Code para a barra, o popout e a aba do Dashboard (módulo C++
// Tamashi.Claude, compat/claude/). Ver caelestia/PATCHES.md.
Singleton {
    id: root

    readonly property var cfg: ClaudeConfig.values
    readonly property var live: ClaudeSessions.live
    readonly property var pending: ClaudeSessions.pending
    readonly property bool hasPending: (pending.id ?? 0) > 0

    // A sessão que acabou de terminar fica uns segundos na barra (check verde).
    property string doneSession: ""
    readonly property bool showDone: doneSession !== ""

    // O Claude ocupa o espaço da aba ativa: trabalhando, esperando você ou acabou de terminar.
    readonly property bool inBar: cfg.bar !== false && (!!live.id || hasPending || showDone)

    // A sessão que a barra mostra: a do aviso, a ao vivo ou a que terminou.
    readonly property string sessionId: hasPending ? pending.sessionId : (live.id ?? doneSession)
    readonly property var session: ClaudeSessions.sessions.find(s => s.id === sessionId) ?? ({})

    // working | waiting | done | idle (o asterisco da barra)
    readonly property string status: {
        if (hasPending)
            return pending.kind === "done" ? "done" : "waiting";
        if (live.id)
            return live.status === "waiting" ? "waiting" : "working";
        return showDone ? "done" : "idle";
    }

    readonly property color tint: cfg.color === "theme" ? Colours.palette.m3primary : "#d97757"

    // O fantasma do TAMA na barra (Logo.meshColours): degradê laranja do Claude trabalhando,
    // amarelo esperando você, verde quando termina.
    readonly property list<color> ghostColours: {
        switch (status) {
        case "waiting":
            return ["#FFF6C2", "#FFC94A", "#E8A317", "#8A5A00", "#2B1C00"];
        case "done":
            return doneColours;
        default:
            return ["#FFD0B5", "#FFB04A", "#D97757", "#8A3520", "#2A120C"];
        }
    }

    readonly property list<color> doneColours: ["#D8FFE4", "#7CF0A0", "#2FBF62", "#136B35", "#06240F"]

    // A sessão que terminou e você ainda não abriu: o fantasma do topo fica verde até o clique
    // (OsIcon.qml), que abre o chat dela.
    property string resolvedSession: ""

    function openResolved(): void {
        const id = resolvedSession;
        resolvedSession = "";
        openChat(id);
    }

    // Barra de progresso embaixo do asterisco (ClaudeConfig barProgress): -1 = sem barra.
    readonly property real progress: {
        switch (cfg.barProgress) {
        case "tasks":
            return taskRatio(session);
        case "context":
            return session.contextRatio ?? 0;
        case "session":
            return ClaudeUsage.hasLimits ? ClaudeUsage.session : 0;
        case "week":
            return ClaudeUsage.hasLimits ? ClaudeUsage.week : 0;
        default:
            return -1;
        }
    }

    // A aba Claude do Dashboard está aberta (o ClaudeTab liga/desliga).
    property int tabsOpen: 0
    readonly property bool usageWanted: tabsOpen > 0 || (inBar && (cfg.barProgress === "session" || cfg.barProgress === "week"))

    // O relógio dos tempos (turno, "há 3 min", tempo que falta do aviso).
    property real now: Date.now()

    // Quanto da lista de tarefas da sessão está concluído; sem lista, o contexto usado.
    function taskRatio(s: var): real {
        const total = s?.tasksTotal ?? 0;
        return total > 0 ? (s.tasksDone ?? 0) / total : (s?.contextRatio ?? 0);
    }

    function openChat(sessionId: string): void {
        const address = ClaudeSessions.openChat(sessionId);
        if (address)
            Hypr.dispatch(`focuswindow address:${address}`);
    }

    // 75 → "1:15"
    function clock(ms: real): string {
        const s = Math.max(0, Math.floor(ms / 1000));
        const h = Math.floor(s / 3600);
        const m = Math.floor(s / 60) % 60;
        const pad = n => String(n).padStart(2, "0");
        return h > 0 ? `${h}:${pad(m)}:${pad(s % 60)}` : `${m}:${pad(s % 60)}`;
    }

    // 1234567 → "1.2M"
    function tokens(n: real): string {
        if (n >= 1e9)
            return (n / 1e9).toFixed(1) + "B";
        if (n >= 1e6)
            return (n / 1e6).toFixed(1) + "M";
        if (n >= 1e3)
            return (n / 1e3).toFixed(n >= 1e4 ? 0 : 1) + "k";
        return String(Math.round(n));
    }

    Binding {
        target: ClaudeUsage
        property: "active"
        value: root.usageWanted
    }

    Connections {
        function onFinished(sessionId: string): void {
            root.doneSession = sessionId;
            root.resolvedSession = sessionId;
            doneTimer.restart();
        }

        function onLiveChanged(): void {
            // Um turno novo da mesma sessão tira o "pronto" na hora.
            if (root.live.id && root.live.id === root.doneSession)
                root.doneSession = "";
            if (root.live.id && root.live.id === root.resolvedSession)
                root.resolvedSession = "";
        }

        target: ClaudeSessions
    }

    Timer {
        id: doneTimer

        interval: 5000
        onTriggered: root.doneSession = ""
    }

    Timer {
        interval: 1000
        repeat: true
        running: root.inBar || root.tabsOpen > 0
        triggeredOnStart: true
        onTriggered: root.now = Date.now()
    }
}
