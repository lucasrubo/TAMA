#include "taskbar.h"

#include "v2/identity.h"

#include <QDebug>
#include <QString>

#include <shellapi.h>

#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <utility>

namespace {

constexpr UINT kAppBarCallback = WM_APP + 1;
constexpr wchar_t kBarClass[] = L"TamashiAppBar";
constexpr UINT kEdges[4] = {ABE_LEFT, ABE_TOP, ABE_RIGHT, ABE_BOTTOM};

LRESULT CALLBACK barProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    auto *self = reinterpret_cast<TaskbarController *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    // Explorer reiniciou: as AppBars somem com ele e precisam ser registradas de novo.
    if (self && msg == self->taskbarCreatedMessage()) {
        QMetaObject::invokeMethod(self, &TaskbarController::reregister, Qt::QueuedConnection);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// Barras do Explorer (a principal e as dos outros monitores), pela janela:
// escondidas continuam existindo, e às vezes reservando a faixa delas.
struct TrayStrip {
    HWND hwnd;
    RECT rect;
    bool visible;
    bool secondary;
};

std::vector<TrayStrip> explorerTrays()
{
    std::vector<TrayStrip> out;
    for (const wchar_t *cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"}) {
        HWND h = nullptr;
        while ((h = FindWindowExW(nullptr, h, cls, nullptr))) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            RECT rc{};
            // O host de bandeja do Tamashi também tem uma Shell_TrayWnd.
            if (pid == GetCurrentProcessId() || !GetWindowRect(h, &rc))
                continue;
            out.push_back({h, rc, IsWindowVisible(h) != FALSE, cls[6] == L'S'});
        }
    }
    return out;
}

// Borda do monitor em que a barra está, na ordem de kEdges.
int stripEdge(const RECT &rc, const RECT &monitor)
{
    if (rc.right - rc.left >= rc.bottom - rc.top)
        return rc.top + rc.bottom < monitor.top + monitor.bottom ? 1 : 3;
    return rc.left + rc.right < monitor.left + monitor.right ? 0 : 2;
}

int stripThickness(const RECT &rc)
{
    return qMin(rc.right - rc.left, rc.bottom - rc.top);
}

void registerBarClass()
{
    static bool done = false;
    if (done)
        return;
    WNDCLASSW wc{};
    wc.lpfnWndProc = barProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kBarClass;
    RegisterClassW(&wc);
    done = true;
}

} // namespace

namespace taskbar {

namespace {
std::function<void(bool)> g_trayYield;
}

void setTrayYield(std::function<void(bool)> yield)
{
    g_trayYield = std::move(yield);
}

bool windowResponds(HWND hwnd, int timeoutMs)
{
    DWORD_PTR r = 0;
    return hwnd && SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_ABORTIFHUNG, UINT(qMax(0, timeoutMs)), &r) != 0;
}

bool trayResponsive(int timeoutMs)
{
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId() && windowResponds(h, timeoutMs))
            return true;
    }
    return false;
}

namespace {

std::atomic<bool> g_blocked{false};
std::atomic<int> g_inFlight{0};
AppBarTransport g_transport; // só a thread principal troca (testes)

// O que roda na thread de trabalho: sonda a barra que o SHAppBarMessage vai
// achar (FindWindow) e só então chama.
AppBarResult realTransport(DWORD message, APPBARDATA *data, UINT_PTR *result)
{
    const HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray)
        return AppBarResult::NoTray;
    if (!windowResponds(tray, 500))
        return AppBarResult::Blocked;
    *result = SHAppBarMessage(message, data);
    return AppBarResult::Done;
}

struct PendingCall {
    APPBARDATA data{};
    UINT_PTR result = 0;
    AppBarResult outcome = AppBarResult::Blocked;
};

// Espera `h` até `deadline` (GetTickCount64) atendendo só as mensagens ENVIADAS a
// esta thread (o que um SendMessage parado também faz): as postadas ficam na fila.
bool waitServingSent(HANDLE h, ULONGLONG deadline)
{
    for (;;) {
        const ULONGLONG now = GetTickCount64();
        const DWORD left = now >= deadline ? 0 : DWORD(deadline - now);
        const DWORD r = MsgWaitForMultipleObjectsEx(1, &h, left, QS_SENDMESSAGE, MWMO_INPUTAVAILABLE);
        if (r == WAIT_OBJECT_0)
            return true;
        if (r == WAIT_OBJECT_0 + 1) {
            MSG msg;
            PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
            if (left == 0)
                return WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
            continue;
        }
        return WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
    }
}

