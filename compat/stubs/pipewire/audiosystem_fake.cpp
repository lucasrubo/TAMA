#include "audiosystem_fake.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

namespace {

QString num(float v)
{
    return QString::number(double(v), 'f', 2);
}

QString flag(bool b)
{
    return b ? QStringLiteral("1") : QStringLiteral("0");
}

} // namespace

FakeAudioSystem::FakeAudioSystem()
    : m_ctx(new QObject)
{
}

FakeAudioSystem::~FakeAudioSystem()
{
    delete m_ctx;
}

void FakeAudioSystem::deliver()
{
    QTimer::singleShot(qMax(0, jobDelayMs), m_ctx, [this] {
        if (m_listener)
            m_listener(state);
    });
}

void FakeAudioSystem::requestRefresh()
{
    deliver();
}

void FakeAudioSystem::setVolume(const QString &deviceId, float v)
{
    v = clampVolume(v);
    calls << QStringLiteral("volume %1 %2").arg(deviceId, num(v));
    if (!state.available)
        return deliver();
    for (AudioDevice &d : state.devices)
        if (d.id == deviceId)
            d.volume = v;
    deliver();
}

void FakeAudioSystem::setMuted(const QString &deviceId, bool m)
{
    calls << QStringLiteral("mute %1 %2").arg(deviceId, flag(m));
    if (!state.available)
        return deliver();
    for (AudioDevice &d : state.devices)
        if (d.id == deviceId)
            d.muted = m;
    deliver();
}

void FakeAudioSystem::setDefault(const QString &deviceId)
{
    calls << QStringLiteral("default ") + deviceId;
    if (!state.available)
        return deliver();
    for (const AudioDevice &d : std::as_const(state.devices)) {
        if (d.id == deviceId) {
            (d.isSink ? state.defaultSink : state.defaultSource) = deviceId;
            break;
        }
    }
    deliver();
}

void FakeAudioSystem::setStreamVolume(const QString &key, float v)
{
    v = clampVolume(v);
    calls << QStringLiteral("svolume %1 %2").arg(key, num(v));
    if (!state.available)
        return deliver();
    for (AudioStream &s : state.streams)
        if (s.key == key)
            s.volume = v;
    deliver();
}

void FakeAudioSystem::setStreamMuted(const QString &key, bool m)
{
    calls << QStringLiteral("smute %1 %2").arg(key, flag(m));
    if (!state.available)
        return deliver();
    for (AudioStream &s : state.streams)
        if (s.key == key)
            s.muted = m;
    deliver();
}

void FakeAudioSystem::emitExternal(AudioSnapshot s)
{
    state = std::move(s);
    deliver();
}

void FakeAudioSystem::setAvailable(bool on)
{
    state.available = on;
    deliver();
}

AudioSnapshot audioSnapshotFromJson(const QByteArray &json)
{
    AudioSnapshot out;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    for (const QJsonValue &v : root.value(QLatin1String("devices")).toArray()) {
        const QJsonObject o = v.toObject();
        AudioDevice d;
        d.id = o.value(QLatin1String("id")).toString();
        if (d.id.isEmpty())
            continue;
        d.description = o.value(QLatin1String("description")).toString();
        d.nickname = o.value(QLatin1String("nickname")).toString();
        d.isSink = o.value(QLatin1String("isSink")).toBool();
        d.volume = clampVolume(o.value(QLatin1String("volume")).toDouble());
        d.muted = o.value(QLatin1String("muted")).toBool();
        d.channels = o.value(QLatin1String("channels")).toInt(2);
        out.devices << d;
    }
    out.defaultSink = root.value(QLatin1String("defaultSink")).toString();
    out.defaultSource = root.value(QLatin1String("defaultSource")).toString();
    out.available = root.value(QLatin1String("available")).toBool(true);
    for (const QJsonValue &v : root.value(QLatin1String("streams")).toArray()) {
        const QJsonObject o = v.toObject();
        AudioStream s;
        s.key = o.value(QLatin1String("key")).toString();
        if (s.key.isEmpty())
            continue;
        s.pid = quint32(o.value(QLatin1String("pid")).toInt());
        s.appName = o.value(QLatin1String("appName")).toString();
        s.exePath = o.value(QLatin1String("exePath")).toString();
        s.volume = clampVolume(o.value(QLatin1String("volume")).toDouble());
        s.muted = o.value(QLatin1String("muted")).toBool();
        out.streams << s;
    }
    return out;
}
