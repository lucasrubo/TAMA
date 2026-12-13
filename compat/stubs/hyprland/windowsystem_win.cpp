// IWindowSystem real: EnumWindows + traços (DWM, estilos) na thread de trabalho, WinEvent
// fora de contexto na thread principal (o callback só avisa), foco/fechar/fixar sem
// mensagem síncrona para outro processo. Nenhum teste constrói esta classe.
#include "windowsystem.h"

#include "io/launchsystem.h"
#include "wayland/screenshotsystem.h"
#include "windows/appwindows.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QGuiApplication>
#include <QHash>
#include <QMutex>
#include <QPainter>
#include <QPen>
#include <QRasterWindow>
#include <QSurfaceFormat>
#include <QMutexLocker>
#include <QScreen>
#include <QSet>
#include <QTimer>
#include <QVariantAnimation>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <cwchar>
#include <vector>

#include <windows.h>
#include <dwmapi.h>
#include <shobjidl.h>

namespace {

void hideMinimizedStub(HWND hwnd); // definida mais abaixo

struct ScreenRect
{
    QString name;
    QRect phys; // px físicos (origem do Qt, tamanho pela escala)
};

// Cache da varredura: HWND + pid + classe de janela (HWND reaproveitado por outro processo
// ou outra janela muda a chave).
struct CacheKey
{
    quintptr hwnd;
    quint32 pid;
    QString windowClass;
    bool operator==(const CacheKey &o) const { return hwnd == o.hwnd && pid == o.pid && windowClass == o.windowClass; }
};
size_t qHash(const CacheKey &k, size_t seed = 0)
{
    return qHashMulti(seed, k.hwnd, k.pid, k.windowClass);
}
struct CacheValue
{
    QString exePath;
    QString cls;
    bool elevated = false; // processo elevado e o v2 não
};

// Valores do dwmapi.h do Windows 11 (SDKs antigos não os têm).
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_COLOR_DEFAULT
#define DWMWA_COLOR_DEFAULT 0xFFFFFFFF
#endif
#ifndef DWMWA_TRANSITIONS_FORCEDISABLED
#define DWMWA_TRANSITIONS_FORCEDISABLED 3
#endif
constexpr int kCornerDefault = 0;
constexpr int kCornerRound = 2;

// O token do processo é elevado? (UAC; false se não dá para ler.)
bool tokenElevated(HANDLE process)
{
    HANDLE tok = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &tok))
        return GetLastError() == ERROR_ACCESS_DENIED; // só um processo mais privilegiado nos nega o token
    TOKEN_ELEVATION e{};
    DWORD len = 0;
    const bool ok = GetTokenInformation(tok, TokenElevation, &e, sizeof(e), &len) && e.TokenIsElevated;
    CloseHandle(tok);
    return ok;
}

// O processo `pid` é elevado e o v2 não? Sem acesso ao processo (negado) conta como elevado:
// só um processo mais privilegiado nos nega isso.
bool targetElevated(DWORD pid, bool selfElevated)
{
    if (selfElevated || !pid)
        return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p)
        return GetLastError() == ERROR_ACCESS_DENIED;
    const bool e = tokenElevated(p);
    CloseHandle(p);
    return e;
}

// Os exes que o Windows conhece como jogo (a Game Bar os registra quando o jogo abre):
// HKCU\System\GameConfigStore\Children\<guid>, valor MatchedExeFullPath.
QSet<QString> readGameExes()
{
    QSet<QString> out;
    HKEY root = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &root) != ERROR_SUCCESS)
        return out;
    wchar_t name[256];
    for (DWORD i = 0;; ++i) {
        DWORD nameLen = 256;
        if (RegEnumKeyExW(root, i, name, &nameLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;
        wchar_t path[1024] = {};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(root, name, L"MatchedExeFullPath", RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS
            && path[0])
            out.insert(gameExeKey(QString::fromWCharArray(path)));
    }
    RegCloseKey(root);
    return out;
}

// ---- Fade por overlay ----
// A janela de verdade nunca fica translúcida (alpha de layered não age em Chromium/Electron/
// WinUI): o Tamashi põe uma janela própria, topmost e transparente pra entrada, com uma
// imagem da região, e é ela que some (1 -> 0 em 150 ms, ease-out 1-(1-t)^3).
class FadeOverlayWindow : public QRasterWindow
{
public:
    explicit FadeOverlayWindow(const QImage &img, std::function<void()> firstPaint)
        : m_img(img), m_firstPaint(std::move(firstPaint))
    {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput
                 | Qt::WindowDoesNotAcceptFocus);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawImage(QRect(QPoint(0, 0), size()), m_img);
        if (m_firstPaint) {
            // Depois da volta do laço (o quadro já foi entregue ao DWM).
            auto cb = std::move(m_firstPaint);
            m_firstPaint = nullptr;
            QTimer::singleShot(0, QCoreApplication::instance(), cb);
        }
    }

private:
    QImage m_img;
    std::function<void()> m_firstPaint;
};

// ---- Preview do arrasto do tiling ----
// Onde a janela arrastada vai ficar ao soltar: retângulo arredondado translúcido na cor da
// borda ativa, topmost e transparente pra entrada (como o FadeOverlayWindow).
class DropPreviewWindow : public QRasterWindow
{
public:
    DropPreviewWindow()
    {
        setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowTransparentForInput
                 | Qt::WindowDoesNotAcceptFocus);
        QSurfaceFormat f = format();
        f.setAlphaBufferSize(8);
        setFormat(f);
    }
    void setColor(QRgb c)
    {
        if (m_color == c)
            return;
        m_color = c;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(QRect(QPoint(0, 0), size()), Qt::transparent);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
        p.setRenderHint(QPainter::Antialiasing);
        // Só marca o espaço que as outras janelas abriram: fundo bem leve e contorno.
        QColor fill = QColor::fromRgb(m_color);
        fill.setAlpha(28);
        QColor edge = QColor::fromRgb(m_color);
        edge.setAlpha(200);
        const QRectF r = QRectF(QPoint(0, 0), size()).adjusted(1.5, 1.5, -1.5, -1.5);
        p.setPen(QPen(edge, 2));
        p.setBrush(fill);
        p.drawRoundedRect(r, 8, 8);
    }

private:
    QRgb m_color = 0xff89b4fa;
};

// Retângulo físico (px) -> lógico do Qt, pela tela que o contém (a origem do Qt é a física).
bool physicalToLogical(const QRect &phys, QRect &logical, qreal &dpr)
{
    QScreen *best = nullptr;
    for (QScreen *s : QGuiApplication::screens()) {
        const QRect g = s->geometry();
        const qreal d = s->devicePixelRatio();
        const QRect sp(g.topLeft(), QSize(qRound(g.width() * d), qRound(g.height() * d)));
        if (sp.contains(phys.center())) {
            best = s;
            break;
        }
    }
    if (!best)
        best = QGuiApplication::primaryScreen();
    if (!best)
        return false;
    dpr = best->devicePixelRatio();
    const QPoint o = best->geometry().topLeft();
    logical = QRect(o + QPoint(qRound((phys.x() - o.x()) / dpr), qRound((phys.y() - o.y()) / dpr)),
                    QSize(qRound(phys.width() / dpr), qRound(phys.height() / dpr)));
    return logical.isValid();
}

