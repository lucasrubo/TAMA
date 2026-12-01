#pragma once

// `GlobalShortcut` do Quickshell.Hyprland (https://quickshell.org/docs/types/Quickshell.Hyprland/GlobalShortcut)
// no Windows: mesmas propriedades do stub QML que existia (appid, name, description,
// triggerDescription; sinais pressed/released). Cada instância se registra no
// ShortcutRegistry como "<appid>:<name>"; quem dispara é o hook de teclado
// (keyboardhook.h) ou, nos testes, ShortcutRegistry::feed().

#include "chord.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlParserStatus>
#include <QString>
#include <QtQml/qqmlregistration.h>

class GlobalShortcut : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QString appid READ appid WRITE setAppid NOTIFY appidChanged)
    Q_PROPERTY(QString name READ name WRITE setName NOTIFY nameChanged)
    Q_PROPERTY(QString description READ description WRITE setDescription NOTIFY descriptionChanged)
    Q_PROPERTY(QString triggerDescription READ triggerDescription WRITE setTriggerDescription
                   NOTIFY triggerDescriptionChanged)

public:
    explicit GlobalShortcut(QObject *parent = nullptr);
    ~GlobalShortcut() override;

    QString appid() const { return m_appid; }
    void setAppid(const QString &v);
    QString name() const { return m_name; }
    void setName(const QString &v);
    QString description() const { return m_description; }
    void setDescription(const QString &v);
    QString triggerDescription() const { return m_triggerDescription; }
    void setTriggerDescription(const QString &v);

    // "<appid>:<name>" (chave do mapa de teclas).
    QString id() const { return m_appid + u':' + m_name; }

    void classBegin() override {}
    void componentComplete() override;

signals:
    void appidChanged();
    void nameChanged();
    void descriptionChanged();
    void triggerDescriptionChanged();
    void pressed();
    void released();

private:
    void reregister();

    QString m_appid = QStringLiteral("quickshell");
    QString m_name;
    QString m_description;
    QString m_triggerDescription;
    bool m_complete = false;
};

namespace v2::keys {

// Liga "<appid>:<name>" aos GlobalShortcut vivos e guarda o mapa de teclas. Um por
// processo (instance()); só a thread principal usa.
class ShortcutRegistry : public QObject
{
    Q_OBJECT
public:
    static ShortcutRegistry *instance();

    void add(GlobalShortcut *s);
    void remove(GlobalShortcut *s);
    QList<GlobalShortcut *> shortcuts(const QString &id) const;

    // Emite pressed()/released() em todo GlobalShortcut com esse id.
    void dispatch(const QString &id, bool pressed);

    // Mapa de teclas: chave "caelestia:<nome>".
    void setBindings(const QMultiMap<QString, Chord> &bindings);
    QMultiMap<QString, Chord> bindings() const { return m_bindings; }
    ChordMatcher &matcher() { return m_matcher; }

    // Alimenta o matcher do registro e despacha o que disparou (testes; o hook real usa
    // o HookCore dele, na thread do hook).
    Output feed(const KeyEvent &e);

    // caelestia-keys.json -> mapa ("caelestia:" + name -> chord). Entradas que não passam
    // por parseChord ou são windowsReserved vão para *errors e ficam de fora. Entradas com
    // "deferred": "<fase>" (backend do Caelestia ainda stub; a tecla fica com o Windows)
    // também ficam de fora e vão para *deferred ("nome = chord (fase)").
    static QMultiMap<QString, Chord> parseKeysJson(const QByteArray &json, QStringList *errors = nullptr,
                                                   QStringList *deferred = nullptr);
    // O mapa embutido (:/tamashi/shortcuts/caelestia-keys.json). false se não leu nada.
    bool loadDefaultKeys();
    static QString defaultKeysPath();

private:
    ShortcutRegistry() = default;

    QMultiHash<QString, QPointer<GlobalShortcut>> m_byId;
    QMultiMap<QString, Chord> m_bindings;
    ChordMatcher m_matcher;
};

} // namespace v2::keys
