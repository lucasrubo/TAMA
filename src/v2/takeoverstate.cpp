#include "v2/takeoverstate.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QSaveFile>

#include <cmath>

namespace v2 {

namespace {

// Um arquivo desse tamanho não é nosso (o real tem poucas centenas de bytes).
constexpr qint64 kMaxFileSize = 1024 * 1024;
constexpr int kMaxItems = 1024;

// Inteiro exato dentro de [lo, hi]; qualquer outra coisa (string, fração, fora da faixa) falha.
bool readInt(const QJsonValue &v, qint64 lo, qint64 hi, qint64 &out)
{
    if (!v.isDouble())
        return false;
    const double d = v.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || d < double(lo) || d > double(hi))
        return false;
    out = qint64(d);
    return true;
}

bool readRect(const QJsonValue &v, QRect &out)
{
    if (!v.isObject())
        return false;
    const QJsonObject o = v.toObject();
    qint64 x, y, w, h;
    constexpr qint64 lim = 1 << 30;
    if (!readInt(o.value("x"), -lim, lim, x) || !readInt(o.value("y"), -lim, lim, y)
        || !readInt(o.value("width"), 0, lim, w) || !readInt(o.value("height"), 0, lim, h))
        return false;
    out = QRect(int(x), int(y), int(w), int(h));
    return true;
}

QJsonObject rectToJson(const QRect &r)
{
    return QJsonObject{{"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}};
}

bool parseState(const QJsonObject &o, TakeoverState &s)
{
    s.version = 1;

    qint64 n;
    if (!readInt(o.value("pid"), 0, (qint64(1) << 53), n))
        return false;
    s.pid = n;

    if (!o.value("startedUtc").isString())
        return false;
    s.startedUtc = QDateTime::fromString(o.value("startedUtc").toString(), Qt::ISODateWithMs);
    if (!s.startedUtc.isValid())
        return false;
    s.startedUtc = s.startedUtc.toUTC();

    if (!o.value("explorerWasRunning").isBool())
        return false;
    s.explorerWasRunning = o.value("explorerWasRunning").toBool();

    const QJsonValue sp = o.value("separateProcessOriginal"); // ausente ou null = não existia
    if (sp.isUndefined() || sp.isNull()) {
        s.separateProcessOriginal.reset();
    } else {
        if (!readInt(sp, 0, qint64(0xFFFFFFFF), n))
            return false;
        s.separateProcessOriginal = quint32(n);
    }

    if (!o.value("workAreas").isArray())
        return false;
    const QJsonArray was = o.value("workAreas").toArray();
    if (was.size() > kMaxItems)
        return false;
    s.workAreas.clear();
    for (const QJsonValue &v : was) {
        if (!v.isObject())
            return false;
        const QJsonObject wo = v.toObject();
        MonitorWorkArea wa;
        if (!wo.value("device").isString() || !readRect(wo.value("monitor"), wa.monitor)
            || !readRect(wo.value("work"), wa.work))
            return false;
        wa.device = wo.value("device").toString();
        s.workAreas.append(wa);
    }

    if (!o.value("killedProcesses").isArray())
        return false;
    const QJsonArray kp = o.value("killedProcesses").toArray();
    if (kp.size() > kMaxItems)
        return false;
    s.killedProcesses.clear();
    for (const QJsonValue &v : kp) {
        if (!v.isString())
            return false;
        s.killedProcesses.append(v.toString());
    }

    // Opcional (fase 2b): ausente = vazio. Presente tem de ser uma lista de pids válidos.
    s.shellPids.clear();
    const QJsonValue sp2 = o.value("shellPids");
    if (!sp2.isUndefined()) {
        if (!sp2.isArray())
            return false;
        const QJsonArray pids = sp2.toArray();
        if (pids.size() > kMaxItems)
            return false;
        for (const QJsonValue &v : pids) {
            if (!readInt(v, 1, qint64(0xFFFFFFFF), n))
                return false;
            s.shellPids.append(quint32(n));
        }
    }

    // Opcional (Task 4): ausente = vazio. Presente: lista de {pid, createdUtc} válidos.
    s.respawnShells.clear();
    const QJsonValue rs = o.value("respawnShells");
    if (!rs.isUndefined()) {
        if (!rs.isArray())
            return false;
        const QJsonArray items = rs.toArray();
        if (items.size() > kMaxItems)
            return false;
        for (const QJsonValue &v : items) {
            if (!v.isObject())
                return false;
            const QJsonObject e = v.toObject();
            TakeoverState::RespawnShell r;
            if (!readInt(e.value("pid"), 1, qint64(0xFFFFFFFF), n) || !e.value("createdUtc").isString())
                return false;
            r.pid = quint32(n);
            r.createdUtc = QDateTime::fromString(e.value("createdUtc").toString(), Qt::ISODateWithMs);
            if (!r.createdUtc.isValid())
                return false;
            r.createdUtc = r.createdUtc.toUTC();
            s.respawnShells.append(r);
        }
    }
    return true;
}

} // namespace

QString takeoverStatePath(const QString &dir)
{
    return QDir(dir).filePath(QStringLiteral("takeover.json"));
}

LoadResult loadTakeoverState(const QString &dir)
{
    LoadResult r;
    QFile f(takeoverStatePath(dir));
    if (!f.exists()) {
        r.status = LoadStatus::Missing;
        return r;
    }
    r.status = LoadStatus::Corrupt;
    if (!f.open(QIODevice::ReadOnly) || f.size() > kMaxFileSize)
        return r;
    const QByteArray data = f.read(kMaxFileSize + 1);
    if (data.size() > kMaxFileSize)
        return r;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return r;
    const QJsonObject o = doc.object();

    qint64 version;
    if (!readInt(o.value("version"), INT_MIN, INT_MAX, version))
        return r;
    if (version != 1) {
        r.status = LoadStatus::UnknownVersion;
        return r;
    }

    TakeoverState s;
    if (!parseState(o, s))
        return r;
    r.state = s;
    r.status = LoadStatus::Ok;
    return r;
}

bool saveTakeoverState(const TakeoverState &s, const QString &dir)
{
    if (!QDir().mkpath(dir))
        return false;

    QJsonArray was;
    for (const MonitorWorkArea &w : s.workAreas)
        was.append(QJsonObject{{"device", w.device}, {"monitor", rectToJson(w.monitor)}, {"work", rectToJson(w.work)}});

    QJsonObject o;
    o["version"] = s.version;
    o["pid"] = double(s.pid);
    o["startedUtc"] = s.startedUtc.toUTC().toString(Qt::ISODateWithMs);
    o["explorerWasRunning"] = s.explorerWasRunning;
    if (s.separateProcessOriginal)
        o["separateProcessOriginal"] = double(*s.separateProcessOriginal);
    o["workAreas"] = was;
    o["killedProcesses"] = QJsonArray::fromStringList(s.killedProcesses);
    QJsonArray pids;
    for (quint32 p : s.shellPids)
        pids.append(double(p));
    o["shellPids"] = pids;
    if (!s.respawnShells.isEmpty()) {
        QJsonArray rs;
        for (const TakeoverState::RespawnShell &r : s.respawnShells)
            rs.append(QJsonObject{{"pid", double(r.pid)}, {"createdUtc", r.createdUtc.toUTC().toString(Qt::ISODateWithMs)}});
        o["respawnShells"] = rs;
    }

    QSaveFile f(takeoverStatePath(dir));
    if (!f.open(QIODevice::WriteOnly))
        return false;
    const QByteArray bytes = QJsonDocument(o).toJson(QJsonDocument::Indented);
    if (f.write(bytes) != bytes.size()) {
        f.cancelWriting();
        return false;
    }
    return f.commit();
}

void clearTakeoverState(const QString &dir)
{
    QFile::remove(takeoverStatePath(dir));
}

bool clearTakeoverStateIf(qint64 pid, const QDateTime &startedUtc, const QString &dir)
{
    const LoadResult r = loadTakeoverState(dir);
    if (r.status != LoadStatus::Ok || r.state.pid != pid || r.state.startedUtc != startedUtc.toUTC())
        return false;
    return QFile::remove(takeoverStatePath(dir));
}

} // namespace v2
