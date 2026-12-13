// Função pura isListedWindow e a escolha real/falso do IWindowSystem.
#include "windowsystem.h"
#include "windowsystem_fake.h"

#include "v2/system.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QThread>

#include <atomic>

bool isListedWindow(const WindowTraits &t)
{
    if (!t.visible)
        return false;
    if (t.toolWindow && !t.appWindow)
        return false;
    if (t.owned || t.titleEmpty || t.ownProcess || t.shellWindow)
        return false;
    if (t.cloak == 0)
        return true;
    // Cloak de shell numa área que não é a atual = janela em outra área virtual (fica na
    // lista, no workspace dela). Cloak de app (UWP suspenso), herdado, ou de shell na área
    // atual (janela escondida pelo próprio shell) = fora.
    return t.cloak == kCloakedShell && !t.onCurrentDesktop;
}

bool stillSameWindow(const WindowInfo &snap, bool exists, bool visibleOrMinimized, quint32 currentPid,
                     const QString &currentWindowClass, quint32 selfPid)
{
    return exists && visibleOrMinimized && currentPid != 0 && currentPid != selfPid && currentPid == snap.pid
        && currentWindowClass == snap.windowClass;
}

bool isFullscreenRect(const QRect &frame, const QRect &monitor, bool zoomed, bool hasCaption)
{
    if (zoomed && hasCaption)
        return false;
    return monitor.isValid() && frame.contains(monitor);
}

QString gameExeKey(const QString &exePath)
{
    return QString(exePath).replace(QLatin1Char('\\'), QLatin1Char('/')).toLower();
}

bool isGameExe(const QString &exePath, const QSet<QString> &games)
{
    return !exePath.isEmpty() && games.contains(gameExeKey(exePath));
}

QRect outerRectFor(const QRect &visible, const QRect &windowRect, const QRect &frameBounds)
{
    // Quanto a janela real passa da parte visível em cada lado (bordas de QRect: x+width).
    const int left = frameBounds.x() - windowRect.x();
    const int top = frameBounds.y() - windowRect.y();
    const int right = (windowRect.x() + windowRect.width()) - (frameBounds.x() + frameBounds.width());
    const int bottom = (windowRect.y() + windowRect.height()) - (frameBounds.y() + frameBounds.height());
    return QRect(visible.x() - left, visible.y() - top, visible.width() + left + right, visible.height() + top + bottom);
}

QList<quint8> fadeSteps(quint8 from, quint8 to, int durationMs, int stepMs)
{
    QList<quint8> out;
    if (from == to || durationMs <= 0 || stepMs <= 0)
        return out;
    const int n = qMax(1, durationMs / stepMs);
    int prev = from;
    for (int i = 1; i <= n; ++i) {
        int v;
        if (i == n) {
            v = to;
        } else {
            const double t = double(i) / n;
            const double e = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
            v = qRound(from + (double(to) - from) * e);
            if (v == to) // só o último passo chega em `to`
                v = to + (from > to ? 1 : -1);
        }
        if (v == prev)
            continue; // não repete o valor anterior (nem o from)
        out << quint8(v);
        prev = v;
    }
    return out;
}

QRect workspaceToScreen(const QRect &rcNormal, const QRect &workArea)
{
    return rcNormal.translated(workArea.topLeft());
}

bool iconicStubOnScreen(const QRect &windowRect)
{
    // Canto de baixo à direita (borda exclusiva) ainda acima de -20000 em algum eixo = aparece.
    constexpr int kOffscreen = -20000;
    return windowRect.x() + windowRect.width() > kOffscreen && windowRect.y() + windowRect.height() > kOffscreen;
}

namespace {

std::atomic<int> g_realCreated{0};
std::atomic<bool> g_testProcess{false};

// Mesma regra do ILaunchSystem (compat/io/launchsystem.cpp): processo de teste ou sistema
// falso nunca recebe o real.
bool mustBeFake()
{
    return g_testProcess.load() || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

} // namespace

void markWindowSystemTestProcess()
{
    g_testProcess = true;
}

int realWindowSystemsCreated()
{
    return g_realCreated.load();
}

std::shared_ptr<IWindowSystem> shareOnMainThread(std::unique_ptr<IWindowSystem> sys)
{
    return std::shared_ptr<IWindowSystem>(sys.release(), [](IWindowSystem *p) {
        QCoreApplication *app = QCoreApplication::instance();
        if (!app || QThread::currentThread() == app->thread()) {
            delete p;
            return;
        }
        QMetaObject::invokeMethod(app, [p] { delete p; }, Qt::QueuedConnection);
    });
}

std::unique_ptr<IWindowSystem> IWindowSystem::create()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[Hyprland] usando o IWindowSystem real");
        return createWinWindowSystem();
    }
    static std::atomic<bool> warned{false};
    if (!v2::sys::usingFakeSystem() && qEnvironmentVariableIsSet("TAMASHI2_TESTING") && !warned.exchange(true))
        qWarning("[Hyprland] IWindowSystem: usando FAKE porque TAMASHI2_TESTING está definido");
    auto fake = std::make_unique<FakeWindowSystem>();
    fake->windows = windowsFromJson(qgetenv("TAMASHI2_FAKE_WINDOWS"));
    return fake;
}
