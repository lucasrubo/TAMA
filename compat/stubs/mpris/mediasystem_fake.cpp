#include "mediasystem_fake.h"

#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

namespace {

QString num(double v)
{
    return QString::number(v, 'f', 2);
}

QString commandCall(MediaCommand c, const QString &key, double value)
{
    switch (c) {
    case MediaCommand::Play: return QStringLiteral("play ") + key;
    case MediaCommand::Pause: return QStringLiteral("pause ") + key;
    case MediaCommand::Toggle: return QStringLiteral("toggle ") + key;
    case MediaCommand::Stop: return QStringLiteral("stop ") + key;
    case MediaCommand::Next: return QStringLiteral("next ") + key;
    case MediaCommand::Previous: return QStringLiteral("previous ") + key;
    case MediaCommand::SeekTo: return QStringLiteral("seek %1 %2").arg(key, num(value));
    case MediaCommand::SetLoop: return QStringLiteral("loop %1 %2").arg(key).arg(int(value));
    case MediaCommand::SetShuffle: return QStringLiteral("shuffle %1 %2").arg(key).arg(value != 0 ? 1 : 0);
    case MediaCommand::SetRate: return QStringLiteral("rate %1 %2").arg(key, num(value));
    }
    return QString();
}

QString mimeFromFile(const QString &path)
{
    const QString ext = QFileInfo(path).suffix().toLower();
    if (ext == QLatin1String("png"))
        return QStringLiteral("image/png");
    if (ext == QLatin1String("bmp"))
        return QStringLiteral("image/bmp");
    if (ext == QLatin1String("webp"))
        return QStringLiteral("image/webp");
    return QStringLiteral("image/jpeg");
}

} // namespace

FakeMediaSystem::FakeMediaSystem()
    : m_ctx(new QObject)
{
}

FakeMediaSystem::~FakeMediaSystem()
{
    delete m_ctx;
}

void FakeMediaSystem::deliver()
{
    QTimer::singleShot(qMax(0, jobDelayMs), m_ctx, [this] {
        if (m_listener)
            m_listener(state);
        // Capa só uma vez (como o real): os próximos instantâneos dizem "mantém".
        for (MediaSession &m : state.sessions) {
            m.artState = MediaSession::ArtState::Keep;
            m.artBytes.clear();
            m.artMime.clear();
        }
    });
}

void FakeMediaSystem::requestRefresh()
{
    deliver();
}

void FakeMediaSystem::command(const QString &key, MediaCommand c, double value)
{
    MediaSession *s = nullptr;
    for (MediaSession &m : state.sessions) {
        if (m.key == key) {
            s = &m;
            break;
        }
    }
    if (!s)
        return; // player fechado: ignorado
    calls << commandCall(c, key, value);
    if (!state.available)
        return deliver();
    switch (c) {
    case MediaCommand::Play: s->playbackState = 1; break;
    case MediaCommand::Pause: s->playbackState = 2; break;
    case MediaCommand::Toggle: s->playbackState = s->playbackState == 1 ? 2 : 1; break;
    case MediaCommand::Stop: s->playbackState = 0; break;
    case MediaCommand::Next:
    case MediaCommand::Previous: break;
    case MediaCommand::SeekTo:
        s->positionSec = value;
        s->positionAtMs = QDateTime::currentMSecsSinceEpoch();
        break;
    case MediaCommand::SetLoop: s->loopState = int(value); break;
    case MediaCommand::SetShuffle: s->shuffle = value != 0; break;
    case MediaCommand::SetRate: s->rate = value; break;
    }
    deliver();
}

void FakeMediaSystem::emitExternal(MediaSnapshot s)
{
    state = std::move(s);
    deliver();
}

void FakeMediaSystem::setAvailable(bool on)
{
    state.available = on;
    deliver();
}

MediaSnapshot mediaSnapshotFromJson(const QByteArray &json)
{
    MediaSnapshot out;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    out.currentKey = root.value(QLatin1String("currentKey")).toString();
    out.available = root.value(QLatin1String("available")).toBool(true);
    for (const QJsonValue &v : root.value(QLatin1String("sessions")).toArray()) {
        const QJsonObject o = v.toObject();
        auto str = [&o](const char *k) { return o.value(QLatin1String(k)).toString(); };
        auto boolean = [&o](const char *k) { return o.value(QLatin1String(k)).toBool(); };
        MediaSession m;
        m.key = str("key");
        if (m.key.isEmpty())
            continue;
        m.aumid = str("aumid");
        m.identity = str("identity");
        if (m.identity.isEmpty())
            m.identity = identityFromAumid(m.aumid);
        m.title = str("title");
        m.artist = str("artist");
        m.album = str("album");
        m.albumArtist = str("albumArtist");
        m.playbackState = o.value(QLatin1String("playbackState")).toInt();
        m.canPlay = boolean("canPlay");
        m.canPause = boolean("canPause");
        m.canToggle = boolean("canToggle");
        m.canNext = boolean("canNext");
        m.canPrevious = boolean("canPrevious");
        m.canStop = boolean("canStop");
        m.canSeek = boolean("canSeek");
        m.loopState = o.value(QLatin1String("loopState")).toInt();
        m.loopSupported = boolean("loopSupported");
        m.shuffle = boolean("shuffle");
        m.shuffleSupported = boolean("shuffleSupported");
        m.rate = o.value(QLatin1String("rate")).toDouble(1);
        m.positionSec = o.value(QLatin1String("positionSec")).toDouble();
        m.lengthSec = o.value(QLatin1String("lengthSec")).toDouble();
        m.positionAtMs = qint64(o.value(QLatin1String("positionAtMs")).toDouble());
        m.trackKey = mediaTrackKey(m.title, m.artist, m.album);
        const QString artFile = str("artFile");
        if (!artFile.isEmpty()) {
            QFile f(artFile);
            if (f.open(QIODevice::ReadOnly)) {
                m.artBytes = f.read(8 * 1024 * 1024);
                m.artMime = mimeFromFile(artFile);
                if (!m.artBytes.isEmpty())
                    m.artState = MediaSession::ArtState::Set;
            }
        }
        out.sessions << m;
    }
    return out;
}