// Um fade em curso: overlay (pode não haver: sem captura), espera da janela mudar de estado
// (sonda de 10 ms, até 500 ms) e animação. Auto-destrói e chama `onEnd` no fim.
class FadeJob : public QObject
{
public:
    // minimizing: a animação roda já e o fim vem quando a janela fica iconic e a animação acaba;
    // restaurando: a animação espera a janela sair de iconic.
    //
    // Ordem (rodada de 25/11: o overlay aparecia DEPOIS da janela já ter voltado, e não havia
    // fade nenhum pra ver): 1) overlay na tela (primeiro paint + DwmFlush); 2) só então
    // `action` (SW_MINIMIZE, ou SW_RESTORE + foco); 3) a janela chega ao estado (sonda de 10 ms,
    // até 500 ms); 4) restaurando, mais kAppPaintMs pro app se redesenhar por baixo;
    // 5) a animação. Sem overlay (sem captura), `action` roda na hora.
    static constexpr int kAppPaintMs = 80;
    FadeJob(HWND hwnd, bool minimizing, const QImage &img, const QRect &physRect, std::function<void()> action,
            std::function<void(HWND)> onEnd)
        : m_hwnd(hwnd), m_minimizing(minimizing), m_action(std::move(action)), m_onEnd(std::move(onEnd))
    {
        m_clock.start();
        QRect logical;
        qreal dpr = 1;
        if (!img.isNull() && physicalToLogical(physRect, logical, dpr)) {
            QImage copy = img;
            copy.setDevicePixelRatio(dpr);
            m_win = new FadeOverlayWindow(copy, [this] { overlayOnScreen(); });
            m_win->setGeometry(logical);
            m_win->setOpacity(1.0);
            m_win->show();
            m_anim = new QVariantAnimation(this);
            m_anim->setDuration(150);
            m_anim->setEasingCurve(QEasingCurve::OutCubic); // = 1-(1-t)^3
            m_anim->setStartValue(1.0);
            m_anim->setEndValue(0.0);
            connect(m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
                if (m_win)
                    m_win->setOpacity(v.toReal());
            });
            connect(m_anim, &QVariantAnimation::finished, this, [this] {
                m_animDone = true;
                destroyOverlay();
                tryFinish();
            });
        } else {
            m_animDone = true;
        }
        connect(&m_poll, &QTimer::timeout, this, [this] { pollTick(); });
        if (!m_win)
            runAction();
        else // overlay que nunca desenha (falha do Qt): não segura a janela mais que 300 ms
            QTimer::singleShot(300, this, [this] { runAction(); });
    }
    ~FadeJob() override { destroyOverlay(); }
    bool hasOverlay() const { return m_win != nullptr; }

private:
    void overlayOnScreen()
    {
        DwmFlush(); // espera o DWM compor o quadro com o overlay
        m_overlayMs = int(m_clock.elapsed());
        runAction();
    }
    void runAction()
    {
        if (m_actionDone)
            return;
        m_actionDone = true;
        if (m_action)
            m_action();
        m_poll.start(10);
    }
    void startAnim()
    {
        qInfo("[Hyprland] fade 0x%llx: overlay na tela em %d ms, janela pronta em %d ms",
              qulonglong(reinterpret_cast<quintptr>(m_hwnd)), m_overlayMs, int(m_clock.elapsed()));
        if (m_anim)
            m_anim->start();
    }
    void destroyOverlay()
    {
        if (m_win) {
            m_win->hide();
            m_win->deleteLater();
            m_win = nullptr;
        }
    }
    void pollTick()
    {
        ++m_ticks;
        const bool reached = !IsWindow(m_hwnd) || bool(IsIconic(m_hwnd)) == m_minimizing;
        if (!reached && m_ticks < 50)
            return;
        m_poll.stop();
        m_pollDone = true;
        if (m_minimizing)
            startAnim();
        else
            QTimer::singleShot(kAppPaintMs, this, [this] { startAnim(); });
        tryFinish();
    }
    void tryFinish()
    {
        if (!m_pollDone || !m_animDone || m_finished)
            return;
        m_finished = true;
        if (m_onEnd)
            m_onEnd(m_hwnd); // TRANSITIONS de volta + tira do arquivo de estado
        deleteLater();
    }

    HWND m_hwnd;
    bool m_minimizing;
    std::function<void()> m_action;
    std::function<void(HWND)> m_onEnd;
    QElapsedTimer m_clock;
    int m_overlayMs = -1;
    bool m_actionDone = false;
    FadeOverlayWindow *m_win = nullptr;
    QVariantAnimation *m_anim = nullptr;
    QTimer m_poll;
    int m_ticks = 0;
    bool m_pollDone = false, m_animDone = false, m_finished = false;
};

// O Windows só deixa trocar o foco quem recebeu a última entrada; anexar à thread da janela
// em foco empresta essa permissão.
// Janelas que o próprio v2 acabou de mexer (foco, mostrar, esconder, restaurar). Quando o
// Windows nega o foco, ele mesmo faz o botão da janela piscar na barra: isso não é um pedido
// de atenção do app, então o aviso de "piscando" é ignorado por um tempo depois do toque.
// Última mudança de foco no sistema (EVENT_SYSTEM_FOREGROUND). Trocar de área (ou o Windows
// negar um foco) faz o sistema piscar botões logo depois da mudança de foco; um pedido de
// atenção de verdade não depende disso. O Tamashi 1 não tinha áreas, então não via isto.
std::atomic<qint64> g_lastForegroundMs{0};
constexpr qint64 kFocusQuietMs = 3000;

// Por processo, não por janela: o app que reaparece tenta pegar o foco sozinho e o Windows,
// ao negar, pisca o botão de outra janela do mesmo app (que o v2 nunca tocou).
QMutex g_touchMu;
QHash<DWORD, qint64> g_touched;
constexpr qint64 kOwnTouchQuietMs = 8000;

DWORD pidOf(HWND hwnd)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    return pid;
}

void noteOwnTouch(HWND hwnd)
{
    const DWORD pid = pidOf(hwnd);
    if (!pid)
        return;
    QMutexLocker l(&g_touchMu);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (g_touched.size() > 64)
        g_touched.removeIf([now](auto it) { return now - it.value() > kOwnTouchQuietMs; });
    g_touched.insert(pid, now);
}

bool recentlyTouchedByUs(HWND hwnd)
{
    const DWORD pid = pidOf(hwnd);
    QMutexLocker l(&g_touchMu);
    const auto it = g_touched.constFind(pid);
    return it != g_touched.constEnd() && QDateTime::currentMSecsSinceEpoch() - it.value() < kOwnTouchQuietMs;
}

