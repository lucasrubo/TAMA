#pragma once

// O que o --takeover faz no Windows, atrás de uma interface: o motor (Takeover)
// só fala com ISystem, então os testes usam um sistema falso e nunca matam
// processo, fecham o Explorer, mexem no registro ou na área de trabalho de verdade.
//
// ISystem::create():
//  - sem TAMASHI2_SYSTEM: a versão real (system_win.cpp);
//  - TAMASHI2_SYSTEM=log:<arquivo>: a versão que só anota (system_log.cpp);
//  - qualquer outro valor: a versão que só anota, sem arquivo (nunca a real: um
//    erro de digitação num teste não pode virar ação de verdade).
//
// Formato do log (uma linha por chamada, UTF-8, '\n'; acrescenta ao arquivo):
//     <método>[ <argumentos>] = <resultado>
//   isElevated = 0
//   processRunning explorer.exe = 1
//   explorerShellRunning = 1
//   shellTrayResponsive = 1
//   shellProcessIds = 4000,4100          ('-' = nenhum)
//   processCreatedUtc 4000 = 2000-01-01T00:00:00.000Z   ('-' = ilegível/sem processo)
//   processIsExplorer 4000 = 1
//   terminateShellProcess 4000 = 1
//   otherTamashi2Running = 0
//   processAlive 4242 = 0
//   closeExplorerShell = 1
//   launchExplorerShell = 1
//   killProcesses Widgets.exe,Copilot.exe = 0
//   readSeparateProcess = -              ('-' = valor ausente; '?' = ilegível/tipo errado)
//   shellCreatedUtc = 2000-01-01T00:00:00.000Z   ('-' = sem shell)
//   writeSeparateProcess 1               (ou "writeSeparateProcess -" = apagar)
//   monitors = \\.\DISPLAY1 0,0,3440,1440 0,0,3440,1400   (monitor e área; ';' entre monitores)
//   setWorkArea 0,0,3440,1440 -> 0,0,3440,1400 = 1     (monitor -> área nova)
//   windowMatches 0x1a2b 100 Notepad = 1
//   showWindowNoActivate 0x1a2b
//   Retângulos: x,y,largura,altura. Booleanos: 0/1.
//
// O mundo falso (Explorer de pé, SeparateProcess, monitores) fica em <arquivo>.state
// (JSON), para o watchdog e o app verem o mesmo mundo: closeExplorerShell derruba o
// Explorer, launchExplorerShell o sobe, writeSeparateProcess/setWorkArea gravam lá.
// Linhas do log e o .state passam pela trava <arquivo>.lock (QLockFile) entre processos.
// Valores iniciais (quando <arquivo>.state ainda não existe), por variável de ambiente:
//   TAMASHI2_FAKE_EXPLORER=0|1          shell de pé (padrão 1)
//   TAMASHI2_FAKE_ELEVATED=0|1          processo elevado (padrão 0)
//   TAMASHI2_FAKE_SEPARATEPROCESS=<n>   valor existente (padrão: ausente); "bad" = ilegível
//                                       (tipo errado) até a primeira gravação
//   TAMASHI2_FAKE_SHELL_NEW=1           o shell de pé nasceu "agora" (depois de qualquer
//                                       takeover); padrão: shell antigo (2000-01-01)
//   TAMASHI2_FAKE_SHELL_DYING_POLLS=<n> o shell de pé é o original saindo: some depois de n
//                                       leituras de explorerShellRunning (contadas no .state)
//   TAMASHI2_FAKE_SHELL_APPEARS_POLLS=<n> sem shell: ele aparece (logon) depois de n leituras
//   TAMASHI2_FAKE_OTHER_TAMASHI2=0|1    outra instância do tamashi2 viva (padrão 0)
//   TAMASHI2_FAKE_ALIVE_PIDS=1,2        pids de tamashi2 vivos (processAlive; padrão nenhum)
//   TAMASHI2_FAKE_RUNNING=a.exe,b.exe   outros exes "rodando" (processRunning/killProcesses)
//   TAMASHI2_FAKE_CLOSE_FAILS=0|1       closeExplorerShell falha (padrão 0)
//   TAMASHI2_FAKE_LAUNCH_FAILS=0|1      launchExplorerShell falha (padrão 0)
//   TAMASHI2_FAKE_LAUNCH_FAILS_FIRST=<n> as n primeiras launchExplorerShell falham (contadas no .state)
//   TAMASHI2_FAKE_MONITORS=x,y,w,h/x,y,w,h;...   monitor/área (padrão 0,0,3440,1440/0,0,3440,1400),
//                                       dispositivos \\.\DISPLAY1, \\.\DISPLAY2, ...
//   TAMASHI2_FAKE_SHELL_PIDS=4000,4100  pids donos da barra com o shell de pé (padrão 4000);
//                                       nascidos em 2000-01-01 (ou "agora+" com SHELL_NEW)
//   TAMASHI2_FAKE_EXTRA_EXPLORERS=pid[@hora ISO],...  outros explorer.exe vivos, sem barra
//                                       (original que ficou, pasta separada, pid reusado);
//                                       sem hora = 2000-01-01
//   TAMASHI2_FAKE_CLOSE_LEAVES_PROCESS=0|1  o 0x5B4 tira a barra, mas o processo do shell
//                                       fica vivo (build 26300); padrão 0 (sai junto)
//   TAMASHI2_FAKE_TERMINATE_FAILS=0|1   terminateShellProcess falha (padrão 0)
//   TAMASHI2_FAKE_WINLOGON_RESPAWN_MS=<n> depois de terminateShellProcess derrubar o último
//                                       shell, o Winlogon sobe um novo (pid novo, nascido
//                                       agora) n ms depois; ausente = nunca
//   TAMASHI2_FAKE_WINLOGON_PROC_MS=<n>  com RESPAWN_MS: o processo do shell novo aparece
//                                       (sem barra) n ms depois do encerramento, e a barra
//                                       só em RESPAWN_MS ("respawn em andamento")
//   TAMASHI2_FAKE_TERMINATE_SLOW_EXIT_MS=<n> terminateShellProcess aceita, mas o processo
//                                       só sai n ms depois
//   TAMASHI2_FAKE_LAUNCH_TRAY_MS=<n>    launchExplorerShell sobe o processo na hora, mas a
//                                       barra só aparece n ms depois (devolve 0 até lá)
//   TAMASHI2_FAKE_TRAY_HUNG=0|1         a barra existe mas não responde (padrão 0)
//   TAMASHI2_FAKE_TRAY_HUNG_FOR_MS=<n>  com TRAY_HUNG: o travamento dura n ms; se n < minMs,
//                                       shellTrayHung(minMs) devolve 0 e a barra volta a
//                                       responder (uma falha passageira, não um travamento)
//   TAMASHI2_FAKE_RESPAWN_DURING_MS=<n> depois de cada closeExplorerShell que derrubou uma
//                                       barra, o Winlogon religa um shell novo (pid novo,
//                                       nascido agora) n ms depois (o caso da rodada real:
//                                       shell religado durante o takeover); ausente = nunca
// ELEVATED, OTHER_TAMASHI2, ALIVE_PIDS, RUNNING, CLOSE_FAILS, LAUNCH_FAILS, CLOSE_LEAVES_PROCESS,
// TERMINATE_FAILS, WINLOGON_RESPAWN_MS, WINLOGON_PROC_MS, TERMINATE_SLOW_EXIT_MS,
// LAUNCH_TRAY_MS, TRAY_HUNG, TRAY_HUNG_FOR_MS e RESPAWN_DURING_MS são lidas a cada chamada. "Jovem" (startingExplorers) =
// nascido há menos de 45 s. TAMASHI2_FAKE_EXTRA_EXPLORERS aceita hora no futuro ou no passado
// recente ("4100@<iso>") para simular idades.
// Dois shells: um launchExplorerShell com outro explorer.exe subindo (um respawn do Winlogon
// pendente ou um processo jovem sem barra) anota a linha "TWO SHELLS" no log; os testes
// conferem que ela nunca aparece.

