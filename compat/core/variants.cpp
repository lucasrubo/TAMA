#include "variants.h"

#include <QDebug>
#include <QJSValue>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlListReference>

namespace {

// Objetos viram QObject* para que o mesmo objeto compare igual em qualquer tipo.
QVariant normalized(const QVariant &v)
{
    if (v.metaType().flags() & QMetaType::PointerToQObject)
        return QVariant::fromValue(v.value<QObject *>());
    return v;
}

} // namespace

Variants::Variants(QObject *parent)
    : QObject(parent)
{
}

Variants::~Variants()
{
    for (const Instance &instance : std::as_const(m_instances))
        delete instance.object.data();
}

void Variants::setDelegate(QQmlComponent *delegate)
{
    if (m_delegate == delegate)
        return;
    m_delegate = delegate;
    emit delegateChanged();
    update(true);
}

void Variants::setModel(const QVariant &model)
{
    QVariant value = model;
    if (value.metaType() == QMetaType::fromType<QJSValue>())
        value = value.value<QJSValue>().toVariant();
    m_model = value;
    emit modelChanged();
    update(false);
}

QList<QObject *> Variants::instances() const
{
    QList<QObject *> list;
    list.reserve(m_instances.size());
    for (const Instance &instance : m_instances)
        if (instance.object)
            list << instance.object.data();
    return list;
}

void Variants::componentComplete()
{
    m_complete = true;
    update(false);
}

QVariantList Variants::values(const QVariant &model)
{
    if (!model.isValid() || model.isNull())
        return {};
    if (model.metaType() == QMetaType::fromType<QQmlListReference>()) {
        const QQmlListReference ref = model.value<QQmlListReference>();
        QVariantList out;
        for (qsizetype i = 0; i < ref.count(); ++i)
            out << QVariant::fromValue(ref.at(i));
        return out;
    }
    if (model.metaType() == QMetaType::fromType<QVariantList>())
        return model.toList();
    if (model.canConvert<QVariantList>())
        return model.value<QVariantList>();
    qWarning().noquote() << "[Variants] modelo não suportado:" << model.metaType().name();
    return {};
}

QObject *Variants::createInstance(const QVariant &value)
{
    if (!m_delegate)
        return nullptr;
    QQmlContext *context = m_delegate->creationContext();
    if (!context)
        context = qmlContext(this);
    QObject *object = m_delegate->beginCreate(context);
    if (!object) {
        qWarning().noquote() << "[Variants] falha ao criar delegate:" << m_delegate->errorString();
        return nullptr;
    }
    if (object->metaObject()->indexOfProperty("modelData") >= 0)
        m_delegate->setInitialProperties(object, {{QStringLiteral("modelData"), value}});
    object->setParent(this);
    QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
    m_delegate->completeCreate();
    return object;
}

void Variants::update(bool recreateAll)
{
    if (!m_complete)
        return;
    if (m_updating) {
        // Criar um delegate rodou JS que mexeu no modelo: refaz quando terminar.
        m_dirty = true;
        m_dirtyRecreate |= recreateAll;
        return;
    }
    m_updating = true;
    const QList<QObject *> before = instances();
    do {
        m_dirty = false;
        recreateAll |= std::exchange(m_dirtyRecreate, false);
        QList<Instance> old = m_instances;
        QList<Instance> next;
        if (m_delegate) {
            const QVariantList items = values(m_model);
            for (const QVariant &item : items) {
                const QVariant value = normalized(item);
                qsizetype reuse = -1;
                if (!recreateAll) {
                    for (qsizetype i = 0; i < old.size(); ++i) {
                        if (old[i].object && old[i].value == value) {
                            reuse = i;
                            break;
                        }
                    }
                }
                if (reuse >= 0)
                    next << old.takeAt(reuse);
                else
                    next << Instance{value, createInstance(value)};
            }
        }
        m_instances = next;
        for (const Instance &gone : std::as_const(old))
            if (gone.object)
                gone.object->deleteLater(); // bindings do próprio objeto podem estar na pilha
        recreateAll = false;
    } while (m_dirty);
    m_updating = false;
    if (instances() != before)
        emit instancesChanged();
}
