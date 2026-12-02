#include "hyprbackend.h"

#include <algorithm>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLoggingCategory>
#include <QMutex>
#include <QPointer>
#include <QtConcurrent/QtConcurrentRun>

#include "v2/hiddenwindows.h"
#include "v2/paths.h"
#include "v2/system.h"

namespace {

QMutex g_testMu;
std::unique_ptr<IWindowSystem> g_testWindows; // consumido pelo próximo HyprBackend
std::unique_ptr<IVirtualDesktopSystem> g_testDesktops; // idem

bool g_tilingAllowed = false;
bool g_ownWorkspacesAllowed = false;
HyprBackend *g_instance = nullptr; // a instância viva (só a thread principal mexe)
QString g_rulesPathForTest;
bool g_testProcess = false;

QString hex0x(quintptr hwnd)
{
    return QStringLiteral("0x") + HyprBackend::addressOf(hwnd);
}

const char *kindName(HyprDispatch::Kind k)
{
    switch (k) {
    case HyprDispatch::Workspace: return "workspace";
    case HyprDispatch::WorkspaceRelative: return "workspace relativo";
    case HyprDispatch::MoveToWorkspace: return "movetoworkspace";
    case HyprDispatch::ToggleFloating: return "togglefloating";
    case HyprDispatch::ToggleSpecial: return "togglespecialworkspace";
    case HyprDispatch::Dpms: return "dpms";
    default: return "desconhecido";
    }
}

} // namespace

HyprBackend::HyprBackend(QObject *parent)
    : QObject(parent)
{
    {
        QMutexLocker l(&g_testMu);
        if (g_testWindows)
            m_sys = shareOnMainThread(std::move(g_testWindows));
    }
    if (!m_sys)
        m_sys = shareOnMainThread(IWindowSystem::create());
    g_instance = this;
    // Fade ao minimizar: recupera o que um Tamashi anterior deixou no meio de um fade, antes da
    // primeira varredura. Vale com o tiling desligado também. Estado ao lado do da opacidade.
    {
        const bool testProc = g_testProcess || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
        QString fadePath;
        if (!g_rulesPathForTest.isEmpty())
            fadePath = QFileInfo(g_rulesPathForTest).absolutePath() + QStringLiteral("/state/fade-state.json");
        else if (!testProc)
            fadePath = QDir(v2::stateDir()).filePath(QStringLiteral("fade-state.json"));
        m_sys->setFadeStatePath(fadePath);
        m_sys->recoverFades(fadePath);
    }
    updateTiling();
    // Partida com takeover: janelas que um Tamashi anterior deixou escondidas voltam antes
    // da primeira varredura (só as que ainda são as mesmas; ISystem confere pid e classe).
    if (g_tilingAllowed && !m_hiddenPath.isEmpty() && QFile::exists(m_hiddenPath)) {
        const std::unique_ptr<v2::ISystem> sys = v2::ISystem::create();
        v2::restoreHiddenWindows(sys.get(), m_hiddenPath);
    }

    // Junta rajadas de eventos: o primeiro arma o timer, os seguintes só esperam por ele
    // (arrastar uma janela ainda atualiza a cada 50 ms, sem ficar parado esperando sossego).
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(kDebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, &HyprBackend::startScan);
    m_slow.setSingleShot(true);
    m_slow.setInterval(kSlowScanMs);
    connect(&m_slow, &QTimer::timeout, this, [this] {
        if (m_inFlight && !m_warnedSlow) {
            m_warnedSlow = true;
            qWarning("[Hyprland] varredura de janelas lenta (> %d ms); a lista segue a anterior até ela voltar",
                     kSlowScanMs);
        }
    });

    m_animTimer.setInterval(16);
    m_stateTimer.setSingleShot(true);
    m_stateTimer.setInterval(400);
    connect(&m_stateTimer, &QTimer::timeout, this, [this] {
        if (m_tiling)
            m_tiling->flushOpacityState();
    });
    connect(&m_animTimer, &QTimer::timeout, this, [this] {
        if (m_tiling)
            m_tiling->tick();
        if (!m_tiling || !m_tiling->animating())
            m_animTimer.stop();
    });

    // Preview do arrasto: onde a janela vai ficar ao soltar (a mesma decisão do soltar). Só
    // depois de o cursor andar um pouco, para um clique na barra de título não piscar nada.
    m_previewTimer.setInterval(30);
    connect(&m_previewTimer, &QTimer::timeout, this, [this] {
        if (!m_tiling) {
            m_previewTimer.stop();
            m_sys->hideDropPreview();
            return;
        }
        const QPoint cur = m_sys->cursorPos();
        if ((cur - m_dragStartCursor).manhattanLength() < 12) {
            m_sys->hideDropPreview();
            return;
        }
        const QRect r = m_tiling->dropPreview(cur); // as outras janelas já abrem espaço (deslizam)
        if (m_tiling->animating() && !m_animTimer.isActive())
            m_animTimer.start();
        if (r.isValid())
            m_sys->showDropPreview(r, m_activeBorder.rgb());
        else
            m_sys->hideDropPreview();
    });

    QPointer<HyprBackend> self(this);
    m_sys->startEvents(
        [self] {
            if (self)
                self->refresh();
        },
        [self](quintptr hwnd, bool started) {
            if (!self || !self->m_tiling)
                return;
            if (started) {
                self->m_tiling->moveSizeStarted(hwnd);
                if (self->m_tiling->isTiled(hwnd)) {
                    self->m_dragStartCursor = self->m_sys->cursorPos();
                    self->m_previewTimer.start();
                }
            } else {
                self->m_previewTimer.stop();
                self->m_sys->hideDropPreview();
                self->m_tiling->moveSizeEnded(hwnd);
                self->refresh();
            }
        });
    m_sys->setFlashHandler([self](quintptr hwnd) {
        if (self)
            self->noteFlash(hwnd);
    });
    startScan();

    // Áreas de trabalho virtuais: até a primeira lista chegar (ou se a API não existir), 1
    // workspace com todas as janelas.
    {
        QMutexLocker l(&g_testMu);
        if (g_testDesktops)
            m_vd = std::move(g_testDesktops);
    }
    if (!m_vd)
        m_vd = IVirtualDesktopSystem::create();
    m_workspaces = {QVariantMap{{QStringLiteral("id"), 1}, {QStringLiteral("name"), QStringLiteral("1")}}};
    m_vdTimeout.setSingleShot(true);
    m_vdTimeout.setInterval(v2::sys::testEnvInt("TAMASHI2_FAKE_VD_TIMEOUT_MS", 1000));
    connect(&m_vdTimeout, &QTimer::timeout, this, [this] {
        m_vdHung = true;
        if (!m_warnedHung) {
            m_warnedHung = true;
            qWarning("[Hyprland] áreas de trabalho virtuais sem resposta (> %d ms); 1 workspace até a API voltar",
                     m_vdTimeout.interval());
        }
        updateWorkspaces();
    });
    m_pendingTimer.setSingleShot(true);
    m_pendingTimer.setInterval(3 * m_vdTimeout.interval());
    connect(&m_pendingTimer, &QTimer::timeout, this, [this] {
        if (m_pendingWorkspace)
            qInfo("[Hyprland] workspace %d não apareceu a tempo; pedido esquecido", m_pendingWorkspace);
        clearPending();
    });
    m_vd->setListener([this](QList<DesktopInfo> desktops, QString current) { applyDesktops(desktops, current); });
    vdJobQueued();
    m_vd->requestRefresh();
}