// Apps que piscam o botão sem pedir atenção ao usuário: a Área de Trabalho Remota (mstsc)
// repassa o que acontece na sessão remota e pisca o tempo todo.
bool flashIsNoise(HWND hwnd)
{
    static const wchar_t *const kNoisy[] = {L"mstsc.exe", L"msrdc.exe"};
    const DWORD pid = pidOf(hwnd);
    HANDLE proc = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    if (!proc)
        return false;
    wchar_t path[MAX_PATH] = {};
    DWORD len = MAX_PATH;
    const bool ok = QueryFullProcessImageNameW(proc, 0, path, &len);
    CloseHandle(proc);
    if (!ok)
        return false;
    const wchar_t *name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    for (const wchar_t *n : kNoisy)
        if (_wcsicmp(name, n) == 0)
            return true;
    return false;
}

void bringToFront(HWND hwnd)
{
    noteOwnTouch(hwnd);
    if (SetForegroundWindow(hwnd))
        return;
    const DWORD me = GetCurrentThreadId();
    const DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
    const bool attach = fg && fg != me && AttachThreadInput(me, fg, TRUE);
    SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
    if (attach)
        AttachThreadInput(me, fg, FALSE);
}

class WinWindowSystem;
WinWindowSystem *s_hookOwner = nullptr;

class WinWindowSystem : public IWindowSystem
{
public:
    WinWindowSystem()
    {
        updateScreens();
        // As telas só são lidas na thread principal; a varredura usa a cópia.
        if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
            // Tela que chega depois (RDP conectando, desbloqueio reenumerando os monitores) também
            // precisa avisar quando muda de resolução/escala; antes só as do início avisavam e a
            // cópia ficava com o tamanho velho (janela caía no monitor errado ou em nenhum).
            const auto watch = [this](QScreen *s) {
                QObject::connect(s, &QScreen::geometryChanged, &m_ctx, [this] { updateScreens(); });
                QObject::connect(s, &QScreen::physicalDotsPerInchChanged, &m_ctx, [this] { updateScreens(); });
            };
            QObject::connect(app, &QGuiApplication::screenAdded, &m_ctx, [this, watch](QScreen *s) {
                watch(s);
                updateScreens();
            });
            QObject::connect(app, &QGuiApplication::screenRemoved, &m_ctx, [this] { updateScreens(); });
            for (QScreen *s : QGuiApplication::screens())
                watch(s);
        }
    }
    ~WinWindowSystem() override
    {
        stopEvents();
        if (m_flashWnd) {
            DeregisterShellHookWindow(m_flashWnd);
            DestroyWindow(m_flashWnd);
        }
        stopOpacityWorker();
        // Fade por overlay em curso: devolve o TRANSITIONS das janelas. E, se o worker não terminou
        // (app travado), o que o arquivo de estado lista.
        QString path;
        bool done;
        {
            std::lock_guard<std::mutex> l(m_op->mu);
            path = m_op->fadePath;
            done = m_op->done || !m_op->started;
        }
        if ((!done || !m_fades.empty()) && !path.isEmpty())
            recoverFadesFile(path);
    }

    QList<WindowInfo> snapshot() override;
    quintptr foreground() override { return reinterpret_cast<quintptr>(GetForegroundWindow()); }
    bool isOwnWindow(quintptr h) override
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(reinterpret_cast<HWND>(h), &pid);
        return pid && pid == GetCurrentProcessId();
    }
    bool isDesktopWindow(quintptr h) override
    {
        wchar_t cls[64] = {};
        GetClassNameW(reinterpret_cast<HWND>(h), cls, 64);
        return wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0;
    }
    void startEvents(std::function<void()> changed, std::function<void(quintptr, bool)> moveSize = {}) override;
    void stopEvents() override;
    void setFlashHandler(std::function<void(quintptr)> handler) override;
    void focus(const WindowInfo &w) override;
    void close(const WindowInfo &w) override
    {
        if (still(w))
            PostMessageW(reinterpret_cast<HWND>(w.hwnd), WM_CLOSE, 0, 0);
    }
    // Some com um fade de overlay (thread principal): captura a região, cobre com uma janela
    // do v2, minimiza na hora (sem a animação do DWM) e some com o overlay.
    void minimize(const WindowInfo &w) override
    {
        if (!still(w)) {
            logFade(w, true, QStringLiteral("pulado: a janela mudou desde a varredura"));
            return;
        }
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        if (IsIconic(hwnd)) {
            logFade(w, true, QStringLiteral("pulado: já minimizada"));
            return;
        }
        RECT fb{};
        QImage img;
        QRect rect;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &fb, sizeof(fb)))) {
            rect = QRect(fb.left, fb.top, fb.right - fb.left, fb.bottom - fb.top);
            if (rect.isValid())
                img = IScreenshotSystem::instance().capture(rect);
        }
        startFade(w, true, img, rect, [hwnd] { ShowWindowAsync(hwnd, SW_MINIMIZE); });
    }
    void setTopmost(const WindowInfo &w, bool on) override
    {
        if (still(w))
            SetWindowPos(reinterpret_cast<HWND>(w.hwnd), on ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
    }

    bool place(const WindowInfo &w, const QRect &visible) override
    {
        {
            // Escondida pelo Tamashi: nada a posicionar (e não é recusa).
            QMutexLocker l(&m_hiddenMu);
            if (m_hidden.contains(w.hwnd))
                return true;
        }
        if (!still(w))
            return false;
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        // Minimizada (ou minimizando): um SetWindowPos a arrastaria pro canto como uma tirinha.
        // Não faz nada e não conta como recusa.
        if (IsIconic(hwnd))
            return true;
        RECT wr{};
        if (!GetWindowRect(hwnd, &wr))
            return false;
        RECT fb{};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &fb, sizeof(fb))))
            fb = wr;
        const QRect outer = outerRectFor(visible, QRect(wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top),
                                         QRect(fb.left, fb.top, fb.right - fb.left, fb.bottom - fb.top));
        // Assíncrono: não espera a janela do outro processo.
        return SetWindowPos(hwnd, nullptr, outer.x(), outer.y(), outer.width(), outer.height(),
                            SWP_ASYNCWINDOWPOS | SWP_NOZORDER | SWP_NOACTIVATE)
            != 0;
    }
    void setFrame(const WindowInfo &w, QRgb border) override
    {
        if (!still(w))
            return;
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        const int corner = kCornerRound;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        // COLORREF é 0x00BBGGRR; QRgb é 0xAARRGGBB.
        const COLORREF c = RGB(qRed(border), qGreen(border), qBlue(border));
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &c, sizeof(c));
    }
    void resetFrame(const WindowInfo &w) override
    {
        if (!still(w))
            return;
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        const int corner = kCornerDefault;
        DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
        const COLORREF c = DWMWA_COLOR_DEFAULT;
        DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &c, sizeof(c));
    }
    void restore(const WindowInfo &w) override
    {
        if (!still(w))
            return;
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        noteOwnTouch(hwnd);
        // SW_SHOWNOACTIVATE pode não tirar do estado maximizado: SW_RESTORE tira.
        ShowWindowAsync(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_SHOWNOACTIVATE);
    }
    // Áreas próprias: ShowWindowAsync nunca espera o outro processo. Mostrar aceita a janela
    // invisível (é a que o próprio v2 escondeu), mas ainda confere pid e classe.
    void hide(const WindowInfo &w) override
    {
        if (!still(w))
            return;
        noteOwnTouch(reinterpret_cast<HWND>(w.hwnd));
        ShowWindowAsync(reinterpret_cast<HWND>(w.hwnd), SW_HIDE);
    }
    void show(const WindowInfo &w) override
    {
        if (!still(w, true))
            return;
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        const bool minimized = w.minimized || IsIconic(hwnd);
        noteOwnTouch(hwnd);
        ShowWindowAsync(hwnd, minimized ? SW_SHOWMINNOACTIVE : SW_SHOWNA);
        // Sem o Explorer, a minimizada reaparece como tirinha no canto: manda pra fora da tela.
        if (minimized)
            QTimer::singleShot(150, QCoreApplication::instance(), [hwnd] { hideMinimizedStub(hwnd); });
    }
    void setShellHidden(const QSet<quintptr> &hwnds) override
    {
        QMutexLocker l(&m_hiddenMu);
        m_hidden = hwnds;
    }
    // Só enfileira (thread principal); quem mexe na janela é a thread de opacidade.
    void setOpacity(const WindowInfo &w, quint8 alpha) override { enqueue({w, alpha, OpJob::Opacity, {}}); }
    void setFadeStatePath(const QString &path) override
    {
        std::lock_guard<std::mutex> l(m_op->mu);
        m_op->fadePath = path;
    }
    void recoverFades(const QString &path) override
    {
        if (path.isEmpty())
            return;
        enqueue({WindowInfo{}, 0, OpJob::Recover, path});
    }
    // Espera (até ~1 s) a fila de opacidade esvaziar; devolve as janelas que não voltaram a 255.
    QList<quintptr> settleOpacity() override
    {
        std::unique_lock<std::mutex> l(m_op->mu);
        if (m_op->started)
            m_op->cv.wait_for(l, std::chrono::seconds(1), [&] { return m_op->done || (m_op->queue.empty() && !m_op->busy); });
        QList<quintptr> out;
        for (quintptr h : m_op->unrestored)
            out << h;
        return out;
    }
    QRect workArea(const QString &monitor) override
    {
        QRect phys;
        {
            QMutexLocker l(&m_screensMu);
            for (const ScreenRect &s : std::as_const(m_screens))
                if (s.name == monitor)
                    phys = s.phys;
        }
        if (!phys.isValid())
            return {};
        const POINT pt{phys.center().x(), phys.center().y()};
        MONITORINFO mi{sizeof(mi)};
        if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONULL), &mi))
            return {};
        return QRect(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);
    }
    QPoint cursorPos() override
    {
        POINT p{};
        GetCursorPos(&p);
        return QPoint(p.x, p.y);
    }
    QString monitorAt(const QPoint &p) override
    {
        QMutexLocker l(&m_screensMu);
        for (const ScreenRect &s : std::as_const(m_screens))
            if (s.phys.contains(p))
                return s.name;
        return {};
    }
    void showDropPreview(const QRect &rect, QRgb color) override
    {
        QRect logical;
        qreal dpr = 1;
        if (!rect.isValid() || !physicalToLogical(rect, logical, dpr)) {
            hideDropPreview();
            return;
        }
        if (!m_preview)
            m_preview = std::make_unique<DropPreviewWindow>();
        m_preview->setColor(color);
        if (m_preview->geometry() != logical) {
            qInfo("[Tiling] preview fisico %d,%d %dx%d -> logico %d,%d %dx%d (dpr %.2f)", rect.x(), rect.y(),
                  rect.width(), rect.height(), logical.x(), logical.y(), logical.width(), logical.height(), dpr);
            m_preview->setGeometry(logical);
            // Translúcida: sem um paint novo o contorno ficava no tamanho anterior (só a posição mudava).
            m_preview->update();
        }
        if (!m_preview->isVisible())
            m_preview->show();
    }
    void hideDropPreview() override
    {
        if (m_preview && m_preview->isVisible())
            m_preview->hide();
    }
    void forwardWinArrow(int dir) override
    {
        static const WORD vks[] = {VK_LEFT, VK_RIGHT, VK_UP, VK_DOWN};
        if (dir < 0 || dir > 3)
            return;
        if (!(GetAsyncKeyState(VK_LWIN) & 0x8000) && !(GetAsyncKeyState(VK_RWIN) & 0x8000))
            return; // o Win já foi solto: nada (uma seta solta iria pro app)
        INPUT in[2] = {};
        for (int i = 0; i < 2; ++i) {
            in[i].type = INPUT_KEYBOARD;
            in[i].ki.wVk = vks[dir];
            in[i].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | (i == 1 ? KEYEVENTF_KEYUP : 0);
        }
        if (SendInput(2, in, sizeof(INPUT)) != 2)
            qWarning("[Hyprland] Win+seta: SendInput falhou (%lu)", GetLastError());
    }

    // Logo antes de agir: o HWND da varredura ainda é a mesma janela (não fechou nem foi
    // reaproveitado por outro processo).
    static bool still(const WindowInfo &w, bool allowHidden = false)
    {
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        const bool exists = IsWindow(hwnd);
        DWORD pid = 0;
        if (exists)
            GetWindowThreadProcessId(hwnd, &pid);
        wchar_t cls[128] = {};
        if (exists)
            GetClassNameW(hwnd, cls, 128);
        const bool ok = stillSameWindow(w, exists, exists && (allowHidden || IsWindowVisible(hwnd) || IsIconic(hwnd)), quint32(pid),
                                        QString::fromWCharArray(cls), quint32(GetCurrentProcessId()));
        if (!ok)
            qWarning("[Hyprland] janela 0x%llx mudou desde a varredura; ação recusada", qulonglong(w.hwnd));
        return ok;
    }

    std::function<void()> m_changed;
    std::function<void(quintptr, bool)> m_moveSize;
    std::unique_ptr<DropPreviewWindow> m_preview; // preview do arrasto do tiling (criado no primeiro uso)
    std::function<void(quintptr)> m_flash;
    HWND m_flashWnd = nullptr; // janela escondida que recebe o SHELLHOOK

