#include "virtualdesktops_fake.h"

#include <QTimer>

QString FakeVirtualDesktopSystem::fakeDesktopId(int index)
{
    return QStringLiteral("{FA4E0000-0000-0000-0000-%1}").arg(index + 1, 12, 10, QLatin1Char('0'));
}

QList<DesktopInfo> FakeVirtualDesktopSystem::makeDesktops(int n)
{
    QList<DesktopInfo> list;
    for (int i = 0; i < n; ++i)
        list << DesktopInfo{fakeDesktopId(i), QString()};
    return list;
}

void FakeVirtualDesktopSystem::requestRefresh()
{
    enqueue([] {});
}

void FakeVirtualDesktopSystem::switchTo(const QString &id)
{
    calls << QStringLiteral("switch ") + id;
    enqueue([this, id] {
        for (const DesktopInfo &d : std::as_const(desktops))
            if (d.id == id)
                current = id;
    });
}

void FakeVirtualDesktopSystem::createDesktops(int total)
{
    calls << QStringLiteral("create %1").arg(total);
    enqueue([this, total] {
        if (!createAllowed)
            return;
        while (desktops.size() < qMin(qMin(total, kMaxVirtualDesktops), createCap))
            desktops << DesktopInfo{fakeDesktopId(int(desktops.size())), QString()};
    });
}

void FakeVirtualDesktopSystem::moveWindow(quintptr hwnd, const QString &id)
{
    calls << QStringLiteral("move 0x%1 %2").arg(QString::number(qulonglong(hwnd), 16), id);
    enqueue([] {});
}

void FakeVirtualDesktopSystem::enqueue(std::function<void()> job)
{
    m_queue.push_back(std::move(job));
    if (!m_busy)
        runNext();
}

void FakeVirtualDesktopSystem::runNext()
{
    if (m_queue.empty()) {
        m_busy = false;
        return;
    }
    m_busy = true;
    std::function<void()> job = std::move(m_queue.front());
    m_queue.pop_front();
    QTimer::singleShot(jobDelayMs, &m_ctx, [this, job] {
        if (isAvailable)
            job();
        deliver();
        runNext();
    });
}

void FakeVirtualDesktopSystem::deliver()
{
    if (!m_listener)
        return;
    if (isAvailable)
        m_listener(desktops, current);
    else
        m_listener({}, QString());
}