void markBlocked(DWORD message, const char *why)
{
    if (!g_blocked.exchange(true))
        qWarning("taskbar: barra do Explorer travada (%s na mensagem AppBar %lu); chamadas de AppBar suspensas",
                 why, ulong(message));
}

// Espera aninhada (uma mensagem enviada atendida durante a espera chamou de novo):
// o prazo é o da de fora, para a thread nunca ficar mais que um prazo parada.
thread_local int t_waitDepth = 0;
thread_local ULONGLONG t_waitDeadline = 0;

} // namespace

BoundedRun runBounded(std::function<void()> work, int timeoutMs)
{
    struct Done {
        HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Done()
        {
            if (h)
                CloseHandle(h);
        }
    };
    auto done = std::make_shared<Done>();
    if (!done->h)
        return BoundedRun::NotStarted;
    try {
        std::thread([done, work = std::move(work)] {
            work();
            SetEvent(done->h);
        }).detach();
    } catch (...) {
        return BoundedRun::NotStarted;
    }
    const ULONGLONG own = GetTickCount64() + ULONGLONG(qMax(0, timeoutMs));
    const ULONGLONG deadline = t_waitDepth > 0 ? qMin(t_waitDeadline, own) : own;
    const ULONGLONG outer = t_waitDeadline;
    ++t_waitDepth;
    t_waitDeadline = deadline;
    const bool finished = waitServingSent(done->h, deadline);
    --t_waitDepth;
    t_waitDeadline = outer;
    return finished ? BoundedRun::Finished : BoundedRun::TimedOut;
}

bool appBarBlocked()
{
    return g_blocked.load();
}

bool clearAppBarBlock()
{
    if (g_inFlight.load() > 0)
        return false;
    if (g_blocked.exchange(false))
        qInfo("taskbar: barra do Explorer responde de novo; chamadas de AppBar liberadas");
    return true;
}

int appBarCallsInFlight()
{
    return g_inFlight.load();
}

void setAppBarTransportForTest(AppBarTransport transport)
{
    g_transport = std::move(transport);
}

AppBarResult appBarCall(DWORD message, APPBARDATA *data, UINT_PTR *result)
{
    if (result)
        *result = 0;
    if (g_blocked.load())
        return AppBarResult::Blocked;
    auto call = std::make_shared<PendingCall>();
    call->data = *data;
    AppBarTransport transport = g_transport ? g_transport : AppBarTransport(&realTransport);

    // O host de bandeja tem a sua Shell_TrayWnd na frente, e AppBar
    // repassada por ele não vale para o Explorer: abre caminho durante a
    // chamada para o Windows entregar direto na barra do Explorer.
    if (g_trayYield)
        g_trayYield(true);
    ++g_inFlight;
    const BoundedRun run = runBounded(
        [call, message, transport] {
            call->outcome = transport(message, &call->data, &call->result);
            --g_inFlight;
        },
        kAppBarTimeoutMs);
    if (run == BoundedRun::NotStarted)
        --g_inFlight;
    if (g_trayYield)
        g_trayYield(false);

    if (run == BoundedRun::NotStarted)
        return AppBarResult::Blocked; // sem thread: não arrisca chamar daqui
    if (run == BoundedRun::TimedOut) {
        // A thread fica presa na barra; termina sozinha se ela voltar.
        markBlocked(message, "tempo esgotado");
        return AppBarResult::Blocked;
    }
    if (call->outcome == AppBarResult::Blocked) {
        markBlocked(message, "não respondeu à sondagem");
        return AppBarResult::Blocked;
    }
    if (call->outcome == AppBarResult::Done) {
        *data = call->data;
        if (result)
            *result = call->result;
    }
    return call->outcome;
}

UINT_PTR appBar(DWORD message, APPBARDATA *data)
{
    UINT_PTR result = 0;
    appBarCall(message, data, &result);
    return result;
}

