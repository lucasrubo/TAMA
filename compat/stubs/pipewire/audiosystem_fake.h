#pragma once

// IAudioSystem falso: aplica cada pedido em `state`, anota em `calls` e entrega o
// instantâneo ao listener por QTimer::singleShot(jobDelayMs) (na thread principal). Nunca lê
// nem muda o áudio real.
#include "audiosystem.h"

#include <QObject>
#include <QStringList>

class FakeAudioSystem : public IAudioSystem
{
public:
    FakeAudioSystem();
    ~FakeAudioSystem() override;

    AudioSnapshot state;
    int jobDelayMs = 0; // o lote demora isso (simula um driver lento)
    // "volume <id> 0.50", "mute <id> 1", "default <id>", "svolume <key> 0.30", "smute <key> 0"
    QStringList calls;

    void setListener(Listener listener) override { m_listener = std::move(listener); }
    void requestRefresh() override;
    void setVolume(const QString &deviceId, float v) override;
    void setMuted(const QString &deviceId, bool m) override;
    void setDefault(const QString &deviceId) override;
    void setStreamVolume(const QString &key, float v) override;
    void setStreamMuted(const QString &key, bool m) override;

    // Mudança "de fora" (tecla de volume, fone plugado): vira o estado e vai ao listener.
    void emitExternal(AudioSnapshot s);
    // Core Audio caiu (false: instantâneo com available falso, pedidos anotados mas sem
    // efeito) ou voltou (true).
    void setAvailable(bool on);

private:
    void deliver();
    Listener m_listener;
    QObject *m_ctx; // contexto dos timers: morre com o falso, os pendentes não disparam
};
