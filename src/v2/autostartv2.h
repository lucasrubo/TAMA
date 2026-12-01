#pragma once

// Partida automática do v2: tarefa agendada "Tamashi2" (gatilho de logon do usuário,
// sem elevação, ou elevada com --admin) que sobe o tamashi2.exe no modo Explorer, e a convivência com a tarefa
// "Tamashi" do v1: ao instalar, a do v1 é desabilitada (se existia e estava ligada) e
// a marca vai para <stateDir>/autostart.json; ao desinstalar, só é reabilitada se foi
// o v2 que a desabilitou. O v2 nunca cria, apaga nem altera a tarefa do v1 além do
// liga/desliga.
//
// install() é tudo ou nada: se não der para desabilitar o v1 e gravar a marca, a
// tarefa do v2 é desfeita e devolve false. Limite conhecido: se o usuário reabilitar a
// tarefa do v1 à mão, ou o instalador do v1 a recriar, as duas sobem no logon até rodar
// --install-autostart de novo (o --takeover do v2 fecha um v1 em execução, na medida do
// possível, mas a interação existe).

#include <QString>
#include <QStringList>

#include <functional>

namespace v2::autostart {

struct IRunner {
    virtual ~IRunner() = default;
    // Roda "schtasks.exe <args>"; devolve o código de saída (-1 se não rodou ou não
    // respondeu a tempo). A saída (stdout+stderr) vai em *out, quando dado.
    virtual int schtasks(const QStringList &args, QString *out) = 0;
};

// O schtasks.exe de verdade (escondido, sem pergunta no console, 8 s de limite).
IRunner *realRunner();

// XML da tarefa. user vazio = USERDOMAIN\USERNAME do processo. Gatilho de logon só
// quando logon é true; RunLevel HighestAvailable só com admin.
QString buildTaskXml(const QString &exePath, const QStringList &arguments, bool logon, bool admin,
                     const QString &user = {});
// DOMÍNIO\usuário; se um dos dois falta, usa fallback (padrão: GetUserNameExW
// NameSamCompatible, depois GetUserNameW). Nunca devolve só "\\".
QString userIdFrom(const QString &domain, const QString &user, const std::function<QString()> &fallback = {});
// Tarefa do v2: logon do usuário, "<exe>" sem argumentos (modo Explorer), sem limite de
// tempo; admin = RunLevel HighestAvailable (sobe elevado; criar a tarefa exige elevação).
QString buildTaskXml(const QString &exePath, bool admin = false);
// Grava o XML em UTF-16 com BOM (o que o schtasks /xml lê).
bool writeTaskXmlFile(const QString &path, const QString &xml);

bool install(IRunner &r, const QString &exePath, bool admin = false);
bool uninstall(IRunner &r);

// --install-autostart / --uninstall-autostart: sem app Qt, com o runner real; deixa
// uma linha (hora, ação, resultado) em <stateDir>/autostart.log. 0 = ok, 1 = falhou.
int runCommand(bool install, bool admin = false);

} // namespace v2::autostart
