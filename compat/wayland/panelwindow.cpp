#include "panelwindow.h"

#include "core/quickshell.h"
#include "reservationhub.h" // zona exclusiva: AppBar com Explorer, área de trabalho sem
#include "shell/taskbar.h" // taskbar::appBar (SHAppBarMessage que chega ao Explorer)
#include "v2/identity.h"   // v2::settings (TAMASHI2_SETTINGS_SCOPE nos testes)

#include <QDebug>
#include <QGuiApplication>
#include <QHash>
#include <QPlatformSurfaceEvent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QScreen>
#include <QTimer>
#include <QtGui/qscreen_platform.h>
#include <QtQuick/private/qquickscreen_p.h>

#include <cmath>
#include <optional>
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>

namespace {

HWND hwndOf(const QWindow *w)
{
    return reinterpret_cast<HWND>(w->winId());
}

// Liga/desliga bits do estilo estendido sem mexer nos outros.
void setExStyle(HWND hwnd, LONG_PTR on, LONG_PTR off)
{
    const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR next = (ex | on) & ~off;
    if (next != ex)
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next);
}

} // namespace

// --- AppBar da zona exclusiva -------------------------------------------------
// Uma AppBar invisível por PanelWindow (a zona exclusiva é do painel; não esconde
// a barra do Windows como o TaskbarController). Os HWNDs ficam salvos em
// QSettings enquanto existem: se o processo cair sem ABM_REMOVE, a reserva
// ficaria presa no Explorer até ele reiniciar; panelAppBars::removeStale()
// (chamada no início do main) desfaz, como o taskbar::restoreFromSettings do v1.
namespace {

const wchar_t kAppBarClass[] = L"TamashiPanelAppBar";

const QString kAppBarsKey = QStringLiteral("panel/appBars");

QList<quintptr> savedAppBars()
{
    QList<quintptr> out;
    for (const QVariant &v : v2::settings().value(kAppBarsKey).toList())
        out << v.value<quintptr>();
    return out;
}

void saveAppBars(const QList<quintptr> &bars)
{
    auto s = v2::settings();
    if (bars.isEmpty()) {
        s.remove(kAppBarsKey);
        return;
    }
    QVariantList list;
    for (quintptr h : bars)
        list << QVariant::fromValue(h);
    s.setValue(kAppBarsKey, list);
}

} // namespace

namespace panelAppBars {

QList<quintptr> saved()
{
    return savedAppBars();
}

int removeStale(int *skipped)
{
    if (skipped)
        *skipped = 0;
    const QList<quintptr> bars = savedAppBars();
    if (bars.isEmpty())
        return 0;
    std::vector<HWND> hwnds;
    for (quintptr h : bars) {
        const HWND hwnd = reinterpret_cast<HWND>(h);
        // ABM_REMOVE só compara o valor do HWND: funciona com a janela já morta.
        // Mas se o valor foi reaproveitado por uma janela viva de outro app, não
        // é nossa: remover tiraria a AppBar dele.
        if (IsWindow(hwnd)) {
            wchar_t cls[64] = {};
            GetClassNameW(hwnd, cls, int(std::size(cls)));
            if (wcscmp(cls, kAppBarClass) != 0) {
                if (skipped)
                    ++*skipped;
                continue;
            }
        }
        hwnds.push_back(hwnd);
    }
    // Barra travada: as que não deu para tirar continuam salvas (próxima limpeza).
    const std::vector<HWND> left = hwnds.empty() ? std::vector<HWND>{} : taskbar::removeAppBars(hwnds);
    QList<quintptr> keep;
    for (HWND h : left)
        keep << reinterpret_cast<quintptr>(h);
    saveAppBars(keep);
    return int(hwnds.size() - left.size());
}

} // namespace panelAppBars

// Backend AppBar do ReservationHub: uma AppBar por reserva, enquanto o Explorer
// roda (sem ele o hub destrói as AppBars e cuida da área de trabalho).
// Atenção: painéis na mesma borda SOMAM aqui (cada AppBar empurra a seguinte
// pelo QUERYPOS), enquanto o backend WorkArea do hub usa a MAIOR espessura da
// borda. Para o Caelestia (uma janela de drawers por borda) dá no mesmo.
namespace {

class AppBarBackend : public v2::IAppBarBackend
{
public:
    AppBarBackend() = default;
    ~AppBarBackend() override { release(); }

