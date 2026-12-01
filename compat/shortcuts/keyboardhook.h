#pragma once

// Hook de teclado de baixo nível (WH_KEYBOARD_LL) que alimenta o ChordMatcher, mais um hook
// de mouse (WH_MOUSE_LL) que só observa: clique/roda com o Win do launcher segurado
// interrompe o atalho só-Win (sem isso Win+clique abriria o launcher).
//
// Duas partes:
//   - HookCore: o que os callbacks fazem, puro e testável (relógio e estado físico injetados).
//     Filtra eventos injetados e o LCtrl falso do AltGr, consulta o kill-switch, classifica
//     com o ChordMatcher e põe os disparos numa fila sem trava (um produtor, um consumidor).
//     Não aloca, não loga, não chama Qt nem pega trava: o Windows tira em silêncio um hook
//     que demora (LowLevelHooksTimeout).
//   - KeyboardHook: QObject da thread principal. Instala os hooks numa thread própria (com
//     laço de mensagens; os callbacks rodam nela). Para acordar a principal o callback faz
//     PostMessageW numa janela só-de-mensagens dela (Win32 puro: nenhuma trava compartilhada
//     com a thread principal, nada do Qt na thread do hook); a principal esvazia a fila e
//     emite pressed/released nos GlobalShortcut (ShortcutRegistry).
//     A thread do hook NUNCA loga (o log do app pega mutex e grava em disco; com a principal
//     travada segurando esse mutex o hook pararia o teclado inteiro): tudo que precisa de log
//     vira contador/marca atômica e a principal loga no drain().
//
// Kill-switch: se um disparo fica na fila sem a thread principal consumir por mais de
// kStallBudgetMs, o próximo evento desarma tudo (não engole mais nada, não alimenta o
// matcher) e marca a hora; a principal loga a queda e a volta. Quando a principal volta a
// consumir, o hook se rearma com o matcher zerado, e os `pressed` que ficaram velhos na fila
// (> kStallBudgetMs) são descartados (os `released` são entregues).
//
// Injetados (LLKHF_INJECTED): ignorados (passam direto, sem alimentar o matcher), a não ser
// com TAMASHI2_ACCEPT_INJECTED_KEYS=1 E (sistema falso ou --shortcuts) (só testes/verificação
// manual). Os eventos que o
// próprio hook injeta (máscara E8) levam kOwnInjectionTag e são sempre ignorados.
//
// Política (hookWanted): o hook só é instalado com o takeover ligado (Explorer fora) ou com
// --shortcuts (teste manual). Sem nenhum dos dois o v2 é a fase 1: nenhum hook de teclado.

#include "chord.h"

#include <QObject>

#include <array>
#include <atomic>
#include <memory>

namespace v2::keys {

inline constexpr quintptr kOwnInjectionTag = 0x54414D32; // 'TAM2' em dwExtraInfo
inline constexpr qint64 kStallBudgetMs = 2000;
inline constexpr quint32 kMaskVk = 0xE8;                 // tecla sem uso (máscara do Iniciar)
inline constexpr quint32 kAltGrFakeCtrlScan = 0x21D;     // LCtrl sintético do AltGr

// Instalar o hook real? Só com o Explorer fora (takeover ligado) ou --shortcuts.
inline bool hookWanted(bool takeoverEngaged, bool shortcutsFlag)
{
    return takeoverEngaged || shortcutsFlag;
}

struct RawKey { quint32 vk; bool down; bool injected; quintptr extraInfo; quint32 scanCode = 0; };

struct HookDecision
{
    bool swallow = false;    // devolver 1 (o Windows não vê a tecla). Nunca num modificador.
    bool injectMask = false; // injetar kMaskVk↓↑ (com kOwnInjectionTag) depois deste evento
    bool replaceWinUp = false; // engolir este Win↑ e injetar kMaskVk↓↑ + Win↑ (FastOutput)
    bool wake = false;       // primeiro disparo desde o último consumo: acordar a principal
    bool tripped = false;    // o kill-switch desarmou agora
};

// O que o drain() achou, para a thread principal logar.
struct DrainReport
{
    int delivered = 0;
    int stalePressesDropped = 0; // pressed mais velhos que kStallBudgetMs
    bool rearmed = false;
    qint64 trippedAtMs = -1;     // hora (relógio do hook) em que o kill-switch desarmou
    quint32 overflowed = 0;      // disparos perdidos com a fila cheia desde o último drain
    quint32 maskFailures = 0;    // SendInput da máscara que falharam desde o último drain
    quint32 wakeFailures = 0;    // PostMessageW do acordar que falharam desde o último drain
};

class HookCore
{
public:
    using PhysicalFn = bool (*)(quint32 vk) noexcept;

    // physical: estado físico das teclas (no hook: GetAsyncKeyState); nullptr = só o que o
    // hook viu.
    explicit HookCore(bool acceptInjected = false, PhysicalFn physical = nullptr)
        : m_acceptInjected(acceptInjected), m_phys(physical, &m_altGrCtrlDown)
    {
    }

    // Só com o hook parado; com ele instalado é uso errado: devolve false e não muda nada.
    bool setBindings(const QMultiMap<QString, Chord> &bindings);
    const QStringList &names() const { return m_matcher.names(); }
    void setLive(bool live) { m_live.store(live, std::memory_order_release); }

