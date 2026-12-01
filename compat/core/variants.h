#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlParserStatus>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

// Variants do Quickshell: uma instância do delegate por item do modelo. Quando o
// modelo muda, itens que continuam (mesmo valor) mantêm a instância; os novos
// são criados e os que saíram são destruídos. O delegate recebe `modelData`.
class Variants : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QQmlComponent *delegate READ delegate WRITE setDelegate NOTIFY delegateChanged)
    Q_PROPERTY(QVariant model READ model WRITE setModel NOTIFY modelChanged)
    Q_PROPERTY(QList<QObject *> instances READ instances NOTIFY instancesChanged)
    Q_CLASSINFO("DefaultProperty", "delegate")

public:
    explicit Variants(QObject *parent = nullptr);
    ~Variants() override;

    QQmlComponent *delegate() const { return m_delegate; }
    void setDelegate(QQmlComponent *delegate);
    QVariant model() const { return m_model; }
    void setModel(const QVariant &model);
    QList<QObject *> instances() const;

    void classBegin() override { m_complete = false; }
    void componentComplete() override;

signals:
    void delegateChanged();
    void modelChanged();
    void instancesChanged();

private:
    struct Instance
    {
        QVariant value;
        QPointer<QObject> object;
    };

    static QVariantList values(const QVariant &model);
    QObject *createInstance(const QVariant &value);
    void update(bool recreateAll);

    QPointer<QQmlComponent> m_delegate;
    QVariant m_model;
    QList<Instance> m_instances;
    bool m_updating = false;
    bool m_dirty = false;
    bool m_dirtyRecreate = false;
    bool m_complete = true; // fora do QML já nasce pronto; classBegin() desliga
};
