#include "wrappermanager.h"

#include <QDebug>

#include <algorithm>

// --- WrapperManager --------------------------------------------------------------

void WrapperManager::componentComplete()
{
    m_complete = true;
    if (!m_wrapper)
        setWrapper(qobject_cast<QQuickItem *>(parent()));
    if (!m_childSet)
        pickDefaultChild();
}

void WrapperManager::setChild(QQuickItem *child)
{
    m_childSet = true;
    assignChild(child);
}

void WrapperManager::assignChild(QQuickItem *child)
{
    if (m_child == child)
        return;
    QQuickItem *old = m_child;
    m_child = child;
    if (child && m_wrapper && child->parentItem() != m_wrapper)
        child->setParentItem(m_wrapper);
    onChildChanged(old, child);
    emit childChanged();
}

void WrapperManager::setWrapper(QQuickItem *wrapper)
{
    if (m_wrapper == wrapper)
        return;
    QQuickItem *old = m_wrapper;
    disconnect(m_childrenConnection);
    m_wrapper = wrapper;
    if (wrapper) {
        // Filhos criados depois (Loader, Repeater) também podem virar o `child`.
        m_childrenConnection = connect(wrapper, &QQuickItem::childrenChanged, this, [this] {
            if (m_complete && !m_childSet)
                pickDefaultChild();
        });
    }
    onWrapperChanged(old, wrapper);
    emit wrapperChanged();
    if (m_complete && !m_childSet)
        pickDefaultChild();
}

void WrapperManager::pickDefaultChild()
{
    QQuickItem *first = nullptr;
    if (m_wrapper) {
        const QList<QQuickItem *> items = m_wrapper->childItems();
        if (!items.isEmpty())
            first = items.first();
        if (items.size() > 1 && !m_child)
            qWarning().noquote() << "[WrapperManager]" << m_wrapper
                                 << "tem mais de um filho visual; usando o primeiro como child";
    }
    assignChild(first);
}

// --- MarginWrapperManager ----------------------------------------------------------

void MarginWrapperManager::componentComplete()
{
    WrapperManager::componentComplete();
    updateX();
    updateY();
}

void MarginWrapperManager::setMargin(qreal v)
{
    if (m_margin == v)
        return;
    m_margin = v;
    emit marginChanged();
    if (!m_top.set)
        emit topMarginChanged();
    if (!m_bottom.set)
        emit bottomMarginChanged();
    if (!m_left.set)
        emit leftMarginChanged();
    if (!m_right.set)
        emit rightMarginChanged();
    marginsChanged();
}

void MarginWrapperManager::setExtraMargin(qreal v)
{
    if (m_extraMargin == v)
        return;
    m_extraMargin = v;
    emit extraMarginChanged();
    marginsChanged();
}

void MarginWrapperManager::emitSide(const Side &side)
{
    if (&side == &m_top)
        emit topMarginChanged();
    else if (&side == &m_bottom)
        emit bottomMarginChanged();
    else if (&side == &m_left)
        emit leftMarginChanged();
    else
        emit rightMarginChanged();
}

void MarginWrapperManager::setSide(Side &side, qreal v)
{
    if (side.set && side.value == v)
        return;
    side.value = v;
    side.set = true;
    emitSide(side);
    marginsChanged();
}

void MarginWrapperManager::resetSide(Side &side)
{
    if (!side.set)
        return;
    side.set = false;
    emitSide(side);
    marginsChanged();
}

void MarginWrapperManager::setResizeChild(bool v)
{
    if (m_resizeChild == v)
        return;
    m_resizeChild = v;
    emit resizeChildChanged();
    updateX();
    updateY();
}

qreal MarginWrapperManager::implicitWidth() const
{
    if (m_implicitWidthOverride >= 0)
        return m_implicitWidthOverride;
    const qreal content = child() ? child()->implicitWidth() : 0;
    return content + leftMargin() + rightMargin() + 2 * m_extraMargin;
}

void MarginWrapperManager::setImplicitWidth(qreal v)
{
    if (m_implicitWidthOverride == v)
        return;
    m_implicitWidthOverride = v;
    emit implicitWidthChanged();
}

void MarginWrapperManager::resetImplicitWidth()
{
    setImplicitWidth(-1);
}

qreal MarginWrapperManager::implicitHeight() const
{
    if (m_implicitHeightOverride >= 0)
        return m_implicitHeightOverride;
    const qreal content = child() ? child()->implicitHeight() : 0;
    return content + topMargin() + bottomMargin() + 2 * m_extraMargin;
}

void MarginWrapperManager::setImplicitHeight(qreal v)
{
    if (m_implicitHeightOverride == v)
        return;
    m_implicitHeightOverride = v;
    emit implicitHeightChanged();
}

void MarginWrapperManager::resetImplicitHeight()
{
    setImplicitHeight(-1);
}

void MarginWrapperManager::marginsChanged()
{
    emit implicitWidthChanged();
    emit implicitHeightChanged();
    updateX();
    updateY();
}

void MarginWrapperManager::onChildChanged(QQuickItem *, QQuickItem *now)
{
    for (const auto &c : std::as_const(m_childConnections))
        disconnect(c);
    m_childConnections.clear();
    if (now) {
        m_childConnections << connect(now, &QQuickItem::implicitWidthChanged, this, [this] {
            emit implicitWidthChanged();
            updateX();
        });
        m_childConnections << connect(now, &QQuickItem::implicitHeightChanged, this, [this] {
            emit implicitHeightChanged();
            updateY();
        });
    }
    emit implicitWidthChanged();
    emit implicitHeightChanged();
    updateX();
    updateY();
}

void MarginWrapperManager::onWrapperChanged(QQuickItem *, QQuickItem *now)
{
    for (const auto &c : std::as_const(m_wrapperConnections))
        disconnect(c);
    m_wrapperConnections.clear();
    if (now) {
        m_wrapperConnections << connect(now, &QQuickItem::widthChanged, this, &MarginWrapperManager::updateX);
        m_wrapperConnections << connect(now, &QQuickItem::heightChanged, this, &MarginWrapperManager::updateY);
    }
    updateX();
    updateY();
}

void MarginWrapperManager::updateX()
{
    if (!child() || !wrapper() || !isComplete())
        return;
    const qreal start = leftMargin() + m_extraMargin;
    const qreal avail = std::max<qreal>(0, wrapper()->width() - start - rightMargin() - m_extraMargin);
    const qreal w = m_resizeChild ? avail : std::min(child()->implicitWidth(), avail);
    child()->setX(start + (avail - w) / 2);
    child()->setWidth(w);
}

void MarginWrapperManager::updateY()
{
    if (!child() || !wrapper() || !isComplete())
        return;
    const qreal start = topMargin() + m_extraMargin;
    const qreal avail = std::max<qreal>(0, wrapper()->height() - start - bottomMargin() - m_extraMargin);
    const qreal h = m_resizeChild ? avail : std::min(child()->implicitHeight(), avail);
    child()->setY(start + (avail - h) / 2);
    child()->setHeight(h);
}
