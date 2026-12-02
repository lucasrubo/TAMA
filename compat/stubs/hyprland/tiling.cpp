#include "tiling.h"

#include <cmath>
#include <cstdlib>

namespace {
// Como o `split_width_multiplier` do dwindle do Hyprland: a largura conta só 75% na hora
// de decidir o lado mais longo, senão num monitor ultrawide metades de 1705x1380 sairiam
// sempre lado a lado, em colunas finas demais.
constexpr double kSplitWidthMultiplier = 0.75;
}

int DwindleTree::newNode()
{
    if (!m_free.empty()) {
        const int i = m_free.back();
        m_free.pop_back();
        m_nodes[i] = Node{};
        return i;
    }
    m_nodes.emplace_back();
    return int(m_nodes.size()) - 1;
}

void DwindleTree::freeNode(int i)
{
    m_free.push_back(i);
}

int DwindleTree::leafIndex(quintptr hwnd) const
{
    if (m_root < 0)
        return -1;
    // Percorre só os nós vivos (a partir da raiz).
    std::vector<int> pilha{m_root};
    while (!pilha.empty()) {
        const int i = pilha.back();
        pilha.pop_back();
        const Node &n = m_nodes[i];
        if (n.first < 0) {
            if (n.hwnd == hwnd)
                return i;
        } else {
            pilha.push_back(n.first);
            pilha.push_back(n.second);
        }
    }
    return -1;
}

bool DwindleTree::contains(quintptr hwnd) const
{
    return leafIndex(hwnd) >= 0;
}

void DwindleTree::insert(quintptr hwnd, quintptr at, const QRect &area)
{
    if (hwnd == 0 || contains(hwnd))
        return;

    if (m_root < 0) {
        m_root = newNode();
        m_nodes[m_root].hwnd = hwnd;
        m_order.append(hwnd);
        return;
    }

    int alvo = at ? leafIndex(at) : -1;
    if (alvo < 0)
        alvo = leafIndex(m_order.last());
    if (alvo < 0)
        return;

    // Retângulo atual da folha (sem gaps basta para escolher o lado mais longo).
    const QRect rect = layout(area, 0).value(m_nodes[alvo].hwnd, area);

    const int velho = newNode();
    const int nova = newNode();
    // newNode() pode realocar o vetor: sempre reindexar m_nodes[], sem guardar referências.
    m_nodes[velho].hwnd = m_nodes[alvo].hwnd;
    m_nodes[velho].parent = alvo;
    m_nodes[nova].hwnd = hwnd;
    m_nodes[nova].parent = alvo;
    // `alvo` vira o nó interno (os dois filhos são a janela antiga e a nova).
    m_nodes[alvo].hwnd = 0;
    m_nodes[alvo].first = velho;
    m_nodes[alvo].second = nova;
    m_nodes[alvo].sideBySide = rect.width() * kSplitWidthMultiplier > rect.height();
    m_order.append(hwnd);
}

bool DwindleTree::insertBeside(quintptr hwnd, quintptr target, DropSide side)
{
    if (hwnd == 0 || contains(hwnd))
        return false;
    const int alvo = leafIndex(target);
    if (alvo < 0)
        return false;

    const int velho = newNode();
    const int nova = newNode();
    // newNode() pode realocar o vetor: sempre reindexar m_nodes[], sem guardar referências.
    const bool novaPrimeiro = side == DropSide::Left || side == DropSide::Top;
    m_nodes[velho].hwnd = m_nodes[alvo].hwnd;
    m_nodes[velho].parent = alvo;
    m_nodes[nova].hwnd = hwnd;
    m_nodes[nova].parent = alvo;
    m_nodes[alvo].hwnd = 0;
    m_nodes[alvo].first = novaPrimeiro ? nova : velho;
    m_nodes[alvo].second = novaPrimeiro ? velho : nova;
    m_nodes[alvo].sideBySide = side == DropSide::Left || side == DropSide::Right;
    m_order.append(hwnd);
    return true;
}

