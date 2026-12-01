// ISystem que só anota (TAMASHI2_SYSTEM=log:<arquivo>): formato e variáveis em system.h.
#include "v2/system.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QDebug>
#include <QLockFile>
#include <QMap>
#include <QMutex>
#include <QSaveFile>
#include <QTimeZone>

namespace v2::sys {

namespace {

QMutex g_mu; // threads deste processo; entre processos, o QLockFile

bool envFlag(const char *name, bool def)
{
    const QByteArray v = qgetenv(name).trimmed();
    if (v.isEmpty())
        return def;
    return v != "0";
}

QString rectStr(const QRect &r)
{
    return QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}

bool parseRect(const QString &s, QRect &out)
{
    const QStringList p = s.trimmed().split(QLatin1Char(','));
    if (p.size() != 4)
        return false;
    int v[4];
    for (int i = 0; i < 4; ++i) {
        bool ok = false;
        v[i] = p[i].trimmed().toInt(&ok);
        if (!ok)
            return false;
    }
    out = QRect(v[0], v[1], v[2], v[3]);
    return true;
}

QJsonArray rectJson(const QRect &r) { return QJsonArray{r.x(), r.y(), r.width(), r.height()}; }
QRect jsonRect(const QJsonValue &v)
{
    const QJsonArray a = v.toArray();
    return a.size() == 4 ? QRect(a[0].toInt(), a[1].toInt(), a[2].toInt(), a[3].toInt()) : QRect();
}

// Shell "antigo" (nasceu antes de qualquer takeover de teste).
const QDateTime kOldShell = QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::UTC);

QString isoOr(const QDateTime &t)
{
    return t.isValid() ? t.toUTC().toString(Qt::ISODateWithMs) : QStringLiteral("-");
}

struct World
{
    bool explorer = true;    // há uma barra (janela), travada ou não
    std::optional<quint32> sep;
    bool sepUnreadable = false; // TAMASHI2_FAKE_SEPARATEPROCESS=bad, até a primeira gravação
    QList<MonitorWorkArea> mons;
    int launchFailsLeft = 0; // TAMASHI2_FAKE_LAUNCH_FAILS_FIRST
    int dyingPolls = 0;      // TAMASHI2_FAKE_SHELL_DYING_POLLS
    int appearsPolls = 0;    // TAMASHI2_FAKE_SHELL_APPEARS_POLLS
    QList<quint32> owners;               // donos da barra (com explorer)
    QMap<quint32, QDateTime> procs;      // explorer.exe vivos e a hora em que nasceram
    quint32 nextPid = 6000;
    // Shell subindo (Winlogon ou launchExplorerShell lento): o processo aparece em
    // pendingProcAtMs (0 = já está em procs) e a barra em pendingTrayAtMs (época, ms).
    quint32 pendingPid = 0;
    qint64 pendingProcAtMs = 0;
    qint64 pendingTrayAtMs = 0;
    bool pendingLaunched = false;        // lançado por launchExplorerShell (não pelo Winlogon)
    QMap<quint32, qint64> dying;         // encerrados com saída lenta: somem nessa hora
    bool trayRecovered = false;          // TRAY_HUNG_FOR_MS: a barra voltou a responder
};

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

// Um shell novo (logon, launchExplorerShell, Winlogon): pid novo, nascido agora.
void newShell(World &w)
{
    const quint32 pid = w.nextPid++;
    w.procs.insert(pid, QDateTime::currentDateTimeUtc());
    w.owners = {pid};
    w.explorer = true;
    w.pendingPid = 0;
    w.pendingProcAtMs = w.pendingTrayAtMs = 0;
    w.pendingLaunched = false;
}

// Um shell que sobe aos poucos: processo em procDelayMs, barra em trayDelayMs.
void scheduleShell(World &w, int procDelayMs, int trayDelayMs, bool launched)
{
    const quint32 pid = w.nextPid++;
    const qint64 now = nowMs();
    w.pendingPid = pid;
    w.pendingLaunched = launched;
    w.pendingTrayAtMs = now + qMax(0, trayDelayMs);
    if (procDelayMs <= 0) {
        w.procs.insert(pid, QDateTime::currentDateTimeUtc());
        w.pendingProcAtMs = 0;
    } else {
        w.pendingProcAtMs = now + procDelayMs;
    }
}

// explorer.exe sem barra, nascidos há menos de 45 s ou de hora ilegível (falha segura).
QList<ISystem::StartingExplorer> starting(const World &w)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    QList<ISystem::StartingExplorer> r;
    for (auto it = w.procs.cbegin(); it != w.procs.cend(); ++it) {
        if ((w.explorer && w.owners.contains(it.key())) || w.dying.contains(it.key()))
            continue;
        const qint64 age = it.value().isValid() ? it.value().msecsTo(now) : -1;
        if (!it.value().isValid() || (age >= 0 && age < kExplorerYoungMs))
            r.push_back({it.key(), it.value()});
    }
    return r;
}

