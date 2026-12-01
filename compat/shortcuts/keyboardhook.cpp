#include "keyboardhook.h"

#include "globalshortcut.h"

#include <QDebug>

#include <windows.h>

#include <atomic>
#include <chrono>
#include <future>
#include <thread>

namespace v2::keys {

// --- HookCore (callbacks; thread do hook) ------------------------------------------

bool HookCore::setBindings(const QMultiMap<QString, Chord> &bindings)
{
    if (m_live.load(std::memory_order_acquire))
        return false; // uso errado: o matcher é da thread do hook enquanto ela vive
    m_matcher.setBindings(bindings);
    return true;
}

bool HookCore::push(Record r) noexcept
{
    const quint32 head = m_head.load(std::memory_order_relaxed);
    const quint32 tail = m_tail.load(std::memory_order_acquire);
    if (head - tail >= kCapacity) {
        m_dropped.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    m_ring[head & (kCapacity - 1)] = r;
    m_head.store(head + 1, std::memory_order_release);
    return true;
}

bool HookCore::pop(Record &r) noexcept
{
    const quint32 tail = m_tail.load(std::memory_order_relaxed);
    if (tail == m_head.load(std::memory_order_acquire))
        return false;
    r = m_ring[tail & (kCapacity - 1)];
    m_tail.store(tail + 1, std::memory_order_release);
    return true;
}

bool HookCore::checkArmed(qint64 nowMs, HookDecision &d) noexcept
{
    if (m_resetMatcher.exchange(false, std::memory_order_acq_rel))
        m_matcher.reset();
    if (!m_armed.load(std::memory_order_acquire))
        return false;
    // Kill-switch: disparo esperando a thread principal há mais que o orçamento.
    const qint64 oldest = m_oldestPendingMs.load(std::memory_order_acquire);
    if (oldest >= 0 && nowMs - oldest > kStallBudgetMs) {
        m_armed.store(false, std::memory_order_release);
        m_matcher.reset();
        m_trippedAtMs.store(nowMs, std::memory_order_release); // a principal loga
        d.tripped = true;
        return false;
    }
    return true;
}

void HookCore::publish(const FastOutput &o, qint64 nowMs, HookDecision &d) noexcept
{
    bool pushed = false;
    for (quint8 i = 0; i < o.count; ++i)
        pushed = push(Record {o.fired[i].name, o.fired[i].pressed, nowMs}) || pushed;
    if (pushed) {
        qint64 none = -1;
        m_oldestPendingMs.compare_exchange_strong(none, nowMs, std::memory_order_acq_rel);
        d.wake = !m_wakePending.exchange(true, std::memory_order_acq_rel);
    }
}

HookDecision HookCore::process(const RawKey &key, qint64 nowMs) noexcept
{
    HookDecision d;
    // Injetados: só com TAMASHI2_ACCEPT_INJECTED_KEYS=1, e nunca os nossos (máscara).
    if (key.injected && (!m_acceptInjected || key.extraInfo == kOwnInjectionTag))
        return d;
    // AltGr (ABNT2 e afins) chega como LCtrl sintético + RAlt: o LCtrl não conta, senão
    // AltGr+C casaria Ctrl+Alt+C.
    if (key.vk == 0xA2 /* VK_LCONTROL */ && key.scanCode == kAltGrFakeCtrlScan) {
        m_altGrCtrlDown = key.down;
        return d;
    }
    if (!checkArmed(nowMs, d))
        return d;

    const FastOutput o = m_matcher.feedFast(KeyEvent {key.vk, key.down, m_phys.fn ? &m_phys : nullptr});
    publish(o, nowMs, d);
    d.swallow = o.swallow;
    d.injectMask = o.injectMask;
    d.replaceWinUp = o.replaceWinUp;
    // Defesa: um modificador nunca é engolido (o matcher já garante), fora o Win↑ trocado.
    if (modifierOfVk(key.vk) && !d.replaceWinUp)
        d.swallow = false;
    return d;
}

HookDecision HookCore::processMouse(bool injected, qint64 nowMs) noexcept
{
    HookDecision d;
    if (injected && !m_acceptInjected)
        return d;
    if (!checkArmed(nowMs, d))
        return d;
    publish(m_matcher.interruptFast(), nowMs, d);
    return d; // nunca engole
}

// --- KeyboardHook (Win32) -----------------------------------------------------------

namespace {

constexpr UINT kWakeMsg = WM_APP + 0x31;
constexpr UINT kRehookMs = 10000;
constexpr int kJoinTimeoutMs = 2000;

// Os callbacks do Windows não têm contexto: um hook por processo.
std::atomic<HookCore *> g_core {nullptr};
std::atomic<HWND> g_wakeWindow {nullptr}; // janela só-de-mensagens da thread principal
std::atomic<DWORD> g_threadId {0};
std::atomic<bool> g_forceUninstallTimeout {false};
std::atomic<HHOOK> g_keyHook {nullptr};
std::atomic<HHOOK> g_mouseHook {nullptr};
std::atomic<DWORD> g_installError {0};

// [thread-do-hook] Daqui até [/thread-do-hook] roda na thread do hook: sem log, sem Qt que
// pegue trava ou faça E/S, sem alocação nos callbacks (tst_shortcuts::hookThreadNeverLogs).

bool physicallyDown(quint32 vk) noexcept
{
    return (GetAsyncKeyState(int(vk)) & 0x8000) != 0;
}

void wakeMain(HookCore *core, const HookDecision &d) noexcept
{
    // PostMessageW não espera a outra thread nem pega trava do Qt. hwnd nulo seria "postar
    // para a thread atual": só posta com a janela viva. Se o post falhar (fila cheia), o
    // próximo disparo tenta acordar de novo (noteWakeFailure) e a principal loga a conta.
    if (d.wake) {
        HWND w = g_wakeWindow.load(std::memory_order_acquire);
        if (!w || !PostMessageW(w, kWakeMsg, 0, 0))
            core->noteWakeFailure();
    }
}

LRESULT CALLBACK keyboardProc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        if (HookCore *core = g_core.load(std::memory_order_acquire)) {
            const auto *k = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lp);
            const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
            const HookDecision d = core->process(
                RawKey {k->vkCode, down, (k->flags & LLKHF_INJECTED) != 0, k->dwExtraInfo, k->scanCode},
                qint64(GetTickCount64()));
            wakeMain(core, d);
            if (d.injectMask) {
                // E8↓ E8↑ marcados: o Windows vê Win↓ E8 Win↑ e não abre o Iniciar/menu.
                // Se não injetar tudo, só conta (no pior caso o Iniciar abre; nada fica preso).
                INPUT in[2] {};
                for (INPUT &i : in) {
                    i.type = INPUT_KEYBOARD;
                    i.ki.wVk = WORD(kMaskVk);
                    i.ki.dwExtraInfo = kOwnInjectionTag;
                }
                in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                if (SendInput(2, in, sizeof(INPUT)) != 2)
                    core->noteMaskFailure();
            }
            if (d.replaceWinUp) {
                // E8↓ E8↑ Win↑ marcados no lugar do Win↑ real: o Windows vê Win↓ E8 Win↑ e
                // não abre o Iniciar. Falhou: deixa o Win↑ real passar (nada fica preso).
                INPUT in[3] {};
                for (INPUT &i : in) {
                    i.type = INPUT_KEYBOARD;
                    i.ki.dwExtraInfo = kOwnInjectionTag;
                }
                in[0].ki.wVk = WORD(kMaskVk);
                in[1].ki.wVk = WORD(kMaskVk);
                in[1].ki.dwFlags = KEYEVENTF_KEYUP;
                in[2].ki.wVk = WORD(k->vkCode);
                in[2].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
                if (SendInput(3, in, sizeof(INPUT)) != 3) {
                    core->noteMaskFailure();
                    return CallNextHookEx(nullptr, code, wp, lp);
                }
                return 1;
            }
            if (d.swallow)
                return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

LRESULT CALLBACK mouseProc(int code, WPARAM wp, LPARAM lp)
{
    if (code == HC_ACTION) {
        switch (wp) {
        case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
        case WM_MOUSEWHEEL: case WM_MOUSEHWHEEL:
            if (HookCore *core = g_core.load(std::memory_order_acquire)) {
                const auto *m = reinterpret_cast<const MSLLHOOKSTRUCT *>(lp);
                wakeMain(core, core->processMouse((m->flags & LLMHF_INJECTED) != 0, qint64(GetTickCount64())));
            }
            break;
        default:
            break;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp); // nunca engole
}

void hookThreadMain(std::shared_ptr<std::promise<bool>> started, std::shared_ptr<std::promise<void>> exited)
{
    // O Windows dá poucos ms ao hook; prioridade máxima, como no v1.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE); // cria a fila antes de avisar
    g_threadId.store(GetCurrentThreadId());
    HHOOK key = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProc, GetModuleHandleW(nullptr), 0);
    if (!key) {
        g_installError.store(GetLastError()); // a principal loga
        started->set_value(false);
        exited->set_value();
        return;
    }
    g_keyHook.store(key);
    g_mouseHook.store(SetWindowsHookExW(WH_MOUSE_LL, mouseProc, GetModuleHandleW(nullptr), 0));
    started->set_value(true);
    // O Windows tira em silêncio um hook que estourou o tempo algumas vezes; de tempos
    // em tempos instala um novo antes de tirar o velho (sem buraco), como no v1.
    const UINT_PTR rehook = SetTimer(nullptr, 0, kRehookMs, nullptr);
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_TIMER && msg.wParam == rehook) {
            if (HHOOK fresh = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProc, GetModuleHandleW(nullptr), 0))
                if (HHOOK old = g_keyHook.exchange(fresh))
                    UnhookWindowsHookEx(old);
            if (HHOOK fresh = SetWindowsHookExW(WH_MOUSE_LL, mouseProc, GetModuleHandleW(nullptr), 0))
                if (HHOOK old = g_mouseHook.exchange(fresh))
                    UnhookWindowsHookEx(old);
        }
    }
    KillTimer(nullptr, rehook);
    if (HHOOK h = g_keyHook.exchange(nullptr))
        UnhookWindowsHookEx(h);
    if (HHOOK h = g_mouseHook.exchange(nullptr))
        UnhookWindowsHookEx(h);
    exited->set_value();
}

