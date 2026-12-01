#include "misc.h"

#include <QQuickItem>

// --- ElapsedTimer ----------------------------------------------------------------

ElapsedTimer::ElapsedTimer(QObject *parent)
    : QObject(parent)
{
    m_timer.start();
}

qreal ElapsedTimer::elapsed() const
{
    return qreal(m_timer.nsecsElapsed()) / 1e9;
}

qreal ElapsedTimer::restart()
{
    const qint64 ns = m_timer.nsecsElapsed();
    m_timer.restart();
    return qreal(ns) / 1e9;
}

qint64 ElapsedTimer::elapsedMs() const
{
    return m_timer.elapsed();
}

qint64 ElapsedTimer::restartMs()
{
    return m_timer.restart();
}

qint64 ElapsedTimer::elapsedNs() const
{
    return m_timer.nsecsElapsed();
}

qint64 ElapsedTimer::restartNs()
{
    const qint64 ns = m_timer.nsecsElapsed();
    m_timer.restart();
    return ns;
}

// --- SystemClock -------------------------------------------------------------------

SystemClock::SystemClock(QObject *parent)
    : QObject(parent)
    , m_date(QDateTime::currentDateTime())
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &SystemClock::tick);
}

void SystemClock::componentComplete()
{
    tick();
}

void SystemClock::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    emit enabledChanged();
    if (enabled)
        tick();
    else
        m_timer.stop();
}

void SystemClock::setPrecision(Enum precision)
{
    if (m_precision == precision)
        return;
    m_precision = precision;
    emit precisionChanged();
    tick();
}

void SystemClock::tick()
{
    if (!m_enabled)
        return;
    const QDateTime now = QDateTime::currentDateTime();
    QTime t = now.time();
    // Trunca na precisão pedida (como o Quickshell, que só muda na virada).
    if (m_precision < Seconds)
        t.setHMS(t.hour(), m_precision >= Minutes ? t.minute() : 0, 0);
    else
        t.setHMS(t.hour(), t.minute(), t.second());
    const QDateTime next(now.date(), t);

    const QDateTime prev = m_date;
    m_date = next;
    if (prev != next)
        emit dateChanged();
    if (prev.time().hour() != next.time().hour())
        emit hoursChanged();
    if (prev.time().minute() != next.time().minute())
        emit minutesChanged();
    if (prev.time().second() != next.time().second())
        emit secondsChanged();

    // Próxima virada.
    const qint64 unitMs = m_precision == Seconds ? 1000 : m_precision == Minutes ? 60000 : 3600000;
    const qint64 msOfDay = now.time().msecsSinceStartOfDay();
    m_timer.start(int(unitMs - msOfDay % unitMs + 1));
}

// --- TransformWatcher --------------------------------------------------------------

void TransformWatcher::setA(QQuickItem *item)
{
    if (m_a == item)
        return;
    m_a = item;
    emit aChanged();
    rewire();
}

void TransformWatcher::setB(QQuickItem *item)
{
    if (m_b == item)
        return;
    m_b = item;
    emit bChanged();
    rewire();
}

void TransformWatcher::setCommonParent(QQuickItem *item)
{
    if (m_commonParent == item)
        return;
    m_commonParent = item;
    emit commonParentChanged();
    rewire();
}

void TransformWatcher::watchChain(QQuickItem *item)
{
    for (QQuickItem *it = item; it; it = it->parentItem()) {
        const auto changed = [this] { emit transformChanged(); };
        m_connections << connect(it, &QQuickItem::xChanged, this, changed);
        m_connections << connect(it, &QQuickItem::yChanged, this, changed);
        m_connections << connect(it, &QQuickItem::scaleChanged, this, changed);
        m_connections << connect(it, &QQuickItem::rotationChanged, this, changed);
        m_connections << connect(it, &QQuickItem::widthChanged, this, changed);
        m_connections << connect(it, &QQuickItem::heightChanged, this, changed);
        // Mudou a hierarquia: refaz as ligações (fora do sinal, que vem no meio da troca).
        m_connections << connect(it, &QQuickItem::parentChanged, this,
                                 [this] { QMetaObject::invokeMethod(this, &TransformWatcher::rewire, Qt::QueuedConnection); });
        m_connections << connect(it, &QObject::destroyed, this,
                                 [this] { QMetaObject::invokeMethod(this, &TransformWatcher::rewire, Qt::QueuedConnection); });
        if (it == m_commonParent)
            break;
    }
}

void TransformWatcher::rewire()
{
    for (const auto &c : std::as_const(m_connections))
        disconnect(c);
    m_connections.clear();
    watchChain(m_a);
    watchChain(m_b);
    emit transformChanged();
}
