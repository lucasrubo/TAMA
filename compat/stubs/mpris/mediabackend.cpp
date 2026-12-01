#include "mediabackend.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QFuture>
#include <QMutex>
#include <QPointer>
#include <QSet>
#include <QtConcurrent>

MediaBackend *MediaBackend::s_instance = nullptr;

namespace {
QMutex g_testMu;
std::unique_ptr<IMediaSystem> g_testSystem; // usado pela próxima instância construída
std::function<qint64()> g_clock;            // só na thread principal

QString trackKeyOf(const MediaSession &m)
{
    return m.trackKey.isEmpty() ? mediaTrackKey(m.title, m.artist, m.album) : m.trackKey;
}
} // namespace

MediaBackend::MediaBackend(std::unique_ptr<IMediaSystem> sys)
    : QObject(QCoreApplication::instance())
    , m_players(new ObjectModel(this))
{
    m_hung.setSingleShot(true);
    m_hung.setInterval(kHungMs);
    connect(&m_hung, &QTimer::timeout, this, [this] {
        if (m_warnedHung)
            return;
        m_warnedHung = true;
        qWarning("[Mpris] sistema de mídia sem resposta");
    });
    attach(std::move(sys));
}

MediaBackend::~MediaBackend()
{
    if (m_sys)
        m_sys->setListener({});
    if (s_instance == this)
        s_instance = nullptr;
}

MediaBackend *MediaBackend::instance()
{
    if (!s_instance) {
        std::unique_ptr<IMediaSystem> sys;
        {
            QMutexLocker l(&g_testMu);
            sys = std::move(g_testSystem);
        }
        if (!sys)
            sys = IMediaSystem::create();
        s_instance = new MediaBackend(std::move(sys));
    }
    return s_instance;
}

void MediaBackend::setSystemForTest(std::unique_ptr<IMediaSystem> sys)
{
    markMediaTestProcess();
    if (!s_instance) {
        QMutexLocker l(&g_testMu);
        g_testSystem = std::move(sys);
        return;
    }
    s_instance->attach(std::move(sys));
}

void MediaBackend::setClockForTest(std::function<qint64()> nowMs)
{
    g_clock = std::move(nowMs);
}

qint64 MediaBackend::nowMs()
{
    return g_clock ? g_clock() : QDateTime::currentMSecsSinceEpoch();
}

void MediaBackend::attach(std::unique_ptr<IMediaSystem> sys)
{
    if (m_sys)
        m_sys->setListener({});
    m_sys.reset();
    m_hung.stop();
    m_warnedHung = false;

    // Troca de sistema (testes): sem players.
    const QList<QObject *> old = m_players->values();
    m_players->clear();
    m_byKey.clear();
    m_artSeq.clear();
    for (QObject *o : old)
        o->deleteLater();

    m_sys = shareOnMainThread(std::move(sys));
    QPointer<MediaBackend> self(this);
    m_sys->setListener([self](MediaSnapshot s) {
        if (self)
            self->applySnapshot(s);
    });
    m_sys->requestRefresh();
}

QSet<QString> MediaBackend::artInUse() const
{
    QSet<QString> out;
    for (MprisPlayer *p : m_byKey)
        if (!p->artPath().isEmpty())
            out.insert(p->artPath());
    return out;
}

void MediaBackend::applyArt(MprisPlayer *p, const MediaSession &m, bool trackChanged)
{
    using Art = MediaSession::ArtState;
    const bool set = m.artState == Art::Set && !m.artBytes.isEmpty();
    if (!set) {
        // Cleared, ou faixa nova sem capa nova: sem capa (não a da faixa anterior). Keep na
        // mesma faixa: mantém.
        if (m.artState == Art::Cleared || trackChanged) {
            m_artSeq.insert(p, m_nextArtSeq++); // pedido pendente da faixa anterior não vale
            p->setArt(QString());
        }
        return;
    }

    const QString dir = mediaArtDir();
    const quint64 seq = m_nextArtSeq++;
    m_artSeq.insert(p, seq);
    // Já gravada (mesma capa, ex.: faixa do mesmo álbum): aplica na hora; a gravação abaixo
    // só renova a data.
    const QString known = mediaArtPath(m.artBytes, m.artMime, dir);
    if (!known.isEmpty() && QFileInfo::exists(known))
        p->setArt(known);
    else if (trackChanged)
        p->setArt(QString());

    QSet<QString> inUse = artInUse();
    if (!known.isEmpty())
        inUse.insert(known);
    const QString trackKey = p->trackKey();
    QPointer<MprisPlayer> guard(p);
    (void)QtConcurrent::run([bytes = m.artBytes, mime = m.artMime, dir, inUse] {
        return storeMediaArt(bytes, mime, dir, inUse);
    }).then(this, [this, guard, seq, trackKey](const QString &path) {
        MprisPlayer *pl = guard.data();
        if (!pl || !isLive(pl) || m_artSeq.value(pl) != seq || pl->trackKey() != trackKey)
            return;
        pl->setArt(path);
    });
}

void MediaBackend::applySnapshot(const MediaSnapshot &s)
{
    m_hung.stop();
    m_warnedHung = false;

    // SMTC fora do ar: a lista pode estar vazia sem ser "nenhum player"; fica o que já se
    // sabia.
    if (s.available) {
        QList<MprisPlayer *> order;
        QSet<QString> seen;
        // Sessão atual primeiro, depois a ordem do GetSessions().
        QList<const MediaSession *> sessions;
        for (const MediaSession &m : s.sessions)
            if (!s.currentKey.isEmpty() && m.key == s.currentKey)
                sessions << &m;
        for (const MediaSession &m : s.sessions)
            if (s.currentKey.isEmpty() || m.key != s.currentKey)
                sessions << &m;

        for (const MediaSession *mp : std::as_const(sessions)) {
            if (mp->key.isEmpty() || seen.contains(mp->key))
                continue;
            seen.insert(mp->key);
            MediaSession m = *mp;
            m.trackKey = trackKeyOf(m);
            MprisPlayer *p = m_byKey.value(m.key);
            if (!p) {
                // Novo: tudo preenchido antes de entrar no modelo, sem sinais de faixa.
                p = new MprisPlayer(this, m.key);
                p->apply(m);
                m_byKey.insert(m.key, p);
                applyArt(p, m, false);
            } else if (p->trackKey() != m.trackKey) {
                emit p->trackChanged();
                p->apply(m);
                applyArt(p, m, true);
                emit p->postTrackChanged();
            } else {
                p->apply(m);
                applyArt(p, m, false);
            }
            order << p;
        }

        QList<MprisPlayer *> gone;
        for (auto it = m_byKey.begin(); it != m_byKey.end();) {
            if (seen.contains(it.key())) {
                ++it;
                continue;
            }
            gone << it.value();
            m_artSeq.remove(it.value());
            it = m_byKey.erase(it);
        }

        // Um valuesChanged por instantâneo que muda a lista; mover = o mesmo objeto. Os que
        // sumiram morrem adiados (o QML pode estar segurando).
        m_players->setObjects(QList<QObject *>(order.begin(), order.end()));
        for (MprisPlayer *p : std::as_const(gone))
            p->deleteLater();
    }

    emit snapshotApplied();
}

bool MediaBackend::isLive(const MprisPlayer *p) const
{
    return p && m_byKey.value(p->key()) == p;
}

void MediaBackend::command(MprisPlayer *p, MediaCommand c, double value)
{
    if (!m_sys || !isLive(p))
        return;
    m_sys->command(p->key(), c, value);
    if (!m_hung.isActive())
        m_hung.start();
}
