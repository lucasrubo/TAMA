#pragma once

// IToggleSystem falso: guarda o estado em `state`, anota os pedidos em `calls` e entrega o
// estado ao listener na próxima volta do laço (QTimer::singleShot 0). Imita o modo avião
// (liga ⇒ Wi-Fi e Bluetooth desligam). Nunca toca o Windows.
#include "togglesystem.h"

#include <QObject>
#include <QStringList>

class FakeToggleSystem : public IToggleSystem
{
public:
    FakeToggleSystem();
    ~FakeToggleSystem() override;

    ToggleSnapshot state;
    QStringList calls; // "set <chave> <0|1>", "projection <modo>", "refresh"
    bool applySets = true; // false: anota o pedido mas o "Windows" não muda (pedido pendente)

    void setListener(Listener listener) override;
    void set(const QString &key, bool on) override;
    void setProjection(int mode) override;
    void refresh() override;

    // Mudança "de fora" (pelo Windows): vira o estado e vai ao listener.
    void emitExternal(ToggleSnapshot s);

private:
    void deliver();
    Listener m_listener;
    QObject *m_ctx;
};
