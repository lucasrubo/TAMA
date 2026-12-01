#pragma once

// Motor do --takeover: desliga o Explorer e os apps de fundo e garante que tudo
// volte (saída normal, queda, --restore, próximo início). Fala só com ISystem.
//
// Não chama o ReservationHub (src/v2 não depende de compat/): quem liga o hub é o
// app (Task 7), com TakeoverState::workAreas capturado aqui. Na saída a ordem é:
// hub restaura a área (com o Explorer ainda morto) e DEPOIS Takeover::release()
// religa o Explorer. release()/restoreStale também restauram a área por ISystem
// (caminho do watchdog/--restore, que não têm hub), mas só com o shell fora do ar:
// nunca SPI_SETWORKAREA num Explorer vivo.
//
// Uso só na thread principal (timers). restoreStale, release e o começo do engage
// serializam entre processos e threads pelo mutex nomeado restoreMutexName()
// (Local\Tamashi2Restore; espera de 15 s; TAMASHI2_RESTORE_LOCK_MS muda isso nos testes,
// só com o sistema falso).
//
// Shell original saindo (revisão final, C1): o 0x5B4 leva ~0,5-3 s para derrubar o
// Explorer, e nesse meio-tempo o Shell_TrayWnd ainda existe. Se o v2 morre aí, o restore
// veria "shell de pé" e não religaria nada. Por isso o undo, quando o estado diz que o
// Explorer estava rodando e há um shell de pé, olha a hora em que esse shell nasceu
// (ISystem::shellCreatedUtc): antes de startedUtc (ou ilegível) = o ORIGINAL, que pode estar
// saindo: vigia até 10 s (TAMASHI2_SHELL_EXIT_WAIT_MS nos testes) e, se ele sumir, religa.
// Nascido depois = shell novo e saudável: sem espera.
//
// Fase 2b (rodada real, build 26300): o 0x5B4 tira a barra mas o explorer.exe original
// pode continuar vivo, e abrir outro explorer.exe com ele vivo deixa um shell travado.
// Então: "fechado" = a barra sumiu; "shell de pé" = uma barra que RESPONDE
// (ISystem::shellTrayResponsive); o estado guarda os pids do shell lidos antes do 0x5B4
// (TakeoverState::shellPids). O undo/restoreStale, em ordem e cada passo só se preciso:
// (1) SeparateProcess e área de trabalho (área só sem barra nenhuma); (2) barra
// respondendo = nada a fazer; (3) cada pid de shellPids ainda vivo, explorer.exe do mesmo
// usuário/sessão e nascido antes de startedUtc, é encerrado (terminateShellProcess; nunca
// por nome; um pid reaproveitado nunca); (4) espera até 15 s (TAMASHI2_WINLOGON_WAIT_MS nos
// testes) o Winlogon subir um shell que responda; (5) se nenhum apareceu e nenhum original
// vive, lança o Explorer uma vez; (6) original vivo que não pôde ser encerrado: NUNCA lança,
// o estado fica para nova tentativa (Incomplete). Uma barra travada de um explorer.exe que
// não está em shellPids não é encerrada nem coberta: só um aviso alto no log.
//
// Fix round 1 da fase 2b: (a) com shellPids não vazio, nenhum vivo e nenhuma barra
// respondendo, o passo (4) espera SEMPRE (o original pode ter saído sozinho e o Winlogon
// estar no meio do respawn); um TerminateProcess aceito conta como encerrado mesmo com
// saída lenta. (b) Antes de lançar, explorerStartingNow(): um explorer.exe jovem sem barra
// está subindo; espera até 20 s (TAMASHI2_STARTING_WAIT_MS nos testes) a barra dele e, se
// ele segue sem barra, não lança por cima (estado fica). Fix round 2: o retrato
// (startingExplorers: pid + hora de criação) é tirado ANTES da espera e conferido por
// identidade depois (explorerAliveWithoutTray), então um processo que passa dos 45 s
// durante a espera continua bloqueando o lançamento. (c) Um original que ainda é dono
// de uma barra só é encerrado se shellTrayHung(3 s) confirma o travamento. (d) O engage
// descarta shellPids antigos que não vivem mais.

#include "v2/paths.h"
#include "v2/system.h"
#include "v2/takeoverstate.h"

#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <mutex>
#include <thread>

