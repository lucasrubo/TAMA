#pragma once

#include <QFileSystemWatcher>
#include <QObject>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

// Lê config/tokens.json (visual e animação) e config/shell.json (comportamento)
// ao lado do exe, aplica por cima o que o usuário mudou (%APPDATA%/Tamashi) e
// recarrega quando qualquer um dos arquivos muda.
class Config : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantMap tokens READ tokens NOTIFY changed)
    Q_PROPERTY(QVariantMap shell READ shell NOTIFY changed)
    // file:///<pasta do exe>/assets/ (animações da Tama)
    Q_PROPERTY(QString assetsUrl READ assetsUrl CONSTANT)

public:
    // Sem construtor padrão: o QML usa create() e não cria uma segunda instância.
    explicit Config(QObject *parent);
    ~Config() override;

    static Config *instance() { return s_instance; }
    static Config *create(QQmlEngine *, QJSEngine *);

    QVariantMap tokens() const { return m_tokens; }
    QVariantMap shell() const { return m_shell; }
    // Só o que o usuário gravou (sem o padrão por baixo).
    QVariantMap userShell() const { return m_userShell; }
    QVariantMap userTokens() const { return m_userTokens; }
    // Pasta das configs do usuário (shell.json, tokens.json, presets.json).
    QString userDir() const { return m_userDir; }
    // O shell.json do usuário existe em disco?
    bool userShellExists() const;
    QString assetsUrl() const;

    // Atalho para "frame.thickness" etc.
    QVariant token(const QString &path) const;

    // Grava uma mudança do usuário: file = "shell" | "tokens", path = "island.mode".
    Q_INVOKABLE void setValue(const QString &file, const QString &path, const QVariant &value);
    // Troca as duas configs do usuário de uma vez e recarrega uma vez só (aplicar um preset).
    void replaceUser(const QVariantMap &shell, const QVariantMap &tokens);
    // Volta tudo ao padrão.
    Q_INVOKABLE void resetUser();
    // Volta só estas chaves ao padrão (tira do arquivo do usuário; "frame.sides"
    // leva junto tudo o que está dentro). O "Restaurar padrão" de uma seção.
    Q_INVOKABLE void resetPaths(const QStringList &shellPaths, const QStringList &tokenPaths);

signals:
    void changed();

private:
    void reload();
    bool readJson(const QString &path, QVariantMap &out) const;
    void writeUser(bool tokens);

    static Config *s_instance;
    QString m_dir;
    QString m_userDir;
    QVariantMap m_tokens;
    QVariantMap m_shell;
    QVariantMap m_userTokens;
    QVariantMap m_userShell;
    QFileSystemWatcher m_watcher;
    QTimer m_debounce;
};
