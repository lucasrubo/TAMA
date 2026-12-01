#pragma once

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlListProperty>
#include <QRegion>
#include <QtQml/qqmlregistration.h>

#include <QQuickItem>

// Enums `Intersection` e `RegionShape` do Quickshell.
namespace Intersection {
Q_NAMESPACE
QML_ELEMENT
enum Enum { Combine, Subtract, Intersect, Xor };
Q_ENUM_NS(Enum)
}

namespace RegionShape {
Q_NAMESPACE
QML_ELEMENT
enum Enum { Rect, Ellipse };
Q_ENUM_NS(Enum)
}

// `Region` do Quickshell: retângulo (ou elipse) fixo ou seguindo um `item`, com
// regiões filhas aplicadas por cima conforme o `intersection` de cada uma.
// Coordenadas lógicas da janela. `changed()` sai em qualquer mudança da forma,
// inclusive das filhas e do item.
class Region : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QQuickItem *item READ item WRITE setItem NOTIFY itemChanged)
    Q_PROPERTY(int x READ x WRITE setX NOTIFY xChanged)
    Q_PROPERTY(int y READ y WRITE setY NOTIFY yChanged)
    Q_PROPERTY(int width READ width WRITE setWidth NOTIFY widthChanged)
    Q_PROPERTY(int height READ height WRITE setHeight NOTIFY heightChanged)
    Q_PROPERTY(Intersection::Enum intersection READ intersection WRITE setIntersection NOTIFY intersectionChanged)
    Q_PROPERTY(RegionShape::Enum shape READ shape WRITE setShape NOTIFY shapeChanged)
    Q_PROPERTY(QQmlListProperty<Region> regions READ regions NOTIFY childrenChanged)
    Q_CLASSINFO("DefaultProperty", "regions")

public:
    explicit Region(QObject *parent = nullptr);

    QQuickItem *item() const { return m_item; }
    void setItem(QQuickItem *item);
    int x() const { return m_x; }
    void setX(int v);
    int y() const { return m_y; }
    void setY(int v);
    int width() const { return m_width; }
    void setWidth(int v);
    int height() const { return m_height; }
    void setHeight(int v);
    Intersection::Enum intersection() const { return m_intersection; }
    void setIntersection(Intersection::Enum v);
    RegionShape::Enum shape() const { return m_shape; }
    void setShape(RegionShape::Enum v);
    QQmlListProperty<Region> regions();

    // Esta região com as filhas aplicadas (sem levar em conta o próprio intersection).
    QRegion build() const;
    // Aplica esta região sobre `base` conforme o intersection.
    QRegion applyTo(const QRegion &base) const;
    // Máscara de uma janela de tamanho `window`: Combine usa a região como está;
    // os outros modos aplicam sobre a janela inteira (Xor inverte, por exemplo).
    QRegion maskFor(const QRect &window) const;

signals:
    void changed();
    void childrenChanged();
    void itemChanged();
    void xChanged();
    void yChanged();
    void widthChanged();
    void heightChanged();
    void intersectionChanged();
    void shapeChanged();

private:
    static void appendRegion(QQmlListProperty<Region> *list, Region *region);
    static qsizetype regionCount(QQmlListProperty<Region> *list);
    static Region *regionAt(QQmlListProperty<Region> *list, qsizetype index);
    static void clearRegions(QQmlListProperty<Region> *list);

    QPointer<QQuickItem> m_item;
    QList<QMetaObject::Connection> m_itemConnections;
    int m_x = 0;
    int m_y = 0;
    int m_width = 0;
    int m_height = 0;
    Intersection::Enum m_intersection = Intersection::Combine;
    RegionShape::Enum m_shape = RegionShape::Rect;
    QList<Region *> m_regions;
};
