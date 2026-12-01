#include "mediaservice.h"
#include "media.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QJSEngine>
#include <QPointer>

MediaService *MediaService::s_instance = nullptr;

namespace {

// AUMID -> nome legível: "Spotify.exe" -> "Spotify", "...!App" -> antes do "!".
QString appName(const QString &aumid)
{
    QString name = aumid.section(u'!', 0, 0).section(u'_', 0, 0);
    if (name.endsWith(QLatin1StringView(".exe"), Qt::CaseInsensitive))
        name.chop(4);
    name = QFileInfo(name).fileName();
    if (name.contains(u'.'))
        name = name.section(u'.', -1);
    return name;
}

} // namespace

MediaService::MediaService(QObject *parent)
    : QObject(parent)
{
    s_instance = this;
    QPointer<MediaService> self(this);
    media::start([self](const media::State &s) {
        QImage cover;
        if (!s.cover.empty())
            cover = QImage::fromData(s.cover.data(), int(s.cover.size()));
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, s, cover] {
            if (!self)
                return;
            self->m_available = s.hasSession;
            self->m_title = QString::fromStdWString(s.title);
            self->m_artist = QString::fromStdWString(s.artist);
            self->m_app = appName(QString::fromStdWString(s.app));
            self->m_playing = s.playing;
            self->m_canNext = s.canNext;
            self->m_canPrevious = s.canPrevious;
            self->m_canSeek = s.canSeek && s.durationMs > 0;
            self->m_durationMs = qreal(s.durationMs);
            // Logo depois de um seek ainda chega a posição medida antes dele:
            // a barra voltaria e pularia de novo. Só aceita a mais nova.
            const bool stale = s.positionAtMs < self->m_seekAtMs
                && QDateTime::currentMSecsSinceEpoch() - self->m_seekAtMs < 3000;
            if (!stale) {
                self->m_positionMs = qreal(s.positionMs);
                self->m_positionAtMs = qreal(s.positionAtMs);
            }
            if (s.coverRevision != self->m_coverRevision) {
                QMutexLocker lock(&self->m_coverLock);
                self->m_cover = cover;
                self->m_coverRevision = s.coverRevision;
            }
            emit self->changed();
        }, Qt::QueuedConnection);
    });
}

MediaService::~MediaService()
{
    media::stop();
    if (s_instance == this)
        s_instance = nullptr;
}

MediaService *MediaService::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

QString MediaService::cover() const
{
    QMutexLocker lock(&m_coverLock);
    return m_cover.isNull() ? QString() : QStringLiteral("image://mediacover/%1").arg(m_coverRevision);
}

QImage MediaService::coverImage() const
{
    QMutexLocker lock(&m_coverLock);
    return m_cover;
}

void MediaService::playPause()
{
    media::send(media::PlayPause);
}

void MediaService::next()
{
    media::send(media::Next);
}

void MediaService::previous()
{
    media::send(media::Previous);
}

void MediaService::seek(qreal positionMs)
{
    if (!m_canSeek)
        return;
    const qint64 target = qBound<qint64>(0, qint64(positionMs), qint64(m_durationMs));
    media::seek(target);
    // A barra já vai para lá; o app confirma pela timeline quando puder.
    m_seekAtMs = QDateTime::currentMSecsSinceEpoch();
    m_positionMs = qreal(target);
    m_positionAtMs = qreal(m_seekAtMs);
    emit changed();
}