    void reserve(const QRect &monitorRect, Qt::Edge qtEdge, int thickness) override
    {
        const RECT monitor{monitorRect.x(), monitorRect.y(), monitorRect.x() + monitorRect.width(),
                           monitorRect.y() + monitorRect.height()};
        UINT edge = ABE_LEFT;
        switch (qtEdge) {
        case Qt::TopEdge: edge = ABE_TOP; break;
        case Qt::RightEdge: edge = ABE_RIGHT; break;
        case Qt::BottomEdge: edge = ABE_BOTTOM; break;
        case Qt::LeftEdge: break;
        }
        if (!m_hwnd && !create())
            return;
        if (m_placed && m_edge == edge && m_thickness == thickness && EqualRect(&m_monitor, &monitor))
            return; // repetir o mesmo SETPOS faz o Explorer mexer nas janelas maximizadas
        m_monitor = monitor;
        m_edge = edge;
        m_thickness = thickness;
        m_placed = true;
        m_lastRect = RECT{}; // mudou a reserva: SETPOS de novo
        place();
    }

    void release()
    {
        if (!m_hwnd)
            return;
        // Barra travada: o ABM_REMOVE não chegou; o HWND fica salvo e a limpeza
        // (removeStale, na volta da barra ou na próxima execução) tira.
        if (taskbar::removeAppBars({m_hwnd}).empty()) {
            QList<quintptr> bars = savedAppBars();
            bars.removeAll(reinterpret_cast<quintptr>(m_hwnd));
            saveAppBars(bars);
        }
        DestroyWindow(m_hwnd);
        m_hwnd = nullptr;
        m_placed = false;
    }

    int setPosCount() const override { return m_setPosCount; }
    HWND hwnd() const { return m_hwnd; }

private:
    static constexpr UINT kCallback = WM_APP + 2;
    static constexpr wchar_t kClass[] = L"TamashiPanelAppBar";

    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        auto *self = reinterpret_cast<AppBarBackend *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self && msg == kCallback && wp == ABN_POSCHANGED) {
            // Outra AppBar (ou a barra do Windows) mudou: reacomoda, mas só manda
            // SETPOS se o lugar mudou de fato — dois painéis na mesma borda
            // ficavam se avisando (cada SETPOS gera ABN_POSCHANGED no outro).
            self->place();
            return 0;
        }
        if (self && msg == taskbarCreated) {
            // Explorer reiniciou: as AppBars somem com ele; registra de novo.
            self->registerBar();
            self->m_lastRect = RECT{};
            self->place();
            return 0;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    bool create()
    {
        static const bool registered = [] {
            WNDCLASSW wc{};
            wc.lpfnWndProc = &AppBarBackend::proc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kClass;
            return RegisterClassW(&wc) != 0;
        }();
        if (!registered)
            return false;
        m_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
        if (!m_hwnd)
            return false;
        SetWindowLongPtrW(m_hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        // Salva antes do ABM_NEW: caindo logo depois, a próxima execução remove.
        QList<quintptr> bars = savedAppBars();
        bars << reinterpret_cast<quintptr>(m_hwnd);
        saveAppBars(bars);
        registerBar();
        return true;
    }

    void registerBar()
    {
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = m_hwnd;
        abd.uCallbackMessage = kCallback;
        if (!taskbar::appBar(ABM_NEW, &abd))
            qWarning() << "PanelWindow: ABM_NEW falhou";
    }

    void place()
    {
        if (!m_hwnd || !m_placed)
            return;
        if (taskbar::placeAppBar(m_hwnd, m_monitor, m_edge, m_thickness, &m_lastRect))
            ++m_setPosCount;
    }

    HWND m_hwnd = nullptr;
    RECT m_monitor{};
    UINT m_edge = ABE_LEFT;
    int m_thickness = 0;
    bool m_placed = false;
    RECT m_lastRect{};
    int m_setPosCount = 0;
};

} // namespace

std::unique_ptr<v2::IAppBarBackend> v2::createWin32AppBarBackend()
{
    return std::make_unique<AppBarBackend>();
}

void v2::removeStaleWin32AppBars()
{
    if (const int n = panelAppBars::removeStale())
        qInfo() << "PanelWindow: AppBars que ficaram com a barra travada removidas:" << n;
}

// --- Máscara de entrada --------------------------------------------------------
// SetWindowRgn (QWindow::setMask) corta o desenho junto com o clique: o scrim e
// as sombras das drawers sumiam fora da região. Aqui a máscara é só de entrada:
// a janela (já WS_EX_LAYERED por ser translúcida) fica WS_EX_TRANSPARENT — o
// clique passa para quem está atrás — enquanto o cursor está fora da região, e
// perde o bit quando ele entra. Um timer só (~60 Hz) para todas as janelas, que
// para quando nenhuma tem máscara parcial; o estilo só muda quando o estado
// dentro/fora vira. WM_NCHITTEST/HTTRANSPARENT não serve: não passa o clique
// para outro processo.
class InputMaskPoller
{
public:
    static InputMaskPoller &instance()
    {
        // Nunca destruído: o QTimer não pode morrer depois do QCoreApplication.
        static auto *poller = new InputMaskPoller;
        return *poller;
    }