    // Callback do teclado (thread do hook). nowMs: relógio monotônico em ms.
    HookDecision process(const RawKey &key, qint64 nowMs) noexcept;
    // Callback do mouse: botão apertado ou roda (nunca engole).
    HookDecision processMouse(bool injected, qint64 nowMs) noexcept;
    // SendInput da máscara não injetou tudo (UIPI etc.): só conta, a principal loga.
    void noteMaskFailure() noexcept { m_maskFailures.fetch_add(1, std::memory_order_relaxed); }
    // O PostMessageW que acordaria a principal falhou: o próximo disparo pede acordar de
    // novo (senão a fila ficaria sem consumo até o kill-switch) e a principal loga a conta.
    void noteWakeFailure() noexcept
    {
        m_wakePending.store(false, std::memory_order_release);
        m_wakeFailures.fetch_add(1, std::memory_order_relaxed);
    }

    // Thread principal: tira tudo da fila e chama sink(nome, pressed), menos os pressed
    // velhos. Rearma o hook se o kill-switch tinha desarmado.
    template <typename Sink>
    DrainReport drain(Sink &&sink, qint64 nowMs)
    {
        DrainReport rep;
        m_wakePending.store(false, std::memory_order_release);
        m_oldestPendingMs.store(-1, std::memory_order_release);
        Record r;
        while (pop(r)) {
            if (r.pressed && nowMs - r.atMs > kStallBudgetMs) {
                ++rep.stalePressesDropped;
                continue;
            }
            if (r.name < m_matcher.names().size())
                sink(m_matcher.names().at(r.name), r.pressed);
            ++rep.delivered;
        }
        rep.trippedAtMs = m_trippedAtMs.exchange(-1, std::memory_order_acq_rel);
        rep.overflowed = m_dropped.exchange(0, std::memory_order_relaxed);
        rep.maskFailures = m_maskFailures.exchange(0, std::memory_order_relaxed);
        rep.wakeFailures = m_wakeFailures.exchange(0, std::memory_order_relaxed);
        if (!m_armed.load(std::memory_order_acquire)) {
            m_resetMatcher.store(true, std::memory_order_release);
            m_armed.store(true, std::memory_order_release);
            rep.rearmed = true;
        }
        return rep;
    }

    bool armed() const { return m_armed.load(std::memory_order_acquire); }
    bool acceptsInjected() const { return m_acceptInjected; }

private:
    struct Record { quint16 name; bool pressed; qint64 atMs; };
    static constexpr quint32 kCapacity = 256; // potência de 2

    struct Physical final : PhysicalKeys
    {
        Physical(PhysicalFn f, const bool *altGr) : fn(f), altGrCtrlDown(altGr) {}
        bool down(quint32 vk) const noexcept override
        {
            // O LCtrl do AltGr aparece no GetAsyncKeyState; não é Ctrl de verdade.
            if (vk == 0xA2 /* VK_LCONTROL */ && *altGrCtrlDown)
                return false;
            return fn(vk);
        }
        PhysicalFn fn;
        const bool *altGrCtrlDown;
    };

    bool checkArmed(qint64 nowMs, HookDecision &d) noexcept;
    void publish(const FastOutput &o, qint64 nowMs, HookDecision &d) noexcept;
    bool push(Record r) noexcept;
    bool pop(Record &r) noexcept;

    const bool m_acceptInjected;
    bool m_altGrCtrlDown = false; // só a thread do hook
    const Physical m_phys;
    ChordMatcher m_matcher; // só a thread do hook mexe (depois de instalado)
    std::array<Record, kCapacity> m_ring {};
    std::atomic<quint32> m_head {0}; // produtor (hook)
    std::atomic<quint32> m_tail {0}; // consumidor (principal)
    std::atomic<qint64> m_oldestPendingMs {-1};
    std::atomic<qint64> m_trippedAtMs {-1};
    std::atomic<bool> m_armed {true};
    std::atomic<bool> m_resetMatcher {false};
    std::atomic<bool> m_wakePending {false};
    std::atomic<bool> m_live {false};
    std::atomic<quint32> m_dropped {0};
    std::atomic<quint32> m_maskFailures {0};
    std::atomic<quint32> m_wakeFailures {0};
};

class ShortcutRegistry;

// Hooks reais. Um por processo. install() só no tamashi2.exe (shell carregado, nunca com
// --no-ui, e hookWanted()) e no teste opcional TST_SHORTCUTS_HOOK=1.
class KeyboardHook : public QObject
{
    Q_OBJECT
public:
    explicit KeyboardHook(ShortcutRegistry *registry, QObject *parent = nullptr);
    ~KeyboardHook() override;

    // Copia o mapa do registro e instala os hooks numa thread própria. false se falhar
    // (ou se já houver outro KeyboardHook instalado no processo).
    bool install();
    void uninstall();
    bool installed() const;

    // TAMASHI2_ACCEPT_INJECTED_KEYS=1, mas só com o sistema falso (TAMASHI2_SYSTEM) ou com a
    // flag --shortcuts (setShortcutsFlag): em produção comum a variável é ignorada.
    static bool acceptInjectedFromEnv();
    // A regra acima, pura.
    static bool acceptInjected(bool envSet, bool fakeSystem, bool shortcutsFlag);
    // O main.cpp passa a flag --shortcuts antes de criar o hook.
    static void setShortcutsFlag(bool on);

    // Testes: faz o próximo uninstall() agir como se a thread do hook não tivesse saído a
    // tempo (caminho de detach). coreLeaked(): esse caminho vazou o HookCore de propósito.
    static void forceUninstallTimeoutForTest(bool force);
    bool coreLeaked() const { return m_coreLeaked; }

    // Thread principal (janela de acordar e uninstall).
    void drain();

private:
    struct Thread;
    ShortcutRegistry *m_registry;
    std::unique_ptr<HookCore> m_core;
    HookCore *m_coreRaw;          // o mesmo core; continua válido depois de um vazamento
    bool m_coreLeaked = false;
    void *m_wakeWindow = nullptr; // HWND só-de-mensagens (thread principal)
    std::unique_ptr<Thread> m_thread;
};

} // namespace v2::keys
