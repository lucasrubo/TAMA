#pragma once

// IWindowSystem falso: janelas de uma lista, pedidos anotados em `calls`. Nunca lê nem
// mexe nas janelas reais.
#include "windowsystem.h"

#include <QHash>
#include <QPoint>
#include <QMutex>
#include <QSet>
#include <QStringList>

#include <atomic>

class FakeWindowSystem : public IWindowSystem
{
public:
    QList<WindowInfo> windows;  // copiado a cada snapshot (sob mutex; ver setWindows)
    quintptr fg = 0;
    QSet<quintptr> ownHwnds;     // janelas "do próprio v2"
    QSet<quintptr> desktopHwnds; // "Progman/WorkerW"
    int snapshotDelayMs = 0;     // a varredura demora isso (simula um app travado)
    std::atomic<int> snapshotCount{0};
    QStringList calls; // "focus 0x1a2b", "close 0x1a2b", "topmost 0x1a2b 1", "refused close 0x1a2b"
    // Estado "atual" de um HWND quando a ação chega (simula janela fechada ou HWND
    // reaproveitado por outro processo entre a varredura e a ação).
    QSet<quintptr> vanished;
    QHash<quintptr, quint32> livePid; // ausente = o pid da varredura

    QList<WindowInfo> snapshot() override;
    quintptr foreground() override { return fg; }
    bool isOwnWindow(quintptr hwnd) override { return ownHwnds.contains(hwnd); }
    bool isDesktopWindow(quintptr hwnd) override { return desktopHwnds.contains(hwnd); }
    void startEvents(std::function<void()> changed, std::function<void(quintptr, bool)> moveSize = {}) override
    {
        m_changed = std::move(changed);
        m_moveSize = std::move(moveSize);
    }
    void stopEvents() override
    {
        m_changed = nullptr;
        m_moveSize = nullptr;
    }
    void focus(const WindowInfo &w) override;
    void close(const WindowInfo &w) override;
    void minimize(const WindowInfo &w) override;
    void setTopmost(const WindowInfo &w, bool on) override;
    bool place(const WindowInfo &w, const QRect &visible) override;
    void setFrame(const WindowInfo &w, QRgb border) override;
    void resetFrame(const WindowInfo &w) override;
    void restore(const WindowInfo &w) override;
    void hide(const WindowInfo &w) override;
    void show(const WindowInfo &w) override;
    void setShellHidden(const QSet<quintptr> &hwnds) override;
    void setOpacity(const WindowInfo &w, quint8 alpha) override;
    // Só anota com caminho (sem arquivo não é um pedido): os outros testes comparam `calls` inteiro.
    void setFadeStatePath(const QString &path) override
    {
        if (!path.isEmpty())
            calls << QStringLiteral("fadestate ") + path;
    }
    void recoverFades(const QString &path) override
    {
        if (!path.isEmpty())
            calls << QStringLiteral("recoverfades ") + path;
    }
    QRect workArea(const QString &monitor) override { return workAreas.value(monitor); }
    QPoint cursorPos() override { return cursor; }
    QString monitorAt(const QPoint &p) override
    {
        for (auto it = workAreas.constBegin(); it != workAreas.constEnd(); ++it)
            if (it.value().contains(p))
                return it.key();
        return {};
    }

    QHash<QString, QRect> workAreas;
    QPoint cursor;
    QSet<quintptr> refusePlace; // place() devolve false para estes HWND
    // Existem mas não estão visíveis: a varredura só os lista se estiverem em setShellHidden
    // (com shellHidden = true), como o real.
    QList<WindowInfo> invisible;
    // Como o real: só as de `invisible` saem marcadas shellHidden; uma de `windows` (visível) sai
    // como visível mesmo estando no setShellHidden (o app se mostrou sozinho).
    bool onlyInvisibleShellHidden = false;

    // Como um WinEvent: avisa quem chamou startEvents (na thread principal).
    void emitChanged()
    {
        if (m_changed)
            m_changed();
    }
    // Como EVENT_SYSTEM_MOVESIZESTART/END.
    void emitMoveSize(quintptr hwnd, bool started)
    {
        if (m_moveSize)
            m_moveSize(hwnd, started);
    }
    bool eventsStarted() const { return bool(m_changed); }

    // Para quem troca `windows` com uma varredura em andamento.
    void setWindows(const QList<WindowInfo> &list);

private:
    bool still(const WindowInfo &w, const QString &what);
    QMutex m_mu;
    QSet<quintptr> m_shellHidden; // sob m_mu
    std::function<void()> m_changed;
    std::function<void(quintptr, bool)> m_moveSize;
};
