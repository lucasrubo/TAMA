#include "config.h"

#include <QJSValue>

#include <QColor>
#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QStyleHints>
#include <QJSEngine>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

Config *Config::s_instance = nullptr;

namespace {

// Junta o que o usuário mudou por cima do padrão, chave a chave.
QVariantMap merged(QVariantMap base, const QVariantMap &over)
{
    for (auto it = over.cbegin(); it != over.cend(); ++it) {
        if (it.value().typeId() == QMetaType::QVariantMap && base.value(it.key()).typeId() == QMetaType::QVariantMap)
            base.insert(it.key(), merged(base.value(it.key()).toMap(), it.value().toMap()));
        else
            base.insert(it.key(), it.value());
    }
    return base;
}

QVariantMap withValue(QVariantMap map, QStringList path, const QVariant &value)
{
    const QString key = path.takeFirst();
    if (path.isEmpty())
        map.insert(key, value);
    else
        map.insert(key, withValue(map.value(key).toMap(), path, value));
    return map;
}

// O mapa sem a chave do caminho; objeto que fica vazio sai também.
QVariantMap withoutValue(QVariantMap map, QStringList path)
{
    const QString key = path.takeFirst();
    if (path.isEmpty()) {
        map.remove(key);
    } else if (map.contains(key)) {
        const QVariantMap inner = withoutValue(map.value(key).toMap(), path);
        if (inner.isEmpty())
            map.remove(key);
        else
            map.insert(key, inner);
    }
    return map;
}

} // namespace

Config::Config(QObject *parent)
    : QObject(parent)
    , m_dir(QCoreApplication::applicationDirPath() + QStringLiteral("/config"))
    , m_userDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation))
{
    s_instance = this;
    QDir().mkpath(m_userDir);

    // Editores costumam salvar trocando o arquivo; o debounce junta os eventos
    // e o reload volta a observar o caminho.
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(120);
    connect(&m_debounce, &QTimer::timeout, this, &Config::reload);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_debounce, qOverload<>(&QTimer::start));
    // Tema do Windows trocou (claro/escuro): no modo "sistema", a paleta segue.
    if (auto *hints = QGuiApplication::styleHints())
        connect(hints, &QStyleHints::colorSchemeChanged, &m_debounce, qOverload<>(&QTimer::start));

    reload();
}

Config::~Config()
{
    if (s_instance == this)
        s_instance = nullptr;
}

Config *Config::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

QVariant Config::token(const QString &path) const
{
    QVariant v = m_tokens;
    for (const QString &key : path.split(u'.'))
        v = v.toMap().value(key);
    return v;
}

bool Config::readJson(const QString &path, QVariantMap &out) const
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return false;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        // JSON quebrado no meio da edição: mantém o valor anterior
        qWarning() << "config:" << path << err.errorString() << "offset" << err.offset;
        return false;
    }
    out = doc.object().toVariantMap();
    return true;
}

