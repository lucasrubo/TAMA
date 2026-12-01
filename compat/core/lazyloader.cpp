#include "lazyloader.h"

#include <QDebug>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlIncubator>
#include <QTimer>

class LazyLoaderIncubator : public QQmlIncubator
{
public:
    explicit LazyLoaderIncubator(LazyLoader *loader)
        : QQmlIncubator(Asynchronous)
        , m_loader(loader)
    {
    }

protected:
    void setInitialState(QObject *object) override
    {
        object->setParent(m_loader);
        QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
    }

    void statusChanged(Status status) override
    {
        if (status == Ready) {
            m_loader->finishAsync(object());
        } else if (status == Error) {
            qWarning().noquote() << "[LazyLoader] falha ao criar:" << errors();
            m_loader->finishAsync(nullptr);
        }
    }

private:
    LazyLoader *m_loader;
};

LazyLoader::LazyLoader(QObject *parent)
    : QObject(parent)
{
}

LazyLoader::~LazyLoader()
{
    if (m_incubator)
        m_incubator->clear();
    delete m_item.data();
}

void LazyLoader::setActive(bool active)
{
    if (active) {
        m_want = Want::Sync;
        apply();
        return;
    }
    m_want = Want::None;
    cancelAsync();
    destroyItem();
}

void LazyLoader::setActiveAsync(bool active)
{
    if (!active) {
        setActive(false);
        return;
    }
    if (m_item || m_want == Want::Sync)
        return;
    m_want = Want::Async;
    apply();
}

void LazyLoader::setLoading(bool loading)
{
    if (loading) {
        setActiveAsync(true);
        return;
    }
    if (m_want == Want::Async)
        m_want = Want::None;
    cancelAsync();
}

void LazyLoader::setComponent(QQmlComponent *component)
{
    if (m_component == component)
        return;
    cancelAsync();
    destroyItem();
    m_component = component;
    emit componentChanged();
    apply();
}

void LazyLoader::setSource(const QUrl &source)
{
    if (m_source == source)
        return;
    m_source = source;
    emit sourceChanged();
    QQmlEngine *engine = qmlEngine(this);
    if (!engine)
        return;
    QQmlComponent *old = m_ownedComponent;
    m_ownedComponent = source.isEmpty() ? nullptr : new QQmlComponent(engine, source, this);
    setComponent(m_ownedComponent);
    delete old;
}

void LazyLoader::componentComplete()
{
    m_complete = true;
    if (!m_source.isEmpty() && !m_component) {
        const QUrl source = std::exchange(m_source, QUrl());
        setSource(source);
    }
    apply();
}

QQmlContext *LazyLoader::context() const
{
    QQmlContext *ctx = m_component ? m_component->creationContext() : nullptr;
    return ctx ? ctx : qmlContext(this);
}

void LazyLoader::apply()
{
    if (!m_complete || !m_component || m_item)
        return;
    if (m_want == Want::Async) {
        if (!m_loading)
            startAsync();
        return;
    }
    if (m_want != Want::Sync)
        return;
    if (m_loading && m_incubator) {
        m_incubator->forceCompletion(); // chega em finishAsync()
        if (m_item)
            return;
    }
    QObject *object = m_component->beginCreate(context());
    if (!object) {
        qWarning().noquote() << "[LazyLoader] falha ao criar:" << m_component->errorString();
        return;
    }
    object->setParent(this);
    QQmlEngine::setObjectOwnership(object, QQmlEngine::CppOwnership);
    m_component->completeCreate();
    m_item = object;
    emit itemChanged();
    emit activeChanged();
}

void LazyLoader::startAsync()
{
    if (m_incubator)
        m_incubator->clear();
    m_incubator = std::make_unique<LazyLoaderIncubator>(this);
    m_loading = true;
    emit loadingChanged();
    m_component->create(*m_incubator, context());
    // Sem controlador de incubação (nenhuma janela ainda), a engine não avança
    // sozinha: termina no próximo ciclo do loop.
    QQmlEngine *engine = qmlEngine(this);
    if (m_loading && engine && !engine->incubationController()) {
        QTimer::singleShot(0, this, [this, incubator = m_incubator.get()] {
            if (m_loading && m_incubator.get() == incubator && incubator->isLoading())
                incubator->forceCompletion();
        });
    }
}

void LazyLoader::finishAsync(QObject *object)
{
    m_loading = false;
    if (object && m_want != Want::None && !m_item) {
        m_item = object;
        emit loadingChanged();
        emit itemChanged();
        emit activeChanged();
        return;
    }
    if (object)
        object->deleteLater();
    emit loadingChanged();
}

void LazyLoader::cancelAsync()
{
    if (!m_loading)
        return;
    m_loading = false;
    if (m_incubator)
        m_incubator->clear();
    emit loadingChanged();
}

void LazyLoader::destroyItem()
{
    if (!m_item)
        return;
    QObject *item = m_item.data();
    m_item = nullptr;
    item->deleteLater();
    emit itemChanged();
    emit activeChanged();
}
