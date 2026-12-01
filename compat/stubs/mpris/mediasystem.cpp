// Funções puras, cache de capas, fila de comandos e a escolha real/falso do IMediaSystem.
#include "mediasystem.h"
#include "mediasystem_fake.h"

#include "v2/paths.h"
#include "v2/system.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSaveFile>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cmath>

QString sessionKey(const QString &aumid, int ordinal)
{
    return aumid + QLatin1Char('#') + QString::number(ordinal);
}

QString mediaTrackKey(const QString &title, const QString &artist, const QString &album)
{
    return title + QChar(0x1f) + artist + QChar(0x1f) + album;
}

QString identityFromAumid(const QString &aumid)
{
    const qsizetype bang = aumid.lastIndexOf(QLatin1Char('!'));
    if (bang >= 0 && bang + 1 < aumid.size())
        return aumid.mid(bang + 1);
    QString name = aumid;
    const qsizetype slash = std::max(name.lastIndexOf(QLatin1Char('\\')), name.lastIndexOf(QLatin1Char('/')));
    if (slash >= 0)
        name = name.mid(slash + 1);
    if (name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive) && name.size() > 4)
        name.chop(4);
    return name;
}

double extrapolatedPosition(double pos, qint64 atMs, qint64 nowMs, double rate, bool playing, double length)
{
    if (!std::isfinite(pos))
        pos = 0;
    if (!playing)
        return pos;
    if (!std::isfinite(rate))
        rate = 1;
    // Relógio do player à frente do nosso (LastUpdatedTime no futuro): não anda para trás.
    double p = pos + double(std::max<qint64>(0, nowMs - atMs)) / 1000.0 * rate;
    if (p < 0)
        p = 0;
    if (length > 0 && p > length)
        p = length;
    return p;
}

int playbackFromSmtc(int status)
{
    switch (status) {
    case 4: return 1; // Playing
    case 5: return 2; // Paused
    default: return 0;
    }
}

QString mediaArtDir()
{
    const QString env = qEnvironmentVariable("TAMASHI2_MEDIA_ART_DIR");
    if (!env.isEmpty())
        return env;
    return v2::stateDir() + QStringLiteral("/media-art");
}

namespace {

QString artExtension(const QString &mime)
{
    const QString m = mime.toLower();
    if (m.contains(QLatin1String("png")))
        return QStringLiteral("png");
    if (m.contains(QLatin1String("bmp")))
        return QStringLiteral("bmp");
    if (m.contains(QLatin1String("webp")))
        return QStringLiteral("webp");
    return QStringLiteral("jpg");
}

} // namespace

void pruneMediaArt(const QString &dir, const QSet<QString> &keep, int maxFiles, qint64 maxBytes)
{
    const QFileInfoList files = QDir(dir).entryInfoList({QStringLiteral("*.png"), QStringLiteral("*.jpg"),
                                                         QStringLiteral("*.bmp"), QStringLiteral("*.webp")},
                                                        QDir::Files, QDir::Time); // mais nova primeiro
    QSet<QString> keepAbs;
    for (const QString &k : keep)
        keepAbs.insert(QFileInfo(k).absoluteFilePath());
    int count = 0;
    qint64 total = 0;
    for (const QFileInfo &fi : files) {
        if (keepAbs.contains(fi.absoluteFilePath())) {
            ++count;
            total += fi.size();
        }
    }
    // Das não referenciadas, ficam as mais novas que ainda cabem; as mais velhas saem.
    for (const QFileInfo &fi : files) {
        if (keepAbs.contains(fi.absoluteFilePath()))
            continue;
        if (count < maxFiles && total + fi.size() <= maxBytes) {
            ++count;
            total += fi.size();
            continue;
        }
        QFile::remove(fi.absoluteFilePath());
    }
}

QString mediaArtPath(const QByteArray &bytes, const QString &mime, const QString &dir)
{
    if (bytes.isEmpty() || dir.isEmpty())
        return QString();
    const QString name = QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha1).toHex())
        + QLatin1Char('.') + artExtension(mime);
    return QDir(dir).filePath(name);
}

QString storeMediaArt(const QByteArray &bytes, const QString &mime, const QString &dir, const QSet<QString> &inUse)
{
    if (bytes.isEmpty() || dir.isEmpty())
        return QString();
    if (!QDir().mkpath(dir))
        return QString();
    const QString path = mediaArtPath(bytes, mime, dir);
    if (QFileInfo::exists(path)) {
        // Capa reaproveitada: renova a data para a poda não a levar.
        QFile f(path);
        if (f.open(QIODevice::ReadWrite))
            f.setFileTime(QDateTime::currentDateTime(), QFileDevice::FileModificationTime);
    } else {
        QSaveFile f(path);
        if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size() || !f.commit())
            return QString();
    }
    QSet<QString> keep = inUse;
    keep.insert(path);
    pruneMediaArt(dir, keep, kMaxMediaArtFiles, kMaxMediaArtBytes);
    return path;
}

bool MediaArtTracker::shouldRead(const QString &key, const QString &trackKey, qint64 nowMs)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end() || it->trackKey != trackKey) {
        m_entries.insert(key, Entry{trackKey, {}, true});
        return true;
    }
    if (!it->due.isEmpty() && it->due.constFirst() <= nowMs) {
        it->due.removeFirst();
        return true;
    }
    return false;
}