private:
    // Estado compartilhado com a thread de opacidade (que pode sobreviver ao objeto se travar).
    struct OpJob
    {
        enum Kind { Opacity, Recover };
        WindowInfo w;
        quint8 alpha;
        Kind kind = Opacity;
        QString path; // Recover: arquivo de estado do fade
    };
    struct OpShared
    {
        std::mutex mu;
        std::condition_variable cv;
        std::deque<OpJob> queue;
        bool stop = false, started = false, done = false, busy = false;
        std::unordered_set<quintptr> unrestored; // restauração a 255 adiada (janela travada)
        QString fadePath;                        // vazio = sem arquivo de estado do fade
    };
    // Janela em meio a um fade (vai pro arquivo de estado).
    struct FadeEntry
    {
        quintptr hwnd;
        quint32 pid;
        QString cls;
        bool addedLayered;
    };

    // Estado só da thread de opacidade.
    struct OpState
    {
        std::unordered_map<HWND, bool> layered;   // true = o v2 ligou o WS_EX_LAYERED; false = o app já tinha
        std::unordered_map<HWND, OpJob> held;     // pedidos adiados (janela travada); tentam de novo depois
        std::unordered_set<HWND> failed;          // SetLayeredWindowAttributes falhou: nunca mais toca
    };
    enum class OpResult { Done, Held };

    // Janelas de UWP/DirectComposition: virar layered quebra a janela, nunca tocam.
    static bool opacityExcluded(HWND hwnd, LONG_PTR ex)
    {
        if (ex & WS_EX_NOREDIRECTIONBITMAP)
            return true;
        wchar_t cls[128] = {};
        GetClassNameW(hwnd, cls, 128);
        return !wcscmp(cls, L"ApplicationFrameWindow") || !wcscmp(cls, L"Windows.UI.Core.CoreWindow");
    }

    static OpResult applyOpacity(OpState &st, const OpJob &job)
    {
        auto &layered = st.layered;
        const HWND hwnd = reinterpret_cast<HWND>(job.w.hwnd);
        if (!still(job.w)) { // fechou ou foi reaproveitado: esquece e nunca toca
            layered.erase(hwnd);
            st.failed.erase(hwnd);
            return OpResult::Done;
        }
        if (st.failed.count(hwnd))
            return OpResult::Done;
        if (IsHungAppWindow(hwnd)) // WS_EX_LAYERED manda mensagem síncrona: janela travada é adiada
            return OpResult::Held;
        const auto it = layered.find(hwnd);
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (it == layered.end() && opacityExcluded(hwnd, ex))
            return OpResult::Done;
        if (job.alpha < 255) {
            bool added = false;
            if (!(ex & WS_EX_LAYERED)) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_LAYERED);
                layered[hwnd] = true;
                added = true;
            } else if (it == layered.end()) {
                layered[hwnd] = false;
            }
            if (!SetLayeredWindowAttributes(hwnd, 0, job.alpha, LWA_ALPHA)) {
                if (added)
                    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & ~LONG_PTR(WS_EX_LAYERED));
                layered.erase(hwnd);
                st.failed.insert(hwnd);
                qWarning("[Hyprland] janela 0x%llx recusou a opacidade; fica opaca nesta sessão", qulonglong(job.w.hwnd));
            }
            return OpResult::Done;
        }
        if (it == layered.end()) {
            // Sem memória (restauração da partida seguinte a um crash): se está layered, volta a
            // opaco, mas o estilo fica (não dá pra saber quem o colocou).
            if (ex & WS_EX_LAYERED)
                SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
            return OpResult::Done;
        }
        if (it->second && (ex & WS_EX_LAYERED))
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex & ~LONG_PTR(WS_EX_LAYERED));
        else if (ex & WS_EX_LAYERED)
            SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        layered.erase(it);
        return OpResult::Done;
    }
    // ---- Fade (thread de opacidade) ----
    static QString classOfWindow(HWND hwnd)
    {
        wchar_t cls[128] = {};
        GetClassNameW(hwnd, cls, 128);
        return QString::fromWCharArray(cls);
    }
    static void setTransitionsDisabled(HWND hwnd, bool off)
    {
        const BOOL v = off ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &v, sizeof(v));
    }
    // Grava a lista de fades em curso (QFile simples, sem fsync); lista vazia apaga o arquivo.
    static void writeFadeState(const std::vector<FadeEntry> &fades, const QString &path)
    {
        if (path.isEmpty())
            return;
        if (fades.empty()) {
            QFile::remove(path);
            return;
        }
        QJsonArray arr;
        for (const FadeEntry &e : fades)
            arr.append(QJsonObject{{QStringLiteral("hwnd"), QString::number(e.hwnd)},
                                   {QStringLiteral("pid"), qint64(e.pid)},
                                   {QStringLiteral("class"), e.cls},
                                   {QStringLiteral("addedLayered"), e.addedLayered}});
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
            f.write(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    }
    // Devolve a 255 as janelas que um fade deixou no meio (ainda a mesma janela: pid e classe) e
    // apaga o arquivo. Usada na partida (job Recover) e no destrutor.
    static void recoverFadesFile(const QString &path)
    {
        if (path.isEmpty() || !QFile::exists(path))
            return;
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonArray arr = QJsonDocument::fromJson(f.readAll()).array();
            f.close();
            for (const QJsonValue &v : arr) {
                const QJsonObject o = v.toObject();
                const HWND hwnd = reinterpret_cast<HWND>(quintptr(o.value(QLatin1String("hwnd")).toString().toULongLong()));
                if (!hwnd || !IsWindow(hwnd))
                    continue;
                DWORD pid = 0;
                GetWindowThreadProcessId(hwnd, &pid);
                if (qint64(pid) != qint64(o.value(QLatin1String("pid")).toDouble()) || classOfWindow(hwnd) != o.value(QLatin1String("class")).toString())
                    continue;
                if (IsHungAppWindow(hwnd))
                    continue;
                const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
                if (ex & WS_EX_LAYERED) {
                    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
                    if (o.value(QLatin1String("addedLayered")).toBool())
                        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & ~LONG_PTR(WS_EX_LAYERED));
                }
                setTransitionsDisabled(hwnd, false);
                if (!IsIconic(hwnd) && !IsWindowVisible(hwnd))
                    ShowWindowAsync(hwnd, SW_SHOWNA);
                qInfo("[Hyprland] fade interrompido de 0x%llx recuperado", qulonglong(quintptr(hwnd)));
            }
        }
        QFile::remove(path);
    }
    // Fade por overlay (thread principal). O TRANSITIONS_FORCEDISABLED é a única coisa que muda na
    // janela de verdade; ela entra no arquivo de estado antes de ligar e sai quando desliga.
    static QString exeNameOf(const WindowInfo &w)
    {
        const QString n = QFileInfo(w.exePath).fileName();
        return n.isEmpty() ? QStringLiteral("?") : n;
    }
    static void logFade(const WindowInfo &w, bool minimizing, const QString &what)
    {
        qInfo("[Hyprland] fade %s 0x%llx %s: %s", minimizing ? "minimizar" : "restaurar", qulonglong(w.hwnd),
              qPrintable(exeNameOf(w)), qPrintable(what));
    }
    void writeFades()
    {
        QString path;
        {
            std::lock_guard<std::mutex> l(m_op->mu);
            path = m_op->fadePath;
        }
        writeFadeState(m_fades, path);
    }
    void startFade(const WindowInfo &w, bool minimizing, const QImage &img, const QRect &physRect,
                   std::function<void()> action)
    {
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        const QString cls = w.windowClass.isEmpty() ? classOfWindow(hwnd) : w.windowClass;
        m_fades.push_back({w.hwnd, w.pid, cls, false});
        writeFades(); // antes de ligar: um crash daqui em diante é desfeito na partida
        setTransitionsDisabled(hwnd, true);
        auto *job = new FadeJob(hwnd, minimizing, img, physRect, std::move(action), [this](HWND h) {
            setTransitionsDisabled(h, false);
            const quintptr k = reinterpret_cast<quintptr>(h);
            for (size_t i = 0; i < m_fades.size(); ++i)
                if (m_fades[i].hwnd == k) {
                    m_fades.erase(m_fades.begin() + i);
                    break;
                }
            writeFades();
        });
        job->setParent(&m_ctx);
        logFade(w, minimizing, job->hasOverlay() ? QStringLiteral("overlay") : QStringLiteral("sem captura"));
    }
    // Restaurar pela lista: o alvo é o rcNormalPosition (ou a área de trabalho, se volta maximizada);
    // o overlay opaco leva o que está atrás e some, e a janela aparece por baixo.
    void restoreWithFade(const WindowInfo &w)
    {
        const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
        WINDOWPLACEMENT wp{sizeof(wp)};
        QImage img;
        QRect rect;
        if (GetWindowPlacement(hwnd, &wp)) {
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
                const QRect work(mi.rcWork.left, mi.rcWork.top, mi.rcWork.right - mi.rcWork.left, mi.rcWork.bottom - mi.rcWork.top);
                const RECT &n = wp.rcNormalPosition;
                rect = (wp.flags & WPF_RESTORETOMAXIMIZED)
                    ? work
                    : workspaceToScreen(QRect(n.left, n.top, n.right - n.left, n.bottom - n.top), work);
                if (rect.isValid())
                    img = IScreenshotSystem::instance().capture(rect);
            }
        }
        startFade(w, false, img, rect, [hwnd] {
            ShowWindowAsync(hwnd, SW_RESTORE);
            bringToFront(hwnd);
        });
    }
    // Aplica um pedido e atualiza o que ficou sem restaurar (pedido 255 adiado).
    static void runJob(OpState &st, OpShared &op, const OpJob &job)
    {
        if (job.kind == OpJob::Recover) {
            recoverFadesFile(job.path);
            return;
        }
        const HWND hwnd = reinterpret_cast<HWND>(job.w.hwnd);
        const OpResult r = applyOpacity(st, job);
        std::lock_guard<std::mutex> l(op.mu);
        if (r == OpResult::Held) {
            st.held[hwnd] = job; // o pedido mais novo vence
            if (job.alpha == 255)
                op.unrestored.insert(job.w.hwnd);
        } else {
            st.held.erase(hwnd);
            op.unrestored.erase(job.w.hwnd);
        }
    }
    static void retryHeld(OpState &st, OpShared &op)
    {
        std::vector<OpJob> jobs;
        for (const auto &kv : st.held)
            if (!IsHungAppWindow(kv.first))
                jobs.push_back(kv.second);
        for (const OpJob &j : jobs)
            runJob(st, op, j);
    }
    static void opacityLoop(std::shared_ptr<OpShared> op)
    {
        OpState st;
        for (;;) {
            OpJob job;
            bool have = false, stopping = false;
            {
                std::unique_lock<std::mutex> l(op->mu);
                auto ready = [&] { return op->stop || !op->queue.empty(); };
                if (st.held.empty())
                    op->cv.wait(l, ready);
                else
                    op->cv.wait_for(l, std::chrono::milliseconds(500), ready);
                if (!op->queue.empty()) {
                    job = op->queue.front();
                    op->queue.pop_front();
                    op->busy = have = true;
                } else if (op->stop) {
                    stopping = true;
                }
            }
            if (have) {
                runJob(st, *op, job);
            } else if (stopping) {
                retryHeld(st, *op); // última chance de restaurar as que estavam travadas
                std::lock_guard<std::mutex> l(op->mu);
                op->busy = false;
                op->done = true;
                op->cv.notify_all();
                return;
            } else {
                retryHeld(st, *op);
            }
            std::lock_guard<std::mutex> l(op->mu);
            if (op->queue.empty()) {
                op->busy = false;
                op->cv.notify_all();
            }
        }
    }
    bool enqueue(OpJob job)
    {
        {
            std::lock_guard<std::mutex> l(m_op->mu);
            if (m_op->stop)
                return false;
            m_op->queue.push_back(std::move(job));
            if (!m_op->started) {
                m_op->started = true;
                std::thread([op = m_op] { opacityLoop(op); }).detach();
            }
        }
        m_op->cv.notify_one();
        return true;
    }
    // Termina o que está na fila, mas espera no máximo ~2 s: um app travado nunca segura a
    // saída do Tamashi (a thread é solta e fica pra trás).
    void stopOpacityWorker()
    {
        std::unique_lock<std::mutex> l(m_op->mu);
        m_op->stop = true;
        if (!m_op->started)
            return;
        m_op->cv.notify_all();
        if (!m_op->cv.wait_for(l, std::chrono::seconds(2), [&] { return m_op->done; }))
            qWarning("[Hyprland] thread de opacidade travada (app sem resposta); solta e segue");
    }
    std::shared_ptr<OpShared> m_op = std::make_shared<OpShared>();
    std::vector<FadeEntry> m_fades; // fades por overlay em curso (thread principal)

    void updateScreens()
    {
        QList<ScreenRect> list;
        for (QScreen *s : QGuiApplication::screens()) {
            const QRect g = s->geometry();
            const qreal dpr = s->devicePixelRatio();
            list << ScreenRect{s->name(), QRect(g.topLeft(), QSize(qRound(g.width() * dpr), qRound(g.height() * dpr)))};
        }
        QMutexLocker l(&m_screensMu);
        m_screens = list;
    }

    QObject m_ctx;
    QMutex m_screensMu;
    QList<ScreenRect> m_screens;
    std::vector<HWINEVENTHOOK> m_hooks;
    // Só a thread da varredura mexe (o HyprBackend roda uma varredura por vez).
    QHash<CacheKey, CacheValue> m_cache;
    // Lista de jogos do Windows: relida de tempos em tempos (jogo novo é registrado depois de abrir).
    static constexpr int kGamesMs = 5000;
    QSet<QString> m_games;
    QElapsedTimer m_gamesAge;
    // Janelas escondidas pelo v2 (setShellHidden, thread principal) e os últimos dados
    // conhecidos de cada janela listada (só a varredura mexe em m_last).
    QMutex m_hiddenMu;
    QSet<quintptr> m_hidden;
    QHash<quintptr, WindowInfo> m_last;
    const bool m_selfElevated = tokenElevated(GetCurrentProcess());
};

