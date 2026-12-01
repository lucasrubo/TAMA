// Funções puras, fila de pedidos e a escolha real/falso do IAudioSystem.
#include "audiosystem.h"
#include "audiosystem_fake.h"

#include "v2/system.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QMetaObject>
#include <QThread>

#include <atomic>
#include <cmath>

long setDefaultForAllRoles(const std::function<long(int role)> &setRole)
{
    long first = 0;
    for (int role = 0; role < 3; ++role) {
        const long hr = setRole(role);
        if (hr < 0 && first == 0)
            first = hr;
    }
    return first;
}

float clampVolume(double v)
{
    if (std::isnan(v) || v <= 0)
        return 0.0f;
    if (v >= 1)
        return 1.0f;
    return float(v);
}

bool audioTraceEnabled()
{
    return qEnvironmentVariableIntValue("TAMASHI2_AUDIO_TRACE") == 1;
}

QString streamAppName(const QString &displayName, const QString &fileDescription, const QString &exePath)
{
    const QString name = displayName.trimmed();
    if (!name.isEmpty() && !name.startsWith(QLatin1Char('@')))
        return name;
    const QString desc = fileDescription.trimmed();
    if (!desc.isEmpty())
        return desc;
    if (exePath.isEmpty())
        return QString();
    QString file = QFileInfo(QString(exePath).replace(QLatin1Char('\\'), QLatin1Char('/'))).fileName();
    if (file.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
        file.chop(4);
    return file;
}

void AudioJobQueue::push(Kind kind, const QString &target, QVariant value)
{
    std::lock_guard l(m_mu);
    for (Job &j : m_jobs) {
        if (j.kind == kind && j.target == target) {
            j.value = std::move(value);
            return;
        }
    }
    m_jobs.append(Job{kind, target, std::move(value)});
}

QList<AudioJobQueue::Job> AudioJobQueue::takeAll()
{
    std::lock_guard l(m_mu);
    QList<Job> out;
    out.swap(m_jobs);
    return out;
}

bool isDeadAudioBackendError(long hr)
{
    const quint32 u = quint32(hr);
    return u == 0x88890004u    // AUDCLNT_E_DEVICE_INVALIDATED
        || u == 0x80010108u    // RPC_E_DISCONNECTED
        || u == 0x800706BAu;   // HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)
}

AudioHealth::Action AudioHealth::record(long hr)
{
    if (hr >= 0) {
        m_failures = 0;
        return Ok;
    }
    if (isDeadAudioBackendError(hr) || ++m_failures >= kMaxFailures) {
        m_failures = 0;
        return Reset;
    }
    return Retry;
}

int AudioHealth::nextReconnectDelayMs()
{
    const int delay = 500 << qMin(m_attempt, 4); // 500, 1000, 2000, 4000, 8000
    ++m_attempt;
    return delay;
}

bool audioStalled(qint64 busySinceMs, qint64 nowMs, qint64 limitMs)
{
    return busySinceMs > 0 && nowMs - busySinceMs >= limitMs;
}

namespace {

std::atomic<int> g_realCreated{0};
std::atomic<bool> g_testProcess{false};

// Mesma regra do IWindowSystem/ILaunchSystem: processo de teste ou sistema falso nunca
// recebe o real (ele mexeria no volume e no dispositivo padrão do usuário).
bool mustBeFake()
{
    return g_testProcess.load() || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

} // namespace

void markAudioTestProcess()
{
    g_testProcess = true;
}

int realAudioSystemsCreated()
{
    return g_realCreated.load();
}

std::shared_ptr<IAudioSystem> shareOnMainThread(std::unique_ptr<IAudioSystem> sys)
{
    return std::shared_ptr<IAudioSystem>(sys.release(), [](IAudioSystem *p) {
        QCoreApplication *app = QCoreApplication::instance();
        if (!app || QThread::currentThread() == app->thread()) {
            delete p;
            return;
        }
        QMetaObject::invokeMethod(app, [p] { delete p; }, Qt::QueuedConnection);
    });
}

std::unique_ptr<IAudioSystem> IAudioSystem::create()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[Pipewire] usando o IAudioSystem real");
        return createWinAudioSystem();
    }
    static std::atomic<bool> warned{false};
    if (!v2::sys::usingFakeSystem() && qEnvironmentVariableIsSet("TAMASHI2_TESTING") && !warned.exchange(true))
        qWarning("[Pipewire] IAudioSystem: usando FAKE porque TAMASHI2_TESTING está definido");
    auto fake = std::make_unique<FakeAudioSystem>();
    fake->state = audioSnapshotFromJson(qgetenv("TAMASHI2_FAKE_AUDIO"));
    fake->state.canSetDefault = true;
    return fake;
}