    void track(QsWindow *w)
    {
        if (!m_windows.contains(w))
            m_windows << w;
        poll(w);
        if (!m_timer.isActive())
            m_timer.start();
    }

    void untrack(QsWindow *w)
    {
        m_windows.removeAll(w);
        m_windows.removeAll(nullptr);
        if (m_windows.isEmpty())
            m_timer.stop();
    }

    bool isActive() const { return m_timer.isActive(); }
    void setOverride(std::optional<QPoint> p) { m_override = p; }

    void pollAll()
    {
        m_windows.removeAll(nullptr);
        if (m_windows.isEmpty()) {
            m_timer.stop();
            return;
        }
        for (const QPointer<QsWindow> &w : std::as_const(m_windows))
            poll(w);
    }

private:
    InputMaskPoller()
    {
        m_timer.setInterval(16);
        m_timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&m_timer, &QTimer::timeout, [this] { pollAll(); });
    }

    void poll(QsWindow *w)
    {
        if (!w || !w->handle())
            return;
        const HWND hwnd = hwndOf(w);
        POINT pt{};
        if (m_override)
            pt = {m_override->x(), m_override->y()};
        else if (!GetCursorPos(&pt))
            return;
        // Px físicos da tela -> px físicos do cliente -> lógicos da janela.
        ScreenToClient(hwnd, &pt);
        const qreal dpr = w->devicePixelRatio();
        const QPoint local(int(std::floor(pt.x / dpr)), int(std::floor(pt.y / dpr)));
        const bool inside = w->inputRegion().contains(local);
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        const LONG_PTR want = inside ? (ex & ~LONG_PTR(WS_EX_TRANSPARENT)) : (ex | WS_EX_TRANSPARENT);
        if (want != ex)
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, want);
    }

    QTimer m_timer;
    QList<QPointer<QsWindow>> m_windows;
    std::optional<QPoint> m_override;
};

// --- QsWindowAttached ---------------------------------------------------------

QsWindowAttached::QsWindowAttached(QObject *attachee)
    : QObject(attachee)
    , m_attachee(attachee)
{
    if (auto *item = qobject_cast<QQuickItem *>(attachee))
        connect(item, &QQuickItem::windowChanged, this, &QsWindowAttached::windowChanged);
}

QObject *QsWindowAttached::window() const
{
    for (QObject *o = m_attachee; o; o = o->parent()) {
        if (auto *w = qobject_cast<QQuickWindow *>(o))
            return w;
        if (auto *item = qobject_cast<QQuickItem *>(o)) {
            if (item->window())
                return item->window();
        }
    }
    return nullptr;
}

// --- QsWindow -----------------------------------------------------------------

QsWindow::QsWindow(QWindow *parent)
    : QQuickWindowQmlImpl(parent)
    , m_surfaceFormat(new SurfaceFormat(this))
{
    connect(this, &QWindow::widthChanged, this, &QsWindow::scheduleMask);
    connect(this, &QWindow::heightChanged, this, &QsWindow::scheduleMask);
    connect(this, &QWindow::screenChanged, this, [this](QScreen *now) {
        // Sem tela pedida, a referência é a atual; com tela pedida, o relayout
        // devolve a janela para ela (o Qt às vezes a joga em outro monitor).
        if (!m_targetScreen)
            watchScreen(now);
        emit QQuickWindowQmlImpl::screenChanged();
        emit devicePixelRatioChanged();
        scheduleLayout();
    });
    watchScreen(QWindow::screen());
}

QsWindow::~QsWindow()
{
    InputMaskPoller::instance().untrack(this);
}

QsWindowAttached *QsWindow::qmlAttachedProperties(QObject *object)
{
    return new QsWindowAttached(object);
}