bool hasTimed(const World &w) { return w.pendingPid != 0 || !w.dying.isEmpty(); }

// Avança os eventos com hora marcada (saída lenta, processo e barra do shell subindo).
void tick(World &w)
{
    const qint64 now = nowMs();
    for (auto it = w.dying.begin(); it != w.dying.end();) {
        if (now >= it.value()) {
            w.procs.remove(it.key());
            it = w.dying.erase(it);
        } else {
            ++it;
        }
    }
    if (w.pendingPid && w.pendingProcAtMs > 0 && now >= w.pendingProcAtMs) {
        w.procs.insert(w.pendingPid, QDateTime::fromMSecsSinceEpoch(w.pendingProcAtMs, QTimeZone::UTC));
        w.pendingProcAtMs = 0;
    }
    if (w.pendingPid && now >= w.pendingTrayAtMs && !w.explorer) {
        if (!w.procs.contains(w.pendingPid))
            w.procs.insert(w.pendingPid, QDateTime::currentDateTimeUtc());
        w.owners = {w.pendingPid};
        w.explorer = true;
        w.pendingPid = 0;
        w.pendingProcAtMs = w.pendingTrayAtMs = 0;
        w.pendingLaunched = false;
    }
}

// A barra some; o processo do shell sai junto, ou fica (TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS).
void dropTray(World &w)
{
    w.explorer = false;
    if (!envFlag("TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS", false))
        for (quint32 p : w.owners)
            w.procs.remove(p);
    w.owners.clear();
}

// Lista "pid[@hora ISO],..." (hora ausente = kOldShell).
void addProcs(World &w, const QString &spec, bool owner, const QDateTime &def)
{
    for (const QString &item : spec.split(QLatin1Char(','), Qt::SkipEmptyParts)) {
        const QStringList parts = item.trimmed().split(QLatin1Char('@'));
        bool ok = false;
        const quint32 pid = parts[0].trimmed().toUInt(&ok);
        if (!ok || !pid)
            continue;
        QDateTime at = def;
        if (parts.size() > 1)
            at = QDateTime::fromString(parts[1].trimmed(), Qt::ISODateWithMs);
        w.procs.insert(pid, at);
        if (owner && !w.owners.contains(pid))
            w.owners << pid;
    }
}

World initialWorld()
{
    World w;
    w.explorer = envFlag("TAMASHI2_FAKE_EXPLORER", true);
    const QDateTime created = envFlag("TAMASHI2_FAKE_SHELL_NEW", false)
        ? QDateTime(QDate(2100, 1, 1), QTime(0, 0), QTimeZone::UTC) // depois de qualquer takeover
        : kOldShell;
    if (w.explorer) {
        QString pids = qEnvironmentVariable("TAMASHI2_FAKE_SHELL_PIDS").trimmed();
        if (pids.isEmpty())
            pids = QStringLiteral("4000");
        addProcs(w, pids, true, created);
    }
    addProcs(w, qEnvironmentVariable("TAMASHI2_FAKE_EXTRA_EXPLORERS"), false, kOldShell);
    w.dyingPolls = qMax(0, qEnvironmentVariableIntValue("TAMASHI2_FAKE_SHELL_DYING_POLLS"));
    w.appearsPolls = qMax(0, qEnvironmentVariableIntValue("TAMASHI2_FAKE_SHELL_APPEARS_POLLS"));
    w.launchFailsLeft = qMax(0, qEnvironmentVariableIntValue("TAMASHI2_FAKE_LAUNCH_FAILS_FIRST"));
    bool ok = false;
    const QString spv = qEnvironmentVariable("TAMASHI2_FAKE_SEPARATEPROCESS").trimmed();
    const uint sp = spv.toUInt(&ok);
    if (ok)
        w.sep = quint32(sp);
    else if (spv == QLatin1String("bad"))
        w.sepUnreadable = true;
    QString spec = qEnvironmentVariable("TAMASHI2_FAKE_MONITORS").trimmed();
    if (spec.isEmpty())
        spec = QStringLiteral("0,0,3440,1440/0,0,3440,1400");
    int n = 0;
    for (const QString &item : spec.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
        const QStringList mw = item.split(QLatin1Char('/'));
        MonitorWorkArea m;
        if (mw.size() != 2 || !parseRect(mw[0], m.monitor) || !parseRect(mw[1], m.work))
            continue;
        m.device = QStringLiteral("\\\\.\\DISPLAY%1").arg(++n);
        w.mons << m;
    }
    return w;
}

