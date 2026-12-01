#pragma once

#include <QObject>
#include <QQmlParserStatus>
#include <QString>
#include <QtQml/qqmlregistration.h>

// PersistentProperties do Quickshell: propriedades declaradas em QML que
// sobrevivem a um reload do shell. Nesta fase não há reload, então os valores
// só vivem em memória; `loaded()` sai ao terminar a criação.
class PersistentProperties : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QString reloadableId READ reloadableId WRITE setReloadableId NOTIFY reloadableIdChanged)

public:
    explicit PersistentProperties(QObject *parent = nullptr) : QObject(parent) {}

    QString reloadableId() const { return m_reloadableId; }
    void setReloadableId(const QString &id);

    void classBegin() override {}
    void componentComplete() override { emit loaded(); }

signals:
    void reloadableIdChanged();
    void loaded();
    void reloaded();

private:
    QString m_reloadableId;
};