bool QsWindow::isNativeWindows()
{
    return QGuiApplication::platformName() == QLatin1String("windows");
}

void QsWindow::classBegin()
{
    QQuickWindowQmlImpl::classBegin();
    // Visível por padrão (Quickshell); um `visible: false` no QML sobrescreve.
    QQuickWindowQmlImpl::setVisible(true);
}

void QsWindow::componentComplete()
{
    m_complete = true;
    // O formato só vale antes de o HWND nascer.
    const bool opaque = m_surfaceFormat->isSet() ? m_surfaceFormat->opaque() : color().alpha() == 255;
    if (!opaque) {
        QSurfaceFormat fmt = format();
        fmt.setAlphaBufferSize(8);
        setFormat(fmt);
    }
    relayout();
    applyMask();
    // Mostra (se visível) com geometria e máscara já certas.
    QQuickWindowQmlImpl::componentComplete();
}

QObject *QsWindow::shellScreen() const
{
    QScreen *screen = QWindow::screen();
    if (!screen)
        return nullptr;
    // O mesmo objeto de Quickshell.screens: o Caelestia compara telas por identidade.
    if (QQmlEngine *engine = qmlEngine(this)) {
        if (auto *qs = engine->singletonInstance<QuickshellGlobal *>("Quickshell", "Quickshell")) {
            for (QQuickScreenInfo *info : qs->screenList()) {
                if (info->wrappedScreen() == screen || info->name() == screen->name())
                    return info;
            }
        }
    }
    return QQuickWindowQmlImpl::screen();
}

void QsWindow::setShellScreen(QObject *object)
{
    QScreen *target = qobject_cast<QScreen *>(object);
    if (auto *info = qobject_cast<QQuickScreenInfo *>(object)) {
        // QQuickScreenInfo != QScreen: casa pelo nome (o wrappedScreen pode ser
        // de um QScreen que já saiu e voltou).
        const QString name = info->name();
        for (QScreen *s : QGuiApplication::screens()) {
            if (s->name() == name) {
                target = s;
                break;
            }
        }
        if (!target)
            target = info->wrappedScreen();
    }
    if (m_targetScreen == target)
        return;
    m_targetScreen = target;
    watchScreen(target);
    if (target && target != QWindow::screen())
        QWindow::setScreen(target);
    scheduleLayout();
    emit QQuickWindowQmlImpl::screenChanged();
}

QScreen *QsWindow::targetScreen() const
{
    if (m_targetScreen)
        return m_targetScreen;
    return QWindow::screen() ? QWindow::screen() : QGuiApplication::primaryScreen();
}

void QsWindow::watchScreen(QScreen *screen)
{
    if (m_watchedScreen == screen)
        return;
    for (const auto &c : std::as_const(m_screenConnections))
        disconnect(c);
    m_screenConnections.clear();
    m_watchedScreen = screen;
    if (!screen)
        return;
    m_screenConnections << connect(screen, &QScreen::geometryChanged, this, &QsWindow::scheduleLayout);
    m_screenConnections << connect(screen, &QScreen::availableGeometryChanged, this, &QsWindow::scheduleLayout);
    m_screenConnections << connect(screen, &QScreen::physicalDotsPerInchChanged, this, &QsWindow::scheduleLayout);
}

void QsWindow::setImplicitWidth(int v)
{
    if (m_implicitWidth == v)
        return;
    m_implicitWidth = v;
    emit implicitWidthChanged();
    scheduleLayout();
}

void QsWindow::setImplicitHeight(int v)
{
    if (m_implicitHeight == v)
        return;
    m_implicitHeight = v;
    emit implicitHeightChanged();
    scheduleLayout();
}

void QsWindow::setMask(Region *mask)
{
    if (m_mask == mask)
        return;
    disconnect(m_maskConnection);
    m_mask = mask;
    if (mask)
        m_maskConnection = connect(mask, &Region::changed, this, &QsWindow::scheduleMask);
    emit maskChanged();
    scheduleMask();
}

QRegion QsWindow::effectiveMask() const
{
    if (!m_mask)
        return {};
    return m_mask->maskFor(QRect(QPoint(0, 0), size()));
}

bool QsWindow::clicksThrough() const
{
    return m_mask && effectiveMask().isEmpty();
}

void QsWindow::scheduleMask()
{
    if (!m_complete || m_maskPending)
        return;
    m_maskPending = true;
    QTimer::singleShot(0, this, [this] {
        m_maskPending = false;
        applyMask();
    });
}

