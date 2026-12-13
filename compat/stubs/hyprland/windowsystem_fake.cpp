#include "windowsystem_fake.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutexLocker>
#include <QThread>

namespace {

QString hex(quintptr hwnd)
{
    return QStringLiteral("0x") + QString::number(qulonglong(hwnd), 16);
}

quintptr hwndFrom(const QJsonValue &v)
{
    if (v.isDouble())
        return quintptr(v.toDouble());
    QString s = v.toString().trimmed();
    int base = 10;
    if (s.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        s = s.mid(2);
        base = 16;
    }
    bool ok = false;
    const qulonglong n = s.toULongLong(&ok, base);
    return ok ? quintptr(n) : 0;
}

} // namespace

QList<WindowInfo> FakeWindowSystem::snapshot()
{
    ++snapshotCount;
    QList<WindowInfo> copy;
    {
        QMutexLocker l(&m_mu);
        copy = windows;
        for (WindowInfo &w : copy)
            w.shellHidden = !onlyInvisibleShellHidden && m_shellHidden.contains(w.hwnd);
        for (WindowInfo w : std::as_const(invisible))
            if (m_shellHidden.contains(w.hwnd)) {
                w.shellHidden = true;
                copy << w;
            }
    }
    if (snapshotDelayMs > 0)
        QThread::msleep(ulong(snapshotDelayMs));
    return copy;
}

void FakeWindowSystem::setWindows(const QList<WindowInfo> &list)
{
    QMutexLocker l(&m_mu);
    windows = list;
}

// A mesma validação do real (stillSameWindow), com o estado "atual" do falso.
bool FakeWindowSystem::still(const WindowInfo &w, const QString &what)
{
    constexpr quint32 kSelfPid = 0xfffffff0u;
    const bool ok = stillSameWindow(w, !vanished.contains(w.hwnd), true, livePid.value(w.hwnd, w.pid),
                                    w.windowClass, kSelfPid);
    if (!ok)
        calls << QStringLiteral("refused %1 %2").arg(what, hex(w.hwnd));
    return ok;
}

void FakeWindowSystem::focus(const WindowInfo &w)
{
    if (still(w, QStringLiteral("focus")))
        calls << QStringLiteral("focus ") + hex(w.hwnd);
}

void FakeWindowSystem::close(const WindowInfo &w)
{
    if (still(w, QStringLiteral("close")))
        calls << QStringLiteral("close ") + hex(w.hwnd);
}

void FakeWindowSystem::minimize(const WindowInfo &w)
{
    if (still(w, QStringLiteral("minimize")))
        calls << QStringLiteral("minimize ") + hex(w.hwnd);
}

void FakeWindowSystem::setTopmost(const WindowInfo &w, bool on)
{
    if (still(w, QStringLiteral("topmost")))
        calls << QStringLiteral("topmost %1 %2").arg(hex(w.hwnd), on ? QStringLiteral("1") : QStringLiteral("0"));
}

bool FakeWindowSystem::place(const WindowInfo &w, const QRect &visible)
{
    if (!still(w, QStringLiteral("place")))
        return false;
    if (refusePlace.contains(w.hwnd)) {
        calls << QStringLiteral("refused place ") + hex(w.hwnd);
        return false;
    }
    calls << QStringLiteral("place %1 %2,%3 %4x%5")
                 .arg(hex(w.hwnd))
                 .arg(visible.x())
                 .arg(visible.y())
                 .arg(visible.width())
                 .arg(visible.height());
    return true;
}

void FakeWindowSystem::setFrame(const WindowInfo &w, QRgb border)
{
    if (still(w, QStringLiteral("frame")))
        calls << QStringLiteral("frame %1 #%2").arg(hex(w.hwnd), QString::number(border & 0xffffff, 16).rightJustified(6, QLatin1Char('0')));
}

void FakeWindowSystem::resetFrame(const WindowInfo &w)
{
    if (still(w, QStringLiteral("resetframe")))
        calls << QStringLiteral("resetframe ") + hex(w.hwnd);
}

void FakeWindowSystem::restore(const WindowInfo &w)
{
    if (still(w, QStringLiteral("restore")))
        calls << QStringLiteral("restore ") + hex(w.hwnd);
}

void FakeWindowSystem::hide(const WindowInfo &w)
{
    if (still(w, QStringLiteral("hide")))
        calls << QStringLiteral("hide ") + hex(w.hwnd);
}

void FakeWindowSystem::show(const WindowInfo &w)
{
    if (still(w, QStringLiteral("show")))
        calls << QStringLiteral("show ") + hex(w.hwnd);
}

void FakeWindowSystem::setShellHidden(const QSet<quintptr> &hwnds)
{
    QMutexLocker l(&m_mu);
    m_shellHidden = hwnds;
}

void FakeWindowSystem::setOpacity(const WindowInfo &w, quint8 alpha)
{
    if (still(w, QStringLiteral("opacity")))
        calls << QStringLiteral("opacity %1 %2").arg(hex(w.hwnd)).arg(alpha);
}

QList<WindowInfo> windowsFromJson(const QByteArray &json)
{
    QList<WindowInfo> out;
    const QJsonArray arr = QJsonDocument::fromJson(json).array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        WindowInfo w;
        w.hwnd = hwndFrom(o.value(QLatin1String("hwnd")));
        if (!w.hwnd)
            continue;
        w.title = o.value(QLatin1String("title")).toString();
        w.cls = o.contains(QLatin1String("cls")) ? o.value(QLatin1String("cls")).toString()
                                                  : o.value(QLatin1String("class")).toString();
        w.exePath = o.value(QLatin1String("exePath")).toString();
        w.pid = quint32(o.value(QLatin1String("pid")).toInt());
        const QJsonArray r = o.value(QLatin1String("rect")).toArray();
        if (r.size() == 4)
            w.rect = QRect(r[0].toInt(), r[1].toInt(), r[2].toInt(), r[3].toInt());
        w.monitor = o.value(QLatin1String("monitor")).toString();
        w.minimized = o.value(QLatin1String("minimized")).toBool();
        w.fullscreen = o.value(QLatin1String("fullscreen")).toBool();
        w.topmost = o.value(QLatin1String("topmost")).toBool();
        w.desktopId = o.value(QLatin1String("desktopId")).toString();
        w.windowClass = o.value(QLatin1String("windowClass")).toString();
        w.resizable = o.value(QLatin1String("resizable")).toBool(true);
        w.hasCaption = o.value(QLatin1String("hasCaption")).toBool(true);
        w.zoomed = o.value(QLatin1String("zoomed")).toBool(false);
        w.elevated = o.value(QLatin1String("elevated")).toBool(false);
        w.game = o.value(QLatin1String("game")).toBool(false);
        out << w;
    }
    return out;
}
