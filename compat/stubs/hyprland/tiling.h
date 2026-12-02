#pragma once

// Motor dwindle do gerenciador de janelas: árvore binária pura (só QtCore, sem Win32).
// Cada folha é uma janela; cada nó interno divide o retângulo em duas metades
// (proporção 0.5 ao nascer; redimensionar pela borda muda a do divisor). A direção é
// escolhida na inserção, pelo lado mais longo.

#include <QHash>
#include <QList>
#include <QRect>
#include <QPoint>
#include <QtGlobal>

#include <optional>

#include <vector>

// Lado da folha-alvo onde uma janela solta é encaixada.
enum class DropSide { Left, Right, Top, Bottom };

class DwindleTree
{
public:
    // Insere dividindo a folha `at` (0 ou ausente = a última inserida; árvore vazia = raiz).
    // A direção segue o lado mais longo do retângulo atual da folha dentro de `area`;
    // a nova janela fica na segunda metade (direita/baixo).
    void insert(quintptr hwnd, quintptr at, const QRect &area);
    // Divide a folha `target`: Left/Right = lado a lado, Top/Bottom = empilhado; `hwnd` fica na
    // metade do lado pedido (ignora a regra do lado mais longo). Falha se `hwnd` já está na
    // árvore ou `target` não existe.
    bool insertBeside(quintptr hwnd, quintptr target, DropSide side);
    // Nova raiz: `hwnd` ocupa a metade do lado `side` da área inteira e a árvore de antes fica
    // na outra metade (Win+seta numa janela já encostada na borda). Falha se já está na árvore.
    bool insertAtEdge(quintptr hwnd, DropSide side);
    bool remove(quintptr hwnd); // o irmão sobe no lugar do pai
    bool swap(quintptr a, quintptr b);
    // A folha de `from` passa a ser de `to` (mesma vaga). Falha se `from` não está ou `to` já está.
    bool replace(quintptr from, quintptr to);
    bool contains(quintptr hwnd) const;
    QList<quintptr> leaves() const; // ordem da esquerda pra direita
    int size() const;
    // area = área útil (já sem o gap externo); gapIn = espaço entre janelas.
    QHash<quintptr, QRect> layout(const QRect &area, int gapIn) const;
    // O usuário redimensionou a janela pela borda até `newRect`: cada borda que mudou (mais de
    // 2 px) e tem um divisor (não encosta na área) move esse divisor; a proporção fica entre
    // kMinRatio e 1 - kMinRatio. false = nenhuma borda com divisor mudou.
    bool resizeLeaf(quintptr hwnd, const QRect &newRect, const QRect &area, int gapIn);
    static constexpr double kMinRatio = 0.1;

private:
    struct Node {
        quintptr hwnd = 0; // folha
        int parent = -1;
        int first = -1; // -1 = folha
        int second = -1;
        bool sideBySide = false; // nó interno: metades lado a lado (senão empilhadas)
        double ratio = 0.5;      // nó interno: fração da primeira metade (redimensionar muda)
    };
    void nodeRects(int i, const QRect &r, int gapIn, std::vector<QRect> &out) const;
    static void splitRect(const Node &n, const QRect &r, int gapIn, QRect &a, QRect &b);

    int leafIndex(quintptr hwnd) const;
    int newNode();
    void freeNode(int i);
    void layoutNode(int i, const QRect &r, int gapIn, QHash<quintptr, QRect> &out) const;
    void collect(int i, QList<quintptr> &out) const;

    std::vector<Node> m_nodes;
    std::vector<int> m_free;
    int m_root = -1;
    QList<quintptr> m_order; // ordem de inserção (a última = a mais recente)
};

// workArea encolhido gapOut de cada lado.
QRect usableArea(const QRect &workArea, int gapOut);

// Zona de soltura de um cursor dentro do tile: faixa de 30% em cada borda (dividir); o miolo
// (os 40% do meio nos dois eixos) devolve nullopt (trocar). Nos cantos vence o eixo em que o
// cursor está proporcionalmente mais perto da borda.
std::optional<DropSide> dropZone(const QRect &tile, QPoint cursor);
