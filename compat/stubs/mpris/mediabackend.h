#pragma once

// Estado de mídia do processo para o Quickshell.Services.Mpris (compat): um por processo, na
// thread principal. Recebe os instantâneos do IMediaSystem e mantém um MprisPlayer por
// sessão (MediaSession.key), reaproveitado entre instantâneos. O singleton QML `Mpris`
// (mpris.h) só embrulha esta instância.
//
// - Player novo: preenchido (inclusive a capa já gravada, se houver) antes de entrar no
//   modelo, sem trackChanged/postTrackChanged.
// - Ordem do modelo: currentKey primeiro, depois a do instantâneo; o modelo troca de uma vez.
// - trackKey mudou num player existente: trackChanged, aplica, postTrackChanged.
// - Capa: Set → storeMediaArt por QtConcurrent::run (inUse = capas dos players vivos),
//   aplicada se o trackKey ainda é o mesmo; Cleared, ou faixa nova sem Set → sem capa; Keep
//   na mesma faixa → mantém.
// - Comando sem instantâneo em kHungMs = um aviso; nada espera.

#include <QHash>
#include <QObject>
#include <QTimer>

#include <functional>
#include <memory>

#include "core/models.h"
#include "mediasystem.h"
#include "mpris.h"

class MediaBackend : public QObject
{
    Q_OBJECT

public:
    static constexpr int kHungMs = 2000;

    static MediaBackend *instance();
    // Troca o sistema (apaga os players) e marca o processo como de teste.
    static void setSystemForTest(std::unique_ptr<IMediaSystem> sys);
    // Relógio (epoch ms) usado na extrapolação da posição; vazio = relógio real.
    static void setClockForTest(std::function<qint64()> nowMs);
    static qint64 nowMs();

    ObjectModel *players() const { return m_players; }

    // Player ainda no modelo (não removido, à espera do deleteLater).
    bool isLive(const MprisPlayer *p) const;
    // Pelo MprisPlayer: só pede ao sistema (player removido = nada).
    void command(MprisPlayer *p, MediaCommand c, double value = 0);

signals:
    void snapshotApplied(); // um instantâneo foi aplicado (testes)

private:
    explicit MediaBackend(std::unique_ptr<IMediaSystem> sys);
    ~MediaBackend() override;

    void attach(std::unique_ptr<IMediaSystem> sys);
    void applySnapshot(const MediaSnapshot &s);
    void applyArt(MprisPlayer *p, const MediaSession &m, bool trackChanged);
    QSet<QString> artInUse() const;

    std::shared_ptr<IMediaSystem> m_sys;
    ObjectModel *m_players;
    QHash<QString, MprisPlayer *> m_byKey;
    QHash<MprisPlayer *, quint64> m_artSeq; // pedido de capa mais novo por player
    quint64 m_nextArtSeq = 1;
    QTimer m_hung;
    bool m_warnedHung = false;

    static MediaBackend *s_instance;
};
