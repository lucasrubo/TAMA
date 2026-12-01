#include "region.h"

#include <QQuickItem>

Region::Region(QObject *parent)
    : QObject(parent)
{
    // Toda mudança de propriedade vira um `changed()` só, que a janela escuta.
    for (auto sig : {&Region::xChanged, &Region::yChanged, &Region::widthChanged, &Region::heightChanged,
                     &Region::intersectionChanged, &Region::shapeChanged, &Region::itemChanged,
                     &Region::childrenChanged})
        connect(this, sig, this, &Region::changed);
}

void Region::setItem(QQuickItem *item)
{
    if (m_item == item)
        return;
    for (const auto &c : std::as_const(m_itemConnections))
        disconnect(c);
    m_itemConnections.clear();
    m_item = item;
    if (item) {
        // Só a geometria do próprio item (o Quickshell faz o mesmo; quem move um
        // ancestral pode emitir changed() à mão).
        for (auto sig : {&QQuickItem::xChanged, &QQuickItem::yChanged, &QQuickItem::widthChanged,
                         &QQuickItem::heightChanged})
            m_itemConnections << connect(item, sig, this, &Region::changed);
        m_itemConnections << connect(item, &QObject::destroyed, this, [this] { setItem(nullptr); });
    }
    emit itemChanged();
}

#define REGION_SETTER(name, member, signal)                                                                \
    void Region::name(decltype(member) v)                                                                  \
    {                                                                                                      \
        if (member == v)                                                                                   \
            return;                                                                                        \
        member = v;                                                                                        \
        emit signal();                                                                                     \
    }

REGION_SETTER(setX, m_x, xChanged)
REGION_SETTER(setY, m_y, yChanged)
REGION_SETTER(setWidth, m_width, widthChanged)
REGION_SETTER(setHeight, m_height, heightChanged)
REGION_SETTER(setIntersection, m_intersection, intersectionChanged)
REGION_SETTER(setShape, m_shape, shapeChanged)
#undef REGION_SETTER

QQmlListProperty<Region> Region::regions()
{
    return QQmlListProperty<Region>(this, nullptr, &Region::appendRegion, &Region::regionCount, &Region::regionAt,
                                    &Region::clearRegions);
}

void Region::appendRegion(QQmlListProperty<Region> *list, Region *region)
{
    auto *self = static_cast<Region *>(list->object);
    if (!region)
        return;
    self->m_regions.append(region);
    connect(region, &Region::changed, self, &Region::changed);
    connect(region, &QObject::destroyed, self, [self, region] {
        self->m_regions.removeAll(region);
        emit self->childrenChanged();
    });
    emit self->childrenChanged();
}

qsizetype Region::regionCount(QQmlListProperty<Region> *list)
{
    return static_cast<Region *>(list->object)->m_regions.size();
}

Region *Region::regionAt(QQmlListProperty<Region> *list, qsizetype index)
{
    return static_cast<Region *>(list->object)->m_regions.value(index);
}

void Region::clearRegions(QQmlListProperty<Region> *list)
{
    auto *self = static_cast<Region *>(list->object);
    for (Region *r : std::as_const(self->m_regions))
        disconnect(r, nullptr, self, nullptr);
    self->m_regions.clear();
    emit self->childrenChanged();
}

QRegion Region::build() const
{
    QRect rect(m_x, m_y, m_width, m_height);
    if (m_item) {
        // Coordenadas da cena = da janela (o contentItem fica na origem).
        rect = m_item->mapRectToScene(QRectF(0, 0, m_item->width(), m_item->height())).toAlignedRect();
    }
    QRegion region(rect, m_shape == RegionShape::Ellipse ? QRegion::Ellipse : QRegion::Rectangle);
    for (const Region *child : m_regions)
        region = child->applyTo(region);
    return region;
}

QRegion Region::applyTo(const QRegion &base) const
{
    const QRegion region = build();
    switch (m_intersection) {
    case Intersection::Combine:
        return base.united(region);
    case Intersection::Subtract:
        return base.subtracted(region);
    case Intersection::Intersect:
        return base.intersected(region);
    case Intersection::Xor:
        return base.xored(region);
    }
    return base;
}

QRegion Region::maskFor(const QRect &window) const
{
    if (m_intersection == Intersection::Combine)
        return build();
    return applyTo(QRegion(window));
}