#include "v2/takeoverstate.h"

#include <QDateTime>
#include <QList>
#include <QRect>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <optional>

namespace v2 {

class ISystem
{
public:
    virtual ~ISystem() = default;

    virtual bool isElevated() = 0;
    // Algum processo com esse nome de exe (sem diferenciar maiúsculas) nesta sessão e usuário.
    virtual bool processRunning(const QString &exeName) = 0; // ex.: "explorer.exe"
    // O shell do Explorer está de pé: há um Shell_TrayWnd de um explorer.exe desta sessão
    // e usuário. Uma janela de pasta num explorer.exe separado NÃO conta.
    // (Só a janela: uma barra que existe mas não responde também conta. Para "há um shell
    // saudável" use shellTrayResponsive.)
    virtual bool explorerShellRunning() = 0;
    // Há um Shell_TrayWnd de um explorer.exe desta sessão/usuário que responde a
    // SendMessageTimeout(WM_NULL, SMTO_ABORTIFHUNG, 500 ms). Barra travada = false.
    virtual bool shellTrayResponsive() = 0;
    // Pids dos explorer.exe (mesmo usuário e sessão) donos de Shell_TrayWnd ou
    // Shell_SecondaryTrayWnd agora (sem repetição).
    virtual QList<quint32> shellProcessIds() = 0;
    // Hora (UTC) em que o processo nasceu; inválida se não der para ler ou não existir.
    virtual QDateTime processCreatedUtc(quint32 pid) = 0;
    // O pid é um processo vivo com a imagem %WINDIR%\explorer.exe (caminho completo), do
    // mesmo usuário e sessão.
    virtual bool processIsExplorer(quint32 pid) = 0;
    // Encerra (TerminateProcess) o processo, só se processIsExplorer(pid) (conferido no
    // mesmo handle, que impede o reuso do pid durante a checagem) e, com `createdBefore`
    // válido, só se ele nasceu antes disso. Nunca por nome. Devolve true se o
    // TerminateProcess foi aceito (ou o processo já tinha saído), mesmo que a saída passe
    // dos 5 s de espera: quem chama trata como "encerrado" e espera o Winlogon (a saída
    // lenta é anotada no log). O Winlogon sobe o shell de novo sozinho (como o
    // "Reiniciar" do Gerenciador de Tarefas).
    virtual bool terminateShellProcess(quint32 pid, const QDateTime &createdBefore = QDateTime()) = 0;
    // A barra está TRAVADA de verdade: existe um Shell_TrayWnd e nenhuma sondagem
    // (WM_NULL, SMTO_ABORTIFHUNG, uma a cada 500 ms) respondeu durante minMs, e o
    // IsHungAppWindow concorda. Uma falha isolada de sondagem não basta. Sem barra = false.
    // Bloqueia até minMs quando a barra não responde. Como o IsHungAppWindow só diz
    // "pendurada" depois de ~5 s sem a janela atender mensagens, o limiar efetivo é
    // max(minMs, ~5 s), não minMs sozinho.
    virtual bool shellTrayHung(int minMs = 3000) = 0;
    // Um explorer.exe sem barra que pode ser um shell subindo, com a identidade (pid + hora
    // de criação; hora inválida = ilegível).
    struct StartingExplorer
    {
        quint32 pid = 0;
        QDateTime created;
    };
    // Os shells que podem estar subindo agora: processos %WINDIR%\explorer.exe desta sessão
    // e usuário, donos de nenhuma barra e nascidos há menos de 45 s (respawn do Winlogon,
    // ou um explorer.exe lançado que ainda não mostrou a barra). Na dúvida conta (falha
    // segura): um explorer.exe que não dá para abrir, ou de hora/caminho ilegível, entra
    // (com hora inválida). Uma janela de pasta em processo próprio recém-aberta também
    // conta (não dá para distinguir).
    virtual QList<StartingExplorer> startingExplorers() = 0;
    bool explorerStartingNow() { return !startingExplorers().isEmpty(); }
    // O explorer.exe `pid` ainda vive SEM barra e é o mesmo processo (com `created` válido,
    // a hora de criação bate; pid reaproveitado = false). Não dá para abrir mas o pid
    // segue na lista de explorer.exe desta sessão = true (falha segura). Sem idade: um
    // processo que envelheceu continua contando.
    virtual bool explorerAliveWithoutTray(quint32 pid, const QDateTime &created) = 0;
    // Hora (UTC) em que nasceu o explorer.exe dono do Shell_TrayWnd (o mais antigo, se
    // houver mais de um). Vazio = sem shell ou hora ilegível. Serve para saber se o shell
    // de pé é o ORIGINAL (nasceu antes do takeover; pode estar no meio da saída do 0x5B4)
    // ou um shell novo (saudável).
    virtual std::optional<QDateTime> shellCreatedUtc() = 0;
    // Há outra instância do tamashi2.exe (fora este processo) nesta sessão e usuário. O
    // watchdog roda como tamashi2-watchdog.exe e NÃO conta.
    virtual bool otherTamashi2Running() = 0;
    // O pid é um tamashi2.exe vivo (não encerrado e com essa imagem). Pid reusado por
    // outro exe conta como morto. (Só o app é dono de estado: o watchdog não conta.)
    virtual bool processAlive(quint32 pid) = 0;