void QsWindow::applyMask()
{
    // Três casos (Quickshell):
    // - sem máscara: a janela inteira recebe clique;
    // - região de área zero: nada recebe clique. QWindow::setMask(QRegion())
    //   tiraria a máscara, então vale a flag WindowTransparentForInput
    //   (WS_EX_LAYERED | WS_EX_TRANSPARENT), que mantém o desenho;
    // - região parcial: só ela recebe clique, pelo InputMaskPoller (o desenho
    //   fora dela continua). Janela nativa sem WS_EX_LAYERED (cor opaca): o bit
    //   transparente não vale nela, então cai no setMask (que corta o desenho).
    const bool through = clicksThrough();
    m_inputRegion = through ? QRegion() : effectiveMask();
    const bool partial = m_mask && !through;

    if (flags().testFlag(Qt::WindowTransparentForInput) != through) {
        setFlag(Qt::WindowTransparentForInput, through);
        applyNative(); // o Qt recalcula o estilo estendido ao trocar as flags
    }

    bool polled = false;
    QRegion clip;
    if (partial && isNativeWindows() && handle()) {
        if (GetWindowLongPtrW(hwndOf(this), GWL_EXSTYLE) & WS_EX_LAYERED)
            polled = true;
        else
            clip = m_inputRegion;
    }
    if (QWindow::mask() != clip)
        QWindow::setMask(clip);

    InputMaskPoller &poller = InputMaskPoller::instance();
    if (polled) {
        poller.track(this);
    } else {
        poller.untrack(this);
        // Saiu do controle do poller: tira o bit que ele pode ter deixado (no
        // caso de área zero o bit é da flag do Qt e fica).
        if (!through && isNativeWindows() && handle())
            setExStyle(hwndOf(this), 0, WS_EX_TRANSPARENT);
    }
}

void QsWindow::setInputCursorOverride(std::optional<QPoint> physical)
{
    InputMaskPoller::instance().setOverride(physical);
}

void QsWindow::pollInputNow()
{
    InputMaskPoller::instance().pollAll();
}

bool QsWindow::isInputPolling()
{
    return InputMaskPoller::instance().isActive();
}

void QsWindow::scheduleLayout()
{
    if (!m_complete || m_layoutPending)
        return;
    m_layoutPending = true;
    QTimer::singleShot(0, this, [this] {
        m_layoutPending = false;
        relayout();
    });
}

bool QsWindow::event(QEvent *e)
{
    const bool handled = QQuickWindowQmlImpl::event(e);
    switch (e->type()) {
    case QEvent::PlatformSurface:
        if (static_cast<QPlatformSurfaceEvent *>(e)->surfaceEventType()
            == QPlatformSurfaceEvent::SurfaceCreated) {
            applyNative();
            // Com o HWND: decide entre poller e setMask (precisa do WS_EX_LAYERED).
            if (m_complete)
                applyMask();
        }
        break;
    case QEvent::Show:
        // O show do Qt reposiciona a janela no z-order: reaplica a camada.
        applyNative();
        break;
    case QEvent::DevicePixelRatioChange:
        emit devicePixelRatioChanged();
        scheduleLayout();
        break;
    default:
        break;
    }
    return handled;
}

bool QsWindow::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType == "windows_generic_MSG" && handleNativeMessage(message, result))
        return true;
    return QQuickWindowQmlImpl::nativeEvent(eventType, message, result);
}

bool QsWindow::handleNativeMessage(void *message, qintptr *)
{
    const auto *msg = static_cast<const MSG *>(message);
    // Resolução, escala ou monitores mudaram: o Qt trata primeiro (WM_DPICHANGED
    // redimensiona pelo retângulo sugerido); a geometria certa vem depois.
    if (msg->message == WM_DISPLAYCHANGE || msg->message == WM_DPICHANGED)
        scheduleLayout();
    return false;
}

// --- PanelWindow --------------------------------------------------------------

namespace {

// Painéis vivos (só a thread da tela mexe).
QList<PanelWindow *> &livePanels()
{
    static QList<PanelWindow *> list;
    return list;
}

HWINEVENTHOOK g_foregroundHook = nullptr;

} // namespace