HyprBackend::~HyprBackend()
{
    if (g_instance == this)
        g_instance = nullptr;
    leaveOwnMode(); // mostra tudo e apaga o arquivo, antes de soltar as janelas do tiling
    if (m_tiling) {
        m_tiling->releaseAll();
        m_tiling.reset();
    }
    if (m_vd) {
        m_vd->setListener(nullptr);
        m_vd.reset();
    }
    if (m_sys)
        m_sys->stopEvents();
}

HyprBackend *HyprBackend::create(QQmlEngine *, QJSEngine *)
{
    return new HyprBackend(nullptr);
}

void HyprBackend::setSystemsForTest(std::unique_ptr<IWindowSystem> windows,
                                    std::unique_ptr<IVirtualDesktopSystem> desktops)
{
    markWindowSystemTestProcess();
    markVirtualDesktopTestProcess();
    g_testProcess = true;
    QMutexLocker l(&g_testMu);
    g_testWindows = std::move(windows);
    g_testDesktops = std::move(desktops);
}

void HyprBackend::setTilingAllowed(bool on)
{
    g_tilingAllowed = on;
    if (g_instance) {
        g_instance->updateTiling();
        g_instance->refresh();
    }
}

void HyprBackend::setOwnWorkspacesAllowed(bool on)
{
    g_ownWorkspacesAllowed = on;
    if (g_instance) {
        g_instance->updateTiling();
        g_instance->refresh();
    }
}

void HyprBackend::setTilingRulesPathForTest(const QString &path)
{
    g_rulesPathForTest = path;
}

void HyprBackend::setTilingActiveBorder(const QColor &c)
{
    if (!c.isValid() || c == m_activeBorder)
        return; // Binding ainda sem valor: não pinta de preto
    m_activeBorder = c;
    pushTilingColors();
    emit tilingColorsChanged();
}

void HyprBackend::setTilingInactiveBorder(const QColor &c)
{
    if (!c.isValid() || c == m_inactiveBorder)
        return;
    m_inactiveBorder = c;
    pushTilingColors();
    emit tilingColorsChanged();
}

void HyprBackend::pushTilingColors()
{
    if (m_tiling && m_activeBorder.isValid() && m_inactiveBorder.isValid())
        m_tiling->setColors(m_activeBorder.rgb(), m_inactiveBorder.rgb());
}