class LogSystem : public ISystem
{
public:
    explicit LogSystem(const QString &file)
        : m_log(file), m_state(file.isEmpty() ? QString() : file + QStringLiteral(".state"))
    {
    }

    bool isElevated() override
    {
        const bool r = envFlag("TAMASHI2_FAKE_ELEVATED", false);
        line(QStringLiteral("isElevated = %1").arg(int(r)));
        return r;
    }

    bool processRunning(const QString &exe) override
    {
        bool r;
        if (exe.compare(QLatin1String("explorer.exe"), Qt::CaseInsensitive) == 0)
            r = read().explorer;
        else
            r = running().contains(exe, Qt::CaseInsensitive);
        line(QStringLiteral("processRunning %1 = %2").arg(exe).arg(int(r)));
        return r;
    }

    bool explorerShellRunning() override
    {
        const bool r = pollShell();
        line(QStringLiteral("explorerShellRunning = %1").arg(int(r)));
        return r;
    }

    bool shellTrayResponsive() override
    {
        const bool r = pollShell() && !trayHungNow();
        line(QStringLiteral("shellTrayResponsive = %1").arg(int(r)));
        return r;
    }

    QList<quint32> shellProcessIds() override
    {
        const World w = current();
        QList<quint32> r;
        QStringList parts;
        if (w.explorer)
            for (quint32 p : w.owners)
                if (w.procs.contains(p)) {
                    r << p;
                    parts << QString::number(p);
                }
        line(QStringLiteral("shellProcessIds = %1").arg(parts.isEmpty() ? QStringLiteral("-") : parts.join(QLatin1Char(','))));
        return r;
    }

    QDateTime processCreatedUtc(quint32 pid) override
    {
        const QDateTime r = current().procs.value(pid);
        line(QStringLiteral("processCreatedUtc %1 = %2").arg(pid).arg(isoOr(r)));
        return r;
    }

    bool processIsExplorer(quint32 pid) override
    {
        const bool r = current().procs.contains(pid);
        line(QStringLiteral("processIsExplorer %1 = %2").arg(pid).arg(int(r)));
        return r;
    }

    bool terminateShellProcess(quint32 pid, const QDateTime &createdBefore) override
    {
        bool r = false;
        if (!envFlag("TAMASHI2_FAKE_TERMINATE_FAILS", false)) {
            bool ok = false;
            const int respawnMs = qEnvironmentVariableIntValue("TAMASHI2_FAKE_WINLOGON_RESPAWN_MS", &ok);
            bool procOk = false;
            const int procMs = qEnvironmentVariableIntValue("TAMASHI2_FAKE_WINLOGON_PROC_MS", &procOk);
            bool slowOk = false;
            const int slowMs = qEnvironmentVariableIntValue("TAMASHI2_FAKE_TERMINATE_SLOW_EXIT_MS", &slowOk);
            modify([&](World &w) {
                tick(w);
                if (!w.procs.contains(pid) || w.dying.contains(pid))
                    return;
                if (createdBefore.isValid() && !(w.procs.value(pid) < createdBefore))
                    return;
                if (slowOk && slowMs > 0)
                    w.dying.insert(pid, nowMs() + slowMs); // aceito; sai depois
                else
                    w.procs.remove(pid);
                if (w.owners.removeAll(pid) > 0 && w.owners.isEmpty())
                    w.explorer = false;
                if (!w.explorer && !w.pendingPid && ok && respawnMs >= 0)
                    scheduleShell(w, procOk ? procMs : respawnMs, respawnMs, false);
                r = true;
            });
        }
        line(QStringLiteral("terminateShellProcess %1 = %2").arg(pid).arg(int(r)));
        return r;
    }