PanelWindow::PanelWindow(QWindow *parent)
    : QsWindow(parent)
    , m_anchors(new PanelAnchors(this))
    , m_margins(new PanelMargins(this))
{
    connect(m_anchors, &PanelAnchors::changed, this, &PanelWindow::scheduleLayout);
    connect(m_margins, &PanelMargins::changed, this, &PanelWindow::scheduleLayout);
    connect(this, &QWindow::visibleChanged, this, [this](bool visible) {
        scheduleLayout();
        if (visible && m_keyboardFocus != NoFocus)
            QTimer::singleShot(0, this, &PanelWindow::takeKeyboard);
    });
    updateFlags();

    // A borda/barra às vezes ia para trás das janelas (topmost perdido ou outra janela
    // topmost por cima). Como a v1 (shell.cpp): a cada troca de foco os painéis voltam ao
    // topo, e uma checagem por segundo devolve o topmost se ele sumir (2026-11-26).
    livePanels().append(this);
    if (isNativeWindows() && !g_foregroundHook) {
        g_foregroundHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
            [](HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) { PanelWindow::raiseAll(false); }, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        auto *poll = new QTimer(QCoreApplication::instance());
        poll->setInterval(1000);
        QObject::connect(poll, &QTimer::timeout, [] { PanelWindow::raiseAll(true); });
        poll->start();
    }
}

PanelWindow::~PanelWindow()
{
    livePanels().removeAll(this);
    releaseReservation();
}

void PanelWindow::raiseAll(bool onlyIfLost)
{
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    QHash<HWND, PanelWindow *> mine;
    bool anyLost = false;
    for (PanelWindow *p : std::as_const(livePanels())) {
        if (p->m_layer < Top || !p->isVisible() || !p->handle())
            continue;
        const HWND hwnd = hwndOf(p);
        mine.insert(hwnd, p);
        if (!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST)) {
            anyLost = true;
            qWarning().noquote() << "[PanelWindow] perdeu o topmost; restaurando" << p->m_namespace;
        }
    }
    if (mine.isEmpty() || (onlyIfLost && !anyLost))
        return;
    // Ordem Z atual, de cima para baixo; levanta de baixo para cima para não inverter a
    // ordem entre os próprios painéis (borda, barra, popouts).
    QList<HWND> order;
    for (HWND h = GetTopWindow(nullptr); h && order.size() < mine.size(); h = GetWindow(h, GW_HWNDNEXT)) {
        if (mine.contains(h))
            order.append(h);
    }
    for (auto it = order.crbegin(); it != order.crend(); ++it)
        SetWindowPos(*it, HWND_TOPMOST, 0, 0, 0, 0, flags);
}

void PanelWindow::releaseReservation()
{
    if (!m_reservation)
        return;
    // Hub já destruído (fim do app): ele soltou as AppBars ao morrer.
    if (auto *hub = v2::ReservationHub::instance())
        hub->release(m_reservation);
    m_reservation = 0;
}

void PanelWindow::setExclusiveZone(int zone)
{
    // Igual ao Quickshell: definir a zona passa o modo para Normal.
    setExclusionMode(ExclusionMode::Normal);
    if (m_exclusiveZone == zone)
        return;
    m_exclusiveZone = zone;
    emit exclusiveZoneChanged();
    scheduleLayout();
}

void PanelWindow::setExclusionMode(ExclusionMode::Enum mode)
{
    if (m_exclusionMode == mode)
        return;
    m_exclusionMode = mode;
    emit exclusionModeChanged();
    scheduleLayout();
}

void PanelWindow::setLayer(Layer layer)
{
    if (m_layer == layer)
        return;
    m_layer = layer;
    emit layerChanged();
    updateFlags();
    applyZOrder();
}

void PanelWindow::setKeyboardFocus(KeyboardFocus focus)
{
    if (m_keyboardFocus == focus)
        return;
    m_keyboardFocus = focus;
    emit keyboardFocusChanged();
    updateFlags();
    applyNative();
    // OnDemand também: no Hyprland a camada que passa a aceitar teclado (launcher aberto pelo
    // Win, senha do Wi-Fi) já recebe o foco; aqui a pesquisa ficava sem foco até um clique.
    // Na próxima volta do laço: as flags novas (sem WS_EX_NOACTIVATE) já valem.
    if (focus != NoFocus)
        QTimer::singleShot(0, this, &PanelWindow::takeKeyboard);
    else
        giveKeyboardBack();
}