bool placeAppBar(HWND bar, const RECT &m, UINT edge, int t, RECT *placed)
{
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = bar;
    abd.uEdge = edge;
    abd.rc = m;
    switch (edge) {
    case ABE_LEFT:   abd.rc.right = m.left + t; break;
    case ABE_TOP:    abd.rc.bottom = m.top + t; break;
    case ABE_RIGHT:  abd.rc.left = m.right - t; break;
    case ABE_BOTTOM: abd.rc.top = m.bottom - t; break;
    }
    // QUERYPOS ajusta o retângulo para não colidir com outras AppBars;
    // depois reimpomos a espessura a partir da borda ajustada.
    // Sem barra ou com ela travada: nada a posicionar (nem SETPOS nem MoveWindow).
    if (taskbar::appBarCall(ABM_QUERYPOS, &abd) != AppBarResult::Done)
        return false;
    switch (edge) {
    case ABE_LEFT:   abd.rc.right = abd.rc.left + t; break;
    case ABE_TOP:    abd.rc.bottom = abd.rc.top + t; break;
    case ABE_RIGHT:  abd.rc.left = abd.rc.right - t; break;
    case ABE_BOTTOM: abd.rc.top = abd.rc.bottom - t; break;
    }
    // Mesmo retângulo do último SETPOS: repetir faz o Explorer avisar as outras
    // AppBars (ABN_POSCHANGED) e recalcular a área à toa.
    if (placed && EqualRect(placed, &abd.rc))
        return false;
    if (taskbar::appBarCall(ABM_SETPOS, &abd) != AppBarResult::Done)
        return false;
    MoveWindow(bar, abd.rc.left, abd.rc.top, abd.rc.right - abd.rc.left, abd.rc.bottom - abd.rc.top, FALSE);
    if (placed)
        *placed = abd.rc;
    return true;
}

HWND explorerTray()
{
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != GetCurrentProcessId())
            return h;
    }
    return nullptr;
}

bool isAutoHide()
{
    APPBARDATA abd{sizeof(abd)};
    return (taskbar::appBar(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) != 0;
}

void setAutoHide(bool on)
{
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = explorerTray();
    abd.lParam = on ? ABS_AUTOHIDE : ABS_ALWAYSONTOP;
    taskbar::appBar(ABM_SETSTATE, &abd);
}

void setVisible(bool visible)
{
    const int cmd = visible ? SW_SHOWNOACTIVATE : SW_HIDE;
    auto apply = [&](HWND h) {
        if (h && (IsWindowVisible(h) != FALSE) != visible)
            ShowWindow(h, cmd);
    };
    apply(explorerTray());
    HWND secondary = nullptr;
    while ((secondary = FindWindowExW(nullptr, secondary, L"Shell_SecondaryTrayWnd", nullptr)))
        apply(secondary);
}

std::vector<HWND> removeAppBars(const std::vector<HWND> &bars)
{
    // ABM_REMOVE só compara o valor do HWND, então funciona mesmo depois que
    // a janela morreu junto com o processo. Sem barra (Explorer fora) conta como
    // removida: as AppBars morreram com ele.
    std::vector<HWND> left;
    for (HWND h : bars) {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = h;
        if (taskbar::appBarCall(ABM_REMOVE, &abd) == AppBarResult::Blocked)
            left.push_back(h);
    }
    return left;
}

void rememberOriginalAutoHide(bool on)
{
    v2::settings().setValue(QStringLiteral("taskbar/originalAutoHide"), on);
}

bool savedOriginalAutoHide(bool *found)
{
    const QVariant v = v2::settings().value(QStringLiteral("taskbar/originalAutoHide"));
    *found = v.isValid();
    return v.toBool();
}

void forgetOriginalAutoHide()
{
    v2::settings().remove(QStringLiteral("taskbar/originalAutoHide"));
    v2::settings().remove(QStringLiteral("taskbar/appBars"));
}

void restoreFromSettings()
{
    bool found = false;
    const bool orig = savedOriginalAutoHide(&found);
    if (!found)
        return;
    std::vector<HWND> bars;
    for (const QVariant &v : v2::settings().value(QStringLiteral("taskbar/appBars")).toList())
        bars.push_back(reinterpret_cast<HWND>(v.value<quintptr>()));
    // ABM_REMOVE só compara o valor do HWND: funciona com a janela já morta.
    removeAppBars(bars);
    setAutoHide(orig);
    setVisible(true);
    forgetOriginalAutoHide();
}

} // namespace taskbar

