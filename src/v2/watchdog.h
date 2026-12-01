#pragma once

// Watchdog do v2: um processo à parte (tamashi2-watchdog.exe --watchdog <pid>) que vigia o
// app e, quando ele sai, cai ou trava, garante o Explorer de volta (Takeover::restoreStale).
//
// Partida (I3/I4 da revisão final):
// - O app roda "tamashi2.exe --spawn-watchdog <pid do app>", um intermediário que lança o
//   watchdog destacado (sem console, fora do job quando o job deixa) e sai na hora,
//   devolvendo o pid do watchdog no código de saída. Assim o watchdog NÃO é filho do app:
//   "Finalizar árvore de processos" no app não o derruba.
// - A imagem do watchdog é uma cópia do exe chamada tamashi2-watchdog.exe (POST_BUILD do
//   CMake, ao lado do tamashi2.exe): Stop-Process -Name tamashi2, taskkill /IM tamashi2.exe
//   e o "Finalizar tarefa" agrupado do Gerenciador NÃO matam mais o watchdog. Sem a cópia,
//   cai para tamashi2.exe (o intermediário anota o aviso no watchdog.log). A cópia só roda
//   --watchdog (main.cpp recusa qualquer outra coisa nela).
// - Prontidão: o app cria o evento readyEventName(pid do app) e espera até 2 s o watchdog
//   sinalizá-lo (depois de abrir o processo vigiado e registrar o atalho). Sem sinal o
//   --takeover não liga. Ligado, o app confere o watchdog a cada 5 s (WatchdogLink::alive);
//   se ele sumiu, relança uma vez; se isso falhar, desliga o takeover e segue sem ele.
//
// - Saída/queda: espera o handle do processo vigiado.
// - Travamento: o v2 grava a cada 1 s, da thread principal (startHeartbeat), um carimbo
//   de 64 bits e a FASE num mapeamento de memória nomeado (heartbeatName()). Fase
//   STARTING desde o primeiro carimbo (antes da engine QML) e RUNNING a partir do primeiro
//   tick do loop de eventos (markHeartbeatRunning). Thread principal bloqueada = carimbo
//   parado. O watchdog lê a cada 1 s e alimenta um HangDetector com o SEU relógio no
//   momento em que viu o carimbo mudar. Relógio: QueryUnbiasedInterruptTime em ms (não
//   anda com a máquina suspensa/hibernada). Antes do primeiro batimento nunca há
//   travamento. Timeout 30 s em RUNNING, 150 s em STARTING e 90 s em EXITING (a saída,
//   marcada por markHeartbeatExiting antes de religar o Explorer) (TAMASHI2_HANG_TIMEOUT_MS,
//   TAMASHI2_HANG_STARTUP_TIMEOUT_MS e TAMASHI2_HANG_EXIT_TIMEOUT_MS nos testes, só com o
//   sistema falso).
// - Atalho de emergência Ctrl+Alt+Shift+E (RegisterHotKey numa janela só de mensagens
//   do watchdog; com o sistema falso, Ctrl+Alt+Shift+F12). Se outro programa já tem o
//   atalho, anota e segue sem ele. O hook de teclado do app nunca o engole.
// Travamento ou atalho: TerminateProcess no v2, mas só se o handle aberto for mesmo de
// um tamashi2.exe com o pid esperado; senão anota "refused" e só restaura.
//
// Restauração (com o mutex restoreMutexName(), recursivo na mesma thread, segurado em
// volta da decisão e do restoreStale): estado Ok de OUTRO pid cujo dono tamashi2.exe
// ainda vive = takeover mais novo, não desfaz (só anota); Ok do pid vigiado (ou de um
// dono mais novo já morto), Corrupt/UnknownVersion ou Missing = restoreStale(Explicit)
// (Missing só sobe o Explorer se não houver shell nenhum). Tenta de novo após
// incomplete/busy com esperas {0, 2, 4, 8, 15, 15, 15} s (TAMASHI2_WATCHDOG_RETRY_MS
// nos testes); se o mutex nunca ficou livre, faz como o Takeover::release(): sem o
// mutex, sobe o Explorer se não houver shell e o estado não for de um dono vivo mais novo.
// Segundo olhar (C1): depois de um sucesso que NÃO lançou o Explorer (restored,
// nothing-to-do, fallback-shell-up), espera ~8 s (TAMASHI2_WATCHDOG_SECOND_LOOK_MS) e olha
// de novo: sem estado, sem shell e sem outro tamashi2 vivo = sobe o Explorer (o shell
// visto no primeiro olhar podia ser o original no meio da saída do 0x5B4).
//
// Sessão acabando (sys::systemShuttingDown): espera até ~60 s
// (TAMASHI2_WATCHDOG_SHUTDOWN_WAIT_MS) — no logoff de verdade o processo morre aí. Se o
// desligamento for cancelado (a marca some), restaura normalmente; se a marca não sumir,
// não restaura nada (anota "session ending; skipped"); o estado fica para o próximo início.
//
// Pid reusado: se o processo aberto nasceu depois do próprio watchdog, não é o v2
// (o app sempre nasce antes do watchdog que lança): trata como "já saiu" e restaura.
//
// Tudo vai para <stateDir>/watchdog.log (girado com crash::rotateLog acima de 512 KB),
// inclusive as mensagens qInfo/qWarning do restore e a linha do intermediário.