void Config::reload()
{
    bool any = false;
    for (const QString name : {QStringLiteral("tokens.json"), QStringLiteral("shell.json")}) {
        QVariantMap defaults, user;
        const QString defaultsPath = m_dir + u'/' + name;
        const QString userPath = m_userDir + u'/' + name;
        if (!readJson(defaultsPath, defaults)) {
            qWarning() << "config: não abriu" << defaultsPath;
            continue;
        }
        readJson(userPath, user);
        (name == u"tokens.json" ? m_userTokens : m_userShell) = user;
        (name == u"tokens.json" ? m_tokens : m_shell) = merged(defaults, user);
        any = true;

        for (const QString &path : {defaultsPath, userPath}) {
            if (QFile::exists(path) && !m_watcher.files().contains(path))
                m_watcher.addPath(path);
        }
    }

    // Versão antiga gravava island.edge; position (que aceita cantos) a substitui.
    const QVariantMap userIsland = m_userShell.value(QStringLiteral("island")).toMap();
    if (userIsland.contains(QStringLiteral("edge")) && !userIsland.contains(QStringLiteral("position")))
        m_shell = withValue(m_shell, {QStringLiteral("island"), QStringLiteral("position")},
                            userIsland.value(QStringLiteral("edge")));

    // Claro ou escuro (Config > Aparência > Tema): escuro por padrão; o claro
    // (beta) aplica o bloco "light" dos tokens por cima, e "system" segue o
    // modo de apps do Windows.
    const QString scheme = m_shell.value(QStringLiteral("appearance")).toMap()
                               .value(QStringLiteral("theme"), QStringLiteral("dark")).toString();
    const auto *hints = QGuiApplication::styleHints();
    const bool light = scheme == u"light"
        || (scheme != u"dark" && hints && hints->colorScheme() == Qt::ColorScheme::Light);
    if (light)
        m_tokens = merged(m_tokens, m_tokens.value(QStringLiteral("light")).toMap());
    const QString schemeName = light ? QStringLiteral("light") : QStringLiteral("dark");
    m_tokens.insert(QStringLiteral("scheme"), schemeName);

    // Cor de fundo da ilha (Config > Aparência), uma por modo: um dos tons
    // de tokens.bases ou uma cor "#rrggbb" escrita no shell.json. Sem
    // escolha, vale o que os tokens já dizem.
    const QString base = m_shell.value(QStringLiteral("appearance")).toMap().value(QStringLiteral("base")).toMap()
                             .value(schemeName).toString();
    const QVariantMap preset = m_tokens.value(QStringLiteral("bases")).toMap().value(schemeName).toMap()
                                   .value(base).toMap();
    if (!preset.isEmpty()) {
        m_tokens = merged(m_tokens, preset);
    } else if (base.startsWith(u'#') && QColor::isValidColorName(base)) {
        const QColor c = QColor::fromString(base);
        m_tokens = withValue(m_tokens, {QStringLiteral("frame"), QStringLiteral("color")}, c.name());
        m_tokens.insert(QStringLiteral("surface"), (light ? c.lighter(104) : c.lighter(c.value() < 20 ? 300 : 160)).name());
    }

    // O tema (antes "tema da Tama") define a cor de destaque de toda a interface.
    const QString theme = m_shell.value(QStringLiteral("mascot")).toMap()
                              .value(QStringLiteral("theme"), QStringLiteral("branco")).toString();
    const QVariant accent = m_tokens.value(QStringLiteral("themes")).toMap()
                                .value(theme).toMap().value(QStringLiteral("accent"));
    if (accent.isValid())
        m_tokens = withValue(m_tokens, {QStringLiteral("text"), QStringLiteral("accent")}, accent);

    if (any)
        emit changed();
}

QString Config::assetsUrl() const
{
    return QUrl::fromLocalFile(QCoreApplication::applicationDirPath() + QStringLiteral("/assets/")).toString();
}

void Config::setValue(const QString &file, const QString &path, const QVariant &value)
{
    const bool tokens = file == u"tokens";
    QVariantMap &user = tokens ? m_userTokens : m_userShell;
    // Objeto ou lista vindos do JavaScript chegam como QJSValue; gravado
    // assim no JSON vira null (os painéis nos cantos sumiam).
    QVariant v = value;
    if (v.metaType() == QMetaType::fromType<QJSValue>())
        v = v.value<QJSValue>().toVariant(QJSValue::ConvertJSObjects);
    user = withValue(user, path.split(u'.'), v);
    writeUser(tokens);
    // Aplica já; o watcher relê o mesmo conteúdo logo depois.
    reload();
}

void Config::writeUser(bool tokens)
{
    QSaveFile f(m_userDir + u'/' + (tokens ? QStringLiteral("tokens.json") : QStringLiteral("shell.json")));
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(QJsonObject::fromVariantMap(tokens ? m_userTokens : m_userShell)).toJson(QJsonDocument::Indented));
        f.commit();
    }
}

void Config::replaceUser(const QVariantMap &shell, const QVariantMap &tokens)
{
    m_userShell = shell;
    m_userTokens = tokens;
    writeUser(false);
    writeUser(true);
    reload();
}

bool Config::userShellExists() const
{
    return QFileInfo::exists(m_userDir + QStringLiteral("/shell.json"));
}

void Config::resetPaths(const QStringList &shellPaths, const QStringList &tokenPaths)
{
    for (const QString &path : shellPaths)
        m_userShell = withoutValue(m_userShell, path.split(u'.'));
    for (const QString &path : tokenPaths)
        m_userTokens = withoutValue(m_userTokens, path.split(u'.'));
    if (!shellPaths.isEmpty())
        writeUser(false);
    if (!tokenPaths.isEmpty())
        writeUser(true);
    reload();
}

void Config::resetUser()
{
    for (const char *name : {"tokens.json", "shell.json"})
        QFile::remove(m_userDir + u'/' + QLatin1StringView(name));
    m_userTokens.clear();
    m_userShell.clear();
    reload();
}