BOOL CALLBACK collect(HWND hwnd, LPARAM lp)
{
    reinterpret_cast<std::vector<HWND> *>(lp)->push_back(hwnd); // nada de Qt aqui
    return TRUE;
}

// Barra do Explorer (Shell_TrayWnd de outro processo; a da bandeja do v2 é deste) de pé?
bool explorerTrayUp()
{
    const DWORD self = GetCurrentProcessId();
    HWND h = nullptr;
    while ((h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr))) {
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != self)
            return true;
    }
    return false;
}

// Sem o Explorer, o Windows desenha a janela minimizada como tirinha de título no canto
// inferior esquerdo (nem ARW_HIDE resolve: rodada de 24/11). Com o takeover, a posição de
// minimizada vai para fora da tela, como o Explorer faz.
//
// 25/11: a tirinha ainda aparecia no alto à esquerda (embaixo da barra). O teste antigo
// olhava o ptMinPosition, que vem em coordenadas da ÁREA DE TRABALHO: -32000 ali não diz
// onde a tirinha está de fato, e qualquer coisa que a mova depois (o próprio Windows sem
// shell, um SetWindowPos atrasado, um app) passava batido. Agora vale o retângulo real na
// tela (iconicStubOnScreen), e o LOCATIONCHANGE de uma janela minimizada também chama
// esta função, então ela volta pra fora da tela sempre que alguém a trouxer.
void hideMinimizedStub(HWND hwnd)
{
    if (!IsWindow(hwnd) || !IsIconic(hwnd) || explorerTrayUp())
        return;
    RECT r{};
    if (!GetWindowRect(hwnd, &r))
        return;
    const QRect rect(QPoint(r.left, r.top), QPoint(r.right - 1, r.bottom - 1));
    if (!iconicStubOnScreen(rect))
        return;
    // Freio: se o Windows insistir em trazer de volta, não briga em laço.
    static QHash<quintptr, QList<qint64>> recent;
    static QSet<quintptr> logged;
    const quintptr key = reinterpret_cast<quintptr>(hwnd);
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<qint64> &times = recent[key];
    times.removeIf([now](qint64 t) { return now - t > 2000; });
    if (times.size() >= 5)
        return;
    times << now;
    WINDOWPLACEMENT wp{sizeof(wp)};
    if (!GetWindowPlacement(hwnd, &wp))
        return;
    if (!logged.contains(key)) {
        logged.insert(key);
        qInfo("[Hyprland] minimizada 0x%llx visível em (%d,%d %dx%d), ptMin (%ld,%ld): mandando pra fora da tela",
              qulonglong(key), rect.x(), rect.y(), rect.width(), rect.height(), wp.ptMinPosition.x,
              wp.ptMinPosition.y);
    }
    wp.flags |= WPF_SETMINPOSITION | WPF_ASYNCWINDOWPLACEMENT;
    wp.ptMinPosition = POINT{-32000, -32000};
    wp.showCmd = SW_SHOWMINNOACTIVE;
    SetWindowPlacement(hwnd, &wp);
}