// Task 4 (rodada real 2026-11-24): com o takeover ligado o original pode sair sozinho e o
// Winlogon (AutoRestartShell) religar um shell novo, com barra. Enquanto o takeover está
// ligado (não saindo, estado ainda deste takeover), o v2 fecha de novo esse shell:
// (1) espera a barra dele responder (até 10 s; TAMASHI2_RESPAWN_RESPONSIVE_WAIT_MS nos
// testes) e nunca manda 0x5B4 a uma barra que não responde (tenta no próximo ciclo);
// (2) grava pid + hora de criação em TakeoverState::respawnShells ANTES do 0x5B4 (com o
// mutex de restore); (3) closeExplorerShell(); (4) no máximo 5 fechamentos em 10 min
// (TAMASHI2_RESPAWN_MAX_CLOSES / TAMASHI2_RESPAWN_WINDOW_MS nos testes) e no máximo 6 na
// execução (TAMASHI2_RESPAWN_MAX_TOTAL): passou disso, desiste até o fim da execução, deixa
// o Explorer de pé (o v2 segue com AppBars) e avisa o app (setOnRespawnGaveUp: tira o hook
// do Win). Fix round 1: depois de gravar, ainda com o mutex, confere de novo que todo dono
// de barra é um shell gravado (pid + hora) e que a barra responde; senão não manda 0x5B4.
// Ao gravar, poda respawnShells (só ficam os vivos com a mesma hora de criação).
// Saindo (stopRespawnWatch/release/releaseForLogoff) ou depois de um --restore (estado
// apagado ou de outro takeover): nada é fechado, e o vigia não volta nesta execução.
// O restore encerra um religado só se o pid ainda é explorer.exe com a MESMA hora de
// criação gravada (o encerramento recusa, no próprio handle, um processo nascido depois).
// Um religado que ainda tem a barra no restore (v2 caiu no meio do 0x5B4) é vigiado como o
// original saindo.

namespace v2 {

// Local\Tamashi2Restore (com o sistema falso e TAMASHI2_SETTINGS_SCOPE:
// Local\Tamashi2Restore-<escopo>, para um teste nunca disputar o mutex do v2 do usuário).
QString restoreMutexName();

class Takeover
{
public:
    // pid 0 = este processo. closeGraceMs < 0 = TAMASHI2_CLOSE_GRACE_MS ou 15000: depois de
    // um closeExplorerShell que falhou, por quanto tempo vigiar se o shell ainda morre.
    explicit Takeover(ISystem *sys, const QString &stateDir = v2::stateDir(), qint64 pid = 0, int closeGraceMs = -1);
    ~Takeover(); // para o vigia do shell religado e espera a thread dele
    Takeover(const Takeover &) = delete;
    Takeover &operator=(const Takeover &) = delete;

    enum class EngageResult {
        Engaged,
        SkippedElevated, // elevado: nada foi tocado (o Explorer relançado nasceria elevado)
        AlreadyEngaged,
        StateWriteFailed, // não gravou takeover.json: nada foi tocado
        ShellCloseFailed, // 0x5B4 não derrubou o shell: já desfez tudo (release), religando
                          // o Explorer se ele morreu tarde, dentro da carência
        Busy,             // outro restore segura o mutex, ou outro tamashi2 vivo tem um
                          // takeover em andamento: nada foi tocado
        NoShellToTakeOver,  // nenhum shell de pé (nem um anterior a religar): nada foi tocado
                            // nem gravado; o app segue como sem --takeover (sem hook, sem hub)
        RegistryUnreadable, // SeparateProcess existe mas não deu para ler (erro/tipo): nada
                            // foi tocado (sobrescrever e apagar depois perderia o valor)
    };

    // Com o mutex de restore: 1) lê o estado antigo (se houver) e restaura (modo Startup);
    // 2) grava o novo estado ANTES de qualquer mudança. Depois, sem o mutex:
    // 3) SeparateProcess=1; 4) fecha os apps de fundo; 5) fecha o shell.
    EngageResult engage();
    // A cada 5 s: fecha de novo os apps de fundo que reabriram (não mexe no Explorer).
    void suppressTick();
    // Idempotente. Religa o Explorer só se ele estava rodando antes; restaura
    // SeparateProcess e a área de trabalho; apaga o estado (só se ainda for o nosso).
    void release();
    // Fim de sessão (WM_ENDSESSION com wParam TRUE: logoff/desligamento confirmado; o
    // Windows pode encerrar o processo a qualquer momento depois). Síncrono e curto
    // (mutex de restore por no máximo 2 s): restaura só o SeparateProcess (registro) e
    // apaga o estado só se ainda for este takeover (pid + startedUtc). NÃO mexe na área
    // de trabalho (SPI_SETWORKAREA faz broadcast de WM_SETTINGCHANGE, que pode travar
    // em janelas penduradas no logoff; a área morre com a sessão) e NÃO religa o
    // Explorer (o Winlogon sobe o shell no próximo logon). Depois dele, release() não
    // faz nada.
    void releaseForLogoff();
    bool engaged() const { return m_engaged; }
    // Cópia de leitura (o vigia do shell religado pode acrescentar respawnShells).
    TakeoverState state() const;