bool DwindleTree::insertAtEdge(quintptr hwnd, DropSide side)
{
    if (hwnd == 0 || contains(hwnd))
        return false;
    const int nova = newNode();
    m_nodes[nova].hwnd = hwnd;
    m_order.append(hwnd);
    if (m_root < 0) {
        m_root = nova;
        return true;
    }
    // Nova raiz: a janela num lado, a árvore inteira de antes no outro.
    const int raiz = newNode();
    const int velha = m_root;
    const bool novaPrimeiro = side == DropSide::Left || side == DropSide::Top;
    m_nodes[raiz].first = novaPrimeiro ? nova : velha;
    m_nodes[raiz].second = novaPrimeiro ? velha : nova;
    m_nodes[raiz].sideBySide = side == DropSide::Left || side == DropSide::Right;
    m_nodes[raiz].parent = -1;
    m_nodes[nova].parent = raiz;
    m_nodes[velha].parent = raiz;
    m_root = raiz;
    return true;
}

bool DwindleTree::remove(quintptr hwnd)
{
    const int i = leafIndex(hwnd);
    if (i < 0)
        return false;
    m_order.removeAll(hwnd);

    const int pai = m_nodes[i].parent;
    if (pai < 0) {
        freeNode(i);
        m_root = -1;
        return true;
    }
    const int irmao = m_nodes[pai].first == i ? m_nodes[pai].second : m_nodes[pai].first;
    // O irmão sobe no lugar do pai.
    const int avo = m_nodes[pai].parent;
    m_nodes[irmao].parent = avo;
    if (avo < 0)
        m_root = irmao;
    else if (m_nodes[avo].first == pai)
        m_nodes[avo].first = irmao;
    else
        m_nodes[avo].second = irmao;
    freeNode(i);
    freeNode(pai);
    return true;
}

bool DwindleTree::swap(quintptr a, quintptr b)
{
    const int ia = leafIndex(a);
    const int ib = leafIndex(b);
    if (ia < 0 || ib < 0)
        return false;
    std::swap(m_nodes[ia].hwnd, m_nodes[ib].hwnd);
    return true;
}

bool DwindleTree::replace(quintptr from, quintptr to)
{
    const int i = leafIndex(from);
    if (i < 0 || leafIndex(to) >= 0)
        return false;
    m_nodes[i].hwnd = to;
    const qsizetype at = m_order.indexOf(from);
    if (at >= 0)
        m_order[at] = to;
    return true;
}

void DwindleTree::collect(int i, QList<quintptr> &out) const
{
    const Node &n = m_nodes[i];
    if (n.first < 0) {
        out.append(n.hwnd);
        return;
    }
    collect(n.first, out);
    collect(n.second, out);
}

QList<quintptr> DwindleTree::leaves() const
{
    QList<quintptr> out;
    if (m_root >= 0)
        collect(m_root, out);
    return out;
}

int DwindleTree::size() const
{
    return int(m_order.size());
}

void DwindleTree::splitRect(const Node &n, const QRect &r, int gapIn, QRect &a, QRect &b)
{
    // A primeira metade fica com o floor de (total * proporção); o epsilon segura o 2300 de
    // 3410 * (2300/3410) que o double daria 2299,999...
    if (n.sideBySide) {
        const int total = qMax(0, r.width() - gapIn);
        const int w1 = qBound(0, int(std::floor(total * n.ratio + 1e-6)), total);
        a = QRect(r.x(), r.y(), w1, r.height());
        b = QRect(r.x() + w1 + gapIn, r.y(), total - w1, r.height());
    } else {
        const int total = qMax(0, r.height() - gapIn);
        const int h1 = qBound(0, int(std::floor(total * n.ratio + 1e-6)), total);
        a = QRect(r.x(), r.y(), r.width(), h1);
        b = QRect(r.x(), r.y() + h1 + gapIn, r.width(), total - h1);
    }
}

void DwindleTree::layoutNode(int i, const QRect &r, int gapIn, QHash<quintptr, QRect> &out) const
{
    const Node &n = m_nodes[i];
    if (n.first < 0) {
        out.insert(n.hwnd, r);
        return;
    }
    QRect a, b;
    splitRect(n, r, gapIn, a, b);
    layoutNode(n.first, a, gapIn, out);
    layoutNode(n.second, b, gapIn, out);
}

void DwindleTree::nodeRects(int i, const QRect &r, int gapIn, std::vector<QRect> &out) const
{
    out[size_t(i)] = r;
    const Node &n = m_nodes[i];
    if (n.first < 0)
        return;
    QRect a, b;
    splitRect(n, r, gapIn, a, b);
    nodeRects(n.first, a, gapIn, out);
    nodeRects(n.second, b, gapIn, out);
}

