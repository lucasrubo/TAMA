pragma Singleton

import QtQuick
import Quickshell
import Quickshell.Io
import qs.utils

// Tamashi v2: eventos locais do calendário, salvos em <state>/calendar-events.json como
// [{id, date: "yyyy-MM-dd", time: "HH:mm" ou "", title}]. Sem sincronizar com nada.
// Ver caelestia/PATCHES.md.
Singleton {
    id: root

    property var events: []
    property bool loaded: false

    // "yyyy-MM-dd" na hora local (toISOString usaria UTC e trocaria o dia à noite)
    function keyFor(date: date): string {
        const pad = n => String(n).padStart(2, "0");
        return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}`;
    }

    // Eventos do dia, os sem hora primeiro e o resto pela hora
    function eventsOn(date: date): var {
        const key = keyFor(date);
        return events.filter(e => e.date === key).sort((a, b) => (a.time || "").localeCompare(b.time || "") || a.title.localeCompare(b.title));
    }

    function hasEvents(date: date): bool {
        const key = keyFor(date);
        return events.some(e => e.date === key);
    }

    function add(date: date, time: string, title: string): void {
        const t = title.trim();
        if (!t)
            return;
        const id = `${Date.now()}-${Math.floor(Math.random() * 1e6)}`;
        events = [...events, {
                id,
                date: keyFor(date),
                time: time.trim(),
                title: t
            }];
        save();
    }

    function remove(id: string): void {
        events = events.filter(e => e.id !== id);
        save();
    }

    function save(): void {
        storage.setText(JSON.stringify(events, null, 2));
    }

    FileView {
        id: storage

        printErrors: false
        path: `${Paths.state}/calendar-events.json`
        onLoaded: {
            try {
                const data = JSON.parse(text());
                root.events = Array.isArray(data) ? data.filter(e => e && typeof e.date === "string" && typeof e.title === "string") : [];
            } catch (e) {
                console.warn("calendar-events.json inválido:", e);
                root.events = [];
            }
            root.loaded = true;
        }
        onLoadFailed: err => {
            root.events = [];
            root.loaded = true;
        }
    }
}
