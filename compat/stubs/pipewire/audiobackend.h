#pragma once

// Estado de áudio do processo para o Quickshell.Services.Pipewire (compat): um por processo,
// na thread principal. Recebe os instantâneos do IAudioSystem e mantém um PwNode por
// dispositivo (AudioDevice.id) e por app tocando som (AudioStream.key), reaproveitado entre
// instantâneos. O singleton QML `Pipewire` (pipewire.h) só embrulha esta instância, então o
// estado aquecido antes do engine.load (warmUp) já está pronto no Component.onCompleted.
//
// Volume/mudo gravados pelo QML: valor local na hora, pedido ao sistema e, por kLocalHoldMs
// (e até chegar um instantâneo depois do pedido), os instantâneos não mexem naquele campo
// daquele nó; ao fim vale o último instantâneo recebido. Pedido sem instantâneo em kHungMs
// = um aviso; nada espera.

#include <QHash>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

#include <memory>

#include "audiosystem.h"
#include "pipewire.h" // QPointer<PwNode> precisa do tipo completo

class AudioBackend : public QObject
{
    Q_OBJECT

public:
    static constexpr int kLocalHoldMs = 300;
    static constexpr int kHungMs = 2000;
    static constexpr int kWarmUpMs = 500; // teto da espera do warmUp

    static AudioBackend *instance();
    // Cria (se preciso), pede o primeiro instantâneo e espera pelo primeiro com dados
    // (available) até kWarmUpMs (laço local; só antes do engine.load). Um quit()/exit() que
    // chegue durante a espera encerra a espera na hora e é reenviado ao exec() principal.
    static void warmUp();
    // Troca o sistema (apaga os nós, volta a não pronto) e marca o processo como de teste.
    static void setSystemForTest(std::unique_ptr<IAudioSystem> sys);

    ObjectModel *nodes() const { return m_nodes; }
    PwNode *defaultSink() const { return m_defaultSink; }
    PwNode *defaultSource() const { return m_defaultSource; }
    bool ready() const { return m_ready; }
    // Nó de dispositivo → vira o padrão do seu lado; stream/nulo → ignora.
    void requestDefault(PwNode *node);

    // Nó ainda no modelo (não removido, à espera do deleteLater).
    bool isLive(const PwNode *n) const;
    // O QML já leu o estado (um singleton Pipewire foi criado).
    void markObserved() { m_observed = true; }

    // Usados pelo PwNodeAudio quando o QML grava (só pedem ao sistema; nó removido = nada).
    void writeVolume(PwNodeAudio *audio, float v);
    void writeMuted(PwNodeAudio *audio, bool m);

signals:
    void defaultsChanged();
    void readyChanged();
    void snapshotApplied(); // um instantâneo foi aplicado (testes)

private:
    explicit AudioBackend(std::unique_ptr<IAudioSystem> sys);
    ~AudioBackend() override;

    void attach(std::unique_ptr<IAudioSystem> sys);
    void applySnapshot(const AudioSnapshot &s);
    void requestSent();
    // Pedido pode ir ao sistema? Se não, qWarning uma vez por (tipo, motivo).
    bool canWrite(const char *what, const PwNode *n);

    std::shared_ptr<IAudioSystem> m_sys;
    ObjectModel *m_nodes;
    QHash<QString, PwNode *> m_byKey; // "d:<id>" / "s:<key>"
    QPointer<PwNode> m_defaultSink;
    QPointer<PwNode> m_defaultSource;
    bool m_ready = false;
    bool m_observed = false;
    bool m_hadData = false; // já chegou um instantâneo disponível (com dados)
    int m_nextId = 1;
    QTimer m_hung;
    bool m_warnedHung = false;
    QSet<QByteArray> m_warnedDrop;

    static AudioBackend *s_instance;
};