#include <QString>
#include <QStringList>

class QObject;

namespace v2 {

namespace watchdog {
constexpr int kExitBadArgs = 2;
constexpr int kExitHang = int(0xE0000100);   // v2 derrubado por travamento
constexpr int kExitHotkey = int(0xE0000101); // v2 derrubado pelo atalho de emergência
constexpr int kExitUnknown = int(0xE0000102); // pid já não existia ao abrir (ou foi reusado)

constexpr int kPhaseStarting = 1;
constexpr int kPhaseRunning = 2;
constexpr int kPhaseExiting = 3; // saída religando o Explorer (timeout de 90 s)

// HANDLEs de processo. `target` nasceu antes de (ou junto com) `reference`. O v2 sempre
// nasce antes do seu watchdog; um pid mais novo foi reusado depois que o v2 morreu.
// Tempos ilegíveis = true (segue vigiando).
bool startedNoLaterThan(void *target, void *reference);

// "tamashi2-watchdog.exe"
QString watchdogExeName();
// Local\Tamashi2WatchdogReady-<pid do app> (com o escopo de teste: sys::scopedName).
QString readyEventName(quint32 watchedPid);
} // namespace watchdog

// args: "--watchdog <pid>" (o resto é ignorado). Devolve o código de saída do processo
// vigiado, kExitHang/kExitHotkey se o watchdog o derrubou (ou tentou), kExitUnknown se
// não deu para abri-lo, kExitBadArgs se o pid é inválido ou é o próprio processo.
// Não usa QGuiApplication nem QML (no máximo QCoreApplication).
int runWatchdog(const QStringList &args);

// O intermediário: args "--spawn-watchdog <pid>". Lança o watchdog e devolve o pid dele
// (o código de saída do processo); 0 = falhou.
int runSpawnWatchdog(const QStringList &args);

// Roda o intermediário e espera ele sair (até 10 s). Devolve o pid do watchdog; 0 = falhou.
quint32 spawnWatchdog();

// O lado do app: lança o watchdog, espera a prontidão e guarda o handle dele.
class WatchdogLink
{
public:
    WatchdogLink() = default;
    ~WatchdogLink();
    WatchdogLink(const WatchdogLink &) = delete;
    WatchdogLink &operator=(const WatchdogLink &) = delete;

    // Lança (via intermediário) e espera até readyTimeoutMs o watchdog ficar pronto.
    // true = vigiando. false = sem watchdog pronto (o --takeover não liga).
    bool start(int readyTimeoutMs = 2000);
    // O watchdog lançado por start() ainda roda.
    bool alive() const;
    quint32 pid() const { return m_pid; }

private:
    void reset();
    void *m_event = nullptr;
    void *m_proc = nullptr;
    quint32 m_pid = 0;
};

// QTimer de 1 s (filho de `parent`, na thread dele) que grava o carimbo no mapeamento
// heartbeatName(), com a fase STARTING. Grava uma vez já na chamada.
void startHeartbeat(QObject *parent);
// Fase RUNNING (chamar no primeiro tick do loop de eventos, depois do app.exec()).
void markHeartbeatRunning();
// Fase EXITING, com um carimbo novo (chamar antes do trabalho de saída, que pode segurar a
// thread principal por mais que os 30 s do RUNNING ao religar o Explorer).
void markHeartbeatExiting();

// Local\Tamashi2Heartbeat, ou TAMASHI2_HEARTBEAT_NAME (testes; só com o sistema
// falso, TAMASHI2_SYSTEM).
QString heartbeatName();
struct Heartbeat
{
    quint64 beat = 0; // 0 = mapeamento inexistente
    int phase = 0;    // kPhaseStarting / kPhaseRunning / kPhaseExiting (0 = sem fase: conta como RUNNING)
};
Heartbeat readHeartbeatFull();
// Valor atual do batimento; 0 = mapeamento inexistente.
quint64 readHeartbeat();

} // namespace v2