// Tamashi v2 (2026-12-01): ao soltar o teclado o painel continuava sendo a janela da frente
// (agora sem aceitar foco), e tudo o que se digitava ia pra ele: o teclado parecia morto até
// clicar noutra janela. Devolve o foco a quem estava na frente antes, se ainda for o painel.
void PanelWindow::giveKeyboardBack()
{
    const HWND prev = reinterpret_cast<HWND>(m_prevForeground);
    m_prevForeground = 0;
    if (!isNativeWindows() || !handle())
        return;
    const HWND self = hwndOf(this);
    const HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg)
        GetWindowThreadProcessId(fg, &fgPid);
    // Só se a frente ainda é nossa (o usuário pode já ter clicado noutro app).
    if (fg && fg != self && fgPid != GetCurrentProcessId())
        return;
    if (!prev || !IsWindow(prev) || !IsWindowVisible(prev) || IsIconic(prev))
        return;
    // Tamashi v2 (2026-12-07): a janela que ficou noutra área de trabalho (cloaked pelo DWM) não
    // recebe o foco de volta: o SetForegroundWindow fazia o Windows voltar pra área dela. Com um
    // jogo em tela cheia, Win + clique/scroll numa workspace trocava e voltava na hora.
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(prev, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return;
    const DWORD me = GetCurrentThreadId();
    const DWORD prevThread = GetWindowThreadProcessId(prev, nullptr);
    if (prevThread && prevThread != me)
        AttachThreadInput(me, prevThread, TRUE);
    SetForegroundWindow(prev);
    if (prevThread && prevThread != me)
        AttachThreadInput(me, prevThread, FALSE);
}

void PanelWindow::setLayerNamespace(const QString &ns)
{
    if (m_namespace == ns)
        return;
    m_namespace = ns;
    // Vira o título da janela: ajuda a achar cada camada em Spy++/logs.
    setTitle(ns);
    emit namespaceChanged();
}

int PanelWindow::effectiveExclusiveZone(const QRect &rect) const
{
    const LayerGeometry::Edge edge = LayerGeometry::exclusiveEdge(m_anchors->value());
    if (edge == LayerGeometry::Edge::None || m_exclusionMode == ExclusionMode::Ignore)
        return 0;
    const LayerGeometry::Margins m = m_margins->value();
    const bool vertical = edge == LayerGeometry::Edge::Left || edge == LayerGeometry::Edge::Right;
    int zone = 0;
    if (m_exclusionMode == ExclusionMode::Normal)
        zone = m_exclusiveZone;
    else // Auto: o tamanho da janela no eixo da borda
        zone = vertical ? rect.width() : rect.height();
    if (zone <= 0)
        return 0;
    // Como no wlroots: a margem do lado ancorado entra na reserva.
    switch (edge) {
    case LayerGeometry::Edge::Left: return zone + m.left;
    case LayerGeometry::Edge::Top: return zone + m.top;
    case LayerGeometry::Edge::Right: return zone + m.right;
    case LayerGeometry::Edge::Bottom: return zone + m.bottom;
    case LayerGeometry::Edge::None: break;
    }
    return 0;
}

void PanelWindow::componentComplete()
{
    updateFlags();
    // Só reserva: nunca mostra (sem HWND do Qt, sem render); a reserva vale mesmo assim.
    if (m_reserveOnly)
        QQuickWindowQmlImpl::setVisible(false);
    QsWindow::componentComplete();
}

void PanelWindow::relayout()
{
    QScreen *screen = targetScreen();
    if (!screen)
        return;
    const QSize implicit(implicitWidth(), implicitHeight());
    // Ignore e quem reserva zona usam a tela inteira; o resto fica na área livre
    // (fora das AppBars, inclusive das zonas exclusivas dos outros painéis).
    QRect rect = LayerGeometry::compute(screen->geometry(), m_anchors->value(), m_margins->value(), implicit);
    const int zone = effectiveExclusiveZone(rect);
    if (m_exclusionMode != ExclusionMode::Ignore && zone <= 0)
        rect = LayerGeometry::compute(screen->availableGeometry(), m_anchors->value(), m_margins->value(), implicit);

    if (QWindow::screen() != screen)
        QWindow::setScreen(screen);
    if (geometry() != rect)
        setGeometry(rect);

    if (!isNativeWindows())
        return;
    // Zona exclusiva na borda ancorada, pelo ReservationHub (AppBar com o
    // Explorer, área de trabalho própria sem ele), em px físicos do monitor.
    auto *hub = zone > 0 && (isVisible() || m_reserveOnly) ? v2::ReservationHub::instance() : nullptr;
    if (!hub) {
        releaseReservation();
        return;
    }
    Qt::Edge edge = Qt::LeftEdge;
    switch (LayerGeometry::exclusiveEdge(m_anchors->value())) {
    case LayerGeometry::Edge::Top: edge = Qt::TopEdge; break;
    case LayerGeometry::Edge::Right: edge = Qt::RightEdge; break;
    case LayerGeometry::Edge::Bottom: edge = Qt::BottomEdge; break;
    default: break;
    }
    const int thickness = int(std::ceil(zone * screen->devicePixelRatio() - 0.001));
    const QString device = v2::ReservationHub::deviceOf(screen);
    if (m_reservation && (m_reservedDevice != device || m_reservedEdge != edge))
        releaseReservation(); // mudou de monitor ou de borda: reserva nova
    if (!m_reservation) {
        m_reservation = hub->reserve(device, edge, thickness);
        m_reservedDevice = device;
        m_reservedEdge = edge;
    } else {
        hub->update(m_reservation, thickness);
    }
}

