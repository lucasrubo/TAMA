#include "scope.h"

QQmlListProperty<QObject> ObjectContainer::data()
{
    return QQmlListProperty<QObject>(this, nullptr, &ObjectContainer::append, &ObjectContainer::count,
                                     &ObjectContainer::at, &ObjectContainer::clear);
}

void ObjectContainer::append(QQmlListProperty<QObject> *list, QObject *object)
{
    if (!object)
        return;
    auto *self = static_cast<ObjectContainer *>(list->object);
    if (!object->parent())
        object->setParent(self);
    self->m_data.append(object);
}

qsizetype ObjectContainer::count(QQmlListProperty<QObject> *list)
{
    return static_cast<ObjectContainer *>(list->object)->m_data.size();
}

QObject *ObjectContainer::at(QQmlListProperty<QObject> *list, qsizetype index)
{
    return static_cast<ObjectContainer *>(list->object)->m_data.value(index);
}

void ObjectContainer::clear(QQmlListProperty<QObject> *list)
{
    static_cast<ObjectContainer *>(list->object)->m_data.clear();
}
