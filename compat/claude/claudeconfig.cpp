#include "claudeconfig.h"

#include "v2/paths.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QQmlEngine>
#include <QSaveFile>

namespace {
ClaudeConfig *s_instance = nullptr;
}

QVariantMap ClaudeConfig::defaults()
{
    return {
        // Barra: o Claude ocupa o espaço da aba ativa enquanto trabalha ou espera você.
        {QStringLiteral("bar"), true},
        // Barra de progresso embaixo do asterisco: "context" (contexto % da sessão),
        // "session" (limite de 5 h), "week" (limite da semana) ou "none".
        {QStringLiteral("barProgress"), QStringLiteral("tasks")},
        // Limites do plano pela consulta do /usage (login de ~/.claude/.credentials.json).
        {QStringLiteral("limits"), true},
        // Por tipo de aviso: "open" (abre o card sozinho), "pulse" (só pulsa na barra), "off".
        {QStringLiteral("alertPermission"), QStringLiteral("open")},
        {QStringLiteral("alertQuestion"), QStringLiteral("open")},
        {QStringLiteral("alertDone"), QStringLiteral("open")},
        // Quanto tempo o TAMA segura o Claude esperando você (s; 0 = solta na hora).
        {QStringLiteral("holdAsk"), 20},
        {QStringLiteral("holdDone"), 30},
        // Contexto no card: "both" | "prompt" | "reason".
        {QStringLiteral("context"), QStringLiteral("both")},
        {QStringLiteral("showAlways"), true},
        {QStringLiteral("showOpenChat"), true},
        // "claude" (laranja do Claude) | "theme" (cor do esquema).
        {QStringLiteral("color"), QStringLiteral("claude")},
        {QStringLiteral("sound"), false},
        // Com app em tela cheia nada abre sozinho.
        {QStringLiteral("quiet"), true},
        {QStringLiteral("interactiveDesktop"), false},
        {QStringLiteral("hiddenProjects"), QVariantList()},
        // Aba Claude do Dashboard.
        {QStringLiteral("listSessions"), true},
        {QStringLiteral("listContext"), true},
        {QStringLiteral("listTime"), true},
        {QStringLiteral("listBackground"), true},
    };
}

ClaudeConfig::ClaudeConfig(QObject *parent)
    : QObject(parent)
{
    if (!s_instance)
        s_instance = this;
    load();
}

ClaudeConfig *ClaudeConfig::instance()
{
    if (!s_instance)
        s_instance = new ClaudeConfig(nullptr);
    return s_instance;
}

ClaudeConfig *ClaudeConfig::create(QQmlEngine *, QJSEngine *)
{
    ClaudeConfig *c = instance();
    QJSEngine::setObjectOwnership(c, QJSEngine::CppOwnership);
    return c;
}

QString ClaudeConfig::path() const
{
    return v2::stateDir() + QStringLiteral("/claude.json");
}

void ClaudeConfig::load()
{
    m_values = defaults();
    QFile f(path());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QVariantMap saved = QJsonDocument::fromJson(f.readAll()).object().toVariantMap();
    for (auto it = saved.cbegin(); it != saved.cend(); ++it)
        if (m_values.contains(it.key()))
            m_values.insert(it.key(), it.value());
}

void ClaudeConfig::save() const
{
    // Só o que difere do padrão: mudar um padrão numa versão nova vale pra quem não mexeu.
    const QVariantMap def = defaults();
    QVariantMap out;
    for (auto it = m_values.cbegin(); it != m_values.cend(); ++it)
        if (def.value(it.key()) != it.value())
            out.insert(it.key(), it.value());
    QSaveFile f(path());
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(QJsonObject::fromVariantMap(out)).toJson(QJsonDocument::Indented));
    f.commit();
}

void ClaudeConfig::set(const QString &key, const QVariant &value)
{
    if (!m_values.contains(key))
        return;
    // O QML manda listas como QJSValue/QVariantList: normaliza pelo JSON pra comparar e gravar.
    const QVariant v = QJsonValue::fromVariant(value).toVariant();
    if (m_values.value(key) == v)
        return;
    m_values.insert(key, v);
    save();
    emit changed();
}
