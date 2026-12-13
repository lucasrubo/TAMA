#pragma once

// Janelas do Windows atrás de uma interface (como o ILaunchSystem): o HyprBackend só fala
// com IWindowSystem, então os testes usam o FakeWindowSystem (windowsystem_fake.h) e
// nunca leem nem mexem nas janelas reais.
//
// IWindowSystem::create():
//  - sem TAMASHI2_SYSTEM e fora de teste: a versão real (windowsystem_win.cpp: EnumWindows,
//    WinEvent, DWM, IVirtualDesktopManager público);
//  - com TAMASHI2_SYSTEM (v2::sys::usingFakeSystem()): o falso, com as janelas de
//    TAMASHI2_FAKE_WINDOWS=<json> (windowsFromJson);
//  - processo de teste (TAMASHI2_TESTING, posta pelo CMake em todo teste, ou depois de
//    qualquer HyprBackend::setSystemsForTest): o falso. Nenhum processo de teste constrói o
//    real (realWindowSystemsCreated() == 0).

#include <QList>
#include <QPoint>
#include <QRect>
#include <QRgb>
#include <QSet>
#include <QString>
#include <QtGlobal>

#include <functional>
#include <memory>

// Traços de uma janela de topo, lidos na varredura (thread de trabalho).
struct WindowTraits
{
    bool visible = false;
    bool toolWindow = false; // WS_EX_TOOLWINDOW / WS_EX_NOACTIVATE
    bool appWindow = false;  // WS_EX_APPWINDOW (força a janela na lista)
    bool owned = false;      // GetWindow(GW_OWNER) != nullptr
    bool titleEmpty = true;
    bool ownProcess = false; // janela do próprio v2
    bool shellWindow = false; // Progman / WorkerW / Shell_TrayWnd / Shell_SecondaryTrayWnd
    int cloak = 0;           // 0, DWM_CLOAKED_APP (1), DWM_CLOAKED_SHELL (2), DWM_CLOAKED_INHERITED (4)
    bool onCurrentDesktop = true;
};

// Valores do DWMWA_CLOAKED (dwmapi.h), aqui para a função pura não puxar o windows.h.
constexpr int kCloakedApp = 0x1;
constexpr int kCloakedShell = 0x2;
constexpr int kCloakedInherited = 0x4;

// A janela entra na lista (barra/workspaces): visível; não ferramenta (salvo
// WS_EX_APPWINDOW); sem dono; com título; não do próprio processo; não da área de trabalho
// nem da barra do Explorer; sem cloak, ou com cloak de shell numa área de trabalho que não
// é a atual (janela em outra área virtual).
bool isListedWindow(const WindowTraits &t);

struct WindowInfo
{
    quintptr hwnd = 0;
    QString title;
    QString cls;      // appClassFor(exePath, AUMID)
    QString exePath;
    quint32 pid = 0;
    QRect rect;       // px físicos
    QString monitor;  // nome do QScreen que mostra a janela
    bool minimized = false;
    bool fullscreen = false; // cobre o monitor inteiro
    bool topmost = false;
    QString desktopId; // GUID da área virtual (IVirtualDesktopManager), vazio se falhou
    QString windowClass; // GetClassName (identidade do HWND, junto com o pid)
    // Traços para o tiling (preenchidos pela varredura real):
    bool resizable = true;   // WS_THICKFRAME
    bool hasCaption = true;  // (style & WS_CAPTION) == WS_CAPTION
    bool zoomed = false;     // IsZoomed
    bool elevated = false;   // processo elevado e o v2 não
    bool game = false;       // o Windows conhece o exe como jogo (isGameExe)
    // Escondida pelo Tamashi (setShellHidden): invisível de propósito, listada com os últimos
    // dados conhecidos (a varredura normal a descartaria por não estar visível).
    bool shellHidden = false;
};

// O HWND ainda é a mesma janela da varredura? (pura; o real a chama logo antes de agir):
// existe, está visível ou minimizada, o pid e a classe de janela são os da varredura e não
// é do próprio processo. Um HWND fechado e reaproveitado por outro processo é recusado.
bool stillSameWindow(const WindowInfo &snap, bool exists, bool visibleOrMinimized, quint32 currentPid,
                     const QString &currentWindowClass, quint32 selfPid);

