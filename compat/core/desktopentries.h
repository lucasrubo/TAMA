#pragma once

// `DesktopEntries`/`DesktopEntry` do Quickshell com os apps do Windows (shell:AppsFolder,
// via ILaunchSystem). A enumeração roda numa thread de trabalho; o resultado é aplicado
// na thread principal, mantendo o mesmo objeto para o mesmo id (os delegates do
// launcher não são recriados a cada recarga).

#include "models.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class QFileSystemWatcher;
class QJSEngine;
class QQmlEngine;
struct AppInfo;

// QObject (não IdentifiedObject): o `id` vem do sistema e é somente leitura, para o QML
// não trocar o que execute() abre nem a chave do byId.
class DesktopEntry : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("DesktopEntry vem de DesktopEntries")
    Q_PROPERTY(QString id READ appId CONSTANT)
    Q_PROPERTY(QString name READ name NOTIFY entryChanged)
    Q_PROPERTY(QString genericName READ genericName NOTIFY entryChanged)
    Q_PROPERTY(QString startupClass READ startupClass NOTIFY entryChanged)
    Q_PROPERTY(bool noDisplay READ noDisplay CONSTANT)
    Q_PROPERTY(QString comment READ comment NOTIFY entryChanged)
    Q_PROPERTY(QString icon READ icon NOTIFY entryChanged)
    Q_PROPERTY(QString execString READ execString NOTIFY entryChanged)
    Q_PROPERTY(QString workingDirectory READ workingDirectory CONSTANT)
    Q_PROPERTY(bool runInTerminal READ runInTerminal CONSTANT)
    Q_PROPERTY(QStringList categories READ categories NOTIFY entryChanged)
    Q_PROPERTY(QStringList keywords READ keywords NOTIFY entryChanged)
    Q_PROPERTY(QList<QObject *> actions READ actions CONSTANT)
    Q_PROPERTY(QStringList command READ command NOTIFY entryChanged)

public:
    DesktopEntry(const QString &id, QObject *parent) : QObject(parent), m_id(id) {}

    QString name() const { return m_name; }
    QString genericName() const { return {}; }
    QString startupClass() const { return m_startupClass; }
    bool noDisplay() const { return false; }
    QString comment() const { return m_comment; }
    QString icon() const { return m_icon; }
    QString execString() const { return m_execString; }
    QString workingDirectory() const { return {}; }
    bool runInTerminal() const { return false; }
    QStringList categories() const { return {}; } // o Windows não tem categorias
    QStringList keywords() const { return m_keywords; }
    QList<QObject *> actions() const { return {}; }
    // Só informativo (o upstream monta o terminal com ele quando runInTerminal).
    QStringList command() const;

    QString appId() const { return m_id; }
    // O que execute() abre: o target do AppInfo (plano B: o .lnk) ou shell:AppsFolder\<id>.
    QString launchTarget() const;
    void apply(const AppInfo &info); // o id não muda (é a chave); o resto avisa se mudou

    // Abre launchTarget() numa volta posterior do laço (nunca dentro do handler QML
    // que chamou).
    Q_INVOKABLE void execute() const;

signals:
    void entryChanged();

private:
    const QString m_id;
    QString m_target;
    QString m_name;
    QString m_startupClass;
    QString m_comment;
    QString m_icon;
    QString m_execString;
    QStringList m_keywords;
};

class DesktopEntries : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(ObjectModel *applications READ applications CONSTANT)

public:
    // Sem construtor padrão de propósito: com ele o QML criaria uma segunda instância
    // em vez de chamar create(). Já pede a primeira carga.
    explicit DesktopEntries(QObject *parent);
    ~DesktopEntries() override;
    static DesktopEntries *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    ObjectModel *applications() const { return m_model; }

    Q_INVOKABLE DesktopEntry *byId(const QString &id) const;
    // Sem diferenciar maiúsculas: startupClass, depois id, depois nome; senão null.
    Q_INVOKABLE DesktopEntry *heuristicLookup(const QString &name) const;

    // Recarrega numa thread de trabalho. Com uma carga em andamento só marca outra
    // para quando ela acabar (vários pedidos viram uma recarga).
    Q_INVOKABLE void refresh();

signals:
    void loaded(); // extensão de compat: uma carga foi aplicada

private:
    void startLoad();
    void applyApps(const QList<AppInfo> &apps);

    ObjectModel *m_model = nullptr;
    QHash<QString, DesktopEntry *> m_byId;
    bool m_inFlight = false;
    bool m_pending = false;
    QFileSystemWatcher *m_watcher = nullptr;
    QTimer m_debounce;  // mudanças no Iniciar (2 s)
    QTimer m_periodic;  // a cada 10 min
};