    bool shellTrayHung(int minMs) override
    {
        // Sem dormir: o falso responde na hora (a sondagem repetida é do real). Com
        // TAMASHI2_FAKE_TRAY_HUNG_FOR_MS < minMs a barra voltou a responder dentro da janela
        // de sondagem: não está travada, e daí em diante responde.
        bool r = pollShell() && trayHungNow();
        if (r) {
            bool forOk = false;
            const int forMs = qEnvironmentVariableIntValue("TAMASHI2_FAKE_TRAY_HUNG_FOR_MS", &forOk);
            if (forOk && forMs < minMs) {
                r = false;
                modify([](World &w) { w.trayRecovered = true; });
            }
        }
        line(QStringLiteral("shellTrayHung %1 = %2").arg(minMs).arg(int(r)));
        return r;
    }

    QList<StartingExplorer> startingExplorers() override
    {
        const QList<StartingExplorer> r = starting(current());
        QStringList parts;
        for (const StartingExplorer &e : r)
            parts << QString::number(e.pid);
        line(QStringLiteral("startingExplorers = %1").arg(parts.isEmpty() ? QStringLiteral("-") : parts.join(QLatin1Char(','))));
        return r;
    }

    bool explorerAliveWithoutTray(quint32 pid, const QDateTime &created) override
    {
        const World w = current();
        const bool r = w.procs.contains(pid) && !(w.explorer && w.owners.contains(pid))
            && (!created.isValid() || !w.procs.value(pid).isValid() || w.procs.value(pid) == created);
        line(QStringLiteral("explorerAliveWithoutTray %1 = %2").arg(pid).arg(int(r)));
        return r;
    }

    std::optional<QDateTime> shellCreatedUtc() override
    {
        const World w = current();
        std::optional<QDateTime> r;
        if (w.explorer)
            for (quint32 p : w.owners) {
                const QDateTime at = w.procs.value(p);
                if (at.isValid() && (!r || at < *r))
                    r = at;
            }
        line(QStringLiteral("shellCreatedUtc = %1").arg(r ? r->toString(Qt::ISODateWithMs) : QStringLiteral("-")));
        return r;
    }

    bool otherTamashi2Running() override
    {
        const bool r = envFlag("TAMASHI2_FAKE_OTHER_TAMASHI2", false);
        line(QStringLiteral("otherTamashi2Running = %1").arg(int(r)));
        return r;
    }

    bool processAlive(quint32 pid) override
    {
        bool r = false;
        for (const QString &p : qEnvironmentVariable("TAMASHI2_FAKE_ALIVE_PIDS").split(QLatin1Char(','), Qt::SkipEmptyParts))
            r = r || p.trimmed().toUInt() == pid;
        line(QStringLiteral("processAlive %1 = %2").arg(pid).arg(int(r)));
        return r;
    }

    bool closeExplorerShell() override
    {
        const bool r = !envFlag("TAMASHI2_FAKE_CLOSE_FAILS", false);
        bool respawnOk = false;
        const int respawnMs = qEnvironmentVariableIntValue("TAMASHI2_FAKE_RESPAWN_DURING_MS", &respawnOk);
        if (r)
            modify([&](World &w) {
                tick(w);
                const bool had = w.explorer;
                dropTray(w); // a barra some (o processo pode ficar: CLOSE_LEAVES_PROCESS)
                w.dyingPolls = 0;
                // O Winlogon religa um shell novo durante o takeover.
                if (had && respawnOk && respawnMs >= 0 && !w.pendingPid)
                    scheduleShell(w, respawnMs, respawnMs, false);
            });
        line(QStringLiteral("closeExplorerShell = %1").arg(int(r)));
        return r;
    }