// Liga/desliga o gerenciador conforme (permitido pelo takeover) e (`enabled` no arquivo).
// O TilingRules (e o arquivo) só existem com o tiling permitido; num processo de teste sem
// caminho de teste as regras são as padrão em memória.
void HyprBackend::updateTiling()
{
    if (!g_tilingAllowed) {
        leaveOwnMode(); // antes do releaseAll: as janelas voltam antes de o tiling soltá-las
        if (m_tiling) {
            m_tiling->releaseAll();
            m_tiling.reset();
        }
        m_rules.reset();
        return;
    }
    const bool testProcess = g_testProcess || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
    if (!m_rules && (!testProcess || !g_rulesPathForTest.isEmpty())) {
        m_rules = std::make_unique<TilingRules>(g_rulesPathForTest.isEmpty() ? tilingRulesPath() : g_rulesPathForTest);
        connect(m_rules.get(), &TilingRules::changed, this, [this] {
            updateTiling();
            refresh();
        });
    }
    // Arquivo das janelas escondidas pelas áreas próprias: ao lado do estado (<pasta das
    // regras>/state em teste; v2::stateDir() de verdade). Teste sem caminho: sem arquivo.
    if (!g_rulesPathForTest.isEmpty())
        m_hiddenPath = v2::hiddenWindowsPath(QFileInfo(g_rulesPathForTest).absolutePath() + QStringLiteral("/state"));
    else if (!testProcess)
        m_hiddenPath = v2::hiddenWindowsPath(v2::stateDir());
    else
        m_hiddenPath.clear();
    const TilingRulesData data = m_rules ? m_rules->data() : defaultTilingRules();
    if (!data.enabled) {
        if (m_tiling) {
            m_tiling->releaseAll();
            m_tiling.reset();
        }
        return;
    }
    if (m_tiling) {
        m_tiling->setRules(data);
        return;
    }
    // Estado da opacidade ao lado do arquivo de regras (<pasta>/state/tiling-opacity.json); sem
    // arquivo de regras (teste sem caminho) não há estado em disco.
    const QString statePath = m_rules ? QFileInfo(m_rules->path()).absolutePath() + QStringLiteral("/state/tiling-opacity.json")
                                      : QString();
    m_tiling = std::make_unique<TilingManager>(m_sys, data, statePath);
    m_tiling->setStateScheduler([this] {
        if (!m_stateTimer.isActive())
            m_stateTimer.start();
    });
    pushTilingColors();
}

void HyprBackend::kickAnimation()
{
    if (m_tiling && m_tiling->animating() && !m_animTimer.isActive())
        m_animTimer.start();
}

void HyprBackend::minimizeLater(const QList<quintptr> &hwnds)
{
    if (hwnds.isEmpty())
        return;
    QList<WindowInfo> infos;
    for (quintptr h : hwnds)
        for (const WindowInfo &w : std::as_const(m_last))
            if (w.hwnd == h)
                infos << w;
    // Já avisa o tiling: animação em curso nessas janelas para antes do minimizar de fato.
    if (m_tiling)
        for (const WindowInfo &w : infos)
            m_tiling->noteMinimizing(w.hwnd);
    std::shared_ptr<IWindowSystem> sys = m_sys;
    QTimer::singleShot(0, this, [this, sys, infos] {
        for (const WindowInfo &w : infos)
            sys->minimize(w);
        refresh();
    });
}

// Uma janela começou a piscar: só vale se ela está na lista e não é a em foco.
void HyprBackend::noteFlash(quintptr hwnd)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    qInfo("[Flash] 0x%llx (%s)%s", qulonglong(hwnd), hwnd == m_active ? "em foco" : "fundo",
          now < m_flashQuietUntil ? " ignorado: troca de área" : "");
    if (now < m_flashQuietUntil)
        return;
    if (!hwnd || hwnd == m_active || m_flashing.contains(hwnd))
        return;
    const bool known = std::any_of(m_last.cbegin(), m_last.cend(), [hwnd](const WindowInfo &w) { return w.hwnd == hwnd; });
    if (!known)
        return;
    m_flashing.insert(hwnd);
    refresh();
}

// Para de piscar quem ganhou o foco ou fechou.
void HyprBackend::pruneFlashing(const QHash<quintptr, int> &index, quintptr active)
{
    m_flashing.removeIf([&](quintptr h) { return h == active || !index.contains(h); });
}

QVariantList HyprBackend::buildWindows() const
{
    QVariantList windows;
    windows.reserve(m_last.size());
    int nextHistory = int(m_focusHistory.size());
    for (const WindowInfo &w : m_last) {
        int history = int(m_focusHistory.indexOf(w.hwnd));
        if (history < 0)
            history = nextHistory++;
        windows << QVariantMap{
            {QStringLiteral("address"), addressOf(w.hwnd)},
            {QStringLiteral("title"), w.title},
            {QStringLiteral("class"), w.cls},
            {QStringLiteral("initialClass"), w.cls},
            {QStringLiteral("initialTitle"), m_initialTitle.value(w.hwnd)},
            {QStringLiteral("pid"), qint64(w.pid)},
            {QStringLiteral("at"), QVariantList{w.rect.x(), w.rect.y()}},
            {QStringLiteral("size"), QVariantList{w.rect.width(), w.rect.height()}},
            {QStringLiteral("monitor"), w.monitor},
            {QStringLiteral("workspace"), workspaceOfWindow(w)},
            {QStringLiteral("fullscreen"), w.fullscreen ? 2 : 0},
            {QStringLiteral("floating"), !m_tiling || !m_tiling->isTiled(w.hwnd)},
            {QStringLiteral("pinned"), w.topmost},
            {QStringLiteral("mapped"), true},
            {QStringLiteral("hidden"), w.minimized},
            {QStringLiteral("xwayland"), false},
            {QStringLiteral("tags"), QVariantList{}},
            {QStringLiteral("focusHistoryID"), history},
            {QStringLiteral("flashing"), m_flashing.contains(w.hwnd)},
        };
    }
    return windows;
}

bool HyprBackend::ownMode() const
{
    return g_tilingAllowed && g_ownWorkspacesAllowed && !m_vdAvailable;
}

int HyprBackend::workspaceOfWindow(const WindowInfo &w) const
{
    if (ownMode())
        return qMax(1, m_own.workspaceOf(w.hwnd));
    return workspaceOfDesktop(w.desktopId);
}

