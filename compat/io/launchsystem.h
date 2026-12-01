#pragma once

// Abrir e listar apps do Windows atrás de uma interface (como o ISystem do takeover):
// o DesktopEntries e o roteador de comandos só falam com ILaunchSystem, então os
// testes usam o FakeLaunchSystem (launchsystem_fake.h) e nunca enumeram o Iniciar
// real nem abrem nada.
//
// ILaunchSystem::instance():
//  - sem TAMASHI2_SYSTEM: a versão real (launchsystem_win.cpp: shell:AppsFolder e
//    launch::openLater);
//  - com TAMASHI2_SYSTEM (v2::sys::usingFakeSystem()): o falso, com os apps de
//    TAMASHI2_FAKE_APPS=<json> (lista de objetos com as chaves de AppInfo) e, com
//    TAMASHI2_SYSTEM=log:<arquivo>, uma linha "open <file>|<args>|<dir> = 1" no log por
//    pedido aberto e "session <ação> = 1" por ação de sessão (mesma trava <arquivo>.lock
//    do ISystem falso);
//  - nos testes: o que setInstanceForTest() instalou; sem isso, com TAMASHI2_TESTING (posta
//    pelo CMake em todo teste) ou depois de qualquer setInstanceForTest, o falso (sem log).
//    Nenhum processo de teste constrói o real (realLaunchSystemsCreated() == 0).

#include <QList>
#include <QString>
#include <QStringList>

#include <memory>

struct AppInfo
{
    QString id;           // nome de análise no shell:AppsFolder (AUMID "Pacote!App" ou "{GUID}\...")
    QString name;
    QString icon;         // = id (QuickshellGlobal::iconPath resolve para image://appicon/app/...)
    QString execString;   // alvo do atalho (vazio em UWP)
    QString startupClass; // appClassFor(execString, AUMID)
    QString comment;
    QStringList keywords;
    QString target;       // o que execute() abre; vazio = "shell:AppsFolder\<id>" (plano B: o .lnk)
};

// Classe de um app/janela (a mesma regra da classe das janelas): AUMID não vazio → ele;
// senão o nome do exe sem ".exe", minúsculo ("C:\X\Code.exe" → "code").
QString appClassFor(const QString &exePath, const QString &aumid);

// Apps limpos para o catálogo: sem nome (vazio/espaços) saem, id repetido fica só o
// primeiro, id vazio sai; ordenados por nome (sem diferenciar maiúsculas, pelo locale).
QList<AppInfo> cleanApps(const QList<AppInfo> &apps);

// Lista JSON (TAMASHI2_FAKE_APPS) → AppInfo; chaves ausentes ficam vazias, "icon" ausente
// = id, "startupClass" ausente = appClassFor(execString, "").
QList<AppInfo> appsFromJson(const QByteArray &json);

// Ações de sessão do Caelestia (Actions.qml / SessionManager.exec), pelo roteador.
enum class SessionAction { Logout, PowerOff, Reboot, Suspend, Hibernate, SuspendThenHibernate };

// "logout", "poweroff", "reboot", "suspend", "hibernate", "suspendthenhibernate".
QString sessionActionName(SessionAction a);

// O real desliga/reinicia/sai/suspende/hiberna, menos num processo de teste
// (TAMASHI2_TESTING) ou com TAMASHI2_SESSION_ACTIONS=0: aí um aviso por pedido e nada acontece.
bool sessionActionsEnabled();

// Junta argumentos numa linha de comando que o CommandLineToArgvW (e o CRT) separa de
// volta nos mesmos argumentos: sem espaço/tab/aspa vai como está; senão entre aspas,
// com as barras antes de aspa (e no fim) dobradas e a aspa escapada.
QString quoteWindowsArgs(const QStringList &args);

// Como abrir o terminal com um comando (Apps.launch com runInTerminal, ou o apelido
// sozinho). O comando pode trazer texto digitado no launcher (CalcItem): nada dele vira
// metacaractere. Windows Terminal (nome do arquivo wt.exe): `new-tab -d "<dir>" -- <comando>`
// (sem -d se dir vazio, sem `-- …` sem comando, vazio sem os dois), com todo ';' (comando
// e pasta) como '\;'. Outro (cmd.exe): o comando nunca vai para a linha do cmd; abre
// command[0] direto com quoteWindowsArgs(resto) (console novo); sem comando = o próprio
// terminal sem argumentos. A pasta vai como pasta de trabalho do ShellExecute.
// O terminal é o Windows Terminal (nome do arquivo wt.exe, sem diferenciar maiúsculas).
bool isWindowsTerminal(const QString &terminalExe);

struct TerminalLaunch
{
    QString file;
    QString args;
};
TerminalLaunch terminalLaunch(const QString &terminalExe, const QStringList &command, const QString &dir);

class ILaunchSystem
{
public:
    virtual ~ILaunchSystem() = default;

    // Bloqueia (COM do Shell): só numa thread de trabalho, nunca na do QML.
    virtual QList<AppInfo> enumerateApps() = 0;
    // Nunca bloqueia: o pedido sai numa volta posterior do laço (e o ShellExecute numa
    // thread à parte), para um clique que fecha o launcher não destruir o delegate
    // dentro do próprio handler.
    virtual void openLater(const QString &file, const QString &args = {}, const QString &dir = {}) = 0;
    // Pastas a vigiar para recarregar o catálogo (o Iniciar do usuário e o comum).
    // O falso não vigia nada.
    virtual QStringList startMenuFolders() { return {}; }

    // Terminal para os apelidos do Linux (foot, kitty...). Real: o wt.exe do
    // %LOCALAPPDATA%\Microsoft\WindowsApps se existir, senão %ComSpec%. Falso:
    // TAMASHI2_FAKE_TERMINAL ou C:\fake\wt.exe.
    virtual QString terminalExecutable() = 0;
    // Caminho do executável: caminho absoluto existente, ou o nome procurado no PATH
    // (QStandardPaths::findExecutable). Vazio = não achou. O roteador só pergunta por
    // caminho absoluto do Windows ou nome com .exe/.com/.bat/.cmd.
    virtual QString findExecutable(const QString &name) = 0;
    // Nunca bloqueia: a ação sai numa thread à parte (real) ou na próxima volta do laço
    // (falso, que só anota "session <nome>").
    virtual void sessionLater(SessionAction a) = 0;

    static ILaunchSystem &instance();
    // A mesma instância, para quem precisa mantê-la viva numa thread de trabalho
    // (uma troca por setInstanceForTest não a destrói no meio da enumeração).
    static std::shared_ptr<ILaunchSystem> shared();
    // nullptr = volta à escolha no próximo acesso, mas nunca ao real: depois de qualquer
    // setInstanceForTest o processo é de teste e recebe um falso vazio.
    static void setInstanceForTest(std::unique_ptr<ILaunchSystem> system);
};

std::unique_ptr<ILaunchSystem> createWinLaunchSystem();

// Quantas vezes este processo construiu o ILaunchSystem real (os testes conferem 0).
int realLaunchSystemsCreated();