void CALLBACK onWinEvent(HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD)
{
    if (event == EVENT_SYSTEM_FOREGROUND)
        g_lastForegroundMs = QDateTime::currentMSecsSinceEpoch();
    if (!s_hookOwner || !s_hookOwner->m_changed || idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd)
        return;
    // Só janelas de topo (DESTROY chega com a janela já inválida: aceita).
    if (event != EVENT_OBJECT_DESTROY && GetAncestor(hwnd, GA_ROOT) != hwnd)
        return;
    if (event == EVENT_SYSTEM_MOVESIZESTART || event == EVENT_SYSTEM_MOVESIZEEND) {
        // Só repassa (thread principal); nada de chamadas a outro processo aqui.
        if (s_hookOwner->m_moveSize)
            s_hookOwner->m_moveSize(reinterpret_cast<quintptr>(hwnd), event == EVENT_SYSTEM_MOVESIZESTART);
    }
    // Uma minimizada que se mexeu (alguém a trouxe pra tela): confere de novo. IsIconic é
    // local (sem mensagem pro outro processo); o resto vai fora do callback.
    if (event == EVENT_OBJECT_LOCATIONCHANGE && IsIconic(hwnd))
        QTimer::singleShot(0, QCoreApplication::instance(), [hwnd] { hideMinimizedStub(hwnd); });
    if (event == EVENT_SYSTEM_MINIMIZESTART) {
        // Fora do callback (SetWindowPlacement fala com a outra janela).
        // Um pouco depois: no MINIMIZESTART a janela ainda pode não estar minimizada.
        QTimer::singleShot(150, QCoreApplication::instance(), [hwnd] { hideMinimizedStub(hwnd); });
    }
    s_hookOwner->m_changed(); // só arma o debounce do HyprBackend
}