int HyprBackend::workspaceOfDesktop(const QString &desktopId) const
{
    if (!desktopsUsable() || desktopId.isEmpty())
        return m_activeWorkspace;
    for (int i = 0; i < m_desktops.size(); ++i)
        if (m_desktops.at(i).id.compare(desktopId, Qt::CaseInsensitive) == 0)
            return i + 1;
    return m_activeWorkspace;
}

void HyprBackend::vdJobQueued()
{
    ++m_vdOutstanding;
    if (!m_vdTimeout.isActive())
        m_vdTimeout.start();
}

void HyprBackend::applyDesktops(const QList<DesktopInfo> &desktops, const QString &current)
{
    // Toda resposta prova que a thread do sistema anda. Uma mudança espontânea (registro)
    // também desconta um trabalho: no pior caso o próximo travamento é notado um trabalho
    // depois.
    m_vdOutstanding = qMax(0, m_vdOutstanding - 1);
    if (m_vdOutstanding > 0)
        m_vdTimeout.start();
    else
        m_vdTimeout.stop();
    if (m_vdHung) {
        m_vdHung = false;
        qInfo("[Hyprland] áreas de trabalho virtuais responderam de novo");
    }
    m_vdAvailable = m_vd->available();
    if (m_vdAvailable)
        leaveOwnMode(); // a API do Windows existe: as áreas dela valem, nada fica escondido
    m_desktops = desktops;
    const bool desktopChanged = current != m_currentDesktop;
    m_currentDesktop = current;
    updateWorkspaces();
    finishPending();
    if (desktopChanged)
        refresh(); // a área nova precisa do layout dela
}

void HyprBackend::clearPending()
{
    m_pendingWorkspace = 0;
    m_pendingMove = 0;
    m_createTarget = 0;
    m_pendingTimer.stop();
}

void HyprBackend::finishPending()
{
    if (!m_pendingWorkspace)
        return;
    if (!desktopsUsable() || m_desktops.size() < m_pendingWorkspace) {
        // Todos os trabalhos responderam e a área não apareceu (criação falhou): esquece,
        // para uma lista posterior não disparar um switch/move surpresa de um HWND velho.
        if (m_vdOutstanding == 0)
            clearPending();
        return;
    }
    const QString id = m_desktops.at(m_pendingWorkspace - 1).id;
    const quintptr move = m_pendingMove;
    clearPending();
    if (move) {
        vdJobQueued();
        m_vd->moveWindow(move, id);
    }
    vdJobQueued();
    m_vd->switchTo(id);
}

void HyprBackend::updateWorkspaces()
{
    QVariantList workspaces;
    int active = 1;
    if (ownMode()) {
        for (int id : m_own.existing())
            workspaces << QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("name"), QString::number(id)}};
        active = m_own.current();
    } else if (desktopsUsable()) {
        for (int i = 0; i < m_desktops.size(); ++i) {
            const DesktopInfo &d = m_desktops.at(i);
            workspaces << QVariantMap{{QStringLiteral("id"), i + 1},
                                      {QStringLiteral("name"), d.name.isEmpty() ? QString::number(i + 1) : d.name}};
            if (d.id.compare(m_currentDesktop, Qt::CaseInsensitive) == 0)
                active = i + 1;
        }
    } else {
        workspaces << QVariantMap{{QStringLiteral("id"), 1}, {QStringLiteral("name"), QStringLiteral("1")}};
    }
    const bool wsDiffer = workspaces != m_workspaces;
    const bool activeDiffer = active != m_activeWorkspace;
    m_workspaces = workspaces;
    m_activeWorkspace = active;
    if (activeDiffer)
        m_flashQuietUntil = QDateTime::currentMSecsSinceEpoch() + 8000;
    const QVariantList windows = buildWindows();
    const bool windowsDiffer = windows != m_windows;
    m_windows = windows;

    if (wsDiffer)
        emit workspacesChanged();
    if (activeDiffer)
        emit activeWorkspaceChanged();
    if (windowsDiffer)
        emit windowsChanged();
    if (activeDiffer)
        emit rawEvent(QStringLiteral("workspace"), QString::number(active));
}

bool HyprBackend::dispatchOwn(const HyprDispatch &d, const QString &request)
{
    WsSwitch sw;
    if (d.kind == HyprDispatch::WorkspaceRelative) {
        // Relativo preso em 1..kMax (a área nova nasce vazia e vira a atual).
        sw = m_own.switchTo(qBound(1, m_own.current() + d.number, TamashiWorkspaces::kMax));
    } else {
        const int n = d.number;
        if (n < 1 || n > TamashiWorkspaces::kMax) {
            if (!m_warnedCap) {
                m_warnedCap = true;
                qWarning("[Hyprland] workspace fora de 1..%d, ignorado: %s", TamashiWorkspaces::kMax, qPrintable(request));
            }
            return false;
        }
        if (d.kind == HyprDispatch::MoveToWorkspace) {
            const quintptr move = d.window ? d.window : m_active;
            bool known = false;
            for (const WindowInfo &x : std::as_const(m_last))
                if (x.hwnd == move)
                    known = true;
            // Só janela da última varredura, nunca do próprio v2 nem da área de trabalho.
            if (!move || !known || m_sys->isOwnWindow(move) || m_sys->isDesktopWindow(move))
                return false;
            sw = m_own.moveWindow(move, n);
        } else {
            sw = m_own.switchTo(n);
        }
    }
    if (!sw.hide.isEmpty() || !sw.show.isEmpty() || sw.focus)
        runOwnSwitch(sw);
    else
        QTimer::singleShot(0, this, [this] { updateWorkspaces(); }); // área vazia criada/atual
    return true;
}

