#pragma once

#include "hookevent.h"
#include "sessiontracker.h"

#include <QHash>
#include <QLocalServer>
#include <QObject>
#include <QPointer>
#include <QThreadPool>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

class QLocalSocket;
class QQmlEngine;
class QJSEngine;

// Sessões do Claude Code pro TAMA (módulo Tamashi.Claude): ouve o tamashi2-hook.exe no pipe
// "tamashi2-claude", mantém o rastreador e segura (ou solta na hora) os hooks que esperam
// resposta. Uma instância só: o QML pega por create() (criada no primeiro uso).
class ClaudeSessions : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    // {id, project, title, activity, status, turnStartedAt, doneAt, contextRatio,
    //  background: [{id, label, startedAt, agent, contextRatio}], hidden, isDesktop}, mais recente primeiro
    Q_PROPERTY(QVariantList sessions READ sessions NOTIFY sessionsChanged)
    // sessão working/waiting mais recente (não escondida) + more, ou {}
    Q_PROPERTY(QVariantMap live READ live NOTIFY liveChanged)
    // o aviso da barra agora, ou {}: {id, sessionId, kind, project, context{prompt, reason}, tool,
    //  title, command, file, questions, summary, holdSec, shownAt, queued}
    Q_PROPERTY(QVariantMap pending READ pending NOTIFY pendingChanged)
    Q_PROPERTY(InstallState installState READ installState NOTIFY installStateChanged)
    // por que o último Instalar/Remover falhou (vazio = deu certo)
    Q_PROPERTY(QString installError READ installError NOTIFY installErrorChanged)

public:
    enum InstallState { Missing, Installed, Outdated };
    Q_ENUM(InstallState)

    // Sem construtor padrão: o QML usa create() e não cria uma segunda instância.
    explicit ClaudeSessions(QObject *parent);
    ~ClaudeSessions() override;

    static ClaudeSessions *create(QQmlEngine *, QJSEngine *);

    QVariantList sessions() const { return m_sessionsList; }
    QVariantMap live() const { return m_live; }
    QVariantMap pending() const { return m_pending; }
    InstallState installState() const { return m_installState; }
    QString installError() const { return m_installError; }

    Q_INVOKABLE void shown(quint64 id);
    Q_INVOKABLE void answerPermission(quint64 id, const QString &choice); // allow|always|deny
    Q_INVOKABLE void answerQuestion(quint64 id, const QStringList &answers);
    Q_INVOKABLE void sendMessage(quint64 id, const QString &text);
    Q_INVOKABLE void release(quint64 id);
    // Solta os avisos da sessão e devolve o endereço da janela dela ("0x<hex>", vazio sem janela)
    // pro QML focar com Hypr.dispatch("focuswindow address:...").
    Q_INVOKABLE QString openChat(const QString &sessionId);
    Q_INVOKABLE void install();
    Q_INVOKABLE void uninstall();
    Q_INVOKABLE void refreshInstallState(); // relê o settings.json (Config > Claude aberta)

signals:
    void sessionsChanged();
    void liveChanged();
    void pendingChanged();
    void installStateChanged();
    void installErrorChanged();
    // todo aviso que espera (permission|question|done), mesmo solto na hora, menos modo "off" e
    // projeto escondido; loud = false com a janela da sessão em foco ou Silêncio + tela cheia
    // (aí sem som nem pulso)
    void attention(const QString &sessionId, const QString &kind, bool loud);
    // a sessão acabou de virar "done" (projeto escondido não conta); sai depois do sessionsChanged
    void finished(const QString &sessionId);

private:
    struct Waiter {
        QPointer<QLocalSocket> socket;
        QString sessionId;
        claude::HookEvent event;
        QList<void *> watch; // handles dos ancestrais próximos: um morreu = sessão caiu
        QList<qint64> chain;  // cadeia de processos da sessão e os exes dela: janela em foco = solta
        QStringList paths;
    };
    struct Context {
        double ratio = 0;
        QString title; // sessão: custom-title; agente: descrição do .meta.json
        qint64 readAt = 0, size = -1, modified = 0;
        bool busy = false, agent = false;
    };

    void onConnection();
    void handleLine(QLocalSocket *socket, const QByteArray &line);
    void reply(quint64 id, const QJsonObject &output); // vazio = sem decisão
    void dropWaiter(quint64 id);
    void releaseSession(const QString &sessionId);
    void tick();
    void refreshContext();
    void publish();
    void setInstallError(const QString &error);
    void ensureTimer();
    bool desktopFor(const claude::HookEvent &e);
    QString hookExe() const;
    QString settingsPath() const;

    QLocalServer m_server;
    claude::SessionTracker m_tracker;
    QHash<quint64, Waiter> m_waiters;
    QHash<QString, bool> m_desktop; // sessão → Desktop
    QHash<QString, void *> m_life;  // sessão → processo do Claude (SYNCHRONIZE): saiu, a sessão sai
    void watchLife(const claude::HookEvent &e);
    QHash<QString, Context> m_context; // sessão, ou "sessão/agente"
    QHash<QString, claude::Status> m_lastStatus; // pra achar a virada pra Done
    QTimer m_timer;
    QThreadPool m_pool;

    QVariantList m_sessionsList;
    QVariantMap m_live, m_pending;
    InstallState m_installState = Missing;
    QString m_installError;

    static ClaudeSessions *s_instance;
};
