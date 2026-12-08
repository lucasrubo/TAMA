#include "hookinstaller.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

#include <iterator>

namespace claude {

namespace {

struct EventSpec {
    const char *name;
    bool matcher; // true → matcher "*"
    int timeout;
};

// PreToolUse espera 150 porque o AskUserQuestion chega por ele; o cliente sai na hora nas outras ferramentas.
const EventSpec kEvents[] = {
    {"SessionStart", false, 5}, {"UserPromptSubmit", false, 5}, {"PreToolUse", true, 150},
    {"PostToolUse", true, 5},   {"PermissionRequest", true, 150}, {"Notification", false, 5},
    {"Stop", false, 150},       {"SubagentStart", false, 5},    {"SubagentStop", false, 5},
    {"SessionEnd", false, 5},
};

QString commandFor(const QString &hookExe) { return "\"" + hookExe + "\""; }

// tamashi2-hook (TAMA) ou tamashi-hook (o Tamashi v1): instalar troca as entradas do v1 pelas do
// TAMA (o v1 escuta outro pipe e ficaria rodando à toa a cada evento) e remover tira as duas.
bool isTamashi(const QJsonValue &hook)
{
    if (!hook.isObject())
        return false;
    const QString cmd = hook.toObject().value("command").toString();
    return cmd.contains("tamashi2-hook") || cmd.contains("tamashi-hook");
}

}

QJsonObject removeHooks(QJsonObject settings)
{
    if (!settings.value("hooks").isObject())
        return settings;
    QJsonObject hooks = settings.value("hooks").toObject();
    for (const QString &event : hooks.keys()) {
        if (!hooks.value(event).isArray())
            continue;
        QJsonArray groups;
        for (const QJsonValue &gv : hooks.value(event).toArray()) {
            if (!gv.isObject() || !gv.toObject().value("hooks").isArray()) {
                groups.append(gv);
                continue;
            }
            QJsonObject group = gv.toObject();
            const QJsonArray inner = group.value("hooks").toArray();
            QJsonArray kept;
            for (const QJsonValue &h : inner)
                if (!isTamashi(h))
                    kept.append(h);
            if (kept.size() == inner.size()) {
                groups.append(gv);
                continue;
            }
            if (kept.isEmpty())
                continue;
            group["hooks"] = kept;
            groups.append(group);
        }
        if (groups.isEmpty())
            hooks.remove(event);
        else
            hooks[event] = groups;
    }
    if (hooks.isEmpty())
        settings.remove("hooks");
    else
        settings["hooks"] = hooks;
    return settings;
}

QJsonObject installHooks(QJsonObject settings, const QString &hookExe)
{
    settings = removeHooks(settings);
    QJsonObject hooks = settings.value("hooks").toObject();
    for (const EventSpec &e : kEvents) {
        QJsonArray groups = hooks.value(e.name).toArray();
        QJsonObject group;
        if (e.matcher)
            group["matcher"] = "*";
        group["hooks"] = QJsonArray{QJsonObject{{"type", "command"}, {"command", commandFor(hookExe)}, {"timeout", e.timeout}}};
        groups.append(group);
        hooks[e.name] = groups;
    }
    settings["hooks"] = hooks;
    return settings;
}

InstallState installState(const QJsonObject &settings, const QString &hookExe)
{
    const QJsonObject hooks = settings.value("hooks").toObject();
    const QString cmd = commandFor(hookExe);
    int found = 0, exact = 0;
    for (const EventSpec &e : kEvents) {
        bool has = false, ok = false;
        for (const QJsonValue &gv : hooks.value(e.name).toArray())
            for (const QJsonValue &h : gv.toObject().value("hooks").toArray())
                if (isTamashi(h)) {
                    has = true;
                    const QJsonObject o = h.toObject();
                    if (o.value("command").toString() == cmd && o.value("timeout").toInt() == e.timeout)
                        ok = true;
                }
        found += has;
        exact += ok;
    }
    if (found == 0)
        return InstallState::Missing;
    return exact == int(std::size(kEvents)) ? InstallState::Installed : InstallState::Outdated;
}

QJsonObject readSettings(const QString &path, bool *ok)
{
    if (ok)
        *ok = true;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        // existe mas não abre (travado, sem permissão, é pasta): não é "vazio", não sobrescrever
        if (ok && QFileInfo::exists(path))
            *ok = false;
        return {};
    }
    QByteArray data = f.readAll();
    f.close();
    if (data.startsWith("\xEF\xBB\xBF"))
        data.remove(0, 3);
    if (data.trimmed().isEmpty())
        return {};
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (ok)
            *ok = false;
        return {};
    }
    return doc.object();
}

bool writeSettings(const QString &path, const QJsonObject &settings)
{
    const QFileInfo fi(path);
    if (!QDir().mkpath(fi.absolutePath()))
        return false;
    if (fi.exists()) {
        const QString bak = path + ".tama-bak";
        QFile::remove(bak);
        if (!QFile::copy(path, bak))
            return false;
    }
    QSaveFile out(path);
    if (!out.open(QIODevice::WriteOnly))
        return false;
    out.write(QJsonDocument(settings).toJson(QJsonDocument::Indented));
    return out.commit();
}

RemoveResult removeHooksFile(const QString &path)
{
    bool ok = false;
    const QJsonObject settings = readSettings(path, &ok);
    if (!ok)
        return RemoveResult::Unreadable;
    const QJsonObject cleaned = removeHooks(settings);
    if (cleaned == settings)
        return RemoveResult::Unchanged;
    return writeSettings(path, cleaned) ? RemoveResult::Removed : RemoveResult::WriteFailed;
}

}