// Fullscreen (pura): o retângulo visível (DWMWA_EXTENDED_FRAME_BOUNDS) cobre o monitor
// inteiro e não é uma janela maximizada com barra de título (essa cobre o monitor quando a
// barra do Windows não reserva espaço, mas não é tela cheia).
bool isFullscreenRect(const QRect &frame, const QRect &monitor, bool zoomed, bool hasCaption);

// Chave de um caminho de exe na lista de jogos (pura): barras normais, minúsculas.
QString gameExeKey(const QString &exePath);
// O exe está na lista de jogos (chaves de gameExeKey)? Caminho vazio = não. Pura.
bool isGameExe(const QString &exePath, const QSet<QString> &games);

// A tirinha de uma janela minimizada (GetWindowRect, px de tela) está na área visível? Fora
// da tela = as duas coordenadas do canto de baixo à direita abaixo de -20000 (o Windows usa
// -32000). Pura; o real chama antes de mandar a minimizada pra fora da tela.
bool iconicStubOnScreen(const QRect &windowRect);

// Pura: o retângulo para SetWindowPos (GetWindowRect inclui a borda invisível do DWM) de modo que
// a parte visível (DWMWA_EXTENDED_FRAME_BOUNDS) caia em `visible`.
QRect outerRectFor(const QRect &visible, const QRect &windowRect, const QRect &frameBounds);

// Pura: alphas de uma rampa de `from` a `to` em `durationMs`, um a cada `stepMs`, com ease-out
// 1-(1-t)^3. Monotônica, termina exatamente em `to`, nunca repete o `from` nem dois valores
// seguidos; com from == to, vazia.
QList<quint8> fadeSteps(quint8 from, quint8 to, int durationMs, int stepMs);

// Pura: o rcNormalPosition de uma janela minimizada (GetWindowPlacement, coordenadas da área
// de trabalho) em coordenadas de tela: soma a origem da área de trabalho do monitor.
QRect workspaceToScreen(const QRect &rcNormal, const QRect &workArea);

class IWindowSystem
{
public:
    virtual ~IWindowSystem() = default;

