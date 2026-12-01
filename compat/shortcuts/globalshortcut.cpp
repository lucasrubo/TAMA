#include "globalshortcut.h"

#include <QDebug>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

using v2::keys::ShortcutRegistry;

GlobalShortcut::GlobalShortcut(QObject *parent) : QObject(parent) {}

GlobalShortcut::~GlobalShortcut()
{
    ShortcutRegistry::instance()->remove(this);
}

void GlobalShortcut::setAppid(const QString &v)
{
    if (v == m_appid)
        return;
    m_appid = v;
    reregister();
    emit appidChanged();
}

void GlobalShortcut::setName(const QString &v)
{
    if (v == m_name)
        return;
    m_name = v;
    reregister();
    emit nameChanged();
}

void GlobalShortcut::setDescription(const QString &v)
{
    if (v == m_description)
        return;
    m_description = v;
    emit descriptionChanged();
}

void GlobalShortcut::setTriggerDescription(const QString &v)
{
    if (v == m_triggerDescription)
        return;
    m_triggerDescription = v;
    emit triggerDescriptionChanged();
}

void GlobalShortcut::componentComplete()
{
    m_complete = true;
    reregister();
}

void GlobalShortcut::reregister()
{
    if (!m_complete)
        return;
    ShortcutRegistry *reg = ShortcutRegistry::instance();
    reg->remove(this);
    if (!m_name.isEmpty())
        reg->add(this);
}

namespace v2::keys {

ShortcutRegistry *ShortcutRegistry::instance()
{
    static ShortcutRegistry registry;
    return &registry;
}

void ShortcutRegistry::add(GlobalShortcut *s)
{
    m_byId.insert(s->id(), s);
}

void ShortcutRegistry::remove(GlobalShortcut *s)
{
    for (auto it = m_byId.begin(); it != m_byId.end();) {
        if (it.value() == s || it.value().isNull())
            it = m_byId.erase(it);
        else
            ++it;
    }
}

QList<GlobalShortcut *> ShortcutRegistry::shortcuts(const QString &id) const
{
    QList<GlobalShortcut *> out;
    for (auto it = m_byId.constFind(id); it != m_byId.cend() && it.key() == id; ++it)
        if (it.value())
            out << it.value().data();
    return out;
}

void ShortcutRegistry::dispatch(const QString &id, bool pressed)
{
    // Cópia em QPointer: um handler pode destruir outro GlobalShortcut.
    QList<QPointer<GlobalShortcut>> targets;
    for (GlobalShortcut *s : shortcuts(id))
        targets << s;
    // Diagnóstico das teclas com o takeover (o Win não dá para simular por script).
    if (pressed && id != QLatin1String("caelestia:launcher") && id != QLatin1String("caelestia:launcherInterrupt"))
        qInfo("atalhos: %s (%lld ouvinte(s))", qPrintable(id), qint64(targets.size()));
    for (const QPointer<GlobalShortcut> &s : targets) {
        if (!s)
            continue;
        if (pressed)
            emit s->pressed();
        else
            emit s->released();
    }
}

void ShortcutRegistry::setBindings(const QMultiMap<QString, Chord> &bindings)
{
    m_bindings = bindings;
    m_matcher.setBindings(bindings);
}

Output ShortcutRegistry::feed(const KeyEvent &e)
{
    const Output o = m_matcher.feed(e);
    for (const auto &f : o.fired)
        dispatch(f.first, f.second);
    return o;
}

QMultiMap<QString, Chord> ShortcutRegistry::parseKeysJson(const QByteArray &json, QStringList *errors,
                                                          QStringList *deferred)
{
    QMultiMap<QString, Chord> map;
    QJsonParseError err {};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (!doc.isObject()) {
        if (errors)
            *errors << QStringLiteral("JSON inválido: %1").arg(err.errorString());
        return map;
    }
    const QJsonArray entries = doc.object().value(u"bindings").toArray();
    for (const QJsonValue &v : entries) {
        const QJsonObject e = v.toObject();
        const QString name = e.value(u"name").toString();
        const QString text = e.value(u"chord").toString();
        const auto c = parseChord(text);
        if (name.isEmpty() || !c) {
            if (errors)
                *errors << QStringLiteral("entrada inválida: %1 = %2").arg(name, text);
            continue;
        }
        const QString later = e.value(u"deferred").toString();
        if (!later.isEmpty()) {
            if (deferred)
                *deferred << QStringLiteral("%1 = %2 (%3)").arg(name, text, later);
            continue;
        }
        if (ChordMatcher::windowsReserved(*c)) {
            if (errors)
                *errors << QStringLiteral("reservado (Windows ou emergência do watchdog): %1 = %2").arg(name, text);
            continue;
        }
        map.insert(QStringLiteral("caelestia:") + name, *c);
    }
    return map;
}

QString ShortcutRegistry::defaultKeysPath()
{
    return QStringLiteral(":/tamashi/shortcuts/caelestia-keys.json");
}

bool ShortcutRegistry::loadDefaultKeys()
{
    QFile f(defaultKeysPath());
    if (!f.open(QIODevice::ReadOnly)) {
        qWarning().noquote() << "atalhos: não abriu" << f.fileName();
        return false;
    }
    QStringList errors, deferred;
    const auto map = parseKeysJson(f.readAll(), &errors, &deferred);
    for (const QString &e : errors)
        qWarning().noquote() << "atalhos:" << e;
    if (!deferred.isEmpty())
        qInfo().noquote() << "atalhos adiados (a tecla fica com o Windows):" << deferred.join(QStringLiteral("; "));
    setBindings(map);
    return !map.isEmpty();
}

} // namespace v2::keys
