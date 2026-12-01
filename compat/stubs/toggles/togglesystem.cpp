#include "togglesystem.h"
#include "togglesystem_fake.h"
#include "v2/system.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <algorithm>
#include <atomic>

namespace {

std::atomic<int> g_realCreated{0};
std::atomic<bool> g_testProcess{false};

// Processo de teste ou sistema falso nunca recebe o real (ele desligaria o Wi-Fi do usuário).
bool mustBeFake()
{
    return g_testProcess.load() || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

constexpr unsigned char kHeader[] = {0x43, 0x42, 0x01, 0x00, 0x0A, 0x02, 0x01, 0x00, 0x2A, 0x06};
constexpr int kStampAt = 10;  // varint de 5 bytes
constexpr int kStampLen = 5;
constexpr int kBlobAt = 15;   // 2A 2B 0E
constexpr int kInnerLenAt = 18;
constexpr int kInnerAt = 19;  // 43 42 01 00
constexpr int kFlagAt = 23;   // 10 00 quando ligada

uchar at(const QByteArray &d, int i)
{
    return uchar(d.at(i));
}

bool knownLayout(const QByteArray &d)
{
    if (d.size() < kFlagAt + 4)
        return false;
    for (int i = 0; i < int(sizeof kHeader); ++i)
        if (at(d, i) != kHeader[i])
            return false;
    for (int i = kStampAt; i < kStampAt + kStampLen - 1; ++i)
        if (!(at(d, i) & 0x80))
            return false;
    if (at(d, kStampAt + kStampLen - 1) & 0x80)
        return false;
    if (at(d, kBlobAt) != 0x2A || at(d, kBlobAt + 1) != 0x2B || at(d, kBlobAt + 2) != 0x0E)
        return false;
    if (at(d, kInnerAt) != 0x43 || at(d, kInnerAt + 1) != 0x42 || at(d, kInnerAt + 2) != 0x01
        || at(d, kInnerAt + 3) != 0x00)
        return false;
    // O bloco interno cabe no blob.
    return kInnerAt + int(at(d, kInnerLenAt)) <= d.size();
}

} // namespace

QStringList togglekeys::all()
{
    return {Wifi, Bluetooth, Airplane, Hotspot, EnergySaver, NightLight,
            NearbyShare, LiveCaptions, Magnifier, Narrator, StickyKeys, ColorFilter};
}

int nightLightState(const QByteArray &d)
{
    if (!knownLayout(d))
        return -1;
    return at(d, kFlagAt) == 0x10 && at(d, kFlagAt + 1) == 0x00 ? 1 : 0;
}

QByteArray nightLightWithState(const QByteArray &data, bool on, quint64 nowSecs)
{
    const int cur = nightLightState(data);
    if (cur < 0)
        return {};
    QByteArray d = data;
    if (cur != int(on)) {
        if (on) {
            d.insert(kFlagAt, QByteArray("\x10\x00", 2));
            d[kInnerLenAt] = char(at(d, kInnerLenAt) + 2);
        } else {
            d.remove(kFlagAt, 2);
            d[kInnerLenAt] = char(at(d, kInnerLenAt) - 2);
        }
    }
    // Carimbo: o Windows só aplica se ele andar para frente.
    quint64 stamp = 0;
    for (int i = kStampLen - 1; i >= 0; --i)
        stamp = (stamp << 7) | (at(d, kStampAt + i) & 0x7F);
    stamp = std::max(stamp + 1, nowSecs);
    if (stamp >= (quint64(1) << (7 * kStampLen)))
        return {};
    for (int i = 0; i < kStampLen; ++i) {
        uchar b = uchar(stamp & 0x7F);
        stamp >>= 7;
        if (i < kStampLen - 1)
            b |= 0x80;
        d[kStampAt + i] = char(b);
    }
    return d;
}

ToggleSnapshot toggleSnapshotFromJson(const QByteArray &json)
{
    ToggleSnapshot s;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    const QJsonObject on = root.value(QLatin1StringView("on")).toObject();
    for (auto it = on.begin(); it != on.end(); ++it)
        s.on.insert(it.key(), it.value().toBool());
    if (root.contains(QLatin1StringView("available"))) {
        for (const QJsonValue &v : root.value(QLatin1StringView("available")).toArray())
            s.available.insert(v.toString());
    } else {
        for (auto it = on.begin(); it != on.end(); ++it)
            s.available.insert(it.key());
    }
    s.projection = root.value(QLatin1StringView("projection")).toInt(0);
    s.displays = root.value(QLatin1StringView("displays")).toInt(1);
    return s;
}

void markToggleTestProcess()
{
    g_testProcess = true;
}

int realToggleSystemsCreated()
{
    return g_realCreated.load();
}

std::unique_ptr<IToggleSystem> IToggleSystem::create()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[Toggles] usando o IToggleSystem real");
        return createWinToggleSystem();
    }
    auto fake = std::make_unique<FakeToggleSystem>();
    if (qEnvironmentVariableIsSet("TAMASHI2_FAKE_TOGGLES"))
        fake->state = toggleSnapshotFromJson(qgetenv("TAMASHI2_FAKE_TOGGLES"));
    return fake;
}

// --- FakeToggleSystem ---------------------------------------------------------------------

FakeToggleSystem::FakeToggleSystem()
    : m_ctx(new QObject)
{
}

FakeToggleSystem::~FakeToggleSystem()
{
    delete m_ctx;
}

void FakeToggleSystem::setListener(Listener listener)
{
    m_listener = std::move(listener);
    deliver();
}

void FakeToggleSystem::set(const QString &key, bool on)
{
    calls << QStringLiteral("set %1 %2").arg(key).arg(on ? 1 : 0);
    if (!applySets)
        return;
    state.on[key] = on;
    if (key == togglekeys::Airplane && on) {
        state.on[togglekeys::Wifi] = false;
        state.on[togglekeys::Bluetooth] = false;
    }
    deliver();
}

void FakeToggleSystem::setProjection(int mode)
{
    calls << QStringLiteral("projection %1").arg(mode);
    if (!applySets)
        return;
    state.projection = mode;
    deliver();
}

void FakeToggleSystem::refresh()
{
    calls << QStringLiteral("refresh");
    deliver();
}

void FakeToggleSystem::emitExternal(ToggleSnapshot s)
{
    state = std::move(s);
    deliver();
}

void FakeToggleSystem::deliver()
{
    QTimer::singleShot(0, m_ctx, [this] {
        if (m_listener)
            m_listener(state);
    });
}
