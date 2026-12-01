#pragma once

// Tipos QML do Quickshell.Services.Notifications (compat) sobre o INotificationSystem.
//
// NotifBackend: um por processo, na thread principal; guarda o último instantâneo (sem as
// dispensadas, que uma leitura atrasada ainda traria) e repassa remove/open ao sistema.
//
// NotificationServer: um Notification por id do Windows.
//  - Primeira leitura com acesso liberado: as que já estavam na Central viram Notification
//    com lastGeneration = true (o Notifs.qml do Tamashi não abre popup para elas).
//  - Id novo depois disso: Notification com lastGeneration = false (popup).
//  - Id que sumiu da Central (apagado no Windows): closed(Expired) e sai.
//  - dismiss()/expire() no QML: closed e remove da Central.
//  - Ação "default" ("Abrir"): abre como o clique no toast e dispensa (resident = false), na
//    próxima volta do laço (o cartão que chamou some junto).

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QQmlListProperty>
#include <QSet>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <memory>

#include "core/models.h"
#include "notifsystem.h"

class NotificationServer;

class NotifBackend : public QObject
{
    Q_OBJECT

public:
    static NotifBackend *instance();
    // Troca o sistema (esquece estado e dispensadas) e marca o processo como de teste.
    static void setSystemForTest(std::unique_ptr<INotificationSystem> sys);

    const NotifSnapshot &snapshot() const { return m_snap; }
    bool hasSnapshot() const { return m_has; }
    void remove(const WinNotification &n);
    void open(const WinNotification &n);

signals:
    void snapshotChanged();

private:
    explicit NotifBackend(std::unique_ptr<INotificationSystem> sys);
    void attach(std::unique_ptr<INotificationSystem> sys);
    void apply(NotifSnapshot s);

    std::shared_ptr<INotificationSystem> m_sys;
    NotifSnapshot m_snap;
    bool m_has = false;
    QSet<uint> m_dismissed;
};

class NotificationAction : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("NotificationAction vem do Notification.actions")
    Q_PROPERTY(QString identifier READ identifier CONSTANT)
    Q_PROPERTY(QString text READ text CONSTANT)

public:
    NotificationAction(const QString &identifier, const QString &text, QObject *parent);
    QString identifier() const { return m_identifier; }
    QString text() const { return m_text; }
    Q_INVOKABLE void invoke();

private:
    QString m_identifier, m_text;
};

class Notification : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("Notification vem do NotificationServer")
    Q_PROPERTY(uint id READ id CONSTANT)
    Q_PROPERTY(bool tracked READ tracked WRITE setTracked NOTIFY trackedChanged)
    Q_PROPERTY(bool lastGeneration READ lastGeneration CONSTANT)
    Q_PROPERTY(qreal expireTimeout READ expireTimeout NOTIFY expireTimeoutChanged)
    Q_PROPERTY(QString appName READ appName NOTIFY appNameChanged)
    Q_PROPERTY(QString appIcon READ appIcon NOTIFY appIconChanged)
    Q_PROPERTY(QString summary READ summary NOTIFY summaryChanged)
    Q_PROPERTY(QString body READ body NOTIFY bodyChanged)
    Q_PROPERTY(int urgency READ urgency NOTIFY urgencyChanged)
    Q_PROPERTY(QQmlListProperty<NotificationAction> actions READ actions NOTIFY actionsChanged)
    Q_PROPERTY(bool hasActionIcons READ falseValue NOTIFY hasActionIconsChanged)
    Q_PROPERTY(bool resident READ falseValue NOTIFY residentChanged)
    Q_PROPERTY(bool transient READ falseValue CONSTANT)
    Q_PROPERTY(QString desktopEntry READ desktopEntry CONSTANT)
    Q_PROPERTY(QString image READ image NOTIFY imageChanged)
    Q_PROPERTY(QVariantMap hints READ hints NOTIFY hintsChanged)
    Q_PROPERTY(bool hasInlineReply READ falseValue CONSTANT)
    Q_PROPERTY(QString inlineReplyPlaceholder READ emptyString CONSTANT)
    // Extensão do Tamashi: quando o toast chegou ao Windows (o Notifs.qml usa no NotifData).
    Q_PROPERTY(QDateTime time READ time CONSTANT)