    // Saída limpa do shell: posta a mensagem não documentada 0x5B4 ("Sair do Explorer")
    // a cada Shell_TrayWnd do shell e espera até 10 s A BARRA sumir (nenhum Shell_TrayWnd
    // nem Shell_SecondaryTrayWnd de um explorer.exe desta sessão/usuário). true se sumiu,
    // mesmo com o processo ainda vivo (build 26300: o explorer.exe original fica vivo sem
    // barra; quem restaura encerra esse processo, ver Takeover). Quem chama lê
    // shellProcessIds() ANTES (os pids vão para o estado). NUNCA cai para TerminateProcess (o Winlogon o renasceria e a força
    // esconderia o comportamento real): se 0x5B4 não bastar devolve false, e o Takeover
    // desfaz o que já fez (release) e devolve ShellCloseFailed. Janelas de pasta em
    // processo separado não são fechadas nem contadas.
    virtual bool closeExplorerShell() = 0;
    // Sobe o shell (barra + desktop) como o usuário atual (o v2 não roda elevado). Se
    // já existe uma barra não lança nada (nunca dois shells) e devolve se ela responde.
    // Espera até ~15 s uma barra que responda; devolve se apareceu. NÃO confere se há
    // um shell original vivo sem barra: isso é do Takeover (nunca lançar com ele vivo), e
    // o Takeover também espera os startingExplorers() antes de chamar isto. Aqui fica
    // só a memória do próprio lançamento: enquanto o explorer.exe que ESTE objeto lançou
    // vive (mesmo pid e hora de criação) e não tem barra, por mais velho que seja, não
    // lança outro (espera ele até 20 s e devolve se a barra apareceu). O Explorer nasce com o
    // ambiente limpo do usuário (CreateEnvironmentBlock; nada do que o v2 pôs no próprio
    // ambiente, ver addedEnvVars) e fora do job do processo quando o job deixa.
    virtual bool launchExplorerShell() = 0;
    // Fecha (TerminateProcess) os processos com esses nomes nesta sessão e usuário,
    // exceto os da lista de proibidos (explorer.exe, tamashi2.exe, winlogon.exe, ...)
    // e este processo, e só se o caminho completo da imagem estiver numa pasta do
    // Windows (isAllowedPath): um copilot.exe do usuário noutra pasta nunca é fechado.
    // Caminho ilegível = não fecha. Devolve quantos foram fechados.
    virtual int killProcesses(const QStringList &exeNames) = 0;