TaskbarController::TaskbarController(QObject *parent)
    : QObject(parent)
    , m_taskbarCreatedMsg(RegisterWindowMessageW(L"TaskbarCreated"))
{
    // O Explorer às vezes mostra a barra de novo (hover, atualização, Win+T).
    // Nos primeiros 20 s (logon, Explorer ainda subindo) verifica bem mais
    // vezes, para a barra sumir antes de chegar a piscar.
    m_reapply.setInterval(500);
    QTimer::singleShot(20000, this, [this] { m_reapply.setInterval(3000); });
    connect(&m_reapply, &QTimer::timeout, this, [this] {
        if (m_paused)
            return;
        taskbar::setVisible(false);
        ensureWorkArea();
    });
}

TaskbarController::~TaskbarController()
{
    restore();
}

void TaskbarController::takeOver(const std::vector<Target> &targets)
{
    if (m_active) {
        // Monitor entrou ou saiu: refaz as AppBars; só espessura: reposiciona.
        bool sameMonitors = targets.size() == m_targets.size();
        for (size_t i = 0; sameMonitors && i < targets.size(); ++i)
            sameMonitors = MonitorFromWindow(targets[i].monitorOf, MONITOR_DEFAULTTONEAREST)
                           == MonitorFromWindow(m_targets[i].monitorOf, MONITOR_DEFAULTTONEAREST);
        m_targets = targets;
        if (m_paused) {
            // Monitores indo e vindo com a tela bloqueada: só na volta.
            m_pendingRebuild = m_pendingRebuild || !sameMonitors;
            return;
        }
        if (!sameMonitors) {
            destroyAppBars();
            createAppBars();
        }
        positionAppBars();
        return;
    }
    m_targets = targets;

    // Se a execução anterior caiu sem restaurar, o "atual" já é o nosso
    // autohide; o original verdadeiro está salvo.
    bool found = false;
    const bool saved = taskbar::savedOriginalAutoHide(&found);
    m_origAutoHide = found ? saved : taskbar::isAutoHide();
    taskbar::rememberOriginalAutoHide(m_origAutoHide);

    taskbar::setAutoHide(true);
    taskbar::setVisible(false);
    createAppBars();
    positionAppBars();

    m_reapply.start();
    m_active = true;
}

void TaskbarController::setPaused(bool paused)
{
    if (m_paused == paused)
        return;
    m_paused = paused;
    if (!paused && m_active) {
        if (std::exchange(m_pendingRebuild, false)) {
            destroyAppBars();
            createAppBars();
        }
        // Bloqueada, o Windows refaz os monitores e recalcula a área de
        // trabalho por conta própria, às vezes com as nossas AppBars num
        // monitor provisório: o que o Explorer guardou delas não é mais o
        // último SETPOS. Reposiciona todas, mesmo sem nada mudar do nosso lado.
        m_placed.clear();
        m_excessRebuilt = false;
        m_trayNudge = NudgeIdle;
        positionAppBars();
        ensureWorkArea();
    }
}

void TaskbarController::restore()
{
    if (!m_active)
        return;
    m_reapply.stop();
    destroyAppBars();
    taskbar::setAutoHide(m_origAutoHide);
    taskbar::setVisible(true);
    taskbar::forgetOriginalAutoHide();
    m_active = false;
}