// O modelo já mudou; a ação sai numa volta posterior do laço (o foco de outra janela pode
// fechar o popout cujo handler chamou o dispatch). Ordem: arquivo (write-ahead, com tudo
// o que ficará escondido) → hide/show → foco → setShellHidden → varredura.
void HyprBackend::runOwnSwitch(const WsSwitch &sw)
{
    m_flashQuietUntil = QDateTime::currentMSecsSinceEpoch() + 8000;
    const auto infoOf = [this](quintptr h, WindowInfo *out) {
        for (const WindowInfo &w : std::as_const(m_last))
            if (w.hwnd == h) {
                *out = w;
                return true;
            }
        return false;
    };
    QList<WindowInfo> hide, show;
    for (quintptr h : sw.hide) {
        WindowInfo w;
        if (infoOf(h, &w))
            hide << w;
    }
    for (quintptr h : sw.show) {
        WindowInfo w;
        if (infoOf(h, &w))
            show << w;
    }
    WindowInfo focus;
    // Foco: a última focada da área, se não estiver minimizada (foco numa minimizada o Windows
    // recusa/restaura); senão a primeira não minimizada que volta. Nenhuma: sem foco.
    bool hasFocus = false;
    if (sw.focus) {
        QList<quintptr> order{sw.focus};
        order << sw.show;
        for (quintptr h : std::as_const(order)) {
            WindowInfo w;
            if (infoOf(h, &w) && !w.minimized) {
                focus = w;
                hasFocus = true;
                break;
            }
        }
    }
    const QSet<quintptr> hiddenAfter = m_own.hidden();
    ++m_ownPending;
    const int gen = m_ownGen;
    std::shared_ptr<IWindowSystem> sys = m_sys;
    QTimer::singleShot(0, this, [this, sys, hide, show, focus, hasFocus, hiddenAfter, gen] {
        --m_ownPending;
        if (!ownMode() || gen != m_ownGen)
            return; // saiu do modo no meio: leaveOwnMode já mostrou tudo (e nada mais esconde)
        const bool written = writeHiddenFile(hiddenAfter);
        if (!written)
            qWarning("[Hyprland] não consegui gravar hidden-windows.json; as janelas não serão escondidas");
        if (written)
            for (const WindowInfo &w : hide)
                sys->hide(w);
        if (written && !hide.isEmpty())
            m_ownHideAt = QDateTime::currentMSecsSinceEpoch();
        QSet<quintptr> shown;
        for (const WindowInfo &w : show) {
            sys->show(w);
            shown.insert(w.hwnd);
        }
        // Carência: o show é assíncrono e a janela ainda não está visível quando a varredura
        // chega. Fica no conjunto "escondida" um pouco, senão a varredura a daria por fechada.
        m_graceShown.unite(shown);
        m_shellHiddenNow = hiddenAfter;
        applyShellHidden();
        // O foco espera o show assíncrono acabar (ainda() recusa janela invisível).
        if (hasFocus)
            QTimer::singleShot(kFocusDelayMs, this, [this, sys, focus, gen] {
                if (gen == m_ownGen && ownMode())
                    sys->focus(focus);
            });
        if (!shown.isEmpty())
            QTimer::singleShot(kShowGraceMs, this, [this, shown, gen] {
                if (gen != m_ownGen)
                    return;
                m_graceShown.subtract(shown);
                applyShellHidden();
                refresh();
            });
        ++m_ownEpoch; // varreduras que começaram antes não valem mais
        updateWorkspaces();
        refresh();
    });
}

// Janela que escondemos (está numa área que não é a atual) mas aparece visível na varredura,
// passada a carência do hide assíncrono: o próprio app se mostrou (ícone da bandeja,
// notificação). Antes ela ficava visível com o modelo achando que estava escondida: o tiling a
// pulava (place ignora as escondidas) e a troca de área não a escondia (seguia em todas).
// Agora ela vem pra área atual.
void HyprBackend::adoptSelfShown(const QList<WindowInfo> &list)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    bool adopted = false, waiting = false;
    for (const WindowInfo &w : list) {
        const int ws = m_own.workspaceOf(w.hwnd);
        if (w.shellHidden || ws == 0 || ws == m_own.current() || m_graceShown.contains(w.hwnd))
            continue;
        if (now - m_ownHideAt < kHideGraceMs) {
            waiting = true; // pode ser o hide que ainda não aconteceu
            continue;
        }
        qInfo("[Hyprland] 0x%llx (%s) apareceu sozinha estando na área %d: vem pra área %d", qulonglong(w.hwnd),
              qPrintable(w.cls), ws, m_own.current());
        m_own.moveWindow(w.hwnd, m_own.current());
        adopted = true;
    }
    if (adopted) {
        m_shellHiddenNow = m_own.hidden();
        applyShellHidden();
        writeHiddenFile(m_shellHiddenNow);
    }
    if (waiting)
        QTimer::singleShot(kHideGraceMs, this, [this] { refresh(); });
}

void HyprBackend::applyShellHidden()
{
    if (m_sys)
        m_sys->setShellHidden(m_shellHiddenNow | m_graceShown);
}