    // Shell religado pelo Windows durante o takeover (Task 4, ver o topo do arquivo).
    enum class RespawnResult {
        NoShell,       // nenhuma barra: nada a fazer
        Closed,        // gravado no estado e fechado de novo (0x5B4, a barra sumiu)
        NotResponding, // a barra não respondeu na espera: nada enviado; próximo ciclo
        Skipped,       // não deu agora (mutex de restore ocupado, hora ilegível, gravação
                       // ou 0x5B4 que falhou): nada fechado ou tenta no próximo ciclo
        GaveUp,        // limite de fechamentos na janela: desistiu; Explorer fica de pé
        Stopped,       // saindo, não ligado, desistido, ou o estado não é mais deste takeover
    };
    // Síncrono (até ~10 s de espera + o 0x5B4): roda fora da thread principal (respawnTick).
    RespawnResult closeRespawnedShell();
    // Thread principal, por timer: barra de pé = dispara closeRespawnedShell numa thread
    // (uma por vez). Nunca bloqueia além de uma olhada em explorerShellRunning.
    void respawnTick();
    // Fase de saída: o vigia para de fechar e a thread dele é esperada. Idempotente.
    void stopRespawnWatch();
    // Chamado uma vez quando o vigia desiste (GaveUp), NA THREAD DO VIGIA: o Explorer fica
    // de pé, então o app tira o hook do Win (o Iniciar de verdade volta). Defina antes do
    // primeiro respawnTick.
    void setOnRespawnGaveUp(std::function<void()> f) { m_onRespawnGaveUp = std::move(f); }

    // Explicit: --restore e watchdog (sempre restaura). Startup: o início do app e o
    // passo 1 do engage (não desfaz o takeover de outro tamashi2 vivo). A Task 7 só
    // pode chamar o modo Startup DEPOIS da checagem de instância única (mutex
    // Local\Tamashi2), senão um segundo processo derrubaria o takeover do primeiro.
    enum class RestoreMode { Explicit, Startup };
    enum class RestoreResult {
        NothingToDo,      // sem estado e nada a garantir (ou o shell já de pé)
        Restored,         // desfez o estado / garantiu o shell; estado apagado
        Incomplete,       // tentou, mas o Explorer não voltou: o estado fica
        SkippedLiveOwner, // Startup: o dono do estado é outro tamashi2 vivo
        Busy,             // não pegou o mutex em 15 s: nada feito
    };

    // Estado Ok: desfaz o que ele diz. Corrupt/UnknownVersion: garante o shell de pé.
    // Missing: garante o shell de pé (no modo Startup, só se não houver outro tamashi2 vivo).
    // Modo Startup num processo elevado: restaura o resto, mas NUNCA lança o Explorer
    // (nasceria elevado); devolve Incomplete e o estado fica para um restore comum.
    static RestoreResult restoreStale(ISystem *sys, const QString &stateDir = v2::stateDir(),
        RestoreMode mode = RestoreMode::Explicit);

    // Garante um shell que responda, sem estado (s nulo: lança se não há barra nenhuma; uma
    // barra travada nunca é encerrada nem coberta por outro Explorer) ou com o estado `s`
    // (passos 3-6 do restore: encerra o original de s.shellPids que ficou, espera o Winlogon,
    // lança só sem original vivo). Não mexe no arquivo de estado. Devolve se há um shell
    // que responde. Para o watchdog sem o mutex de restore.
    static bool ensureShell(ISystem *sys, const TakeoverState *s, RestoreMode mode = RestoreMode::Explicit);

    static const QStringList &backgroundApps();

    // Espera pelo Winlogon depois de encerrar o original (padrão 15 s). O watchdog encurta
    // no atalho de emergência. ms < 0 volta ao padrão. TAMASHI2_WINLOGON_WAIT_MS (só com o
    // sistema falso) ainda vence, para os testes.
    static void setWinlogonWaitMs(int ms);

private:
    void releaseImpl(int shellExitWaitMs);
    void joinRespawnThread();

    ISystem *m_sys;
    QString m_dir;
    qint64 m_pid;
    int m_closeGraceMs;
    std::atomic<bool> m_engaged{false};
    TakeoverState m_state;          // m_mu (o vigia acrescenta respawnShells)
    mutable std::mutex m_mu;
    std::atomic<bool> m_respawnStop{false}; // saindo: o vigia não fecha nada
    std::atomic<bool> m_respawnOff{false};  // desistiu ou o estado não é mais nosso
    std::atomic<bool> m_respawnBusy{false};
    std::thread m_respawnThread;
    QList<qint64> m_respawnCloses;  // m_mu; horas (ms monotônicos) dos fechamentos
    int m_respawnTotal = 0;         // m_mu; fechamentos nesta execução (teto total)
    std::function<void()> m_onRespawnGaveUp;
};

} // namespace v2