void PanelWindow::updateFlags()
{
    Qt::WindowFlags f = Qt::FramelessWindowHint | Qt::Tool | Qt::NoDropShadowWindowHint
                        | (flags() & Qt::WindowTransparentForInput); // essa é da máscara (applyMask)
    if (m_keyboardFocus == NoFocus)
        f |= Qt::WindowDoesNotAcceptFocus;
    f |= m_layer >= Top ? Qt::WindowStaysOnTopHint : Qt::WindowStaysOnBottomHint;
    if (flags() != f) {
        setFlags(f);
        // O Qt recalcula o estilo estendido ao trocar as flags.
        applyNative();
    }
}

void PanelWindow::applyNative()
{
    if (!isNativeWindows() || !handle())
        return;
    const HWND hwnd = hwndOf(this);
    // Fora do Alt+Tab e da barra; sem roubar foco enquanto não pede teclado.
    const LONG_PTR noActivate = m_keyboardFocus == NoFocus ? WS_EX_NOACTIVATE : 0;
    setExStyle(hwnd, WS_EX_TOOLWINDOW | noActivate, WS_EX_APPWINDOW | (noActivate ? 0 : WS_EX_NOACTIVATE));
    applyZOrder();
}

void PanelWindow::applyZOrder()
{
    if (!isNativeWindows() || !handle())
        return;
    const HWND hwnd = hwndOf(this);
    constexpr UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (m_layer >= Top) {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, flags);
    } else {
        // HWND_BOTTOM fica logo acima da janela do desktop (o shell window do
        // Windows é mantido sempre no fundo), isto é, acima do papel de parede.
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, flags);
        SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0, flags);
    }
}

void PanelWindow::takeKeyboard()
{
    if (!isNativeWindows() || !handle() || !isVisible())
        return;
    // Mesmo truque do v1 (Shell::setInteractive): anexar à thread em foco
    // libera o SetForegroundWindow.
    const HWND self = hwndOf(this);
    const HWND fg = GetForegroundWindow();
    const DWORD me = GetCurrentThreadId();
    DWORD fgPid = 0;
    const DWORD fgThread = fg ? GetWindowThreadProcessId(fg, &fgPid) : 0;
    // Guarda o app que estava na frente (não uma janela nossa) para devolver o foco depois.
    if (fg && fg != self && fgPid != GetCurrentProcessId())
        m_prevForeground = reinterpret_cast<quintptr>(fg);
    if (fgThread && fgThread != me)
        AttachThreadInput(me, fgThread, TRUE);
    SetForegroundWindow(self);
    SetFocus(self);
    if (fgThread && fgThread != me)
        AttachThreadInput(me, fgThread, FALSE);
    requestActivate();
}

bool PanelWindow::handleNativeMessage(void *message, qintptr *result)
{
    auto *msg = static_cast<MSG *>(message);
    // Camadas de baixo não sobem: qualquer mudança de z-order volta para o fundo.
    if (msg->message == WM_WINDOWPOSCHANGING && m_layer < Top) {
        auto *pos = reinterpret_cast<WINDOWPOS *>(msg->lParam);
        if (pos && !(pos->flags & SWP_NOZORDER))
            pos->hwndInsertAfter = HWND_BOTTOM;
    }
    return QsWindow::handleNativeMessage(message, result);
}

int PanelWindow::appBarSetPosCount() const
{
    auto *hub = m_reservation ? v2::ReservationHub::instance() : nullptr;
    return hub ? hub->appBarSetPosCount(m_reservation) : 0;
}
