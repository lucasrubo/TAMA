#pragma once

#include <QObject>
#include <QTimer>

#include <functional>
#include <vector>
#include <windows.h>
#include <shellapi.h>

// Funções soltas, usadas também pelo watchdog (que roda sem QGuiApplication).
namespace taskbar {
bool isAutoHide();
void setAutoHide(bool on);
void setVisible(bool visible);
// Devolve as que não deu para tirar (barra travada).
std::vector<HWND> removeAppBars(const std::vector<HWND> &bars);

// A Shell_TrayWnd do Explorer (o Tamashi tem a sua própria, do host de bandeja).
HWND explorerTray();

// A janela responde a WM_NULL (SMTO_ABORTIFHUNG) em até timeoutMs.
bool windowResponds(HWND hwnd, int timeoutMs);
// Alguma Shell_TrayWnd de outro processo responde em até timeoutMs.
bool trayResponsive(int timeoutMs = 500);

// Uma barra do Explorer travada bloqueia quem chama SHAppBarMessage (ele manda
// WM_COPYDATA sem tempo limite). Então toda chamada de AppBar:
//  - roda numa thread de trabalho, e a thread que chama espera no máximo
//    kAppBarTimeoutMs (atendendo as mensagens enviadas a ela, como o próprio
//    SendMessage faria: o Explorer manda ABN_POSCHANGED/WM_SETTINGCHANGE no meio);
//  - antes de chamar, a thread de trabalho sonda a barra (windowResponds, 500 ms)
//    e não chama se ela não responde;
//  - estourou o tempo ou a sondagem falhou: a barra fica marcada travada
//    (appBarBlocked) e as chamadas seguintes nem saem, até clearAppBarBlock.
// Roda `work` numa thread de trabalho e espera no máximo timeoutMs, atendendo as
// mensagens ENVIADAS a esta thread (como um SendMessage parado). Espera aninhada
// (de dentro de uma mensagem atendida) usa o prazo da de fora: a thread nunca fica
// mais que o primeiro prazo parada. TimedOut: `work` continua sozinha (só pode
// capturar o que é dela, por valor ou shared_ptr).
enum class BoundedRun { Finished, TimedOut, NotStarted };
BoundedRun runBounded(std::function<void()> work, int timeoutMs);

enum class AppBarResult {
    Done,    // chamou; *result tem o retorno do SHAppBarMessage
    NoTray,  // não há barra (Explorer fora): não chamou, nada travado
    Blocked, // barra travada (agora ou antes): a chamada não chegou ou não voltou
};
constexpr int kAppBarTimeoutMs = 1000;
AppBarResult appBarCall(DWORD message, APPBARDATA *data, UINT_PTR *result = nullptr);
bool appBarBlocked();
// A barra voltou: tira a marca. false (e a marca fica) enquanto uma chamada
// presa ainda não voltou da barra.
bool clearAppBarBlock();
int appBarCallsInFlight();
// Testes: troca a sondagem + SHAppBarMessage (o que roda na thread de trabalho)
// por um falso; vazio = o real.
using AppBarTransport = std::function<AppBarResult(DWORD message, APPBARDATA *data, UINT_PTR *result)>;
void setAppBarTransportForTest(AppBarTransport transport);

// SHAppBarMessage que sempre chega à barra do Explorer: o host de bandeja
// registra em setTrayYield como sair da frente (true) e voltar (false).
// appBarCall com o retorno; 0 quando a chamada não aconteceu.
UINT_PTR appBar(DWORD message, APPBARDATA *data);
void setTrayYield(std::function<void(bool)> yield);

// Posiciona a AppBar `bar` numa borda (ABE_*) do monitor (px físicos) com a
// espessura `thickness`: QUERYPOS desvia de outras AppBars, a espessura é
// reimposta a partir da borda ajustada e então SETPOS + MoveWindow. Com
// `placed`, pula o SETPOS se o retângulo final é igual ao último (*placed) e
// guarda o novo ali; devolve se mandou SETPOS.
bool placeAppBar(HWND bar, const RECT &monitor, UINT edge, int thickness, RECT *placed = nullptr);

// Estado original salvo em QSettings enquanto o shell está ativo. Se o
// processo morrer sem restaurar (logoff, kill), a próxima execução ou o
// watchdog ainda sabem qual era o original.
void rememberOriginalAutoHide(bool on);
bool savedOriginalAutoHide(bool *found);
void forgetOriginalAutoHide();

// Usado pelo watchdog: desfaz o que um shell que caiu deixou salvo.
void restoreFromSettings();
}

// Esconde a barra do Windows e reserva a espessura da moldura nas quatro
// bordas com AppBars invisíveis, para janelas maximizadas pararem na moldura.
class TaskbarController : public QObject
{
    Q_OBJECT

public:
    explicit TaskbarController(QObject *parent = nullptr);
    ~TaskbarController() override;

    // Um alvo por monitor com moldura: monitorOf é qualquer janela nele;
    // espessura em px físicos (cada monitor com a sua escala) em cada borda,
    // na ordem esquerda, cima, direita, baixo (0 = sem moldura naquele lado).
    struct Target {
        HWND monitorOf;
        int edges[4];
    };
    void takeOver(const std::vector<Target> &targets);
    void restore();
    bool isActive() const { return m_active; }
    // Tela bloqueada ou monitor desligado: o Windows mexe nos monitores e na
    // área de trabalho sozinho; refazer as AppBars nessa hora virava um laço
    // (cada refeita mexia nas janelas maximizadas). Na volta, confere de novo.
    void setPaused(bool paused);

    UINT taskbarCreatedMessage() const { return m_taskbarCreatedMsg; }

public slots:
    void positionAppBars();
    void reregister();
    // Confere a reserva da moldura na área de trabalho e refaz se sumiu.
    void ensureWorkArea();

private:
    void createAppBars();
    void destroyAppBars();

    bool m_active = false;
    bool m_origAutoHide = false;
    std::vector<Target> m_targets;
    UINT m_taskbarCreatedMsg = 0;
    std::vector<HWND> m_bars;
    HWND m_explorerTray = nullptr;
    QTimer m_reapply;
    bool m_paused = false;
    // Alvos trocados durante a pausa: refaz as AppBars na volta.
    bool m_pendingRebuild = false;
    // Já refez as AppBars por reserva a mais desde a última vez que a
    // reserva mudou (positionAppBars) ou que a pausa acabou.
    bool m_excessRebuilt = false;
    // Barra do Explorer reservando a faixa dela: o pedido de autohide vai
    // uma vez por volta da pausa (Sent), e o log conta se resolveu (Done).
    enum TrayNudge { NudgeIdle, NudgeSent, NudgeDone };
    TrayNudge m_trayNudge = NudgeIdle;
    // O que cada AppBar recebeu no último ABM_SETPOS (monitor e espessura):
    // repetir o mesmo faz o Explorer recalcular a área e mexer nas janelas.
    struct Placed {
        RECT monitor;
        int thickness;
    };
    std::vector<Placed> m_placed;
};
