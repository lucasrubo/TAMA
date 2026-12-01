#include "reservationhub.h"

#include "shell/taskbar.h"
#include "v2/system.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QPointer>
#include <QScreen>
#include <QtGui/qscreen_platform.h>

#include <algorithm>
#include <windows.h>

namespace v2 {

namespace {

constexpr int kFirstBackoffMs = 2000;
constexpr int kMaxBackoffMs = 30000;
constexpr int kStableMs = 60000; // área que ficou esse tempo todo: backoff zera

const MonitorWorkArea *findDevice(const QList<MonitorWorkArea> &monitors, const QString &device)
{
    for (const MonitorWorkArea &m : monitors) {
        if (m.device == device)
            return &m;
    }
    return nullptr;
}

// Janela escondida (de topo: as mensagens em broadcast não chegam a janelas
// HWND_MESSAGE) que recebe WM_DISPLAYCHANGE e TaskbarCreated e pede um poll().
const wchar_t kNotifyClass[] = L"Tamashi2ReservationHub";

LRESULT CALLBACK notifyProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (msg == WM_DISPLAYCHANGE || msg == taskbarCreated) {
        // Na fila, nunca dentro do proc (o poll pode mandar SHAppBarMessage).
        if (auto *hub = reinterpret_cast<ReservationHub *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
            QMetaObject::invokeMethod(hub, &ReservationHub::poll, Qt::QueuedConnection);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

ReservationHub::ReservationHub(IWorkAreaSystem *sys, QObject *parent)
    : QObject(parent)
    , m_sys(sys)
{
    if (m_sys && !m_sys->explorerShellRunning())
        m_backend = Backend::WorkArea;
    connect(&m_timer, &QTimer::timeout, this, &ReservationHub::poll);
    m_refresh.setSingleShot(true);
    m_refresh.setInterval(0);
    connect(&m_refresh, &QTimer::timeout, this, &ReservationHub::refresh);
    setPollInterval(1000);
}

ReservationHub::~ReservationHub()
{
    // Saída sem restore explícito: a área ainda é nossa, devolve (nunca com o
    // Explorer de pé: restoreOriginalWorkAreas confere).
    if (m_backend == Backend::WorkArea && !m_suspended)
        restoreOriginalWorkAreas();
    if (m_notifyWindow)
        DestroyWindow(static_cast<HWND>(m_notifyWindow));
    // Antes do sistema próprio: cada AppBar faz ABM_REMOVE ao morrer.
    m_reservations.clear();
}

ReservationHub *ReservationHub::instance()
{
    static QPointer<ReservationHub> hub;
    static bool created = false;
    if (hub)
        return hub;
    // Uma vez só: depois que o app acabou (o hub morre com ele) não renasce.
    if (created || !QCoreApplication::instance())
        return nullptr;
    created = true;
    // Sistema falso (TAMASHI2_SYSTEM): nem SPI_SETWORKAREA nem AppBar de verdade; as
    // reservas só ficam guardadas e a área vai para o log do falso.
    const bool fake = sys::usingFakeSystem();
    auto sys = createProcessWorkAreaSystem();
    auto *h = new ReservationHub(sys.get(), QCoreApplication::instance());
    h->m_ownedSys = std::move(sys);
    if (!fake) {
        h->setAppBarFactory(&createWin32AppBarBackend);
        h->setAppBarHealth(win32AppBarHealth());
        h->enableSystemNotifications();
    }
    hub = h;
    return h;
}

ReservationHub::AppBarHealth ReservationHub::win32AppBarHealth()
{
    AppBarHealth h;
    h.blocked = &taskbar::appBarBlocked;
    h.unblock = &taskbar::clearAppBarBlock;
    h.cleanup = &removeStaleWin32AppBars;
    return h;
}

void ReservationHub::enableSystemNotifications()
{
    static const bool registered = [] {
        WNDCLASSW wc{};
        wc.lpfnWndProc = &notifyProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kNotifyClass;
        return RegisterClassW(&wc) != 0;
    }();
    if (!registered || m_notifyWindow)
        return;
    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kNotifyClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    if (!hwnd)
        return;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    m_notifyWindow = hwnd;
}

void ReservationHub::setPollInterval(int ms)
{
    if (ms <= 0) {
        m_timer.stop();
        return;
    }
    m_timer.start(ms);
}

QString ReservationHub::deviceOf(QScreen *screen)
{
    if (!screen)
        return {};
    if (auto *native = screen->nativeInterface<QNativeInterface::QWindowsScreen>()) {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(native->handle(), &info))
            return QString::fromWCharArray(info.szDevice);
    }
    return screen->name();
}

int ReservationHub::reserve(QScreen *screen, Qt::Edge edge, int thicknessPhysicalPx)
{
    return reserve(deviceOf(screen), edge, thicknessPhysicalPx);
}

int ReservationHub::reserve(const QString &device, Qt::Edge edge, int thicknessPhysicalPx)
{
    const int id = m_nextId++;
    Reservation &r = m_reservations[id];
    r.device = device;
    r.edge = edge;
    r.thickness = thicknessPhysicalPx;
    m_suspended = false;
    resetAttempts();
    if (m_backend == Backend::AppBar) {
        if (m_sys)
            placeAppBar(r, m_sys->monitors());
        checkAppBarHealth();
    } else {
        scheduleRefresh();
    }
    return id;
}

void ReservationHub::update(int id, int thicknessPhysicalPx)
{
    auto it = m_reservations.find(id);
    if (it == m_reservations.end())
        return;
    if (it->second.thickness == thicknessPhysicalPx) {
        // Mesma espessura, mas o monitor pode ter mudado (o painel chama a cada
        // relayout): a AppBar se reacomoda já, como antes; repetir não manda SETPOS.
        if (m_backend == Backend::AppBar && m_sys && !m_suspended) {
            placeAppBar(it->second, m_sys->monitors());
            checkAppBarHealth();
        }
        return;
    }
    it->second.thickness = thicknessPhysicalPx;
    m_suspended = false;
    resetAttempts();
    if (m_backend == Backend::AppBar) {
        if (m_sys)
            placeAppBar(it->second, m_sys->monitors());
        checkAppBarHealth();
    } else {
        scheduleRefresh();
    }
}

void ReservationHub::release(int id)
{
    // A AppBar (se houver) sai com a reserva. Não tira a suspensão: os painéis
    // soltam as reservas ao fechar, depois do restore da saída.
    if (!m_reservations.erase(id))
        return;
    resetAttempts();
    if (m_backend == Backend::WorkArea)
        scheduleRefresh();
    else
        checkAppBarHealth(); // o ABM_REMOVE pode ter travado
}

int ReservationHub::appBarSetPosCount(int id) const
{
    auto it = m_reservations.find(id);
    if (it == m_reservations.end() || !it->second.appBar)
        return 0;
    return it->second.appBar->setPosCount();
}

void ReservationHub::setOriginalWorkAreas(const QList<MonitorWorkArea> &originals)
{
    m_originals = originals;
}

void ReservationHub::restoreOriginalWorkAreas()
{
    if (!m_sys)
        return;
    // Com o Explorer de pé a área é dele (AppBars): SPI_SETWORKAREA brigaria com
    // ele. A única restauração com o Explorer vivo é a da volta dele, no poll().
    // Barra travada (ou chamada de AppBar presa) não é Explorer de pé: a área é nossa.
    if (m_backend == Backend::WorkArea && (appBarsBlocked() || !m_sys->explorerShellRunning()))
        restoreOriginals(m_sys->monitors());
    // Saída: daqui em diante não briga com quem assumir (o Explorer relançado).
    m_suspended = true;
    m_refresh.stop();
    resetAttempts();
}

void ReservationHub::suspend()
{
    m_suspended = true;
    m_refresh.stop();
    resetAttempts();
}

void ReservationHub::poll()
{
    if (!m_sys || m_suspended)
        return;
    const bool explorer = explorerUsable();
    if (explorer && m_backend == Backend::WorkArea)
        enterAppBar();
    else if (!explorer && m_backend == Backend::AppBar)
        enterWorkArea(appBarsBlocked() ? "chamada de AppBar travada" : "sem Explorer (ou barra sem responder)");
    else
        refresh();
}

bool ReservationHub::explorerUsable()
{
    // explorerShellRunning: a barra existe E responde (barra travada = sem Explorer).
    const bool shell = m_sys->explorerShellRunning();
    if (!appBarsBlocked())
        return shell;
    // Com AppBars vivas não limpa nada: primeiro elas saem (enterWorkArea).
    if (!shell || m_backend == Backend::AppBar)
        return false;
    // A barra responde: só volta se nenhuma chamada ficou presa nela.
    if (!m_health.unblock || !m_health.unblock())
        return false;
    // As AppBars que não deu para tirar enquanto travada (todas as nossas já
    // morreram ao passar para a área): ABM_REMOVE agora.
    if (m_health.cleanup)
        m_health.cleanup();
    // A limpeza pode ter travado de novo: aí fica na área (sem trocar duas vezes).
    return !appBarsBlocked();
}

void ReservationHub::enterAppBar()
{
    // O Explorer voltou: devolve as áreas originais e ele volta a calcular,
    // com as nossas reservas de novo como AppBars.
    qInfo("ReservationHub: Explorer de pé, volta às AppBars");
    restoreOriginals(m_sys->monitors());
    resetAttempts();
    m_backend = Backend::AppBar;
    emit backendChanged();
    placeAppBars(m_sys->monitors());
    checkAppBarHealth();
}

void ReservationHub::enterWorkArea(const char *why)
{
    // Ninguém atende AppBar: tira as nossas (o HWND sai da lista salva; com a
    // barra travada o ABM_REMOVE nem sai e o HWND fica para a limpeza) e a área
    // passa a ser nossa.
    qInfo("ReservationHub: %s; a área de trabalho passa a ser do v2", why);
    for (auto &[id, r] : m_reservations)
        r.appBar.reset();
    m_backend = Backend::WorkArea;
    emit backendChanged();
    if (m_sys && !m_suspended)
        applyWorkAreas(m_sys->monitors());
}

void ReservationHub::checkAppBarHealth()
{
    if (m_backend == Backend::AppBar && appBarsBlocked())
        enterWorkArea("barra do Explorer travada numa chamada de AppBar");
}

void ReservationHub::scheduleRefresh()
{
    if (!m_refresh.isActive())
        m_refresh.start();
}

void ReservationHub::refresh()
{
    if (!m_sys || m_suspended)
        return;
    if (m_backend == Backend::AppBar) {
        placeAppBars(m_sys->monitors());
        checkAppBarHealth();
    } else {
        applyWorkAreas(m_sys->monitors());
    }
}

void ReservationHub::placeAppBars(const QList<MonitorWorkArea> &monitors)
{
    for (auto &[id, r] : m_reservations)
        placeAppBar(r, monitors);
}

void ReservationHub::placeAppBar(Reservation &r, const QList<MonitorWorkArea> &monitors)
{
    // Monitor que saiu: a AppBar fica onde estava até o painel mudar de tela.
    const MonitorWorkArea *mon = findDevice(monitors, r.device);
    if (!mon || r.thickness <= 0)
        return;
    if (!r.appBar) {
        if (!m_appBarFactory)
            return;
        r.appBar = m_appBarFactory();
        if (!r.appBar)
            return;
    }
    // Repetir o mesmo pedido não manda SETPOS (a AppBar compara).
    r.appBar->reserve(mon->monitor, r.edge, r.thickness);
}

QMargins ReservationHub::reservedOn(const QString &device) const
{
    // Vários painéis na mesma borda do mesmo monitor: vale a MAIOR espessura, não
    // a soma. No Caelestia são camadas sobrepostas presas à mesma borda (a borda
    // de 10 px fica por baixo da barra de 60), então a área livre começa na mais
    // grossa. Bordas diferentes somam cada uma no seu lado.
    QMargins m;
    for (const auto &[id, r] : m_reservations) {
        if (r.device != device || r.thickness <= 0)
            continue;
        switch (r.edge) {
        case Qt::LeftEdge: m.setLeft(std::max(m.left(), r.thickness)); break;
        case Qt::TopEdge: m.setTop(std::max(m.top(), r.thickness)); break;
        case Qt::RightEdge: m.setRight(std::max(m.right(), r.thickness)); break;
        case Qt::BottomEdge: m.setBottom(std::max(m.bottom(), r.thickness)); break;
        }
    }
    return m;
}

qint64 ReservationHub::now() const
{
    return m_clock ? m_clock() : QDateTime::currentMSecsSinceEpoch();
}

void ReservationHub::snapshotOriginals(const QList<MonitorWorkArea> &monitors)
{
    if (!m_originals.isEmpty() || monitors.isEmpty())
        return;
    qWarning("ReservationHub: sem as áreas originais do takeover; usando a foto de agora"
             " (pode guardar a faixa da barra do Windows)");
    // A foto é tirada já sem o Explorer: a área ainda pode ter as faixas das
    // nossas AppBars. Borda cujo recuo é exatamente a nossa reserva nela: é nossa,
    // desconta. (AppBars empilhadas somam e não batem com o máximo: ficam.)
    for (MonitorWorkArea m : monitors) {
        const QMargins in = workAreaInsets(m.monitor, m.work);
        const QMargins ours = reservedOn(m.device);
        QMargins orig = in;
        if (ours.left() > 0 && in.left() == ours.left())
            orig.setLeft(0);
        if (ours.top() > 0 && in.top() == ours.top())
            orig.setTop(0);
        if (ours.right() > 0 && in.right() == ours.right())
            orig.setRight(0);
        if (ours.bottom() > 0 && in.bottom() == ours.bottom())
            orig.setBottom(0);
        m.work = computeWorkArea(m.monitor, orig);
        m_originals << m;
    }
}

void ReservationHub::applyWorkAreas(const QList<MonitorWorkArea> &monitors)
{
    // Sem originais do TakeoverState: o que estava valendo quando a área passou
    // a ser nossa (menos as nossas faixas) é o que volta depois.
    snapshotOriginals(monitors);
    const qint64 t = now();
    // Todos os monitores: sem a barra do Windows, o de nenhum painel fica inteiro.
    for (const MonitorWorkArea &mon : monitors) {
        const QRect want = computeWorkArea(mon.monitor, reservedOn(mon.device));
        Attempt &a = m_attempts[mon.device];
        if (a.monitor != mon.monitor || a.want != want) {
            // Pedido novo: sem histórico.
            a = Attempt{};
            a.monitor = mon.monitor;
            a.want = want;
        }
        if (want == mon.work)
            continue;
        if (want.isEmpty()) {
            // Reservas maiores que o monitor: nunca manda retângulo vazio.
            if (!a.logged)
                qWarning() << "ReservationHub: reservas maiores que o monitor" << mon.device << mon.monitor;
            a.logged = true;
            continue;
        }
        // O mesmo pedido de novo (falhou, o Windows não o deixou como pedido, ou
        // alguém o desfaz logo depois): só com backoff, senão era um
        // WM_SETTINGCHANGE (e as maximizadas se mexendo) por segundo.
        if (a.at && t - a.at < a.backoffMs)
            continue;
        a.backoffMs = a.backoffMs == 0 ? kFirstBackoffMs : std::min(a.backoffMs * 2, kMaxBackoffMs);
        a.at = t;
        const bool ok = m_sys->setWorkArea(mon.monitor, want);
        bool held = false;
        if (ok) {
            const QList<MonitorWorkArea> after = m_sys->monitors();
            const MonitorWorkArea *readback = findDevice(after, mon.device);
            held = readback && readback->work == want;
        }
        if (held) {
            // Ficou: se a anterior também tinha ficado por um bom tempo (> 60 s),
            // o backoff zera (a próxima mudança de fora, como a de um hotplug,
            // vale na hora); desfeita logo depois várias vezes, ele continua
            // crescendo até 30 s.
            if (!a.heldAt || t - a.heldAt >= kStableMs)
                a.backoffMs = 0;
            a.heldAt = t;
        } else if (!a.logged) {
            if (!ok)
                qWarning() << "ReservationHub: SPI_SETWORKAREA falhou" << mon.device << want;
            else
                qWarning() << "ReservationHub: a área não ficou como pedida" << mon.device << want;
            a.logged = true;
        }
    }
}

void ReservationHub::restoreOriginals(const QList<MonitorWorkArea> &monitors)
{
    for (const MonitorWorkArea &o : std::as_const(m_originals)) {
        const MonitorWorkArea *cur = findDevice(monitors, o.device);
        if (!cur) {
            for (const MonitorWorkArea &m : monitors) {
                if (m.monitor == o.monitor) {
                    cur = &m;
                    break;
                }
            }
        }
        if (!cur)
            continue; // monitor que saiu: não há o que restaurar nele agora
        // Voltou com outra resolução: as mesmas bordas do original no monitor novo.
        const QRect target = cur->monitor == o.monitor
                                 ? o.work
                                 : computeWorkArea(cur->monitor, workAreaInsets(o.monitor, o.work));
        if (target != cur->work)
            m_sys->setWorkArea(cur->monitor, target);
    }
}

} // namespace v2