bool DwindleTree::resizeLeaf(quintptr hwnd, const QRect &newRect, const QRect &area, int gapIn)
{
    const int leaf = leafIndex(hwnd);
    if (leaf < 0 || m_root < 0 || !newRect.isValid())
        return false;
    gapIn = qMax(0, gapIn);
    std::vector<QRect> rects(m_nodes.size());
    nodeRects(m_root, area, gapIn, rects);
    const QRect cur = rects[size_t(leaf)];

    // Bordas (direita/baixo exclusivas, como x+width).
    const int oldL = cur.x(), oldR = cur.x() + cur.width(), oldT = cur.y(), oldB = cur.y() + cur.height();
    const int newL = newRect.x(), newR = newRect.x() + newRect.width();
    const int newT = newRect.y(), newB = newRect.y() + newRect.height();

    // Divisor de cada lado: o ancestral mais próximo, da direção certa, em que a folha está do
    // lado oposto ao da borda (borda direita = folha na primeira metade de um lado-a-lado).
    int divL = -1, divR = -1, divT = -1, divB = -1;
    for (int c = leaf, p = m_nodes[leaf].parent; p >= 0; c = p, p = m_nodes[p].parent) {
        const Node &n = m_nodes[p];
        const bool inFirst = n.first == c;
        if (n.sideBySide) {
            if (inFirst && divR < 0)
                divR = p;
            if (!inFirst && divL < 0)
                divL = p;
        } else {
            if (inFirst && divB < 0)
                divB = p;
            if (!inFirst && divT < 0)
                divT = p;
        }
    }

    auto setRatio = [&](int node, int firstSize, int total) {
        if (total <= 0)
            return;
        m_nodes[node].ratio = qBound(kMinRatio, double(firstSize) / total, 1.0 - kMinRatio);
    };
    bool changed = false;
    auto moved = [](int a, int b) { return std::abs(a - b) > 2; };
    if (divR >= 0 && moved(newR, oldR)) {
        const QRect &r = rects[size_t(divR)];
        setRatio(divR, newR - r.x(), r.width() - gapIn);
        changed = true;
    }
    if (divL >= 0 && moved(newL, oldL)) {
        const QRect &r = rects[size_t(divL)];
        setRatio(divL, newL - gapIn - r.x(), r.width() - gapIn);
        changed = true;
    }
    if (divB >= 0 && moved(newB, oldB)) {
        const QRect &r = rects[size_t(divB)];
        setRatio(divB, newB - r.y(), r.height() - gapIn);
        changed = true;
    }
    if (divT >= 0 && moved(newT, oldT)) {
        const QRect &r = rects[size_t(divT)];
        setRatio(divT, newT - gapIn - r.y(), r.height() - gapIn);
        changed = true;
    }
    return changed;
}

QHash<quintptr, QRect> DwindleTree::layout(const QRect &area, int gapIn) const
{
    QHash<quintptr, QRect> out;
    if (m_root >= 0)
        layoutNode(m_root, area, qMax(0, gapIn), out);
    return out;
}

QRect usableArea(const QRect &workArea, int gapOut)
{
    return workArea.adjusted(gapOut, gapOut, -gapOut, -gapOut);
}

std::optional<DropSide> dropZone(const QRect &tile, QPoint cursor)
{
    if (tile.width() <= 0 || tile.height() <= 0)
        return std::nullopt;
    // Miolo (troca) = os 40% do meio nos dois eixos; o resto divide pelo lado mais perto. Com
    // 25% a faixa era estreita e quase todo soltar virava troca.
    constexpr double kBand = 0.30;
    // Distância proporcional (0 = na borda, 0.5 = no centro) a cada borda.
    const double l = double(cursor.x() - tile.left()) / tile.width();
    const double r = double(tile.left() + tile.width() - cursor.x()) / tile.width();
    const double t = double(cursor.y() - tile.top()) / tile.height();
    const double b = double(tile.top() + tile.height() - cursor.y()) / tile.height();
    double best = l;
    DropSide side = DropSide::Left;
    if (r < best) { best = r; side = DropSide::Right; }
    if (t < best) { best = t; side = DropSide::Top; }
    if (b < best) { best = b; side = DropSide::Bottom; }
    if (best >= kBand)
        return std::nullopt;
    return side;
}
