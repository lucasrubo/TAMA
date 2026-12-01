#pragma once

#include <QObject>
#include <QPointer>
#include <QQmlParserStatus>
#include <QQuickItem>
#include <QtQml/qqmlregistration.h>

// `WrapperManager` (Quickshell.Widgets): liga um item "embrulho" (`wrapper`, por
// padrão o pai do manager) a um único item filho (`child`, por padrão o primeiro
// filho visual do wrapper).
class WrapperManager : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QQuickItem *child READ child WRITE setChild NOTIFY childChanged)
    Q_PROPERTY(QQuickItem *wrapper READ wrapper WRITE setWrapper NOTIFY wrapperChanged)

public:
    explicit WrapperManager(QObject *parent = nullptr) : QObject(parent) {}

    QQuickItem *child() const { return m_child; }
    void setChild(QQuickItem *child);
    QQuickItem *wrapper() const { return m_wrapper; }
    void setWrapper(QQuickItem *wrapper);

    void classBegin() override {}
    void componentComplete() override;

signals:
    void childChanged();
    void wrapperChanged();

protected:
    virtual void onChildChanged(QQuickItem *, QQuickItem *) {}
    virtual void onWrapperChanged(QQuickItem *, QQuickItem *) {}
    bool isComplete() const { return m_complete; }

private:
    void pickDefaultChild();
    void assignChild(QQuickItem *child);

    QPointer<QQuickItem> m_child;
    QPointer<QQuickItem> m_wrapper;
    QMetaObject::Connection m_childrenConnection;
    bool m_childSet = false;
    bool m_complete = false;
};

// `MarginWrapperManager` (Quickshell.Widgets): o filho fica dentro do wrapper com
// margens; o tamanho implícito é o do filho mais as margens. Com resizeChild
// (padrão) o filho ocupa todo o espaço interno; sem, fica centralizado no tamanho
// implícito. Cada margem lateral vale `margin` até ser definida; `extraMargin`
// soma em todas.
class MarginWrapperManager : public WrapperManager
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(qreal margin READ margin WRITE setMargin NOTIFY marginChanged)
    Q_PROPERTY(qreal extraMargin READ extraMargin WRITE setExtraMargin NOTIFY extraMarginChanged)
    Q_PROPERTY(qreal topMargin READ topMargin WRITE setTopMargin RESET resetTopMargin NOTIFY topMarginChanged)
    Q_PROPERTY(qreal bottomMargin READ bottomMargin WRITE setBottomMargin RESET resetBottomMargin NOTIFY bottomMarginChanged)
    Q_PROPERTY(qreal leftMargin READ leftMargin WRITE setLeftMargin RESET resetLeftMargin NOTIFY leftMarginChanged)
    Q_PROPERTY(qreal rightMargin READ rightMargin WRITE setRightMargin RESET resetRightMargin NOTIFY rightMarginChanged)
    Q_PROPERTY(bool resizeChild READ resizeChild WRITE setResizeChild NOTIFY resizeChildChanged)
    Q_PROPERTY(qreal implicitWidth READ implicitWidth WRITE setImplicitWidth RESET resetImplicitWidth NOTIFY implicitWidthChanged)
    Q_PROPERTY(qreal implicitHeight READ implicitHeight WRITE setImplicitHeight RESET resetImplicitHeight NOTIFY implicitHeightChanged)

public:
    explicit MarginWrapperManager(QObject *parent = nullptr) : WrapperManager(parent) {}

    qreal margin() const { return m_margin; }
    void setMargin(qreal v);
    qreal extraMargin() const { return m_extraMargin; }
    void setExtraMargin(qreal v);

    qreal topMargin() const { return m_top.set ? m_top.value : m_margin; }
    void setTopMargin(qreal v) { setSide(m_top, v); }
    void resetTopMargin() { resetSide(m_top); }
    qreal bottomMargin() const { return m_bottom.set ? m_bottom.value : m_margin; }
    void setBottomMargin(qreal v) { setSide(m_bottom, v); }
    void resetBottomMargin() { resetSide(m_bottom); }
    qreal leftMargin() const { return m_left.set ? m_left.value : m_margin; }
    void setLeftMargin(qreal v) { setSide(m_left, v); }
    void resetLeftMargin() { resetSide(m_left); }
    qreal rightMargin() const { return m_right.set ? m_right.value : m_margin; }
    void setRightMargin(qreal v) { setSide(m_right, v); }
    void resetRightMargin() { resetSide(m_right); }

    bool resizeChild() const { return m_resizeChild; }
    void setResizeChild(bool v);

    qreal implicitWidth() const;
    void setImplicitWidth(qreal v);
    void resetImplicitWidth();
    qreal implicitHeight() const;
    void setImplicitHeight(qreal v);
    void resetImplicitHeight();

    void componentComplete() override;

signals:
    void marginChanged();
    void extraMarginChanged();
    void topMarginChanged();
    void bottomMarginChanged();
    void leftMarginChanged();
    void rightMarginChanged();
    void resizeChildChanged();
    void implicitWidthChanged();
    void implicitHeightChanged();

protected:
    void onChildChanged(QQuickItem *old, QQuickItem *now) override;
    void onWrapperChanged(QQuickItem *old, QQuickItem *now) override;

private:
    struct Side
    {
        qreal value = 0;
        bool set = false;
    };
    void setSide(Side &side, qreal v);
    void resetSide(Side &side);
    void emitSide(const Side &side);
    void marginsChanged();
    void updateX();
    void updateY();

    qreal m_margin = 0;
    qreal m_extraMargin = 0;
    Side m_top, m_bottom, m_left, m_right;
    bool m_resizeChild = true;
    qreal m_implicitWidthOverride = -1;
    qreal m_implicitHeightOverride = -1;
    QList<QMetaObject::Connection> m_childConnections;
    QList<QMetaObject::Connection> m_wrapperConnections;
};
