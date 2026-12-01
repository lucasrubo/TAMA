#include "v2/hiddenwindows.h"

#include "v2/system.h"

#include <QDir>
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

namespace v2 {

namespace {
constexpr qint64 kMaxFileSize = 4 * 1024 * 1024;
}

QString hiddenWindowsPath(const QString &stateDir)
{
    return QDir(stateDir).filePath(QStringLiteral("hidden-windows.json"));
}

bool writeHiddenWindows(const QString &path, const QList<HiddenWindow> &list, quint32 owner)
{
    if (list.isEmpty()) {
        if (!QFile::exists(path))
            return true;
        return QFile::remove(path);
    }
    QJsonArray arr;
    for (const HiddenWindow &w : list) {
        QJsonObject o;
        o.insert(QStringLiteral("hwnd"), QStringLiteral("0x") + QString::number(qulonglong(w.hwnd), 16));
        o.insert(QStringLiteral("pid"), double(w.pid));
        o.insert(QStringLiteral("cls"), w.cls);
        arr.append(o);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), 1);
    root.insert(QStringLiteral("owner"), double(owner ? owner : quint32(QCoreApplication::applicationPid())));
    root.insert(QStringLiteral("windows"), arr);
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    const QByteArray bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

int restoreHiddenWindows(ISystem *sys, const QString &path, bool ignoreLiveOwner)
{
    QFile f(path);
    if (!f.exists())
        return 0;
    QList<HiddenWindow> list;
    quint32 owner = 0;
    if (f.open(QIODevice::ReadOnly) && f.size() <= kMaxFileSize) {
        const QJsonDocument doc = QJsonDocument::fromJson(f.read(kMaxFileSize + 1));
        const QJsonObject root = doc.object();
        owner = quint32(root.value(QStringLiteral("owner")).toDouble());
        const QJsonArray arr = doc.isArray() ? doc.array() : root.value(QStringLiteral("windows")).toArray();
        for (const QJsonValue &v : arr) {
            const QJsonObject o = v.toObject();
            QString s = o.value(QStringLiteral("hwnd")).toString().trimmed();
            if (s.startsWith(QLatin1String("0x"), Qt::CaseInsensitive))
                s = s.mid(2);
            bool ok = false;
            const qulonglong h = s.toULongLong(&ok, 16);
            if (!ok || !h)
                continue;
            HiddenWindow w;
            w.hwnd = quintptr(h);
            w.pid = quint32(o.value(QStringLiteral("pid")).toDouble());
            w.cls = o.value(QStringLiteral("cls")).toString();
            list << w;
        }
    } else {
        qWarning("takeover: hidden-windows.json ilegível; descartado");
    }
    f.close();

    if (sys && !ignoreLiveOwner && owner && owner != quint32(QCoreApplication::applicationPid())
        && sys->processAlive(owner)) {
        qInfo("takeover: janelas escondidas pertencem ao tamashi2 vivo %u; não são mexidas", owner);
        return 0; // o arquivo fica: é a rede de segurança do dono
    }
    int shown = 0;
    if (sys) {
        for (const HiddenWindow &w : list) {
            if (!sys->windowMatches(w.hwnd, w.pid, w.cls)) {
                qInfo("takeover: janela escondida 0x%llx não é mais a mesma; não é mostrada", qulonglong(w.hwnd));
                continue;
            }
            sys->showWindowNoActivate(w.hwnd);
            ++shown;
        }
    }
    QFile::remove(path);
    if (shown > 0)
        qInfo("takeover: %d janela(s) escondida(s) mostrada(s) de volta", shown);
    return shown;
}

} // namespace v2