    // HKCU\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced, DWORD SeparateProcess.
    // vazio = não existe. *readable (se não nulo) = false quando o valor existe mas não dá
    // para ler (erro que não é "não encontrado", ou tipo diferente de DWORD): aí o engage
    // não liga (sobrescrever e depois apagar perderia o valor do usuário).
    virtual std::optional<quint32> readSeparateProcess(bool *readable = nullptr) = 0;
    virtual void writeSeparateProcess(std::optional<quint32> v) = 0; // vazio = apagar o valor

    virtual QList<MonitorWorkArea> monitors() = 0;
    // SPI_SETWORKAREA no monitor `monitor` (o retângulo dele, como em monitors()).
    virtual bool setWorkArea(const QRect &monitor, const QRect &work) = 0;

    // Janelas de outros programas escondidas pelo Tamashi (hidden-windows.json, ver
    // v2/hiddenwindows.h). O HWND ainda é a mesma janela: existe (visível ou não), o pid
    // dono e a classe (GetClassName) são os gravados. HWND fechado e reaproveitado = false.
    virtual bool windowMatches(quintptr hwnd, quint32 pid, const QString &cls) = 0;
    // Mostra a janela de volta sem ativá-la e sem esperar o outro processo
    // (ShowWindowAsync: SW_SHOWMINNOACTIVE se estiver minimizada, senão SW_SHOWNA).
    virtual void showWindowNoActivate(quintptr hwnd) = 0;