// [/thread-do-hook]

// Janela só-de-mensagens da thread principal: o dispatcher do Qt bombeia as mensagens Win32
// da thread, então o kWakeMsg chega aqui sem nada do Qt na thread do hook.
LRESULT CALLBACK wakeWindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == kWakeMsg) {
        if (auto *hook = reinterpret_cast<KeyboardHook *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA)))
            hook->drain();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND createWakeWindow(KeyboardHook *hook)
{
    static const wchar_t *const kClass = L"Tamashi2ShortcutWake";
    static const bool registered = [] {
        WNDCLASSW wc {};
        wc.lpfnWndProc = wakeWindowProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kClass;
        return RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    if (!registered)
        return nullptr;
    HWND w = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr),
                             nullptr);
    if (w)
        SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(hook));
    return w;
}

} // namespace

struct KeyboardHook::Thread
{
    std::thread thread;
    DWORD id = 0;
    std::future<void> exited;
};

KeyboardHook::KeyboardHook(ShortcutRegistry *registry, QObject *parent)
    : QObject(parent),
      m_registry(registry),
      m_core(std::make_unique<HookCore>(acceptInjectedFromEnv(), &physicallyDown)),
      m_coreRaw(m_core.get())
{
}

void KeyboardHook::forceUninstallTimeoutForTest(bool force)
{
    g_forceUninstallTimeout.store(force);
}

