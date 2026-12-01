#pragma once

// Peças da partida do tamashi2.exe que não dependem do QML nem do compat/ (a cola
// com o ReservationHub e a engine fica no main.cpp, onde está a ordem completa).

#include "v2/system.h"
#include "v2/takeover.h"
#include "v2/watchdog.h"

#include <QAbstractNativeEventFilter>
#include <QString>

namespace v2::startup {

// Argumentos do app (--quit, --crash-test e --watchdog são despachados antes):
//   --takeover          desliga o Explorer e os apps de fundo (Takeover::engage)
//   --restore           só Takeover::restoreStale(Explicit) e sai
//   --install-autostart / --uninstall-autostart
//                       cria/apaga a tarefa agendada Tamashi2 (v2/autostartv2.h) e sai, antes
//                       do mutex e sem app Qt; nada de takeover, watchdog ou Explorer
//   --no-ui             tudo menos carregar o shell.qml (testes; o loop de eventos roda
//                       até --quit-after ou --quit)
//   --quit-after <ms>   sai pelo caminho normal de saída depois de <ms> (testes e rede de
//                       segurança da primeira rodada real)
//   --shortcuts         instala o hook dos atalhos do Caelestia mesmo sem --takeover (teste
//                       manual; sem takeover nem esta flag não há hook de teclado)
//   --ipc-server        sobe o servidor do --ipc também com --no-ui (testes; com o shell
//                       carregado ele sempre sobe)
// (--ipc <alvo> <função> [args…] / --ipc show é o cliente, despachado antes no main.)
struct Options {
    bool takeover = false;
    bool restore = false;
    bool installAutostart = false;
    bool uninstallAutostart = false;
    bool autostartAdmin = false; // --admin com --install-autostart: tarefa elevada
    bool noUi = false;
    bool shortcuts = false;
    bool ipcServer = false;
    int quitAfterMs = -1; // < 0 = nunca
};
Options parseOptions(int argc, char *argv[]);

// Mutex de instância única: Local\Tamashi2. Só com o sistema falso (testes) e
// TAMASHI2_SETTINGS_SCOPE: Local\Tamashi2-<escopo>, para um teste nunca brigar com o
// v2 do usuário.
QString instanceMutexName();

// Pipe do --ipc (compat/io/ipcserver.h), no servidor e no cliente (os dois usam esta função):
//   Tamashi2-ipc-<sessão>-<sid>: sessão do Windows (ProcessIdToSessionId) e os 8 primeiros
//   hex do SHA-256 do SID do usuário. Pipes são da máquina inteira: sem isso uma segunda
//   sessão (troca rápida de usuário, RDP) não conseguiria escutar e outro usuário poderia
//   pegar o nome antes (o cliente ainda confere o SID do servidor).
//   Com o sistema falso e TAMASHI2_SETTINGS_SCOPE: Tamashi2-ipc-<escopo> (mesma regra do
//   mutex): um teste nunca fala com o v2 do usuário e vice-versa.
QString ipcPipeName();
// A regra acima, pura (testes).
QString ipcPipeNameFor(bool fakeSystem, const QString &scope, quint32 sessionId, const QString &userSid);

// --restore: restoreStale(Explicit) com ISystem::create(). Código de saída: 0 = nada a
// fazer ou restaurado; 1 = incompleto (o Explorer não voltou, o estado fica);
// 3 = outro restore segurou o mutex (nada feito). Deixa uma linha (hora, modo,
// resultado, pid) em <stateDir>/restore.log.
int runRestore();

// WatchdogLink::start() (lança e espera a prontidão, até 2 s); com o sistema falso,
// TAMASHI2_FAKE_WATCHDOG_SPAWN_FAILS=1 finge que a partida falhou e
// TAMASHI2_FAKE_WATCHDOG_RESPAWN_FAILS=1 que o relançamento (respawn=true) falhou.
// Sem watchdog pronto o --takeover não liga.
bool startWatchdog(WatchdogLink &link, bool respawn = false);

// Com --takeover, ANTES do restore do início (I5): espera até timeoutMs (60 s;
// TAMASHI2_SHELL_WAIT_MS nos testes) o shell do Explorer aparecer (a tarefa do logon pode
// disparar antes do Explorer do userinit). Nunca lança o Explorer. Devolve se apareceu.
bool waitForShell(ISystem *sys, int timeoutMs = -1, int pollMs = 500);

// Mensagens de fim de sessão (janela de topo escondida do main):
//   WM_QUERYENDSESSION                -> AllowEnd (responde TRUE: nunca segura o logoff)
//   WM_ENDSESSION, wParam TRUE        -> EndSession (Takeover::releaseForLogoff, síncrono)
//   WM_ENDSESSION, wParam FALSE       -> None (o desligamento foi cancelado)
//   WM_ENDSESSION com ENDSESSION_CLOSEAPP no lParam -> None (Restart Manager fechando
//                                        apps para um instalador: não é logoff)
enum class SessionAction { None, AllowEnd, EndSession };
SessionAction sessionAction(unsigned msg, quintptr wParam, qintptr lParam = 0);

// "A sessão está acabando" do processo: marcada por WM_ENDSESSION(TRUE) (sem
// ENDSESSION_CLOSEAPP), desmarcada por WM_ENDSESSION(FALSE) (logoff cancelado), vindas
// de qualquer janela (filtro nativo nas janelas do Qt e a janela Tamashi2Session).
// WM_QUERYENDSESSION NÃO marca (outro app pode vetar o logoff depois da pergunta).
// Devolve se a mensagem mexeu na marca.
bool noteSessionMessage(unsigned msg, quintptr wParam, qintptr lParam = 0);
void resetSessionEnding(); // testes
// A marca acima ou sys::systemShuttingDown().
bool sessionEnding();

// Filtro nativo (instalar no QGuiApplication): o Qt trata WM_ENDSESSION(TRUE) numa
// janela dele chamando quit(); o app.exec() pode voltar antes de a Tamashi2Session
// receber a mensagem. O filtro marca a sessão (noteSessionMessage) e não consome nada.
class SessionEndFilter : public QAbstractNativeEventFilter
{
public:
    bool nativeEventFilter(const QByteArray &eventType, void *message, qintptr *result) override;
};

// Desligar o takeover na saída: sessão acabando = releaseForLogoff() (não religa o
// Explorer); senão release(). Loga qual caminho foi.
void releaseTakeover(Takeover &takeover, bool sessionEnding);

// Algum tamashi.exe (o v1) nesta sessão, por Toolhelp (independe do ISystem).
bool v1Running();

enum class V1Close {
    NotRunning,        // não havia v1
    Closed,            // mandou --quit e ele saiu
    StillRunning,      // não saiu em timeoutMs (ou não deu para mandar o --quit)
    SkippedFakeSystem, // TAMASHI2_SYSTEM: o v1 real nunca é tocado
};
// Se o v1 roda, executa %LOCALAPPDATA%\Programs\Tamashi\tamashi.exe --quit e espera
// até timeoutMs ele sumir. Com o sistema falso não faz nada (loga
// "v1 close skipped (log system)").
V1Close closeV1(int timeoutMs = 10000);

const char *resultName(Takeover::EngageResult r);
const char *resultName(Takeover::RestoreResult r);

// Takeover::engage() e o que fazer com o resultado; devolve se ficou ligado. Loga
// "engage returned: <resultado>". Fora Engaged/AlreadyEngaged segue como sem
// --takeover sem chamar release (ou nada foi tocado, ou o próprio engage já desfez);
// depois de ShellCloseFailed ainda garante o shell de pé (ele estava antes).
// NoShellToTakeOver e RegistryUnreadable: não ligado (sem hook de teclado, sem hub).
bool engage(Takeover &takeover, ISystem *sys);

} // namespace v2::startup