    bool launchExplorerShell() override
    {
        bool r = !envFlag("TAMASHI2_FAKE_LAUNCH_FAILS", false);
        bool trayOk = false;
        const int trayMs = qEnvironmentVariableIntValue("TAMASHI2_FAKE_LAUNCH_TRAY_MS", &trayOk);
        QString twoShells;
        modify([&](World &w) {
            tick(w);
            if (r && w.launchFailsLeft > 0) {
                --w.launchFailsLeft;
                r = false;
            }
            if (r && !w.explorer && w.pendingPid && w.pendingLaunched) {
                // O que este sistema lançou ainda está subindo: nunca um segundo.
                r = false;
            } else if (r && !w.explorer) { // de pé: não lança outro (nunca dois shells)
                // Outro shell subindo (respawn do Winlogon pendente ou um explorer.exe jovem
                // sem barra): lançar agora dá dois shells. Nunca substitui em silêncio: anota,
                // e o processo do Winlogon segue vivo (sem barra) ao lado do lançado.
                QStringList others;
                if (w.pendingPid && !w.pendingLaunched) {
                    others << QStringLiteral("winlogon:%1").arg(w.pendingPid);
                    if (!w.procs.contains(w.pendingPid))
                        w.procs.insert(w.pendingPid, QDateTime::currentDateTimeUtc());
                }
                for (const ISystem::StartingExplorer &e : starting(w))
                    if (e.pid != w.pendingPid)
                        others << QString::number(e.pid);
                if (!others.isEmpty())
                    twoShells = others.join(QLatin1Char(','));
                if (trayOk && trayMs > 0) {
                    scheduleShell(w, 0, trayMs, true); // processo já, barra depois
                    r = false;                         // a barra ainda não apareceu
                } else {
                    newShell(w);
                }
                w.dyingPolls = 0;
                w.appearsPolls = 0;
            }
        });
        if (r && trayHungNow())
            r = false; // a barra existe mas não responde
        if (!twoShells.isEmpty())
            line(QStringLiteral("TWO SHELLS: launchExplorerShell com outro explorer.exe subindo (%1)").arg(twoShells));
        line(QStringLiteral("launchExplorerShell = %1").arg(int(r)));
        return r;
    }

    int killProcesses(const QStringList &names) override
    {
        const QStringList run = running();
        int n = 0;
        for (const QString &x : names)
            n += (run.contains(x, Qt::CaseInsensitive) && !isDenied(x)) ? 1 : 0;
        line(QStringLiteral("killProcesses %1 = %2").arg(names.join(QLatin1Char(','))).arg(n));
        return n;
    }

    std::optional<quint32> readSeparateProcess(bool *readable) override
    {
        const World w = read();
        if (readable)
            *readable = !w.sepUnreadable;
        const std::optional<quint32> r = w.sepUnreadable ? std::nullopt : w.sep;
        line(QStringLiteral("readSeparateProcess = %1")
                 .arg(w.sepUnreadable ? QStringLiteral("?") : r ? QString::number(*r) : QStringLiteral("-")));
        return r;
    }

    void writeSeparateProcess(std::optional<quint32> v) override
    {
        modify([v](World &w) {
            w.sep = v;
            w.sepUnreadable = false;
        });
        line(QStringLiteral("writeSeparateProcess %1").arg(v ? QString::number(*v) : QStringLiteral("-")));
    }

    QList<MonitorWorkArea> monitors() override
    {
        const QList<MonitorWorkArea> r = read().mons;
        QStringList parts;
        for (const MonitorWorkArea &m : r)
            parts << QStringLiteral("%1 %2 %3").arg(m.device, rectStr(m.monitor), rectStr(m.work));
        line(QStringLiteral("monitors = %1").arg(parts.join(QStringLiteral("; "))));
        return r;
    }

    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        bool r = false;
        modify([&](World &w) {
            for (MonitorWorkArea &m : w.mons) {
                if (m.monitor == monitor) {
                    m.work = work;
                    r = true;
                }
            }
        });
        line(QStringLiteral("setWorkArea %1 -> %2 = %3").arg(rectStr(monitor), rectStr(work)).arg(int(r)));
        return r;
    }

    // TAMASHI2_FAKE_WINDOWS_GONE=0x1a2b,...: HWND fechados ou reaproveitados (padrão: nenhum).
    bool windowMatches(quintptr hwnd, quint32 pid, const QString &cls) override
    {
        const QString h = QStringLiteral("0x") + QString::number(qulonglong(hwnd), 16);
        bool gone = false;
        for (const QString &p : qEnvironmentVariable("TAMASHI2_FAKE_WINDOWS_GONE").split(QLatin1Char(','), Qt::SkipEmptyParts))
            gone = gone || p.trimmed().compare(h, Qt::CaseInsensitive) == 0;
        line(QStringLiteral("windowMatches %1 %2 %3 = %4").arg(h).arg(pid).arg(cls).arg(int(!gone)));
        return !gone;
    }
    void showWindowNoActivate(quintptr hwnd) override
    {
        line(QStringLiteral("showWindowNoActivate 0x%1").arg(qulonglong(hwnd), 0, 16));
    }

