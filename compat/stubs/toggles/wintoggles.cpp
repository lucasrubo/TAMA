#include "wintoggles.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJSEngine>
#include <QQmlEngine>

#include <algorithm>

namespace {

WinToggles *g_instance = nullptr;
int g_pendingMs = 4000;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

} // namespace

WinToggles *WinToggles::instance()
{
    if (!g_instance)
        g_instance = new WinToggles(IToggleSystem::create());
    return g_instance;
}

WinToggles *WinToggles::create(QQmlEngine *, QJSEngine *)
{
    WinToggles *t = instance();
    QJSEngine::setObjectOwnership(t, QJSEngine::CppOwnership);
    return t;
}

void WinToggles::setSystemForTest(std::unique_ptr<IToggleSystem> sys)
{
    markToggleTestProcess();
    WinToggles *t = instance();
    t->m_state.clear();
    t->m_available.clear();
    t->m_pendingUntil.clear();
    t->m_projection = 0;
    t->m_projectionPendingUntil = 0;
    t->m_displays = 1;
    t->m_ready = false;
    t->attach(std::move(sys));
    emit t->changed();
}

void WinToggles::setPendingMsForTest(int ms)
{
    g_pendingMs = ms;
}

WinToggles::WinToggles(std::unique_ptr<IToggleSystem> sys)
    : QObject(QCoreApplication::instance())
{
    attach(std::move(sys));
    // A thread do real termina antes do fim do laço.
    if (auto *app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, [this] { m_sys.reset(); });
}

void WinToggles::attach(std::unique_ptr<IToggleSystem> sys)
{
    m_sys = std::move(sys);
    if (m_sys) {
        m_sys->setListener([this](ToggleSnapshot s) { apply(s); });
        m_sys->setDevicesListener(
            [this](int kind, QList<ToggleDevice> list) {
                QVariantList out;
                for (const ToggleDevice &d : list)
                    out << QVariantMap{{QStringLiteral("id"), d.id},           {QStringLiteral("name"), d.name},
                                       {QStringLiteral("detail"), d.detail},   {QStringLiteral("connected"), d.connected},
                                       {QStringLiteral("canConnect"), d.canConnect}, {QStringLiteral("wifi"), d.wifi},
                                       {QStringLiteral("secured"), d.secured}, {QStringLiteral("bars"), d.bars}};
                if (kind == int(DeviceKind::Bluetooth))
                    m_btDevices = out;
                else
                    m_networks = out;
                m_loading = std::max(0, m_loading - 1);
                emit devicesChanged();
            },
            [this](QString id) { emit needsPassword(id); });
    }
}

void WinToggles::apply(const ToggleSnapshot &snap)
{
    const qint64 now = nowMs();
    QVariantMap state;
    QVariantMap available;
    for (const QString &key : togglekeys::all()) {
        bool on = snap.on.value(key, false);
        auto pending = m_pendingUntil.find(key);
        if (pending != m_pendingUntil.end()) {
            const bool wanted = m_state.value(key).toBool();
            if (on == wanted || now >= pending.value())
                m_pendingUntil.erase(pending); // confirmado, ou desistimos de esperar
            else
                on = wanted;
        }
        state.insert(key, on);
        available.insert(key, snap.available.contains(key));
    }
    int projection = snap.projection;
    if (m_projectionPendingUntil) {
        if (projection == m_projection || now >= m_projectionPendingUntil)
            m_projectionPendingUntil = 0;
        else
            projection = m_projection;
    }
    QString keyboard = snap.keyboard;
    if (m_keyboardPendingUntil) {
        if (keyboard == m_keyboard || now >= m_keyboardPendingUntil)
            m_keyboardPendingUntil = 0;
        else
            keyboard = m_keyboard;
    }
    if (m_ready && state == m_state && available == m_available && projection == m_projection
        && snap.displays == m_displays && snap.ethernet == m_snap.ethernet
        && snap.bluetoothAdapter == m_snap.bluetoothAdapter && snap.keyboardIds == m_snap.keyboardIds
        && snap.keyboardNames == m_snap.keyboardNames && keyboard == m_keyboard)
        return;
    m_snap = snap;
    m_keyboard = keyboard;
    m_state = state;
    m_available = available;
    m_projection = projection;
    m_displays = snap.displays;
    m_ready = true;
    emit changed();
}

bool WinToggles::isOn(const QString &key) const
{
    return m_state.value(key).toBool();
}

bool WinToggles::isAvailable(const QString &key) const
{
    return m_available.value(key).toBool();
}

void WinToggles::toggle(const QString &key)
{
    set(key, !isOn(key));
}

void WinToggles::set(const QString &key, bool on)
{
    if (!togglekeys::all().contains(key) || !m_sys)
        return;
    m_state.insert(key, on);
    m_pendingUntil.insert(key, nowMs() + (key == togglekeys::Hotspot ? std::max(g_pendingMs, 10000) : g_pendingMs));
    // Modo avião desliga os rádios: mostra já, como o Windows.
    if (key == togglekeys::Airplane && on) {
        for (const QString &radio : {togglekeys::Wifi, togglekeys::Bluetooth}) {
            m_state.insert(radio, false);
            m_pendingUntil.insert(radio, nowMs() + g_pendingMs);
        }
    }
    emit changed();
    m_sys->set(key, on);
}

void WinToggles::setProjection(int mode)
{
    if (mode < int(Projection::Internal) || mode > int(Projection::External) || !m_sys)
        return;
    m_projection = mode;
    m_projectionPendingUntil = nowMs() + g_pendingMs;
    emit changed();
    m_sys->setProjection(mode);
}

QVariantList WinToggles::keyboards() const
{
    QVariantList out;
    for (int i = 0; i < m_snap.keyboardIds.size(); ++i)
        out << QVariantMap{{QStringLiteral("id"), m_snap.keyboardIds[i]},
                           {QStringLiteral("name"), m_snap.keyboardNames.value(i)}};
    return out;
}

QString WinToggles::keyboardName() const
{
    const int i = m_snap.keyboardIds.indexOf(m_keyboard);
    return i >= 0 ? m_snap.keyboardNames.value(i) : QString();
}

void WinToggles::setKeyboard(const QString &id)
{
    if (!m_sys || !m_snap.keyboardIds.contains(id))
        return;
    m_keyboard = id;
    m_keyboardPendingUntil = nowMs() + g_pendingMs;
    emit changed();
    m_sys->setKeyboard(id);
}

void WinToggles::nextKeyboard()
{
    const QStringList &ids = m_snap.keyboardIds;
    if (ids.size() < 2)
        return;
    setKeyboard(ids[(ids.indexOf(m_keyboard) + 1) % ids.size()]);
}

void WinToggles::loadDevices(int kind, bool scan)
{
    if (!m_sys || (kind != int(DeviceKind::Bluetooth) && kind != int(DeviceKind::Network)))
        return;
    ++m_loading;
    emit devicesChanged();
    m_sys->requestDevices(kind, scan);
}

void WinToggles::connectDevice(int kind, const QString &id, bool connect)
{
    if (!m_sys)
        return;
    ++m_loading;
    emit devicesChanged();
    m_sys->connectDevice(kind, id, connect);
}

void WinToggles::refresh()
{
    if (m_sys)
        m_sys->refresh();
}