    static std::unique_ptr<ISystem> create();
};

namespace sys {
// TAMASHI2_SYSTEM definida (não vazia): ISystem::create() devolve o sistema falso. Quem
// mexe no Windows por fora do ISystem (hub da área de trabalho, fechar o v1) consulta
// isto para também não tocar no real.
bool usingFakeSystem();
// Ganchos de teste por variável de ambiente (tempos, janelas de espera): só valem com o
// sistema falso. Em produção devolve sempre `def`, defina-se o que for.
int testEnvInt(const char *name, int def);
// `base` (ex.: L"Local\\Tamashi2Restore") com o escopo de teste: com o sistema falso e
// TAMASHI2_SETTINGS_SCOPE, "<base>-<escopo>" (um teste nunca disputa o objeto do v2 do
// usuário); senão o próprio `base`.
QString scopedName(const QString &base);
// A sessão está acabando (logoff/desligamento): GetSystemMetrics(SM_SHUTTINGDOWN). Com
// o sistema falso, TAMASHI2_FAKE_SESSION_ENDING=1 também conta (testes), e
// TAMASHI2_FAKE_SESSION_ENDING_POLLS=<n> faz as n primeiras chamadas deste processo
// dizerem "acabando" e as seguintes não (desligamento cancelado). Nesse caso ninguém
// religa o Explorer (o Winlogon sobe o shell no próximo logon).
bool systemShuttingDown();

// Variáveis que o v2 põe no PRÓPRIO ambiente (main.cpp: defaultEnv do shell.qml e
// setupXdgEnv). A lista é a mesma usada para montá-las (v2/envvars.h) e para tirá-las do
// ambiente de um Explorer relançado quando CreateEnvironmentBlock falha.
const QStringList &addedEnvVars();
// Entradas "NOME=valor" sem as de addedEnvVars() e sem as TAMASHI2_* (nome sem
// diferenciar maiúsculas). Entradas especiais "=C:=C:\..." ficam. Ordem preservada.
QStringList withoutAddedEnv(const QStringList &entries);
std::unique_ptr<ISystem> createWinSystem();

// Escrita da área de trabalho que nunca espera janela nenhuma (takeover, restaurar,
// vigia). SPIF_SENDCHANGE manda WM_SETTINGCHANGE com SendMessage a toda janela de topo
// e trava enquanto UMA delas estiver travada (a barra do Explorer travada, qualquer app
// parado): o restaurar nunca chegava a encerrar o Explorer original. Então: SPI sem
// flags (sem SPIF_SENDCHANGE, sem gravar no perfil) e depois o aviso assíncrono
// (SendNotifyMessage HWND_BROADCAST, WM_SETTINGCHANGE, SPI_SETWORKAREA). Falhou a
// escrita: não avisa. O aviso que falha não desfaz a escrita.
struct WorkAreaCalls {
    std::function<bool(const QRect &work, unsigned flags)> set; // SystemParametersInfoW(SPI_SETWORKAREA)
    std::function<bool()> notifyAll;                            // SendNotifyMessageW(HWND_BROADCAST, ...)
};
bool writeWorkAreaNoWait(const QRect &work, const WorkAreaCalls &calls);
WorkAreaCalls realWorkAreaCalls();
std::unique_ptr<ISystem> createLogSystem(const QString &logFile); // vazio = não anota
// Uma linha no log do sistema falso (TAMASHI2_SYSTEM=log:<arquivo>), com a mesma trava
// <arquivo>.lock: para os serviços falsos fora do ISystem (ILaunchSystem, ...). Sem
// "log:" não faz nada.
void appendFakeLog(const QString &line);
// Exes que killProcesses nunca fecha, peça o que pedir (defesa extra; inclui
// tamashi2-watchdog.exe). Sem diferenciar maiúsculas; o nome pode vir com ou sem caminho.
bool isDenied(const QString &exeName);
const QStringList &deniedExes();
// Pastas de onde killProcesses aceita fechar: %WINDIR%\SystemApps, %WINDIR%\System32,
// %ProgramFiles%\WindowsApps, %ProgramFiles(x86)%\WindowsApps e
// %LOCALAPPDATA%\Microsoft\WindowsApps (as que existirem no ambiente).
QStringList allowedRoots();
// O caminho completo está dentro de uma dessas pastas (sem diferenciar maiúsculas,
// barras normalizadas, ".." resolvido). Vazio ou relativo = não.
bool isAllowedPath(const QString &fullPath, const QStringList &roots);
bool isAllowedPath(const QString &fullPath); // com allowedRoots()
// O caminho completo é exatamente <windowsDir>\explorer.exe (sem diferenciar maiúsculas,
// barras normalizadas, ".." resolvido). Um explorer.exe noutra pasta não é o shell.
bool isWindowsExplorerPath(const QString &fullPath, const QString &windowsDir);
bool isWindowsExplorerPath(const QString &fullPath); // com GetWindowsDirectoryW()
// Janela de "jovem" de explorerStartingNow.
constexpr int kExplorerYoungMs = 45000;
} // namespace sys

} // namespace v2
