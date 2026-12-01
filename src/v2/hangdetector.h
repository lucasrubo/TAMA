#pragma once

// Detecção de travamento do v2, pura (o relógio entra por parâmetro): o watchdog
// chama heartbeat(agora, fase) quando vê o batimento mudar e pergunta isHung(agora).
// Antes do primeiro batimento nunca está travado. Três fases (I6 da revisão final; EXITING
// da fase 2b): STARTING (o batimento começou, mas o loop de eventos ainda não rodou: a
// engine QML pode estar carregando o shell.qml com a thread principal presa) usa
// startupTimeoutMs (padrão 150 s); RUNNING (o loop já rodou) usa timeoutMs (padrão 30 s);
// EXITING (a saída religa o Explorer com a thread principal presa: encerrar o original,
// esperar o Winlogon, lançar, mutex) usa exitTimeoutMs (padrão 90 s).

#include <QtGlobal>

namespace v2 {

class HangDetector
{
public:
    enum class Phase { Starting, Running, Exiting };

    explicit HangDetector(qint64 timeoutMs = 30000, qint64 startupTimeoutMs = 150000, qint64 exitTimeoutMs = 90000)
        : m_timeoutMs(timeoutMs), m_startupTimeoutMs(startupTimeoutMs), m_exitTimeoutMs(exitTimeoutMs)
    {
    }
    // running = fase RUNNING (false = STARTING). Sem o segundo argumento conta como RUNNING.
    void heartbeat(qint64 nowMs, bool running = true) { heartbeat(nowMs, running ? Phase::Running : Phase::Starting); }
    void heartbeat(qint64 nowMs, Phase phase)
    {
        m_last = nowMs;
        m_beaten = true;
        m_phase = phase;
    }
    // A fase mudou sem carimbo novo: só troca o timeout (não conta como batimento).
    void setRunning(bool running) { m_phase = running ? Phase::Running : Phase::Starting; }
    void setPhase(Phase phase) { m_phase = phase; }
    bool running() const { return m_phase == Phase::Running; }
    Phase phase() const { return m_phase; }
    qint64 timeoutMs() const
    {
        return m_phase == Phase::Running ? m_timeoutMs : m_phase == Phase::Starting ? m_startupTimeoutMs : m_exitTimeoutMs;
    }
    bool isHung(qint64 nowMs) const { return m_beaten && nowMs - m_last > timeoutMs(); }

private:
    qint64 m_timeoutMs;
    qint64 m_startupTimeoutMs;
    qint64 m_exitTimeoutMs;
    qint64 m_last = 0;
    bool m_beaten = false;
    Phase m_phase = Phase::Running;
};

} // namespace v2
