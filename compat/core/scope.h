#pragma once

#include <QList>
#include <QObject>
#include <QQmlListProperty>
#include <QtQml/qqmlregistration.h>

// Lista de objetos filhos (propriedade padrão `data`), sem nada visual.
// Base de Scope e ShellRoot.
class ObjectContainer : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(QQmlListProperty<QObject> data READ data)
    Q_CLASSINFO("DefaultProperty", "data")

public:
    explicit ObjectContainer(QObject *parent = nullptr) : QObject(parent) {}

    QQmlListProperty<QObject> data();

private:
    static void append(QQmlListProperty<QObject> *list, QObject *object);
    static qsizetype count(QQmlListProperty<QObject> *list);
    static QObject *at(QQmlListProperty<QObject> *list, qsizetype index);
    static void clear(QQmlListProperty<QObject> *list);

    QList<QObject *> m_data;
};

// Scope do Quickshell: agrupa objetos (janelas, serviços) num escopo próprio.
class Scope : public ObjectContainer
{
    Q_OBJECT
    QML_ELEMENT

public:
    explicit Scope(QObject *parent = nullptr) : ObjectContainer(parent) {}
};

// Singleton do Quickshell: raiz de arquivos `pragma Singleton`. Igual ao Scope.
class Singleton : public ObjectContainer
{
    Q_OBJECT
    QML_ELEMENT

public:
    explicit Singleton(QObject *parent = nullptr) : ObjectContainer(parent) {}
};