void TaskbarController::createAppBars()
{
    registerBarClass();
    m_explorerTray = taskbar::explorerTray();
    // Quatro AppBars (uma por borda) para cada monitor com moldura.
    for (size_t i = 0; i < 4 * m_targets.size(); ++i) {
        HWND h = CreateWindowExW(WS_EX_TOOLWINDOW, kBarClass, L"", WS_POPUP,
                                 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = h;
        abd.uCallbackMessage = kAppBarCallback;
        if (!taskbar::appBar(ABM_NEW, &abd))
            qWarning() << "taskbar: ABM_NEW falhou na borda" << i;
        m_bars.push_back(h);
    }
    QVariantList ids;
    for (HWND h : m_bars)
        ids << QVariant::fromValue(reinterpret_cast<quintptr>(h));
    v2::settings().setValue(QStringLiteral("taskbar/appBars"), ids);
}

void TaskbarController::destroyAppBars()
{
    taskbar::removeAppBars(m_bars);
    for (HWND h : m_bars)
        DestroyWindow(h);
    m_bars.clear();
    m_placed.clear();
}

void TaskbarController::reregister()
{
    if (!m_active)
        return;
    // O host de bandeja também dispara TaskbarCreated (para os apps
    // reenviarem os ícones). Só refaz as AppBars se o Explorer de fato
    // reiniciou, isto é, se a barra dele é outra janela.
    const HWND tray = taskbar::explorerTray();
    if (tray && tray == m_explorerTray)
        return;
    destroyAppBars();
    createAppBars();
    positionAppBars();
    taskbar::setVisible(false);
}

// O Explorer, ao reiniciar, às vezes recalcula a área de trabalho depois
// de as AppBars já terem sido registradas de novo (ou antes de estar pronto
// para elas): a reserva da moldura sumia e janelas maximizadas ficavam por
// baixo dela. Sem reserva nenhuma no monitor, registra tudo outra vez.
// O contrário também: depois de bloquear e desbloquear a tela sobrava uma
// faixa vazia (~180 px) embaixo das janelas maximizadas; reserva a mais
// numa borda também refaz.
//
// Reserva a mais tem duas origens, e só uma é nossa:
// - AppBars nossas que o Explorer guardou no lugar errado: refazer resolve.
// - Uma barra do Explorer (a principal ou a de outro monitor) reservando a
//   faixa dela mesmo escondida. Ao desbloquear o Windows religa os monitores
//   e o Explorer recria a barra do monitor secundário, que volta reservando.
//   Refazer as AppBars não tira essa faixa: só fazia as janelas maximizadas
//   dançarem a cada conferida. Aqui o que cabe é pedir de novo o autohide.
void TaskbarController::ensureWorkArea()
{
    if (!m_active || m_paused)
        return;
    // A barra do Explorer, escondida mas ainda reservando a faixa dela (o
    // autohide às vezes é ignorado): a nossa AppBar fica do lado de dentro.
    APPBARDATA tray{sizeof(tray)};
    const bool hasTray = taskbar::appBar(ABM_GETTASKBARPOS, &tray) != 0;
    const std::vector<TrayStrip> trays = explorerTrays();
    bool lost = false, excess = false, trayReserve = false;
    for (const Target &t : m_targets) {
        if (t.edges[0] + t.edges[1] + t.edges[2] + t.edges[3] <= 0)
            continue;
        const HMONITOR mon = MonitorFromWindow(t.monitorOf, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(mon, &mi);
        // As AppBars reservam a espessura de cada borda com moldura: uma borda
        // mais perto que isso do monitor perdeu a reserva (o Explorer
        // recalcula a área só com a barra dele, e aí ela nem é igual ao monitor).
        const RECT &w = mi.rcWork, &m = mi.rcMonitor;
        lost = lost || w.left < m.left + t.edges[0] || w.top < m.top + t.edges[1]
                    || w.right > m.right - t.edges[2] || w.bottom > m.bottom - t.edges[3];
        // Máximo esperado em cada borda: a moldura, mais a barra do Explorer
        // se ela está naquela borda deste monitor.
        int most[4] = {t.edges[0], t.edges[1], t.edges[2], t.edges[3]};
        if (hasTray && MonitorFromRect(&tray.rc, MONITOR_DEFAULTTONULL) == mon) {
            for (int i = 0; i < 4; ++i) {
                if (kEdges[i] == tray.uEdge)
                    most[i] += (i % 2 ? tray.rc.bottom - tray.rc.top : tray.rc.right - tray.rc.left);
            }
        }
        // As barras do Explorer neste monitor, pela janela delas (a consulta
        // acima só conhece a principal).
        int trayMost[4] = {0, 0, 0, 0};
        for (const TrayStrip &s : trays) {
            if (MonitorFromWindow(s.hwnd, MONITOR_DEFAULTTONEAREST) != mon)
                continue;
            const int e = stripEdge(s.rect, m);
            trayMost[e] = qMax(trayMost[e], stripThickness(s.rect));
        }
        for (int i = 0; i < 4; ++i)
            most[i] = qMax(most[i], t.edges[i] + trayMost[i]);
        const int got[4] = {int(w.left - m.left), int(w.top - m.top), int(m.right - w.right), int(m.bottom - w.bottom)};
        bool over = false, fromTray = false;
        for (int i = 0; i < 4; ++i) {
            over = over || got[i] > most[i];
            fromTray = fromTray || (got[i] > t.edges[i] && got[i] <= most[i]);
        }
        if ((over && !m_excessRebuilt) || (fromTray && m_trayNudge == NudgeIdle)) {
            qWarning() << "taskbar: reserva a mais na área de trabalho: monitor"
                       << m.left << m.top << m.right << m.bottom << "área" << w.left << w.top << w.right << w.bottom
                       << "moldura" << t.edges[0] << t.edges[1] << t.edges[2] << t.edges[3]
                       << (over ? "(AppBars)" : "(barra do Windows)");
            for (const TrayStrip &s : trays) {
                if (MonitorFromWindow(s.hwnd, MONITOR_DEFAULTTONEAREST) == mon)
                    qWarning() << "taskbar:   barra do Windows" << (s.secondary ? "secundária" : "principal")
                               << s.rect.left << s.rect.top << s.rect.right << s.rect.bottom
                               << (s.visible ? "visível" : "escondida");
            }
        }
        excess = excess || over;
        trayReserve = trayReserve || fromTray;
    }

    // Faixa da barra do Windows: pede o autohide de novo (desligar e ligar
    // faz o Explorer refazer todas as barras), uma vez por desbloqueio.
    if (trayReserve && m_trayNudge == NudgeIdle) {
        m_trayNudge = NudgeSent;
        qWarning() << "taskbar: a barra do Windows voltou a reservar a faixa dela; pedindo o autohide de novo";
        taskbar::setAutoHide(false);
        taskbar::setAutoHide(true);
        taskbar::setVisible(false);
    } else if (!trayReserve && m_trayNudge == NudgeSent) {
        m_trayNudge = NudgeDone;
        qInfo() << "taskbar: a faixa da barra do Windows saiu";
    }

    // Reserva a mais que não sai refazendo as AppBars é de outro app (uma
    // AppBar dele): tenta uma vez só, senão as janelas maximizadas dançavam
    // a cada conferida. Volta a tentar quando a reserva muda de verdade
    // (desbloqueio, monitor ou espessura: ver positionAppBars).
    if (excess && m_excessRebuilt)
        excess = false;
    if (!lost && !excess)
        return;
    if (!excess)
        qWarning() << "taskbar: a área de trabalho perdeu a reserva da moldura; refazendo as AppBars";
    m_explorerTray = nullptr;
    destroyAppBars();
    createAppBars();
    positionAppBars();
    // Depois de posicionar: posicionar zera a marca.
    if (excess)
        m_excessRebuilt = true;
}

void TaskbarController::positionAppBars()
{
    if (m_bars.size() != 4 * m_targets.size())
        return;
    m_placed.resize(m_bars.size(), Placed{{0, 0, 0, 0}, -1});

    // m_bars: quatro por monitor, na ordem de kEdges.
    for (size_t k = 0; k < m_bars.size(); ++k) {
        const Target &target = m_targets[k / 4];
        const UINT edge = kEdges[k % 4];
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromWindow(target.monitorOf, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT m = mi.rcMonitor;
        // Borda sem moldura: a AppBar fica com espessura 0 (não reserva nada).
        const int t = target.edges[k % 4];
        // Nada mudou desde o último SETPOS: não mexe (o Explorer
        // recalcularia a área e as janelas maximizadas dançavam).
        if (m_placed[k].thickness == t && EqualRect(&m_placed[k].monitor, &m))
            continue;
        m_placed[k] = {m, t};
        // A reserva mudou de verdade: a conferida pode refazer de novo.
        // (Só aqui: o Shell reaplica a mesma reserva várias vezes depois de
        // desbloquear, e cada uma liberava mais uma refeita das AppBars.)
        m_excessRebuilt = false;

        taskbar::placeAppBar(m_bars[k], m, edge, t);
    }
}


