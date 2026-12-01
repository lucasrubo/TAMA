#include "layergeometry.h"

#include <algorithm>

namespace LayerGeometry {

namespace {

// Um eixo: início e tamanho da tela, âncoras e margens dos dois lados.
struct Span {
    int start;
    int length;
};

Span place(int screenStart, int screenLength, bool anchorLow, bool anchorHigh, int marginLow, int marginHigh,
           int implicit)
{
    // Margem só conta no lado ancorado.
    const int low = anchorLow ? marginLow : 0;
    const int high = anchorHigh ? marginHigh : 0;
    const int room = std::max(0, screenLength - low - high);
    if (anchorLow && anchorHigh)
        return {screenStart + low, room};
    const int length = std::clamp(implicit, 0, room);
    if (anchorLow)
        return {screenStart + low, length};
    if (anchorHigh)
        return {screenStart + screenLength - high - length, length};
    // Divisão inteira: sobra o pixel ímpar do lado de baixo, nunca fora da tela.
    return {screenStart + (screenLength - length) / 2, length};
}

} // namespace

QRect compute(const QRect &screen, Anchors anchors, Margins margins, QSize implicit)
{
    const Span h = place(screen.x(), screen.width(), anchors.left, anchors.right, margins.left, margins.right,
                         implicit.width());
    const Span v = place(screen.y(), screen.height(), anchors.top, anchors.bottom, margins.top, margins.bottom,
                         implicit.height());
    return QRect(h.start, v.start, h.length, v.length);
}

Edge exclusiveEdge(Anchors a)
{
    const int count = int(a.top) + int(a.bottom) + int(a.left) + int(a.right);
    if (count == 1)
        return a.left ? Edge::Left : a.top ? Edge::Top : a.right ? Edge::Right : Edge::Bottom;
    if (count == 3) {
        // O lado cujo oposto está solto.
        if (!a.right)
            return Edge::Left;
        if (!a.left)
            return Edge::Right;
        if (!a.bottom)
            return Edge::Top;
        return Edge::Bottom;
    }
    return Edge::None;
}

} // namespace LayerGeometry