KeyboardHook::~KeyboardHook()
{
    uninstall();
}

namespace {
std::atomic<bool> g_shortcutsFlag {false};
} // namespace

void KeyboardHook::setShortcutsFlag(bool on)
{
    g_shortcutsFlag.store(on);
}

bool KeyboardHook::acceptInjected(bool envSet, bool fakeSystem, bool shortcutsFlag)
{
    return envSet && (fakeSystem || shortcutsFlag);
}

bool KeyboardHook::acceptInjectedFromEnv()
{
    // TAMASHI2_SYSTEM não vazia = sistema falso (a mesma regra de v2::sys::usingFakeSystem;
    // este módulo não liga com o tamashi-v2).
    return acceptInjected(qEnvironmentVariableIntValue("TAMASHI2_ACCEPT_INJECTED_KEYS") == 1,
                          !qEnvironmentVariable("TAMASHI2_SYSTEM").isEmpty(), g_shortcutsFlag.load());
}

bool KeyboardHook::installed() const
{
    return m_thread != nullptr;
}

bool KeyboardHook::install()
{
    if (m_thread)
        return true;
    if (m_coreLeaked) {
        qWarning("atalhos: o hook anterior não saiu direito; não reinstalo neste objeto");
        return false;
    }
    HookCore *expected = nullptr;
    if (!g_core.compare_exchange_strong(expected, m_core.get())) {
        qWarning("atalhos: já há um hook de teclado neste processo");
        return false;
    }
    m_core->setBindings(m_registry ? m_registry->bindings() : QMultiMap<QString, Chord> {});
    m_core->setLive(true);
    if (m_core->acceptsInjected())
        qWarning("atalhos: TAMASHI2_ACCEPT_INJECTED_KEYS=1 (com sistema falso ou --shortcuts), eventos injetados "
                 "contam (só testes)");
    else if (qEnvironmentVariableIntValue("TAMASHI2_ACCEPT_INJECTED_KEYS") == 1)
        qWarning("atalhos: TAMASHI2_ACCEPT_INJECTED_KEYS=1 ignorada (só vale com o sistema falso ou --shortcuts)");

    auto started = std::make_shared<std::promise<bool>>();
    auto exited = std::make_shared<std::promise<void>>();
    std::future<bool> ok = started->get_future();
    auto t = std::make_unique<Thread>();
    t->exited = exited->get_future();
    g_installError.store(0);
    const HWND wake = createWakeWindow(this);
    if (!wake) {
        qWarning() << "atalhos: janela de acordar não criada, erro" << GetLastError();
        g_core.store(nullptr);
        m_core->setLive(false);
        return false;
    }
    m_wakeWindow = wake;
    g_wakeWindow.store(wake);
    t->thread = std::thread(hookThreadMain, started, exited);
    if (!ok.get()) {
        t->thread.join();
        qWarning() << "atalhos: SetWindowsHookEx falhou, erro" << g_installError.load();
        g_wakeWindow.store(nullptr);
        DestroyWindow(wake);
        m_wakeWindow = nullptr;
        g_threadId.store(0);
        g_core.store(nullptr);
        m_core->setLive(false);
        return false;
    }
    if (!g_mouseHook.load())
        qWarning("atalhos: hook do mouse não instalado (Win+clique pode abrir o launcher)");
    t->id = g_threadId.load();
    m_thread = std::move(t);
    qInfo("atalhos: hook de teclado instalado (%d nomes)", int(m_core->names().size()));
    return true;
}

