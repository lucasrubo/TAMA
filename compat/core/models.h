#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QObject>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

// `ObjectModel` do Quickshell: lista de objetos que serve de `model:` (papel
// `modelData`) e expõe `values` para JS. Os serviços (Hyprland.workspaces,
// Bluetooth.devices, ...) o preenchem.
//
// Diferença do Quickshell: aqui é criável no QML e tem insertObject/removeObject/
// clear, para os stubs QML de compat/stubs/ montarem a lista sem C++.
class ObjectModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QList<QObject *> values READ values NOTIFY valuesChanged)

public:
    explicit ObjectModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}

    QList<QObject *> values() const { return m_values; }

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE qsizetype indexOf(QObject *object) const { return m_values.indexOf(object); }

    // Extensões de compat (não existem no Quickshell).
    Q_INVOKABLE void insertObject(QObject *object, int index = -1);
    Q_INVOKABLE void removeObject(QObject *object);
    Q_INVOKABLE void clear();
    // Troca a lista inteira de uma vez (um reset do modelo e um valuesChanged), para a
    // primeira carga de um catálogo grande não avisar item a item.
    void setObjects(const QList<QObject *> &objects);

signals:
    void valuesChanged();
    void objectInsertedPre(QObject *object, qsizetype index);
    void objectInsertedPost(QObject *object, qsizetype index);
    void objectRemovedPre(QObject *object, qsizetype index);
    void objectRemovedPost(QObject *object, qsizetype index);

private:
    QList<QObject *> m_values;
};

// `ScriptModel` do Quickshell: transforma uma lista JS em modelo, aplicando só a
// diferença (remoções, movimentos e inserções) quando `values` muda, para que os
// delegates de itens que continuam não sejam recriados. Com `objectProp`, objetos
// JS são comparados por essa propriedade em vez da identidade/valor.
class ScriptModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariantList values READ values WRITE setValues NOTIFY valuesChanged)
    Q_PROPERTY(QString objectProp READ objectProp WRITE setObjectProp NOTIFY objectPropChanged)

public:
    explicit ScriptModel(QObject *parent = nullptr) : QAbstractListModel(parent) {}

    QVariantList values() const { return m_values; }
    void setValues(const QVariantList &values);
    QString objectProp() const { return m_objectProp; }
    void setObjectProp(const QString &prop);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

signals:
    void valuesChanged();
    void objectPropChanged();

private:
    bool same(const QVariant &a, const QVariant &b) const;

    QVariantList m_values;
    QString m_objectProp;
};

// Base dos stubs QML cujo tipo do Quickshell tem uma propriedade `id`
// (HyprlandMonitor.id, Notification.id, ...): num documento QML
// `property int id` é proibido, então ela vem daqui. Extensão de compat, não existe
// no Quickshell; os backends reais (C++) não precisam dela.
class IdentifiedObject : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QVariant id READ id WRITE setId NOTIFY idChanged)

public:
    explicit IdentifiedObject(QObject *parent = nullptr) : QObject(parent) {}

    QVariant id() const { return m_id; }
    void setId(const QVariant &id)
    {
        if (m_id == id)
            return;
        m_id = id;
        emit idChanged();
    }

signals:
    void idChanged();

private:
    QVariant m_id;
};
