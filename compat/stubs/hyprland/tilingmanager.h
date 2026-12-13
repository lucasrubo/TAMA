#pragma once

// Gerenciador de janelas: liga o motor dwindle (tiling.h) ao IWindowSystem. Recebe cada
// varredura aplicada, mantém uma árvore por (área virtual, monitor) e pede só as ações
// que mudam algo (place / setFrame / resetFrame). Só a thread principal o usa.

#include <QHash>
#include <QList>
#include <QtGlobal>
#include <QRect>
#include <QRgb>
#include <QSize>
#include <QPoint>
#include <QSet>
#include <QString>

#include <functional>
#include <memory>

#include "tiling.h"
#include "tilingrules.h"
#include "windowsystem.h"

class TilingManager
{
public:
    static constexpr int kGapOut = 10, kGapIn = 10, kMaxPlaceTries = 2, kAnimMs = 150;

    // `opacityStatePath`: arquivo com as janelas translúcidas (cobre crash). Vazio = não persiste.
    // Na criação, as janelas ainda iguais que o arquivo lista voltam a 255 e o arquivo é limpo.
    TilingManager(std::shared_ptr<IWindowSystem> sys, TilingRulesData rules, QString opacityStatePath = {});

    // Cada varredura aplicada. `currentDesktop` vazio = área virtual desconhecida (todas as
    // árvores valem). Devolve as janelas a minimizar (não vazio só quando uma janela encaixada
    // acabou de ser maximizada: o manager a restaura e devolve as outras da árvore, como focusAlone).
    QList<quintptr> apply(const QList<WindowInfo> &snap, const QString &currentDesktop, quintptr focused);
    void setRules(TilingRulesData rules);       // vale a partir da próxima apply
    void setColors(QRgb active, QRgb inactive); // repinta as encaixadas
    bool toggleFloating(quintptr hwnd);         // novo estado (true = solta)
    bool isTiled(quintptr hwnd) const;
    QList<quintptr> focusAlone(quintptr hwnd);  // as outras janelas encaixadas da árvore (a minimizar)
    QList<quintptr> tiledOn(const QString &desktopId, const QString &monitor) const; // folhas da árvore
    // Minimizar pedido (a varredura ainda não sabe): larga a animação e não dá mais place nela
    // até a varredura confirmar (ou ~1 s, se o minimizar falhar). Um place numa janela que está
    // minimizando a arrasta pro canto.
    void noteMinimizing(quintptr hwnd);
    void moveSizeStarted(quintptr hwnd);
    void moveSizeEnded(quintptr hwnd);          // guarda sys->cursorPos(); decide na próxima apply
    // Preview do arrasto: onde a janela sendo arrastada (não redimensionada) ficaria se fosse
    // solta com o cursor em `cursor`; a mesma decisão que o soltar usa. Inválido = nada sendo
    // arrastado (ou redimensionando). Solta fora de um tile = a vaga dela.
    QRect dropPreview(QPoint cursor);
    // Win+seta: troca a janela encaixada com a vizinha na direção `dir` no mesmo monitor (o tile
    // mais perto daquele lado, preferindo os que se sobrepõem no outro eixo). Sem vizinha e sem
    // ocupar a borda inteira: vira a coluna/linha inteira daquele lado (o resto vai pro outro).
    // Já ocupando a borda: entra no monitor ao lado pelo lado de frente. false = nada a fazer.
    bool moveDirection(quintptr hwnd, DropSide dir);
    // Tempo que uma janela recém-solta (e a trocada com ela) fica na árvore escolhida mesmo
    // com a varredura ainda mostrando o monitor antigo.
    static constexpr int kDropGraceMs = 1500;
    // Animação: janela já na tela que muda de alvo desliza em kAnimMs (ease-out cúbico). Quem
    // chama roda tick() num timer de ~16 ms enquanto animating().
    void setClock(std::function<qint64()> nowMs);
    void setAnimationMs(int ms) { m_animMs = ms; } // 0 desliga (testes que checam só o alvo)
    bool animating() const { return !m_anim.isEmpty(); }
    void tick();
    // Gravação do estado de opacidade: no fim de cada varredura vira, no máximo, um pedido ao
    // scheduler (o dono chama flushOpacityState depois de ~400 ms). Sem scheduler grava na hora.
    void setStateScheduler(std::function<void()> schedule);
    void flushOpacityState();
    int stateWrites() const { return m_stateWrites; }
    void releaseAll();                          // resetFrame em todas as pintadas; depois não age mais

private:
    struct WState {
        WindowInfo info;   // última varredura
        QString key;       // árvore em que está
        bool inTree = false;
        QRect target;      // último retângulo pedido
        int tries = 0;     // novos pedidos (além do primeiro) para este alvo
        QRgb color = 0;
        bool painted = false;
        bool frameClean = false; // já voltou ao padrão do Windows (jogo/tela cheia) e não foi repintada
        quint8 alpha = 255; // última opacidade pedida
        bool refused = false; // place recusado: solta pela sessão
        bool zoomed = false;
        bool seen = false;
    };
    struct TreeEntry {
        DwindleTree tree;
        QString desktop;
        QString monitor;
    };