void KeyboardHook::uninstall()
{
    if (!m_thread)
        return;
    const bool posted = PostThreadMessageW(m_thread->id, WM_QUIT, 0, 0) != 0;
    const bool exited = posted && !g_forceUninstallTimeout.exchange(false)
        && m_thread->exited.wait_for(std::chrono::milliseconds(kJoinTimeoutMs)) == std::future_status::ready;
    if (exited) {
        m_thread->thread.join();
    } else {
        // Thread do hook não respondeu: tira os hooks daqui e não espera para sempre.
        if (HHOOK h = g_keyHook.exchange(nullptr))
            UnhookWindowsHookEx(h);
        if (HHOOK h = g_mouseHook.exchange(nullptr))
            UnhookWindowsHookEx(h);
        m_thread->thread.detach();
        // Vazamento de propósito: a thread desanexada pode estar presa DENTRO de um
        // callback com o ponteiro cru do core. Nada que ela possa tocar é liberado (o core
        // fica vivo e marcado como instalado; HHOOK e janela são só handles Win32).
        (void)m_core.release();
        m_coreLeaked = true;
        qWarning("atalhos: a thread do hook não saiu em %d ms (WM_QUIT %s); hooks removidos daqui, "
                 "estado do hook vazado de propósito",
                 kJoinTimeoutMs, posted ? "postado" : "não postado");
    }
    m_thread.reset();
    g_threadId.store(0);
    g_core.store(nullptr);
    g_wakeWindow.store(nullptr);
    // Disparos que sobraram na fila: entregues (released pendentes não ficam presos).
    drain();
    if (m_wakeWindow) {
        DestroyWindow(static_cast<HWND>(m_wakeWindow));
        m_wakeWindow = nullptr;
    }
    if (exited)
        m_coreRaw->setLive(false);
    qInfo("atalhos: hook de teclado removido");
}

void KeyboardHook::drain()
{
    const DrainReport rep = m_coreRaw->drain(
        [this](const QString &name, bool pressed) {
            if (m_registry)
                m_registry->dispatch(name, pressed);
        },
        qint64(GetTickCount64()));
    if (rep.trippedAtMs >= 0)
        qWarning("atalhos: a thread principal não consumiu os atalhos em %lld ms; hook desarmado "
                 "há %lld ms (nenhuma tecla foi engolida nesse meio-tempo)",
                 static_cast<long long>(kStallBudgetMs),
                 static_cast<long long>(qint64(GetTickCount64()) - rep.trippedAtMs));
    if (rep.rearmed)
        qWarning("atalhos: a thread principal voltou; hook rearmado");
    if (rep.stalePressesDropped)
        qWarning("atalhos: %d pressed velhos descartados depois do travamento", rep.stalePressesDropped);
    if (rep.overflowed)
        qWarning("atalhos: fila cheia, %u disparos perdidos", rep.overflowed);
    if (rep.maskFailures)
        qWarning("atalhos: %u injeções da máscara E8 falharam (UIPI?); o Iniciar pode ter aberto",
                 rep.maskFailures);
    if (rep.wakeFailures)
        qWarning("atalhos: %u avisos à thread principal (PostMessageW) falharam; disparos esperaram o próximo",
                 rep.wakeFailures);
}

} // namespace v2::keys
