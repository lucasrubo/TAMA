#pragma once

// INotificationSystem falso: guarda o estado em `state`, anota remove/open em `calls` e entrega
// o instantâneo ao listener na próxima volta do laço (QTimer::singleShot 0). Nunca toca a
// Central do Windows nem o registro.
#include "notifsystem.h"

#include <QObject>
#include <QStringList>

class FakeNotificationSystem : public INotificationSystem
{
public:
    FakeNotificationSystem();
    ~FakeNotificationSystem() override;

    NotifSnapshot state;
    QStringList calls; // "remove <id> <aumid>", "open <id>"

    void setListener(Listener listener) override;
    void remove(uint id, const QString &aumid) override;
    void open(const WinNotification &n) override;

    // Mudança "de fora" (toast novo, apagado no Windows): vira o estado e vai ao listener.
    void emitExternal(NotifSnapshot s);

private:
    void deliver();
    Listener m_listener;
    QObject *m_ctx; // contexto dos timers: morre com o falso, os pendentes não disparam
};
