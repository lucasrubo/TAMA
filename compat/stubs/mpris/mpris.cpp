#include "mpris.h"

#include "mediabackend.h"

#include <QQmlEngine>
#include <QUrl>

#include <algorithm>
#include <cmath>

// ---- MprisPlayer ------------------------------------------------------------

MprisPlayer::MprisPlayer(MediaBackend *backend, const QString &key)
    : QObject(backend)
    , m_backend(backend)
    , m_key(key)
{
    m_s.key = key;
}

qreal MprisPlayer::position() const
{
    return extrapolatedPosition(m_s.positionSec, m_s.positionAtMs, MediaBackend::nowMs(), m_s.rate, isPlaying(),
                                m_s.lengthSec);
}

void MprisPlayer::seekTo(double sec)
{
    if (!seekable() || !std::isfinite(sec))
        return;
    sec = std::clamp(sec, 0.0, m_s.lengthSec);
    // Valor local na hora (a barra não volta enquanto o SMTC responde).
    m_s.positionSec = sec;
    m_s.positionAtMs = MediaBackend::nowMs();
    emit positionChanged();
    m_backend->command(this, MediaCommand::SeekTo, sec);
}

void MprisPlayer::setPosition(qreal v)
{
    seekTo(v);
}

void MprisPlayer::seek(qreal offset)
{
    if (seekable())
        seekTo(position() + offset);
}

QVariantMap MprisPlayer::metadata() const
{
    QVariantMap m{
        {QStringLiteral("xesam:title"), m_s.title},
        {QStringLiteral("xesam:artist"), m_s.artist.isEmpty() ? QStringList() : QStringList{m_s.artist}},
        {QStringLiteral("xesam:album"), m_s.album},
        {QStringLiteral("xesam:albumArtist"),
         m_s.albumArtist.isEmpty() ? QStringList() : QStringList{m_s.albumArtist}},
        {QStringLiteral("mpris:trackid"), m_s.trackKey},
    };
    if (m_s.lengthSec > 0)
        m.insert(QStringLiteral("mpris:length"), qlonglong(std::llround(m_s.lengthSec * 1e6)));
    if (!m_artUrl.isEmpty())
        m.insert(QStringLiteral("mpris:artUrl"), m_artUrl);
    return m;
}

void MprisPlayer::setPlaybackState(int s)
{
    switch (s) {
    case 1: play(); break;
    case 2: pause(); break;
    case 0: stop(); break;
    default: break;
    }
}

void MprisPlayer::setPlaying(bool p)
{
    if (p)
        play();
    else
        pause();
}

void MprisPlayer::setLoopState(int s)
{
    if (m_s.loopSupported && s >= 0 && s <= 2 && s != m_s.loopState)
        m_backend->command(this, MediaCommand::SetLoop, s);
}

void MprisPlayer::setRate(qreal r)
{
    if (std::isfinite(r) && r > 0 && r != m_s.rate)
        m_backend->command(this, MediaCommand::SetRate, r);
}

void MprisPlayer::setShuffle(bool s)
{
    if (m_s.shuffleSupported && s != m_s.shuffle)
        m_backend->command(this, MediaCommand::SetShuffle, s ? 1 : 0);
}

void MprisPlayer::play()
{
    m_backend->command(this, MediaCommand::Play);
}

void MprisPlayer::pause()
{
    m_backend->command(this, MediaCommand::Pause);
}

void MprisPlayer::togglePlaying()
{
    if (m_s.canToggle)
        m_backend->command(this, MediaCommand::Toggle);
    else
        m_backend->command(this, isPlaying() ? MediaCommand::Pause : MediaCommand::Play);
}

void MprisPlayer::stop()
{
    m_backend->command(this, MediaCommand::Stop);
}

void MprisPlayer::next()
{
    m_backend->command(this, MediaCommand::Next);
}

void MprisPlayer::previous()
{
    m_backend->command(this, MediaCommand::Previous);
}

namespace {
void warnUnsupported()
{
    static bool warned = false;
    if (warned)
        return;
    warned = true;
    qWarning("[Mpris] raise/quit/openUri não existem nas sessões de mídia do Windows");
}
} // namespace

void MprisPlayer::raise()
{
    warnUnsupported();
}

void MprisPlayer::quit()
{
    warnUnsupported();
}

void MprisPlayer::openUri(const QString &)
{
    warnUnsupported();
}

void MprisPlayer::apply(const MediaSession &in)
{
    const MediaSession o = m_s;
    m_s = in;
    m_s.key = m_key;
    m_s.artBytes.clear();
    m_s.artMime.clear();
    m_s.artState = MediaSession::ArtState::Keep;

    if (o.canPlay != m_s.canPlay || o.canPause != m_s.canPause || o.canToggle != m_s.canToggle
        || o.canNext != m_s.canNext || o.canPrevious != m_s.canPrevious || o.canStop != m_s.canStop
        || o.canSeek != m_s.canSeek)
        emit capsChanged();
    if (o.identity != m_s.identity)
        emit identityChanged();
    if (o.aumid != m_s.aumid)
        emit desktopEntryChanged();
    if (o.title != m_s.title)
        emit trackTitleChanged();
    if (o.artist != m_s.artist)
        emit trackArtistChanged();
    if (o.album != m_s.album)
        emit trackAlbumChanged();
    if (o.albumArtist != m_s.albumArtist)
        emit trackAlbumArtistChanged();
    if (o.lengthSec != m_s.lengthSec)
        emit lengthChanged();
    if ((o.canSeek || o.lengthSec > 0) != positionSupported())
        emit positionSupportedChanged();
    if (o.title != m_s.title || o.artist != m_s.artist || o.album != m_s.album || o.albumArtist != m_s.albumArtist
        || o.lengthSec != m_s.lengthSec || o.trackKey != m_s.trackKey)
        emit metadataChanged();
    if (o.playbackState != m_s.playbackState)
        emit playbackStateChanged();
    if ((o.playbackState == 1) != isPlaying())
        emit isPlayingChanged();
    if (o.loopState != m_s.loopState)
        emit loopStateChanged();
    if (o.loopSupported != m_s.loopSupported)
        emit loopSupportedChanged();
    if (o.shuffle != m_s.shuffle)
        emit shuffleChanged();
    if (o.shuffleSupported != m_s.shuffleSupported)
        emit shuffleSupportedChanged();
    if (o.rate != m_s.rate)
        emit rateChanged();
    if (o.positionSec != m_s.positionSec || o.positionAtMs != m_s.positionAtMs || o.rate != m_s.rate
        || o.playbackState != m_s.playbackState || o.lengthSec != m_s.lengthSec)
        emit positionChanged();
}

void MprisPlayer::setArt(const QString &path)
{
    if (path == m_artPath)
        return;
    m_artPath = path;
    m_artUrl = path.isEmpty() ? QString() : QUrl::fromLocalFile(path).toString();
    emit trackArtUrlChanged();
    emit metadataChanged();
}

// ---- Mpris ------------------------------------------------------------------

Mpris::Mpris(MediaBackend *backend)
    : m_backend(backend)
{
}

Mpris *Mpris::create(QQmlEngine *, QJSEngine *)
{
    return new Mpris(MediaBackend::instance());
}

ObjectModel *Mpris::players() const
{
    return m_backend->players();
}
