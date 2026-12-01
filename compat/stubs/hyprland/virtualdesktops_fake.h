#pragma once

// IVirtualDesktopSystem falso: áreas numa lista, pedidos anotados em `calls`. Os trabalhos
// rodam em fila, um por vez, numa volta posterior do laço da thread principal (depois de
// `jobDelayMs`), e cada um termina chamando o listener, como o real. Nunca toca nas áreas
// reais.
#include "virtualdesktops.h"

#include <QObject>
#include <QStringList>

#include <deque>

class FakeVirtualDesktopSystem : public IVirtualDesktopSystem
{
public:
    QList<DesktopInfo> desktops;
    QString current;
    bool isAvailable = true;
    int jobDelayMs = 0; // cada trabalho demora isso (simula o Explorer travado)
    bool createAllowed = true; // false = build não conferido (canCreate() falso)
    int createCap = kMaxVirtualDesktops; // o "Explorer" não cria além disso (simula falha)
    QStringList calls;  // "switch <id>", "create <total>", "move 0x1a2b <id>"

    // n áreas com ids fakeDesktopId(0..n-1); a atual é a primeira.
    static QList<DesktopInfo> makeDesktops(int n);
    static QString fakeDesktopId(int index);

    bool available() override { return isAvailable; }
    bool canCreate() override { return isAvailable && createAllowed; }
    void setListener(Listener listener) override { m_listener = std::move(listener); }
    void requestRefresh() override;
    void switchTo(const QString &id) override;
    void createDesktops(int total) override;
    void moveWindow(quintptr hwnd, const QString &id) override;

    // Como uma mudança vista no registro: manda a lista agora (fora da fila).
    void emitChanged() { deliver(); }

private:
    void enqueue(std::function<void()> job);
    void runNext();
    void deliver();

    QObject m_ctx; // contexto dos timers: nada chega depois da destruição
    std::deque<std::function<void()>> m_queue;
    bool m_busy = false;
    Listener m_listener;
};
