#pragma once

#include <QRect>
#include <QSize>

// Regras de posicionamento do wlr-layer-shell, sem dependência de janela: tudo
// em coordenadas lógicas do Qt (independentes de DPI). Quem chama passa a
// geometria lógica da tela e o Qt converte para pixels físicos.
namespace LayerGeometry {

struct Anchors {
    bool top = false;
    bool bottom = false;
    bool left = false;
    bool right = false;
};

struct Margins {
    int top = 0;
    int bottom = 0;
    int left = 0;
    int right = 0;
};

enum class Edge { None, Left, Top, Right, Bottom };

// Ancorado em lados opostos: estica entre eles (menos as margens); senão usa o
// tamanho implícito, encostado no lado ancorado (mais a margem dele) ou
// centralizado se nenhum dos dois lados daquele eixo está ancorado. O resultado
// nunca passa da tela: o tamanho é limitado ao espaço entre as margens.
QRect compute(const QRect &screen, Anchors anchors, Margins margins, QSize implicit);

// Borda em que a zona exclusiva vale: um lado só, ou um lado mais os dois
// perpendiculares (1 ou 3 âncoras, como no layer-shell). Outros casos: None.
Edge exclusiveEdge(Anchors anchors);

} // namespace LayerGeometry
