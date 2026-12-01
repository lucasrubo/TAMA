#include "screenshotsystem.h"
#include "screenshotsystem_fake.h"

#include "io/commandrouter.h"
#include "v2/system.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>

namespace {

QMutex g_mu;
bool g_testInstalled = false;
std::unique_ptr<IScreenshotSystem> g_instance;

bool fakeOnly()
{
    return g_testInstalled || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

} // namespace

IScreenshotSystem &IScreenshotSystem::instance()
{
    QMutexLocker l(&g_mu);
    if (!g_instance) {
        if (fakeOnly())
            g_instance = std::make_unique<FakeScreenshotSystem>();
        else
            g_instance = createWinScreenshotSystem();
    }
    return *g_instance;
}

void IScreenshotSystem::setInstanceForTest(std::unique_ptr<IScreenshotSystem> system)
{
    QMutexLocker l(&g_mu);
    g_testInstalled = true;
    g_instance = std::move(system);
}

QString wlCopyImagePath(const QStringList &args)
{
    if (args.size() != 3 || args[0] != u"sh" || args[1] != u"-c")
        return {};
    static const QRegularExpression re(QStringLiteral(R"(^\s*wl-copy\s+--type\s+image/png\s*<\s*(.+?)\s*$)"));
    const auto m = re.match(args[2]);
    if (!m.hasMatch())
        return {};
    QString path = m.captured(1);
    if (path.size() >= 2 && (path.front() == u'"' || path.front() == u'\'') && path.back() == path.front())
        path = path.mid(1, path.size() - 2);
    return path;
}

void installScreenshotRoutes()
{
    CommandRouter::setExtraRoute(QStringLiteral("areapicker"),
                                 [](const QStringList &args, bool detached) -> std::optional<RouteResult> {
        // Picker.qml: Process { command: ["hyprctl", "cursorpos", "-j"] }.
        if (args == QStringList{QStringLiteral("hyprctl"), QStringLiteral("cursorpos"), QStringLiteral("-j")}) {
            const QPoint p = IScreenshotSystem::instance().cursorPos();
            const QJsonObject o{{QStringLiteral("x"), p.x()}, {QStringLiteral("y"), p.y()}};
            return RouteResult{true, 0, QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact))};
        }
        if (detached) {
            const QString path = wlCopyImagePath(args);
            if (!path.isEmpty())
                return RouteResult{true, IScreenshotSystem::instance().copyImageFile(path) ? 0 : 1, {}};
        }
        return std::nullopt;
    });
}
