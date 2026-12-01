#pragma once

#include <QObject>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlParserStatus>
#include <QUrl>
#include <QtQml/qqmlregistration.h>

#include <memory>

class LazyLoaderIncubator;

// LazyLoader do Quickshell: cria `component` só quando pedido.
// active=true carrega na hora (bloqueia); loading/activeAsync=true carrega em
// segundo plano e vira active ao terminar; active=false destrói o item.
class LazyLoader : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(bool activeAsync READ active WRITE setActiveAsync NOTIFY activeChanged)
    Q_PROPERTY(bool loading READ loading WRITE setLoading NOTIFY loadingChanged)
    Q_PROPERTY(QQmlComponent *component READ component WRITE setComponent NOTIFY componentChanged)
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(QObject *item READ item NOTIFY itemChanged)
    Q_CLASSINFO("DefaultProperty", "component")

public:
    explicit LazyLoader(QObject *parent = nullptr);
    ~LazyLoader() override;

    bool active() const { return m_item != nullptr; }
    void setActive(bool active);
    void setActiveAsync(bool active);
    bool loading() const { return m_loading; }
    void setLoading(bool loading);
    QQmlComponent *component() const { return m_component; }
    void setComponent(QQmlComponent *component);
    QUrl source() const { return m_source; }
    void setSource(const QUrl &source);
    QObject *item() const { return m_item; }

    void classBegin() override { m_complete = false; }
    void componentComplete() override;

signals:
    void activeChanged();
    void loadingChanged();
    void componentChanged();
    void sourceChanged();
    void itemChanged();

private:
    friend class LazyLoaderIncubator;

    enum class Want { None, Sync, Async };
    QQmlContext *context() const;
    void startAsync();
    void finishAsync(QObject *object);
    void cancelAsync();
    void destroyItem();
    void apply();

    QPointer<QQmlComponent> m_component;
    QQmlComponent *m_ownedComponent = nullptr; // criado a partir de `source`
    QUrl m_source;
    QPointer<QObject> m_item;
    std::unique_ptr<LazyLoaderIncubator> m_incubator;
    Want m_want = Want::None;
    bool m_loading = false;
    bool m_complete = true; // fora do QML já nasce pronto; classBegin() desliga
};