    // Bloqueia (EnumWindows, processos, COM): só numa thread de trabalho.
    virtual QList<WindowInfo> snapshot() = 0;
    // Baratos e sem mensagem para outros processos: na thread principal.
    virtual quintptr foreground() = 0;
    virtual bool isOwnWindow(quintptr hwnd) = 0;
    virtual bool isDesktopWindow(quintptr hwnd) = 0;
    // `changed` é chamado na thread principal sempre que algo nas janelas pode ter mudado
    // (o real: WinEvent; o callback só marca e quem chama junta por debounce).
    // `moveSize(hwnd, started)`: o usuário começou/terminou de arrastar ou redimensionar uma
    // janela (EVENT_SYSTEM_MOVESIZESTART/END); só avisa, na thread principal.
    virtual void startEvents(std::function<void()> changed,
                             std::function<void(quintptr hwnd, bool started)> moveSize = {}) = 0;
    virtual void stopEvents() = 0;
    // Uma janela começou a piscar na barra (FlashWindowEx; HSHELL_FLASH do gancho do shell).
    // `hwnd` já é a dona de topo. Chamado na thread principal. O falso não faz nada.
    virtual void setFlashHandler(std::function<void(quintptr hwnd)> handler) { Q_UNUSED(handler) }
    // Nunca bloqueiam nem mandam mensagem síncrona para outro processo. Recebem a janela
    // como estava na varredura e não fazem nada se o HWND não é mais ela (stillSameWindow).
    virtual void focus(const WindowInfo &w) = 0;
    virtual void close(const WindowInfo &w) = 0;
    virtual void minimize(const WindowInfo &w) = 0;
    virtual void setTopmost(const WindowInfo &w, bool on) = 0;
    // Tiling. `visible` é o retângulo da parte visível (como WindowInfo::rect); false = recusada
    // (HWND não é mais a janela, ou SetWindowPos falhou).
    virtual bool place(const WindowInfo &w, const QRect &visible) = 0;
    virtual void setFrame(const WindowInfo &w, QRgb border) = 0; // cantos redondos + cor da borda (DWM)
    virtual void resetFrame(const WindowInfo &w) = 0;            // volta ao padrão do Windows
    virtual void restore(const WindowInfo &w) = 0;               // ShowWindowAsync(SW_SHOWNOACTIVATE)
    // Áreas próprias: esconde (SW_HIDE) e mostra de volta. Recebem a janela como na varredura
    // (inclusive escondida, no show) e recusam um HWND que não é mais ela. Assíncronos. O show
    // de uma janela minimizada usa SW_SHOWMINNOACTIVE; senão SW_SHOWNA.
    virtual void hide(const WindowInfo &w) = 0;
    virtual void show(const WindowInfo &w) = 0;
    // HWNDs que o Tamashi escondeu: a varredura os lista também (mesmo invisíveis), com
    // WindowInfo::shellHidden = true. Substitui o conjunto anterior; thread principal.
    virtual void setShellHidden(const QSet<quintptr> &hwnds) = 0;
    // Opacidade (0..255). Só enfileira: o real aplica numa thread própria (ligar o WS_EX_LAYERED
    // manda mensagem síncrona para a janela). 255 tira o layered que o v2 colocou.
    virtual void setOpacity(const WindowInfo &w, quint8 alpha) = 0;
    // Espera brevemente a fila de opacidade e devolve as janelas cuja volta a 255 ficou adiada
    // (travadas). O fake não tem fila.
    virtual QList<quintptr> settleOpacity() { return {}; }
    // Fade ao minimizar/restaurar. `minimize` e `focus` (numa janela minimizada) já usam o fade no
    // real. O estado do fade (janelas em meio a um fade, para recuperar depois de um crash) fica
    // em `path`; vazio = sem arquivo (teste). recoverFades devolve a 255 (e tira o layered que o
    // v2 ligou) tudo o que um Tamashi anterior deixou no arquivo, e o apaga; roda na thread de
    // opacidade.
    virtual void setFadeStatePath(const QString &path) = 0;
    virtual void recoverFades(const QString &path) = 0;
    // Área de trabalho (rcWork) do monitor de nome `monitor`, em px físicos; inválida se não existe.
    virtual QRect workArea(const QString &monitor) = 0;
    virtual QPoint cursorPos() = 0;
    // Nome do monitor (QScreen) que contém o ponto (px físicos); vazio se nenhum.
    virtual QString monitorAt(const QPoint &p)
    {
        Q_UNUSED(p)
        return {};
    }
    // Preview do arrasto do tiling: retângulo translúcido (px físicos) na cor `color`, por cima
    // de tudo e sem receber entrada. O falso não faz nada.
    virtual void showDropPreview(const QRect &rect, QRgb color)
    {
        Q_UNUSED(rect)
        Q_UNUSED(color)
    }
    virtual void hideDropPreview() {}
    // Win+seta numa janela fora do tiling: reenvia a seta (0 esq, 1 dir, 2 cima, 3 baixo) ao
    // Windows, que faz o encaixe nativo. O hook de atalhos ignora teclas injetadas, então ela
    // passa. Só com o Win ainda pressionado (senão sairia uma seta solta no app).
    virtual void forwardWinArrow(int dir) { Q_UNUSED(dir) }

    static std::unique_ptr<IWindowSystem> create();
};

std::unique_ptr<IWindowSystem> createWinWindowSystem();

// shared_ptr cujo último dono pode soltar em qualquer thread (a varredura no pool segura
// uma cópia), mas o objeto (QObject/QTimer internos do real) sempre morre na thread
// principal: fora dela o delete vai por uma chamada enfileirada para o qApp.
std::shared_ptr<IWindowSystem> shareOnMainThread(std::unique_ptr<IWindowSystem> sys);

// Lista JSON (TAMASHI2_FAKE_WINDOWS) → WindowInfo. Chaves: hwnd (número ou "0x<hex>"),
// title, cls (ou class), exePath, pid, rect [x, y, w, h], monitor, minimized, fullscreen,
// topmost, desktopId.
QList<WindowInfo> windowsFromJson(const QByteArray &json);

// Daqui em diante create() sempre devolve o falso (HyprBackend::setSystemsForTest chama).
void markWindowSystemTestProcess();

// Quantas vezes este processo construiu o IWindowSystem real (os testes conferem 0).
int realWindowSystemsCreated();