private:
    QString m_log;
    QString m_state; // vazio: mundo só em memória
    World m_mem;
    bool m_memInit = false;

    // TAMASHI2_FAKE_TRAY_HUNG, a menos que a barra já tenha voltado (TRAY_HUNG_FOR_MS).
    bool trayHungNow()
    {
        return envFlag("TAMASHI2_FAKE_TRAY_HUNG", false) && !read().trayRecovered;
    }

    // Só lê/escreve o .state a cada leitura do shell quando há contagem ou evento marcado.
    bool needsPollModify()
    {
        const World w = read();
        return (w.explorer && w.dyingPolls > 0) || (!w.explorer && w.appearsPolls > 0) || hasTimed(w);
    }

    // O mundo agora, com os eventos marcados (saída lenta, shell subindo) já aplicados.
    World current()
    {
        World out = read();
        if (!hasTimed(out))
            return out;
        modify([&out](World &w) {
            tick(w);
            out = w;
        });
        return out;
    }

    // A barra existe agora? Cada leitura conta (shell original saindo, shell do logon
    // aparecendo, Winlogon subindo um shell depois de um terminateShellProcess).
    bool pollShell()
    {
        if (!needsPollModify())
            return read().explorer;
        bool r = false;
        modify([&r](World &w) {
            tick(w);
            if (w.explorer && w.dyingPolls > 0 && --w.dyingPolls == 0)
                dropTray(w);
            else if (!w.explorer && w.appearsPolls > 0 && --w.appearsPolls == 0)
                newShell(w);
            r = w.explorer;
        });
        return r;
    }

    static QStringList running()
    {
        return qEnvironmentVariable("TAMASHI2_FAKE_RUNNING").split(QLatin1Char(','), Qt::SkipEmptyParts);
    }

    World readUnlocked()
    {
        if (m_state.isEmpty()) {
            if (!m_memInit) {
                m_mem = initialWorld();
                m_memInit = true;
            }
            return m_mem;
        }
        QFile f(m_state);
        if (!f.open(QIODevice::ReadOnly))
            return initialWorld();
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (o.isEmpty())
            return initialWorld();
        World w;
        w.explorer = o.value("explorer").toBool(true);
        w.launchFailsLeft = o.value("launchFailsLeft").toInt(0);
        w.dyingPolls = o.value("dyingPolls").toInt(0);
        w.appearsPolls = o.value("appearsPolls").toInt(0);
        w.sepUnreadable = o.value("separateProcessUnreadable").toBool(false);
        for (const QJsonValue &v : o.value("owners").toArray())
            w.owners << quint32(v.toDouble());
        for (const QJsonValue &v : o.value("procs").toArray()) {
            const QJsonObject p = v.toObject();
            w.procs.insert(quint32(p.value("pid").toDouble()),
                           QDateTime::fromString(p.value("created").toString(), Qt::ISODateWithMs));
        }
        w.pendingPid = quint32(o.value("pendingPid").toDouble(0));
        w.pendingProcAtMs = qint64(o.value("pendingProcAtMs").toDouble(0));
        w.pendingTrayAtMs = qint64(o.value("pendingTrayAtMs").toDouble(0));
        w.pendingLaunched = o.value("pendingLaunched").toBool(false);
        w.trayRecovered = o.value("trayRecovered").toBool(false);
        for (const QJsonValue &v : o.value("dying").toArray()) {
            const QJsonObject d = v.toObject();
            w.dying.insert(quint32(d.value("pid").toDouble()), qint64(d.value("atMs").toDouble()));
        }
        w.nextPid = quint32(o.value("nextPid").toDouble(6000));
        const QJsonValue sp = o.value("separateProcess");
        if (sp.isDouble())
            w.sep = quint32(sp.toDouble());
        for (const QJsonValue &v : o.value("monitors").toArray()) {
            const QJsonObject m = v.toObject();
            w.mons << MonitorWorkArea{m.value("device").toString(), jsonRect(m.value("monitor")), jsonRect(m.value("work"))};
        }
        return w;
    }

    void writeUnlocked(const World &w)
    {
        if (m_state.isEmpty()) {
            m_mem = w;
            m_memInit = true;
            return;
        }
        QJsonArray mons;
        for (const MonitorWorkArea &m : w.mons)
            mons.append(QJsonObject{{"device", m.device}, {"monitor", rectJson(m.monitor)}, {"work", rectJson(m.work)}});
        QJsonObject o{{"explorer", w.explorer}, {"monitors", mons}, {"launchFailsLeft", w.launchFailsLeft},
            {"dyingPolls", w.dyingPolls}, {"appearsPolls", w.appearsPolls},
            {"separateProcessUnreadable", w.sepUnreadable},
            {"nextPid", double(w.nextPid)}, {"pendingPid", double(w.pendingPid)},
            {"pendingProcAtMs", double(w.pendingProcAtMs)}, {"pendingTrayAtMs", double(w.pendingTrayAtMs)},
            {"pendingLaunched", w.pendingLaunched}, {"trayRecovered", w.trayRecovered}};
        QJsonArray dying;
        for (auto it = w.dying.cbegin(); it != w.dying.cend(); ++it)
            dying.append(QJsonObject{{"pid", double(it.key())}, {"atMs", double(it.value())}});
        o["dying"] = dying;
        QJsonArray owners;
        for (quint32 p : w.owners)
            owners.append(double(p));
        o["owners"] = owners;
        QJsonArray procs;
        for (auto it = w.procs.cbegin(); it != w.procs.cend(); ++it)
            procs.append(QJsonObject{{"pid", double(it.key())}, {"created", isoOr(it.value())}});
        o["procs"] = procs;
        o["separateProcess"] = w.sep ? QJsonValue(double(*w.sep)) : QJsonValue(QJsonValue::Null);
        QSaveFile f(m_state);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
            f.commit();
        }
    }

    // Uma trava entre processos (<arquivo>.lock) para o .state e para as linhas do log.
    bool lockFile(QLockFile &lf)
    {
        if (lf.tryLock(5000))
            return true;
        qWarning().noquote() << "system_log: trava" << lf.error() << "em" << m_log;
        return false;
    }

    World read()
    {
        QMutexLocker l(&g_mu);
        if (m_state.isEmpty())
            return readUnlocked();
        // Sem a trava ainda lê: o .state é trocado de uma vez (QSaveFile).
        QLockFile lf(m_log + QStringLiteral(".lock"));
        lockFile(lf);
        return readUnlocked();
    }

    template<typename F>
    void modify(F f)
    {
        QMutexLocker l(&g_mu);
        if (m_state.isEmpty()) {
            World w = readUnlocked();
            f(w);
            writeUnlocked(w);
            return;
        }
        QLockFile lf(m_log + QStringLiteral(".lock"));
        if (!lockFile(lf))
            return; // sem a trava não grava (perderia a escrita do outro processo)
        World w = readUnlocked();
        f(w);
        writeUnlocked(w);
    }

    void line(const QString &s)
    {
        if (m_log.isEmpty())
            return;
        QMutexLocker l(&g_mu);
        QLockFile lf(m_log + QStringLiteral(".lock"));
        if (!lockFile(lf))
            return;
        QFile f(m_log);
        if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
            f.write(s.toUtf8() + '\n'); // uma escrita por linha
            f.flush();
        }
    }
};

} // namespace

std::unique_ptr<ISystem> createLogSystem(const QString &logFile)
{
    return std::make_unique<LogSystem>(logFile);
}

void appendFakeLog(const QString &line)
{
    const QString v = qEnvironmentVariable("TAMASHI2_SYSTEM");
    if (!v.startsWith(QLatin1String("log:")) || v.size() <= 4)
        return;
    const QString log = v.mid(4);
    QMutexLocker l(&g_mu);
    QLockFile lf(log + QStringLiteral(".lock"));
    if (!lf.tryLock(5000)) {
        qWarning().noquote() << "system_log: trava" << lf.error() << "em" << log;
        return;
    }
    QFile f(log);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append)) {
        f.write(line.toUtf8() + '\n'); // uma escrita por linha
        f.flush();
    }
}

} // namespace v2::sys