public:
    Notification(NotificationServer *server, const WinNotification &n, bool lastGeneration);

    uint id() const { return m_n.id; }
    bool tracked() const { return m_tracked; }
    void setTracked(bool t);
    bool lastGeneration() const { return m_lastGeneration; }
    qreal expireTimeout() const { return -1; }
    QString appName() const { return m_n.app; }
    QString appIcon() const { return notifAppIcon(m_n.aumid); }
    QString summary() const { return m_n.title; }
    QString body() const { return m_n.body; }
    int urgency() const { return 1; } // NotificationUrgency.Normal
    QQmlListProperty<NotificationAction> actions();
    bool falseValue() const { return false; }
    QString emptyString() const { return {}; }
    QString desktopEntry() const { return m_n.aumid; }
    QString image() const { return {}; }
    QVariantMap hints() const { return {}; }
    QDateTime time() const { return QDateTime::fromMSecsSinceEpoch(m_n.timeMs); }

    const WinNotification &data() const { return m_n; }

    Q_INVOKABLE void expire();
    Q_INVOKABLE void dismiss();
    Q_INVOKABLE void sendInlineReply(const QString &) {}

    // Pelo servidor/ação. reason = NotificationCloseReason (1 Expired, 2 Dismissed).
    void close(int reason, bool removeFromWindows);
    void openAndDismiss();

signals:
    void trackedChanged();
    void expireTimeoutChanged();
    void appNameChanged();
    void appIconChanged();
    void summaryChanged();
    void bodyChanged();
    void urgencyChanged();
    void actionsChanged();
    void hasActionIconsChanged();
    void residentChanged();
    void imageChanged();
    void hintsChanged();
    void closed(int reason);

private:
    QPointer<NotificationServer> m_server;
    WinNotification m_n;
    bool m_lastGeneration;
    bool m_tracked = false;
    bool m_open = true;
    QList<NotificationAction *> m_actions;
};

class NotificationServer : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool keepOnReload MEMBER m_keepOnReload NOTIFY settingsChanged)
    Q_PROPERTY(bool persistenceSupported MEMBER m_persistence NOTIFY settingsChanged)
    Q_PROPERTY(bool bodySupported MEMBER m_body NOTIFY settingsChanged)
    Q_PROPERTY(bool bodyMarkupSupported MEMBER m_bodyMarkup NOTIFY settingsChanged)
    Q_PROPERTY(bool bodyHyperlinksSupported MEMBER m_bodyLinks NOTIFY settingsChanged)
    Q_PROPERTY(bool bodyImagesSupported MEMBER m_bodyImages NOTIFY settingsChanged)
    Q_PROPERTY(bool actionsSupported MEMBER m_actions NOTIFY settingsChanged)
    Q_PROPERTY(bool actionIconsSupported MEMBER m_actionIcons NOTIFY settingsChanged)
    Q_PROPERTY(bool imageSupported MEMBER m_image NOTIFY settingsChanged)
    Q_PROPERTY(bool inlineReplySupported MEMBER m_inlineReply NOTIFY settingsChanged)
    Q_PROPERTY(QStringList extraHints MEMBER m_extraHints NOTIFY settingsChanged)
    Q_PROPERTY(ObjectModel *trackedNotifications READ trackedNotifications CONSTANT)
    // Extensão do Tamashi: "allowed", "denied" (Privacidade > Notificações) ou "unknown".
    Q_PROPERTY(QString access READ access NOTIFY accessChanged)

public:
    explicit NotificationServer(QObject *parent = nullptr);
    ~NotificationServer() override;

    ObjectModel *trackedNotifications() const { return m_tracked; }
    QString access() const { return m_access; }

    // Pelo Notification.
    void untrack(Notification *n);
    void setTracked(Notification *n, bool tracked);

signals:
    void settingsChanged();
    void accessChanged();
    void notification(Notification *notification);

private:
    void sync();

    bool m_keepOnReload = true, m_persistence = false, m_body = true, m_bodyMarkup = false, m_bodyLinks = false,
         m_bodyImages = false, m_actions = false, m_actionIcons = false, m_image = false, m_inlineReply = false;
    QStringList m_extraHints;
    ObjectModel *m_tracked;
    QString m_access = QStringLiteral("unknown");
    bool m_primed = false;
    QHash<uint, Notification *> m_live;
};