    struct Anim {
        QRect from, to, cur; // cur = último retângulo pedido (ponto de partida se o alvo mudar)
        qint64 start = 0;
    };
    qint64 now() const;

    // Destino de um soltar: tile `target` da árvore `key`; `side` vazio = troca com ele.
    // `target` 0 = entra na árvore `key` (outro monitor, fora de qualquer tile; a árvore pode
    // ainda não existir: `desktop` e `monitor` a criam).
    struct DropPlan {
        QString key;
        quintptr target = 0;
        std::optional<DropSide> side;
        QString desktop;
        QString monitor;
    };
    std::optional<DropPlan> planDrop(quintptr hwnd, QPoint cursor) const;
    QHash<QString, DwindleTree> simulateDrop(quintptr hwnd, const DropPlan &plan);
    void applyDrop(quintptr hwnd, const DropPlan &plan);
    void clearDrag();

    QList<quintptr> run();
    bool eligible(const WindowInfo &w, const WState &st);
    void leaveTree(quintptr hwnd, WState &st);
    void paint(WState &st, quintptr hwnd);
    void applyOpacity(WState &st, quintptr hwnd);
    void restoreOpacity(WState &st);
    void persistOpacity();
    void requestStateWrite();
    QRect usable(const QString &monitor);

    std::shared_ptr<IWindowSystem> m_sys;
    TilingRulesData m_rules;
    QRgb m_active = 0xff89b4fa, m_inactive = 0xff6c7086;
    QHash<QString, TreeEntry> m_trees;
    QHash<quintptr, WState> m_state;
    QSet<quintptr> m_floating; // marcadas pelo usuário
    QSet<quintptr> m_moving;
    QHash<quintptr, QSize> m_moveStart;   // tamanho ao começar a arrastar/redimensionar
    QHash<quintptr, QPoint> m_endPending; // fim já avisado; cursor no momento; decide na próxima apply
    QHash<quintptr, qint64> m_keyGrace;   // recém-solta → até quando ignora o monitor da varredura
    QSet<quintptr> m_resizing;            // agarrada pela borda (cursor perto da borda ao começar): sem preview
    // Arrasto em curso: o plano mostrado (o soltar usa ele) e as árvores do layout simulado, que
    // o posicionamento usa no lugar das reais até o soltar.
    std::optional<DropPlan> m_curPlan;
    bool m_previewActive = false; // houve preview neste arrasto (o soltar segue m_curPlan)
    QHash<QString, DwindleTree> m_previewTrees;
    QString m_previewPlan; // plano do preview atual ("" = nenhum)
    QHash<quintptr, qint64> m_minimizing; // minimizar pedido → prazo (ms) para a varredura confirmar
    QHash<quintptr, Anim> m_anim; // janelas deslizando até o alvo
    std::function<qint64()> m_clock;
    int m_animMs = kAnimMs;
    QString m_statePath;
    std::function<void()> m_scheduler;
    bool m_stateDirty = false;
    int m_stateWrites = 0;
    QSet<quintptr> m_unrestored; // janelas que não voltaram a 255 (mantidas no arquivo)
    quintptr m_lastTiledFocus = 0;
    QList<WindowInfo> m_snap;
    QString m_cur;
    quintptr m_focused = 0;
    bool m_inert = false;
};
