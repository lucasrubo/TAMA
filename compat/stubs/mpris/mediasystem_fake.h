#pragma once

// IMediaSystem falso: aplica cada comando em `state`, anota em `calls` e entrega o
// instantâneo ao listener por QTimer::singleShot(jobDelayMs) (na thread principal). Nunca lê
// nem controla sessões de mídia reais.
#include "mediasystem.h"

#include <QObject>
#include <QStringList>

class FakeMediaSystem : public IMediaSystem
{
public:
    FakeMediaSystem();
    ~FakeMediaSystem() override;

    MediaSnapshot state;
    int jobDelayMs = 0; // o lote demora isso (simula um SMTC lento)
    // "play <k>", "pause <k>", "toggle <k>", "stop <k>", "next <k>", "previous <k>",
    // "seek <k> 12.50", "loop <k> 1", "shuffle <k> 1", "rate <k> 1.50"
    QStringList calls;

    void setListener(Listener listener) override { m_listener = std::move(listener); }
    void requestRefresh() override;
    void command(const QString &key, MediaCommand c, double value = 0) override;

    // Mudança "de fora" (faixa nova, player aberto/fechado): vira o estado e vai ao listener.
    // artState/artBytes de cada sessão vão uma vez; depois de entregues voltam a Keep.
    void emitExternal(MediaSnapshot s);
    // SMTC caiu (false: instantâneo com available falso, comandos anotados sem efeito) ou
    // voltou (true).
    void setAvailable(bool on);

private:
    void deliver();
    Listener m_listener;
    QObject *m_ctx; // contexto dos timers: morre com o falso, os pendentes não disparam
};