// Grava a lista (formato de v2/hiddenwindows.h) com as janelas de `hidden` que a última
// varredura conhece. Sem caminho (teste): não faz nada.
bool HyprBackend::writeHiddenFile(const QSet<quintptr> &hidden)
{
    if (m_hiddenPath.isEmpty())
        return true;
    QList<v2::HiddenWindow> list;
    QSet<quintptr> written;
    for (const WindowInfo &w : std::as_const(m_last))
        if (hidden.contains(w.hwnd)) {
            list << v2::HiddenWindow{w.hwnd, w.pid, w.windowClass};
            written.insert(w.hwnd);
        }
    QDir().mkpath(QFileInfo(m_hiddenPath).absolutePath());
    if (!v2::writeHiddenWindows(m_hiddenPath, list))
        return false;
    m_fileHidden = written;
    return true;
}

// Janela escondida que fechou sai do arquivo (só encolhe; nunca com troca pendente, que
// ainda vai esconder o que o arquivo cita).
void HyprBackend::syncHiddenFile()
{
    if (m_hiddenPath.isEmpty() || m_ownPending > 0)
        return;
    const QSet<quintptr> cur = m_own.hidden();
    if (cur == m_fileHidden)
        return;
    QSet<quintptr> extra = cur;
    extra.subtract(m_fileHidden);
    if (!extra.isEmpty() || m_fileHidden.isEmpty())
        return;
    writeHiddenFile(cur);
}

// Mostra tudo o que as áreas próprias esconderam, apaga o arquivo e zera o modelo. O modelo
// pode ter mudado no dispatch sem o hide/show físico ter rodado ainda (singleShot): o que
// mostrar é a união do modelo, do arquivo, da carência e do que a varredura marcou escondido.
void HyprBackend::leaveOwnMode()
{
    ++m_ownGen; // trocas enfileiradas ainda não rodaram: não valem mais (não escondem depois)
    QSet<quintptr> toShow = m_own.hidden();
    toShow.unite(m_fileHidden);
    toShow.unite(m_graceShown);
    toShow.unite(m_shellHiddenNow);
    for (const WindowInfo &w : std::as_const(m_last))
        if (w.shellHidden)
            toShow.insert(w.hwnd);
    if (toShow.isEmpty()) {
        m_own = TamashiWorkspaces();
        m_ownFirstScan = true;
        return;
    }
    if (m_sys) {
        for (const WindowInfo &w : std::as_const(m_last))
            if (toShow.contains(w.hwnd))
                m_sys->show(w);
        m_sys->setShellHidden({});
    }
    if (!m_hiddenPath.isEmpty())
        v2::writeHiddenWindows(m_hiddenPath, {}); // lista vazia apaga o arquivo
    m_fileHidden.clear();
    m_graceShown.clear();
    m_shellHiddenNow.clear();
    m_own = TamashiWorkspaces();
    m_ownFirstScan = true;
}

bool HyprBackend::dispatchWorkspace(const HyprDispatch &d, const QString &request)
{
    if (ownMode())
        return dispatchOwn(d, request);
    if (!desktopsUsable()) {
        warnOnce(d.kind, request);
        return false;
    }
    const int count = int(m_desktops.size());
    if (d.kind == HyprDispatch::WorkspaceRelative) {
        // Relativo nunca cria: limita a 1..count.
        const int target = qBound(1, m_activeWorkspace + d.number, count);
        if (target != m_activeWorkspace) {
            vdJobQueued();
            m_vd->switchTo(m_desktops.at(target - 1).id);
        }
        return true;
    }

    const int n = d.number;
    if (n < 1 || n > kMaxWorkspaces) {
        if (!m_warnedCap) {
            m_warnedCap = true;
            qWarning("[Hyprland] workspace fora de 1..%d, ignorado: %s", kMaxWorkspaces, qPrintable(request));
        }
        return false;
    }
    quintptr move = 0;
    if (d.kind == HyprDispatch::MoveToWorkspace) {
        if (!m_vd->canCreate()) {
            warnKey(QStringLiteral("readonly"), request);
            return false; // MoveViewToDesktop só em build conferido
        }
        move = d.window ? d.window : m_active;
        bool known = false;
        for (const WindowInfo &x : std::as_const(m_last))
            if (x.hwnd == move)
                known = true;
        // Só janela da última varredura, nunca do próprio v2 nem da área de trabalho.
        if (!move || !known || m_sys->isOwnWindow(move) || m_sys->isDesktopWindow(move))
            return false;
    }
    if (n <= count) {
        clearPending(); // um pedido novo vence o anterior ainda pendente
        const QString id = m_desktops.at(n - 1).id;
        if (move) {
            vdJobQueued();
            m_vd->moveWindow(move, id);
        }
        vdJobQueued();
        m_vd->switchTo(id); // o Hyprland segue a janela movida
        return true;
    }
    if (!m_vd->canCreate()) {
        warnKey(QStringLiteral("readonly"), request);
        return false; // CreateDesktop só em build conferido
    }
    // Cria até haver n (alvo total); o switch (e o move) sai quando a lista nova chegar. Um
    // pedido com alvo igual ou menor que o já em andamento só atualiza o destino.
    m_pendingWorkspace = n;
    m_pendingMove = move;
    m_pendingTimer.start();
    if (n > m_createTarget) {
        m_createTarget = n;
        vdJobQueued();
        m_vd->createDesktops(n);
    }
    return true;
}