void WinWindowSystem::startEvents(std::function<void()> changed, std::function<void(quintptr, bool)> moveSize)
{
    stopEvents();
    m_changed = std::move(changed);
    m_moveSize = std::move(moveSize);
    s_hookOwner = this;
    const DWORD flags = WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS;
    const std::pair<DWORD, DWORD> ranges[] = {
        {EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND},
        {EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND},
        {EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND},
        {EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE}, // CREATE, DESTROY, SHOW, HIDE
        {EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_NAMECHANGE},
        {EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED},
    };
    for (const auto &r : ranges)
        if (HWINEVENTHOOK h = SetWinEventHook(r.first, r.second, nullptr, onWinEvent, 0, 0, flags))
            m_hooks.push_back(h);
    // As que já estavam minimizadas quando o takeover fechou o Explorer.
    for (int ms : {3000, 10000}) {
        QTimer::singleShot(ms, QCoreApplication::instance(), [] {
            std::vector<HWND> all;
            EnumWindows(collect, reinterpret_cast<LPARAM>(&all));
            for (HWND h : all)
                hideMinimizedStub(h);
        });
    }
}

// Gancho do shell: HSHELL_FLASH = alguém chamou FlashWindowEx numa janela que não está em foco.
LRESULT CALLBACK flashHookProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static const UINT shellHook = RegisterWindowMessageW(L"SHELLHOOK");
    if (msg == shellHook && wp == HSHELL_FLASH) {
        auto *self = reinterpret_cast<WinWindowSystem *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        HWND target = reinterpret_cast<HWND>(lp);
        if (target && IsWindow(target)) {
            // Janela de ferramenta/diálogo pisca pela dona (é ela que tem botão na barra).
            const bool touched = recentlyTouchedByUs(target);
            if (HWND owner = GetAncestor(target, GA_ROOTOWNER))
                target = owner;
            const bool afterFocusChange = QDateTime::currentMSecsSinceEpoch() - g_lastForegroundMs < kFocusQuietMs;
            if (self && self->m_flash && !afterFocusChange && !touched && !recentlyTouchedByUs(target)
                && !flashIsNoise(target))
                self->m_flash(reinterpret_cast<quintptr>(target));
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void WinWindowSystem::setFlashHandler(std::function<void(quintptr)> handler)
{
    m_flash = std::move(handler);
    if (m_flashWnd || !m_flash)
        return;
    static const wchar_t kClass[] = L"Tamashi2FlashHook";
    WNDCLASSW wc = {};
    wc.lpfnWndProc = flashHookProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);
    m_flashWnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                 nullptr, wc.hInstance, nullptr);
    if (!m_flashWnd)
        return;
    SetWindowLongPtrW(m_flashWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    // O shell (medium) manda o SHELLHOOK a este processo, que pode estar elevado.
    ChangeWindowMessageFilterEx(m_flashWnd, RegisterWindowMessageW(L"SHELLHOOK"), MSGFLT_ALLOW, nullptr);
    RegisterShellHookWindow(m_flashWnd);
}

void WinWindowSystem::stopEvents()
{
    for (HWINEVENTHOOK h : m_hooks)
        UnhookWinEvent(h);
    m_hooks.clear();
    m_changed = nullptr;
    m_moveSize = nullptr;
    if (s_hookOwner == this)
        s_hookOwner = nullptr;
}

// Cópia da técnica do WindowList::bringToFront (v1), com ShowWindowAsync.
void WinWindowSystem::focus(const WindowInfo &w)
{
    if (!still(w))
        return;
    const HWND hwnd = reinterpret_cast<HWND>(w.hwnd);
    // Minimizada: volta com fade de overlay (a janela aparece por baixo do fundo que some); o
    // foco vai junto da restauração, depois do overlay estar na tela (um SetForegroundWindow
    // antes podia restaurar a janela por conta do app, com a animação do Windows).
    if (IsIconic(hwnd)) {
        restoreWithFade(w);
        return;
    }
    bringToFront(hwnd);
}

QString classOf(HWND hwnd)
{
    wchar_t cls[128] = {};
    GetClassNameW(hwnd, cls, 128);
    return QString::fromWCharArray(cls);
}

QList<WindowInfo> WinWindowSystem::snapshot()
{
    std::vector<HWND> hwnds;
    EnumWindows(collect, reinterpret_cast<LPARAM>(&hwnds));

    QList<ScreenRect> screens;
    {
        QMutexLocker l(&m_screensMu);
        screens = m_screens;
    }

    // IVirtualDesktopManager público, criado nesta thread (falha = desktopId vazio).
    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IVirtualDesktopManager *vdm = nullptr;
    CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&vdm));

    const DWORD self = GetCurrentProcessId();
    QSet<quintptr> hidden;
    {
        QMutexLocker l(&m_hiddenMu);
        hidden = m_hidden;
    }
    QList<WindowInfo> out;
    QSet<CacheKey> seen;
    if (!m_gamesAge.isValid() || m_gamesAge.elapsed() >= kGamesMs) {
        m_games = readGameExes();
        m_gamesAge.start();
    }
    QHash<quintptr, WindowInfo> last;
    for (HWND hwnd : hwnds) {
        if (!IsWindow(hwnd)) // sumiu no meio da varredura
            continue;
        WindowTraits t;
        t.visible = IsWindowVisible(hwnd);
        if (!t.visible) {
            // Escondida pelo v2: segue na lista com os últimos dados conhecidos, desde que
            // ainda seja a mesma janela (HWND reaproveitado por outro processo não conta).
            const quintptr h = reinterpret_cast<quintptr>(hwnd);
            const auto it = hidden.contains(h) ? m_last.constFind(h) : m_last.constEnd();
            if (it != m_last.constEnd()) {
                DWORD hpid = 0;
                GetWindowThreadProcessId(hwnd, &hpid);
                const QString hcls = classOf(hwnd);
                if (quint32(hpid) == it->pid && hcls == it->windowClass) {
                    WindowInfo w = *it;
                    w.shellHidden = true;
                    out << w;
                    last.insert(h, w);
                    seen.insert(CacheKey{w.hwnd, w.pid, hcls});
                }
            }
            continue;
        }
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        t.toolWindow = ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        t.appWindow = ex & WS_EX_APPWINDOW;
        t.owned = GetWindow(hwnd, GW_OWNER) != nullptr;
        wchar_t title[512] = {};
        const int len = InternalGetWindowText(hwnd, title, 512); // nunca manda WM_GETTEXT
        t.titleEmpty = len <= 0;
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        t.ownProcess = pid == self;
        const QString cls = classOf(hwnd);
        t.shellWindow = cls == QLatin1String("Progman") || cls == QLatin1String("WorkerW")
            || cls == QLatin1String("Shell_TrayWnd") || cls == QLatin1String("Shell_SecondaryTrayWnd");
        DWORD cloak = 0;
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloak, sizeof(cloak))))
            cloak = 0;
        t.cloak = int(cloak);
        // Os traços baratos primeiro: a área virtual só para quem pode entrar.
        WindowTraits basic = t;
        basic.cloak = 0;
        if (!isListedWindow(basic))
            continue;
        QString desktopId;
        if (vdm) {
            GUID g{};
            if (SUCCEEDED(vdm->GetWindowDesktopId(hwnd, &g)) && g != GUID{}) {
                wchar_t buf[64] = {};
                StringFromGUID2(g, buf, 64);
                desktopId = QString::fromWCharArray(buf);
            }
        }
        t.onCurrentDesktop = true;
        if (!desktopId.isEmpty() && vdm) {
            BOOL on = TRUE;
            if (SUCCEEDED(vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &on)))
                t.onCurrentDesktop = on;
        }
        if (!isListedWindow(t))
            continue;

        WindowInfo w;
        w.hwnd = reinterpret_cast<quintptr>(hwnd);
        w.title = QString::fromWCharArray(title, len);
        w.windowClass = cls;
        w.pid = quint32(pid);
        // exe/AUMID/classe por HWND+pid: abrir o processo e ler o AUMID a cada varredura
        // (até 20 por segundo arrastando uma janela) é o caro da varredura.
        const CacheKey key{w.hwnd, w.pid, cls};
        if (const auto it = m_cache.constFind(key); it != m_cache.constEnd()) {
            w.exePath = it->exePath;
            w.cls = it->cls;
            w.elevated = it->elevated;
        } else {
            w.exePath = appwin::exePath(hwnd);
            w.cls = appClassFor(w.exePath, appwin::appUserModelId(hwnd));
            w.elevated = targetElevated(pid, m_selfElevated);
            m_cache.insert(key, CacheValue{w.exePath, w.cls, w.elevated});
        }
        w.game = isGameExe(w.exePath, m_games);
        seen.insert(key);
        RECT r{};
        if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))))
            GetWindowRect(hwnd, &r);
        w.rect = QRect(QPoint(r.left, r.top), QPoint(r.right - 1, r.bottom - 1));
        w.minimized = IsIconic(hwnd);
        const LONG_PTR wstyle = GetWindowLongPtrW(hwnd, GWL_STYLE);
        w.resizable = (wstyle & WS_THICKFRAME) != 0;
        w.hasCaption = (wstyle & WS_CAPTION) == WS_CAPTION;
        w.zoomed = IsZoomed(hwnd);
        w.topmost = ex & WS_EX_TOPMOST;
        w.desktopId = desktopId;
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi)) {
            const QRect mon(QPoint(mi.rcMonitor.left, mi.rcMonitor.top),
                            QPoint(mi.rcMonitor.right - 1, mi.rcMonitor.bottom - 1));
            for (const ScreenRect &s : std::as_const(screens))
                if (s.phys.contains(mon.center())) {
                    w.monitor = s.name;
                    break;
                }
            const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
            w.fullscreen = !w.minimized
                && isFullscreenRect(w.rect, mon, IsZoomed(hwnd), (style & WS_CAPTION) == WS_CAPTION);
        }
        out << w;
        last.insert(w.hwnd, w);
    }
    m_last = std::move(last);

    // O cache fica só com as janelas desta varredura.
    for (auto it = m_cache.begin(); it != m_cache.end();)
        it = seen.contains(it.key()) ? std::next(it) : m_cache.erase(it);
    if (vdm)
        vdm->Release();
    if (SUCCEEDED(coHr))
        CoUninitialize();
    return out;
}

} // namespace

std::unique_ptr<IWindowSystem> createWinWindowSystem()
{
    return std::make_unique<WinWindowSystem>();
}