MediaSession::ArtState MediaArtTracker::result(const QString &key, const QString &trackKey, bool found, qint64 nowMs)
{
    auto it = m_entries.find(key);
    if (it == m_entries.end() || it->trackKey != trackKey)
        return found ? MediaSession::ArtState::Set : MediaSession::ArtState::Keep;
    const bool fresh = it->fresh;
    it->fresh = false;
    if (found) {
        it->due.clear();
        return MediaSession::ArtState::Set;
    }
    if (fresh) {
        it->due = {nowMs + 1500, nowMs + 4000, nowMs + 9000};
        return MediaSession::ArtState::Cleared;
    }
    return MediaSession::ArtState::Keep; // releitura ainda sem capa: já está limpa
}

void MediaArtTracker::skipDue(const QString &key, qint64 nowMs)
{
    auto it = m_entries.find(key);
    if (it != m_entries.end())
        while (!it->due.isEmpty() && it->due.constFirst() <= nowMs)
            it->due.removeFirst();
}

void MediaArtTracker::retain(const QSet<QString> &keys)
{
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (keys.contains(it.key()))
            ++it;
        else
            it = m_entries.erase(it);
    }
}

qint64 MediaArtTracker::nextDueMs() const
{
    qint64 next = 0;
    for (const Entry &e : m_entries)
        if (!e.due.isEmpty() && (next == 0 || e.due.constFirst() < next))
            next = e.due.constFirst();
    return next;
}

void MediaCommandQueue::push(const QString &key, MediaCommand command, double value)
{
    std::lock_guard l(m_mu);
    const bool coalesce = command == MediaCommand::SeekTo || command == MediaCommand::SetLoop
        || command == MediaCommand::SetShuffle || command == MediaCommand::SetRate;
    if (coalesce) {
        for (Job &j : m_jobs) {
            if (j.key == key && j.command == command) {
                j.value = value;
                return;
            }
        }
    }
    m_jobs.append(Job{key, command, value});
}

QList<MediaCommandQueue::Job> MediaCommandQueue::takeAll()
{
    std::lock_guard l(m_mu);
    QList<Job> out;
    out.swap(m_jobs);
    return out;
}

bool isDeadMediaBackendError(long hr)
{
    const quint32 u = quint32(hr);
    return u == 0x80010108u    // RPC_E_DISCONNECTED
        || u == 0x800706BAu    // HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)
        || u == 0x80010007u    // RPC_E_SERVER_DIED
        || u == 0x80010012u;   // RPC_E_SERVER_DIED_DNE
}

MediaHealth::Action MediaHealth::record(long hr)
{
    if (hr >= 0) {
        m_failures = 0;
        return Ok;
    }
    if (isDeadMediaBackendError(hr) || ++m_failures >= kMaxFailures) {
        m_failures = 0;
        return Reset;
    }
    return Retry;
}

bool mediaStalled(qint64 busySinceMs, qint64 nowMs, qint64 limitMs)
{
    return busySinceMs > 0 && nowMs - busySinceMs >= limitMs;
}

long runMediaBatch(const QList<std::function<void()>> &steps, const std::function<long(std::exception_ptr)> &errorCode)
{
    for (const std::function<void()> &step : steps) {
        try {
            step();
        } catch (...) {
            long hr = long(0x80004005u); // E_FAIL
            try {
                if (errorCode)
                    hr = errorCode(std::current_exception());
            } catch (...) {
            }
            return hr == 0 ? long(0x80004005u) : hr;
        }
    }
    return 0;
}

namespace {

std::atomic<int> g_realCreated{0};
std::atomic<bool> g_testProcess{false};

// Mesma regra do IAudioSystem: processo de teste ou sistema falso nunca recebe o real (ele
// pausaria ou pularia a música do usuário).
bool mustBeFake()
{
    return g_testProcess.load() || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

} // namespace

void markMediaTestProcess()
{
    g_testProcess = true;
}

int realMediaSystemsCreated()
{
    return g_realCreated.load();
}

std::shared_ptr<IMediaSystem> shareOnMainThread(std::unique_ptr<IMediaSystem> sys)
{
    return std::shared_ptr<IMediaSystem>(sys.release(), [](IMediaSystem *p) {
        QCoreApplication *app = QCoreApplication::instance();
        if (!app || QThread::currentThread() == app->thread()) {
            delete p;
            return;
        }
        QMetaObject::invokeMethod(app, [p] { delete p; }, Qt::QueuedConnection);
    });
}

std::unique_ptr<IMediaSystem> IMediaSystem::create()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[Mpris] usando o IMediaSystem real");
        return createWinMediaSystem();
    }
    static std::atomic<bool> warned{false};
    if (!v2::sys::usingFakeSystem() && qEnvironmentVariableIsSet("TAMASHI2_TESTING") && !warned.exchange(true))
        qWarning("[Mpris] IMediaSystem: usando FAKE porque TAMASHI2_TESTING está definido");
    auto fake = std::make_unique<FakeMediaSystem>();
    fake->state = mediaSnapshotFromJson(qgetenv("TAMASHI2_FAKE_MEDIA"));
    return fake;
}
