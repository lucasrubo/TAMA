pragma Singleton

import QtQuick
import Quickshell

// Singleton `Hyprland` (Quickshell.Hyprland) no Windows. Um monitor por tela
// (Quickshell.screens). Os workspaces são as áreas de trabalho virtuais do Windows
// (HyprBackend.workspaces, globais: o Windows não tem áreas por monitor): um
// HyprlandWorkspace por área, reaproveitado pelo id, todos no monitor focado; o ativo é o
// activeWorkspace de todo monitor. As janelas vêm do HyprBackend (C++: EnumWindows +
// WinEvent numa thread de trabalho): um HyprlandToplevel por janela, reaproveitado pelo
// endereço, no workspace da área dela. dispatch() vai para o HyprBackend.
Singleton {
    id: root

    readonly property string requestSocketPath: ""
    readonly property string eventSocketPath: ""
    readonly property bool usingLua: false

    readonly property ObjectModel monitors: ObjectModel {}
    readonly property ObjectModel workspaces: ObjectModel {}
    readonly property ObjectModel toplevels: ObjectModel {}

    readonly property HyprlandMonitor focusedMonitor: monitors.values.length > 0 ? monitors.values[0] : null
    readonly property HyprlandWorkspace focusedWorkspace: _activeWs
    readonly property HyprlandToplevel activeToplevel: _active

    property HyprlandToplevel _active: null
    property HyprlandWorkspace _activeWs: null
    property var _byAddress: ({})

    signal rawEvent(event: HyprlandEvent)

    function dispatch(request: string): bool {
        return HyprBackend.dispatch(request);
    }

    function _workspaceById(id: int): HyprlandWorkspace {
        for (const ws of workspaces.values)
            if (ws.id === id)
                return ws;
        return null;
    }

    function _monitorByName(name: string): HyprlandMonitor {
        for (const m of monitors.values)
            if (m.name === name)
                return m;
        return null;
    }

    function _syncToplevels(): void {
        const list = HyprBackend.windows;
        const activeAddress = HyprBackend.activeAddress;
        const seen = {};
        for (const w of list) {
            seen[w.address] = true;
            let t = _byAddress[w.address];
            if (!t) {
                t = toplevelComp.createObject(root, { address: w.address });
                _byAddress[w.address] = t;
                toplevels.insertObject(t);
            }
            t.title = w.title;
            // Só reatribui se mudou: cada atribuição avisa todos os bindings do lastIpcObject.
            const ipc = Object.assign({}, w, { address: "0x" + w.address });
            if (JSON.stringify(ipc) !== JSON.stringify(t.lastIpcObject))
                t.lastIpcObject = ipc;
            t.workspace = _workspaceById(w.workspace);
            t.monitor = _monitorByName(w.monitor) ?? focusedMonitor;
            t.activated = w.address === activeAddress;
        }
        for (const address of Object.keys(_byAddress)) {
            if (seen[address])
                continue;
            const t = _byAddress[address];
            delete _byAddress[address];
            toplevels.removeObject(t);
            for (const ws of workspaces.values)
                ws.toplevels.removeObject(t);
            if (_active === t)
                _active = null;
            t.destroy(); // adiado: um delegate pode estar lendo o objeto nesta volta
        }
        _active = _byAddress[activeAddress] ?? null;
        _syncWorkspaceToplevels();
    }

    function _syncWorkspaceToplevels(): void {
        for (const ws of workspaces.values) {
            const mine = toplevels.values.filter(t => t.workspace === ws);
            for (const t of [...ws.toplevels.values])
                if (!mine.includes(t))
                    ws.toplevels.removeObject(t);
            for (const t of mine)
                if (ws.toplevels.indexOf(t) < 0)
                    ws.toplevels.insertObject(t);
            const last = _active && _active.workspace === ws ? _active : (mine.length > 0 ? mine[0] : null);
            ws.hasFullscreen = mine.some(t => t.lastIpcObject.fullscreen > 1);
            const wsIpc = Object.assign({}, ws.lastIpcObject, {
                windows: mine.length,
                hasfullscreen: ws.hasFullscreen,
                lastwindow: last ? "0x" + last.address : "0x0",
                lastwindowtitle: last ? last.title : ""
            });
            if (JSON.stringify(wsIpc) !== JSON.stringify(ws.lastIpcObject))
                ws.lastIpcObject = wsIpc;
        }
    }

    function monitorFor(screen: var): HyprlandMonitor {
        if (!screen)
            return null;
        for (const m of monitors.values)
            if (m.name === screen.name)
                return m;
        return null;
    }

    function refreshMonitors(): void {
    }

    function refreshWorkspaces(): void {
    }

    function refreshToplevels(): void {
    }

    // Workspaces = HyprBackend.workspaces (ids 1..n), reaproveitados pelo id; todos no
    // monitor focado; o ativo vira o activeWorkspace de todo monitor.
    function _syncWorkspaces(): void {
        const list = HyprBackend.workspaces;
        const activeId = HyprBackend.activeWorkspace;
        const fm = focusedMonitor;
        const ids = list.map(w => w.id);
        for (const ws of [...workspaces.values]) {
            if (ids.includes(ws.id))
                continue;
            workspaces.removeObject(ws);
            ws.toplevels.clear();
            if (_activeWs === ws)
                _activeWs = null;
            ws.destroy(); // adiado: um delegate pode estar lendo o objeto nesta volta
        }
        for (const w of list) {
            let ws = _workspaceById(w.id);
            if (!ws) {
                ws = workspaceComp.createObject(root);
                ws.id = w.id;
                workspaces.insertObject(ws);
            }
            ws.name = w.name;
            ws.monitor = fm;
            ws.active = w.id === activeId;
            ws.focused = ws.active; // todos no monitor focado
            const ipc = Object.assign({
                windows: 0,
                hasfullscreen: false,
                lastwindow: "0x0",
                lastwindowtitle: ""
            }, ws.lastIpcObject, {
                id: ws.id,
                name: ws.name,
                monitor: fm ? fm.name : "",
                monitorID: fm ? fm.id : -1
            });
            if (JSON.stringify(ipc) !== JSON.stringify(ws.lastIpcObject))
                ws.lastIpcObject = ipc;
        }
        _activeWs = _workspaceById(activeId) ?? (workspaces.values.length > 0 ? workspaces.values[0] : null);
        for (const m of monitors.values) {
            m.activeWorkspace = _activeWs;
            const ipc = Object.assign({}, m.lastIpcObject, {
                activeWorkspace: { id: _activeWs ? _activeWs.id : 0, name: _activeWs ? _activeWs.name : "" }
            });
            if (JSON.stringify(ipc) !== JSON.stringify(m.lastIpcObject))
                m.lastIpcObject = ipc;
        }
    }

    function _sync(): void {
        const screens = Quickshell.screens;
        const names = screens.map(s => s.name);
        for (const m of [...monitors.values]) {
            if (!names.includes(m.name)) {
                monitors.removeObject(m);
                m.destroy();
            }
        }
        screens.forEach((s, i) => {
            let m = monitorFor(s);
            if (!m) {
                m = monitorComp.createObject(root, { name: s.name });
                monitors.insertObject(m);
            }
            const dpr = s.devicePixelRatio || 1;
            m.id = i;
            m.description = [s.manufacturer, s.model].filter(x => x).join(" ");
            m.x = Math.round(s.virtualX * dpr);
            m.y = Math.round(s.virtualY * dpr);
            m.width = Math.round(s.width * dpr);
            m.height = Math.round(s.height * dpr);
            m.scale = dpr;
            m.focused = i === 0;
            const ws = _activeWs;
            m.lastIpcObject = {
                id: m.id,
                name: m.name,
                description: m.description,
                make: s.manufacturer,
                model: s.model,
                width: m.width,
                height: m.height,
                x: m.x,
                y: m.y,
                scale: m.scale,
                transform: 0,
                focused: m.focused,
                disabled: false,
                reserved: [0, 0, 0, 0],
                activeWorkspace: { id: ws ? ws.id : 0, name: ws ? ws.name : "" },
                specialWorkspace: { id: 0, name: "" }
            };
        });
    }

    Component.onCompleted: {
        _sync();
        _syncWorkspaces();
        _syncToplevels();
    }

    Connections {
        function onScreensChanged(): void {
            root._sync();
            root._syncWorkspaces();
            root._syncToplevels();
        }

        target: Quickshell
    }

    Connections {
        function onWorkspacesChanged(): void {
            root._syncWorkspaces();
            root._syncToplevels();
        }

        function onActiveWorkspaceChanged(): void {
            root._syncWorkspaces();
            root._syncToplevels();
        }

        function onWindowsChanged(): void {
            root._syncToplevels();
        }

        function onActiveAddressChanged(): void {
            root._syncToplevels();
        }

        function onRawEvent(name: string, data: string): void {
            const e = eventComp.createObject(root, { name: name, data: data });
            root.rawEvent(e);
            e.destroy();
        }

        target: HyprBackend
    }

    Component {
        id: toplevelComp

        HyprlandToplevel {}
    }

    Component {
        id: eventComp

        HyprlandEvent {}
    }

    Component {
        id: monitorComp

        HyprlandMonitor {}
    }

    Component {
        id: workspaceComp

        HyprlandWorkspace {}
    }
}