void HyprBackend::refresh()
{
    if (!m_debounce.isActive())
        m_debounce.start();
}

void HyprBackend::startScan()
{
    if (m_inFlight) {
        m_pending = true; // uma só ao fim da que está rodando
        return;
    }
    m_inFlight = true;
    m_pending = false;
    m_scanEpoch = m_ownEpoch;
    m_slow.start();
    // A thread de trabalho segura o sistema: o backend pode morrer antes dela acabar.
    std::shared_ptr<IWindowSystem> sys = m_sys;
    auto *watcher = new QFutureWatcher<QList<WindowInfo>>(this);
    connect(watcher, &QFutureWatcher<QList<WindowInfo>>::finished, this, [this, watcher] {
        const QList<WindowInfo> list = watcher->result();
        watcher->deleteLater();
        m_inFlight = false;
        m_slow.stop();
        // Uma troca de área rodou durante a varredura: ela pode ter pego janelas no meio do
        // hide/show (e tomaria escondida por fechada). Descarta e varre de novo.
        if (ownMode() && m_scanEpoch != m_ownEpoch) {
            startScan();
            return;
        }
        applySnapshot(list);
        if (m_pending)
            startScan();
    });
    watcher->setFuture(QtConcurrent::run([sys] { return sys->snapshot(); }));
}

void HyprBackend::applySnapshot(const QList<WindowInfo> &raw)
{
    // Janelas do próprio v2 e da área de trabalho nunca entram, mesmo que o sistema as mande.
    QList<WindowInfo> list;
    QHash<quintptr, int> index;
    for (const WindowInfo &w : raw) {
        if (!w.hwnd || index.contains(w.hwnd) || m_sys->isOwnWindow(w.hwnd) || m_sys->isDesktopWindow(w.hwnd))
            continue;
        index.insert(w.hwnd, int(list.size()));
        list << w;
    }
    // Áreas próprias: janela nova entra na área atual (as da 1ª varredura, na 1); a área
    // de cada uma vira o "desktopId" `ws:<N>` que o tiling usa como chave.
    const bool own = ownMode();
    if (own) {
        QList<quintptr> present;
        present.reserve(list.size());
        for (const WindowInfo &w : std::as_const(list))
            present << w.hwnd;
        m_own.sync(present, m_ownFirstScan);
        m_ownFirstScan = false;
        adoptSelfShown(list);
        for (WindowInfo &w : list)
            w.desktopId = QStringLiteral("ws:%1").arg(qMax(1, m_own.workspaceOf(w.hwnd)));
    }

    QHash<quintptr, int> oldIndex;
    for (int i = 0; i < m_last.size(); ++i)
        oldIndex.insert(m_last.at(i).hwnd, i);

    // Ativa.
    const quintptr fg = m_sys->foreground();
    quintptr active = 0;
    if (fg && index.contains(fg))
        active = fg;
    else if (fg && m_sys->isDesktopWindow(fg))
        active = 0;
    else if (m_active && index.contains(m_active))
        active = m_active; // foco no v2, num diálogo/ferramenta ou em nada: mantém o último app
    if (active) {
        m_focusHistory.removeAll(active);
        m_focusHistory.prepend(active);
        if (own)
            m_own.noteFocus(active);
    }
    m_focusHistory.removeIf([&](quintptr h) { return !index.contains(h); });
    pruneFlashing(index, active);

    // Títulos iniciais.
    for (auto it = m_initialTitle.begin(); it != m_initialTitle.end();)
        it = index.contains(it.key()) ? std::next(it) : m_initialTitle.erase(it);
    for (const WindowInfo &w : list)
        if (!m_initialTitle.contains(w.hwnd))
            m_initialTitle.insert(w.hwnd, w.title);

    const QList<WindowInfo> previous = m_last;
    m_last = list;
    // Gerenciador de janelas: antes de montar a lista (o campo `floating` depende dele).
    if (m_tiling) {
        const QString current = own ? QStringLiteral("ws:%1").arg(m_own.current()) : m_currentDesktop;
        minimizeLater(m_tiling->apply(list, current, active));
    }
    kickAnimation();
    if (own) {
        syncHiddenFile();
        updateWorkspaces(); // áreas do modelo + lista de janelas com a área de cada uma
    }
    const QVariantList windows = buildWindows();
    const bool windowsDiffer = windows != m_windows;
    m_windows = windows;
    const quintptr oldActive = m_active;
    m_active = active;
    m_activeAddress = active ? addressOf(active) : QString();

    if (windowsDiffer)
        emit windowsChanged();
    if (oldActive != active)
        emit activeAddressChanged();

    // Eventos crus do IPC do Hyprland, depois do estado novo.
    for (const WindowInfo &w : list)
        if (!oldIndex.contains(w.hwnd))
            emit rawEvent(QStringLiteral("openwindow"),
                          QStringLiteral("%1,%2,%3,%4")
                              .arg(addressOf(w.hwnd))
                              .arg(workspaceOfWindow(w))
                              .arg(w.cls, w.title));
    for (const WindowInfo &w : previous)
        if (!index.contains(w.hwnd))
            emit rawEvent(QStringLiteral("closewindow"), addressOf(w.hwnd));
    if (oldActive != active) {
        const WindowInfo *a = active ? &list.at(index.value(active)) : nullptr;
        emit rawEvent(QStringLiteral("activewindow"),
                      a ? QStringLiteral("%1,%2").arg(a->cls, a->title) : QStringLiteral(","));
    }
    emit snapshotApplied();
}

