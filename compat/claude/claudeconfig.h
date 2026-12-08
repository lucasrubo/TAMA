#pragma once

// ClaudeConfig (módulo Tamashi.Claude): as opções da integração com o Claude Code, em
// <stateDir>/claude.json. No v1 moravam em shell.json (claude.*); no TAMA a config do Caelestia
// é dele, então a integração guarda as suas à parte, como o Updater faz com o update.json.
//
//   ClaudeConfig.values        todas as opções, já com os padrões (chaves em kDefaults)
//   ClaudeConfig.set(k, v)     grava uma opção (chave desconhecida é ignorada)
//
// Os singletons C++ (ClaudeSessions, ClaudeUsage) leem por ClaudeConfig::instance().

#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

class ClaudeConfig : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantMap values READ values NOTIFY changed)

public:
    explicit ClaudeConfig(QObject *parent = nullptr);
    static ClaudeConfig *instance();
    static ClaudeConfig *create(QQmlEngine *, QJSEngine *);
    static QVariantMap defaults();

    QVariantMap values() const { return m_values; }
    QVariant value(const QString &key) const { return m_values.value(key); }
    Q_INVOKABLE void set(const QString &key, const QVariant &value);

signals:
    void changed();

private:
    void load();
    void save() const;
    QString path() const;

    QVariantMap m_values;
};
