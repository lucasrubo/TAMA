#include "notifsystem.h"
#include "notifsystem_fake.h"
#include "v2/system.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>

#include <atomic>

namespace {

std::atomic<int> g_realCreated{0};
std::atomic<bool> g_testProcess{false};

// Processo de teste ou sistema falso nunca recebe o real (ele apagaria notificações do usuário
// e mexeria no registro das faixas).
bool mustBeFake()
{
    return g_testProcess.load() || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

} // namespace

QString notifAppIcon(const QString &aumid)
{
    if (aumid.isEmpty())
        return {};
    return QStringLiteral("image://appicon/app/")
        + QString::fromLatin1(aumid.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

NotifSnapshot notifSnapshotFromJson(const QByteArray &json)
{
    NotifSnapshot s;
    const QJsonObject root = QJsonDocument::fromJson(json).object();
    s.access = root.value(QLatin1StringView("access")).toString(QStringLiteral("allowed"));
    for (const QJsonValue &v : root.value(QLatin1StringView("items")).toArray()) {
        const QJsonObject o = v.toObject();
        const uint id = uint(o.value(QLatin1StringView("id")).toDouble());
        if (id == 0)
            continue;
        WinNotification n;
        n.id = id;
        n.aumid = o.value(QLatin1StringView("aumid")).toString();
        n.app = o.value(QLatin1StringView("app")).toString();
        n.title = o.value(QLatin1StringView("title")).toString();
        n.body = o.value(QLatin1StringView("body")).toString();
        n.timeMs = qint64(o.value(QLatin1StringView("timeMs")).toDouble());
        s.items << n;
    }
    return s;
}

void markNotifTestProcess()
{
    g_testProcess = true;
}

int realNotificationSystemsCreated()
{
    return g_realCreated.load();
}

std::unique_ptr<INotificationSystem> INotificationSystem::create()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[Notifs] usando o INotificationSystem real");
        return createWinNotificationSystem();
    }
    auto fake = std::make_unique<FakeNotificationSystem>();
    if (qEnvironmentVariableIsSet("TAMASHI2_FAKE_NOTIFS"))
        fake->state = notifSnapshotFromJson(qgetenv("TAMASHI2_FAKE_NOTIFS"));
    return fake;
}

// --- FakeNotificationSystem ---------------------------------------------------------------

FakeNotificationSystem::FakeNotificationSystem()
    : m_ctx(new QObject)
{
}

FakeNotificationSystem::~FakeNotificationSystem()
{
    delete m_ctx;
}

void FakeNotificationSystem::setListener(Listener listener)
{
    m_listener = std::move(listener);
    deliver();
}

void FakeNotificationSystem::remove(uint id, const QString &aumid)
{
    calls << QStringLiteral("remove %1 %2").arg(id).arg(aumid);
    state.items.removeIf([id](const WinNotification &n) { return n.id == id; });
    deliver();
}

void FakeNotificationSystem::open(const WinNotification &n)
{
    calls << QStringLiteral("open %1").arg(n.id);
}

void FakeNotificationSystem::emitExternal(NotifSnapshot s)
{
    state = std::move(s);
    deliver();
}

void FakeNotificationSystem::deliver()
{
    QTimer::singleShot(0, m_ctx, [this] {
        if (m_listener)
            m_listener(state);
    });
}