void HyprBackend::warnKey(const QString &key, const QString &request)
{
    if (m_warnedKeys.contains(key))
        return;
    m_warnedKeys.insert(key);
    if (key == QLatin1String("readonly"))
        qWarning("[Hyprland] criar áreas e mover janelas recusado neste build do Windows (layout não conferido); "
                 "ignorado: %s",
                 qPrintable(request));
}

void HyprBackend::warnOnce(HyprDispatch::Kind kind, const QString &request)
{
    if (m_warnedKinds.contains(int(kind)))
        return;
    m_warnedKinds.insert(int(kind));
    qWarning("[Hyprland] dispatch sem suporte no Windows (%s), ignorado: %s", kindName(kind), qPrintable(request));
}

bool HyprBackend::dispatch(const QString &request)
{
    const HyprDispatch d = parseDispatch(request);
    switch (d.kind) {
    case HyprDispatch::FocusWindow:
    case HyprDispatch::KillWindow:
    case HyprDispatch::MinimizeWindow:
    case HyprDispatch::Pin: {
        // Só o pin aceita "sem endereço = ativa"; focus/kill exigem o endereço (o parser já
        // recusa o vazio).
        const quintptr hwnd = d.window ? d.window : (d.kind == HyprDispatch::Pin ? m_active : 0);
        const WindowInfo *w = nullptr;
        for (const WindowInfo &x : std::as_const(m_last))
            if (x.hwnd == hwnd)
                w = &x;
        // Só janela da última varredura, nunca do próprio v2 nem da área de trabalho.
        if (!hwnd || !w || m_sys->isOwnWindow(hwnd) || m_sys->isDesktopWindow(hwnd))
            return false;
        const HyprDispatch::Kind kind = d.kind;
        const bool topmost = !w->topmost;
        const WindowInfo snap = *w; // o sistema confere de novo que o HWND ainda é ela
        // Numa volta posterior do laço: focar outra janela desativa a nossa (WM_ACTIVATE
        // síncrono), o que pode fechar o popout cujo handler chamou o dispatch.
        std::shared_ptr<IWindowSystem> sys = m_sys;
        if (kind == HyprDispatch::MinimizeWindow && m_tiling)
            m_tiling->noteMinimizing(snap.hwnd);
        QTimer::singleShot(0, this, [this, sys, kind, snap, topmost] {
            if (kind == HyprDispatch::FocusWindow)
                sys->focus(snap);
            else if (kind == HyprDispatch::KillWindow)
                sys->close(snap);
            else if (kind == HyprDispatch::MinimizeWindow) {
                sys->minimize(snap);
                refresh();
            }
            else {
                sys->setTopmost(snap, topmost);
                refresh(); // o topmost não gera WinEvent
            }
        });
        return true;
    }
    case HyprDispatch::ToggleFloating:
    case HyprDispatch::FocusAlone: {
        if (!m_tiling)
            return false; // tiling desligado: sem aviso
        const quintptr hwnd = d.window ? d.window : (d.kind == HyprDispatch::ToggleFloating ? m_active : 0);
        const WindowInfo *w = nullptr;
        for (const WindowInfo &x : std::as_const(m_last))
            if (x.hwnd == hwnd)
                w = &x;
        if (!hwnd || !w || m_sys->isOwnWindow(hwnd) || m_sys->isDesktopWindow(hwnd))
            return false;
        const bool alone = d.kind == HyprDispatch::FocusAlone;
        const WindowInfo snap = *w;
        std::shared_ptr<IWindowSystem> sys = m_sys;
        // Numa volta posterior do laço (focar/minimizar mexe em outras janelas).
        QTimer::singleShot(0, this, [this, sys, hwnd, snap, alone] {
            if (!m_tiling)
                return;
            if (!alone) {
                m_tiling->toggleFloating(hwnd);
                kickAnimation();
            } else {
                // Minimizada não está na árvore: as outras são as encaixadas da área/monitor dela.
                const QList<quintptr> others = m_tiling->isTiled(hwnd)
                    ? m_tiling->focusAlone(hwnd)
                    : m_tiling->tiledOn(snap.desktopId, snap.monitor);
                sys->focus(snap);
                minimizeLater(others);
            }
            refresh();
        });
        return true;
    }
    case HyprDispatch::MoveWindow: {
        // Win+seta: a janela ativa encaixada troca com a vizinha naquela direção. Fora do tiling
        // (solta, tiling desligado, nenhuma ativa) a seta volta pro Windows: encaixe nativo.
        if (!m_tiling || !m_active || !m_tiling->isTiled(m_active)) {
            m_sys->forwardWinArrow(qBound(0, d.number, 3));
            return true;
        }
        static const DropSide dirs[] = {DropSide::Left, DropSide::Right, DropSide::Top, DropSide::Bottom};
        const bool moved = m_tiling->moveDirection(m_active, dirs[qBound(0, d.number, 3)]);
        if (moved)
            kickAnimation();
        return moved;
    }
    case HyprDispatch::Workspace:
    case HyprDispatch::WorkspaceRelative:
    case HyprDispatch::MoveToWorkspace:
        return dispatchWorkspace(d, request);
    default:
        warnOnce(d.kind, request);
        return false;
    }
}
