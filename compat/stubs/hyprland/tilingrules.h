#pragma once

// Regras do tiling: quais janelas ficam soltas (flutuantes) e o arquivo tiling-rules.json
// que o usuário edita. shouldTile é pura; TilingRules lê o arquivo e avisa quando muda.

#include <QByteArray>
#include <QFileSystemWatcher>
#include <QList>
#include <QObject>
#include <QTimer>
#include <QString>

#include "windowsystem.h"

// Campo vazio = não confere (todos os campos preenchidos precisam bater; regra vazia nunca confere).
struct TilingRule
{
    QString exe;   // nome do arquivo de exePath, sem diferenciar maiúsculas
    QString cls;   // windowClass exato
    QString title; // trecho do título, sem diferenciar maiúsculas
};

struct TilingRulesData
{
    bool enabled = true;
    QList<TilingRule> floats;
    double inactiveOpacity = 0.9; // janelas encaixadas sem foco; 1.0 desliga
    QList<TilingRule> opaque;     // encaixadas que ficam em 1.0 mesmo sem foco
};

TilingRulesData defaultTilingRules();
// JSON inválido → padrões e ok=false.
TilingRulesData parseTilingRules(const QByteArray &json, bool *ok);
bool ruleMatches(const TilingRule &r, const WindowInfo &w);
// Sem área nem minimizada: quem chama já filtrou. Pura.
bool shouldTile(const WindowInfo &w, const TilingRulesData &rules, bool userFloating);

class TilingRules : public QObject
{
    Q_OBJECT
public:
    // Cria o arquivo com os padrões se faltar.
    explicit TilingRules(const QString &path, QObject *parent = nullptr);
    const TilingRulesData &data() const { return m_data; }
    const QString &path() const { return m_path; }

signals:
    void changed();

private:
    bool load(bool initial);
    QString signature() const; // data+tamanho do arquivo
    static constexpr int kMaxReloadTries = 5, kPollMs = 1000;

    QString m_path;
    TilingRulesData m_data;
    QFileSystemWatcher m_watcher;
    QTimer m_retry, m_poll;
    QString m_sig;
    int m_tries = 0;
};

// %LOCALAPPDATA%\Tamashi2\tiling-rules.json
QString tilingRulesPath();
