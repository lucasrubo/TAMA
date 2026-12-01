#include "v2/autostartv2.h"

#include "v2/identity.h"
#include "v2/paths.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>

#include <windows.h>
#define SECURITY_WIN32
#include <security.h>

#include <functional>
#include <optional>

namespace v2::autostart {

namespace {

// A tarefa do v1. Único lugar do v2 que a nomeia: só para consultá-la e ligar/desligar
// (nunca criar, apagar nem trocar). Não casa com a regra kTaskName do check_identity.
const QString kV1TaskName = QStringLiteral("Tamashi");

class RealRunner : public IRunner
{
public:
    int schtasks(const QStringList &args, QString *out) override
    {
        if (out)
            out->clear();
        QProcess p;
        p.setProcessChannelMode(QProcess::MergedChannels);
        p.start(QStringLiteral("schtasks.exe"), args);
        // Nada de pergunta no console (senha): sem entrada, ele falha na hora.
        p.closeWriteChannel();
        if (!p.waitForFinished(8000)) {
            p.kill();
            p.waitForFinished(1000);
            qWarning() << "autostart: schtasks não respondeu" << args.value(0);
            return -1;
        }
        if (out)
            *out = QString::fromLocal8Bit(p.readAll());
        return p.exitStatus() == QProcess::NormalExit ? p.exitCode() : -1;
    }
};

QString escapeXml(QString s)
{
    return s.replace(u'&', QStringLiteral("&amp;"))
        .replace(u'<', QStringLiteral("&lt;"))
        .replace(u'>', QStringLiteral("&gt;"));
}

QString quoteArg(const QString &s)
{
    return s.contains(u' ') || s.contains(u'"') ? u'"' + QString(s).replace(u'"', QStringLiteral("\\\"")) + u'"' : s;
}

QString stateFilePath()
{
    return QDir(v2::stateDir()).filePath(QStringLiteral("autostart.json"));
}

// Ausente, ilegível ou de outro formato = false.
bool v1TaskDisabledMark()
{
    QFile f(stateFilePath());
    if (!f.open(QIODevice::ReadOnly))
        return false;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject())
        return false;
    const QJsonValue v = doc.object().value(QStringLiteral("v1TaskDisabled"));
    return v.isBool() && v.toBool();
}

bool saveV1TaskDisabledMark(bool value)
{
    QSaveFile f(stateFilePath());
    if (!f.open(QIODevice::WriteOnly))
        return false;
    f.write(QJsonDocument(QJsonObject{{QStringLiteral("v1TaskDisabled"), value}}).toJson(QJsonDocument::Compact));
    return f.commit();
}

// Unknown: a consulta estourou o tempo ou saiu com código que não é "não existe".
enum class V1State { Absent, Unknown, Enabled, Disabled };

V1State queryV1(IRunner &r)
{
    QString out;
    const int code = r.schtasks({QStringLiteral("/query"), QStringLiteral("/tn"), kV1TaskName, QStringLiteral("/xml")}, &out);
    if (code == 1)
        return V1State::Absent; // o schtasks sai com 1 quando a tarefa não existe (em qualquer idioma)
    if (code != 0)
        return V1State::Unknown;
    // Tarefa desabilitada: <Enabled>false</Enabled> dentro de <Settings> (o dos gatilhos é outro).
    static const QRegularExpression settingsDisabled(
        QStringLiteral("<Settings>.*?<Enabled>\\s*false\\s*</Enabled>.*?</Settings>"),
        QRegularExpression::DotMatchesEverythingOption | QRegularExpression::CaseInsensitiveOption);
    return settingsDisabled.match(out).hasMatch() ? V1State::Disabled : V1State::Enabled;
}

QString systemUserName()
{
    wchar_t buf[512];
    ULONG n = ULONG(std::size(buf));
    if (GetUserNameExW(NameSamCompatible, buf, &n) && n > 0)
        return QString::fromWCharArray(buf, int(n));
    DWORD m = DWORD(std::size(buf));
    if (GetUserNameW(buf, &m) && m > 1)
        return QString::fromWCharArray(buf, int(m) - 1);
    return {};
}

QString exePathNow()
{
    wchar_t buf[MAX_PATH * 2];
    const DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(std::size(buf)));
    return QDir::toNativeSeparators(QString::fromWCharArray(buf, int(n)));
}

} // namespace

QString userIdFrom(const QString &domain, const QString &user, const std::function<QString()> &fallback)
{
    if (!domain.isEmpty() && !user.isEmpty())
        return domain + QLatin1Char('\\') + user;
    return fallback ? fallback() : systemUserName();
}

IRunner *realRunner()
{
    static RealRunner runner;
    return &runner;
}

QString buildTaskXml(const QString &exePath, const QStringList &arguments, bool logon, bool admin, const QString &userIn)
{
    const QString user = userIn.isEmpty() ? userIdFrom(qEnvironmentVariable("USERDOMAIN"), qEnvironmentVariable("USERNAME")) : userIn;
    // Gatilho de logon só deste usuário, 10 s depois do logon (o Explorer do userinit
    // costuma estar de pé; o app ainda espera até 60 s por ele com --takeover); prioridade
    // 2 = acima do normal (o padrão das tarefas, 7, é abaixo do normal e atrasaria a subida).
    const QString triggers = logon
        ? QStringLiteral("<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>%1</UserId>"
                         "<Delay>PT10S</Delay></LogonTrigger></Triggers>")
              .arg(escapeXml(user))
        : QStringLiteral("<Triggers/>");
    QStringList quoted;
    for (const QString &a : arguments)
        quoted << quoteArg(a);
    const QString args = arguments.isEmpty() ? QString() : QStringLiteral("<Arguments>%1</Arguments>").arg(escapeXml(quoted.join(u' ')));
    return QStringLiteral(
               "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
               "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
               "  %3\n"
               "  <Principals><Principal id=\"Author\"><UserId>%1</UserId><LogonType>InteractiveToken</LogonType>"
               "<RunLevel>%4</RunLevel></Principal></Principals>\n"
               "  <Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
               "<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
               "<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
               "<AllowStartOnDemand>true</AllowStartOnDemand>"
               "<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>2</Priority></Settings>\n"
               "  <Actions Context=\"Author\"><Exec><Command>%2</Command>%5</Exec></Actions>\n"
               "</Task>\n")
        .arg(escapeXml(user), escapeXml(u'"' + exePath + u'"'), triggers,
             admin ? QStringLiteral("HighestAvailable") : QStringLiteral("LeastPrivilege"), args);
}

QString buildTaskXml(const QString &exePath, bool admin)
{
    // Modo Explorer é o padrão (2026-11-25): sobe sem --takeover. admin = RunLevel
    // HighestAvailable (sobe elevado sem pedir o UAC no logon; criar exige elevação).
    return buildTaskXml(exePath, {}, true, admin);
}

bool writeTaskXmlFile(const QString &path, const QString &xml)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    // O schtasks lê o XML em UTF-16 com BOM.
    f.write("\xFF\xFE", 2);
    f.write(reinterpret_cast<const char *>(xml.utf16()), xml.size() * 2);
    const bool ok = f.flush();
    f.close();
    return ok;
}

namespace {

// Desfaz o /create, mas só se esta chamada criou a tarefa: uma que já existia (e
// funcionava) nunca é apagada; o /create /f só a trocou pela mesma definição.
void rollbackOwnTask(IRunner &r, bool ownExisted)
{
    if (ownExisted) {
        qWarning() << "autostart: falhou, mas a tarefa Tamashi2 já existia e foi mantida";
        return;
    }
    if (r.schtasks({QStringLiteral("/delete"), QStringLiteral("/tn"), v2::taskName(), QStringLiteral("/f")}, nullptr) != 0)
        qWarning() << "autostart: rollback failed: Tamashi2 remains";
    else
        qInfo() << "autostart: rollback: Tamashi2 removida";
}

} // namespace

// Tudo ou nada: ou a tarefa do v2 existe e o v1 não vai subir junto (desabilitado por
// nós, com a marca gravada, ou inexistente/já desabilitado pelo usuário), ou, se a
// tarefa do v2 não existia antes, nada fica (false). Reinstalar sobre uma tarefa que já
// existia (ou cuja existência não deu para confirmar) nunca a apaga.
bool install(IRunner &r, const QString &exePath, bool admin)
{
    // Consulta inconclusiva (timeout etc.) conta como "já existia": nunca apaga o que talvez funcione.
    const bool ownExisted = r.schtasks({QStringLiteral("/query"), QStringLiteral("/tn"), v2::taskName()}, nullptr) != 1;
    {
        QTemporaryDir dir; // apagada ao sair do bloco, com ou sem falha
        if (!dir.isValid())
            return false;
        const QString path = dir.filePath(QStringLiteral("tamashi2-task.xml"));
        if (!writeTaskXmlFile(path, buildTaskXml(exePath, admin)))
            return false;
        const int code = r.schtasks({QStringLiteral("/create"), QStringLiteral("/tn"), v2::taskName(),
                                     QStringLiteral("/xml"), QDir::toNativeSeparators(path), QStringLiteral("/f")}, nullptr);
        if (code != 0) {
            qWarning() << "autostart: /create falhou" << code;
            return false; // nada mais é tocado
        }
    }
    switch (queryV1(r)) {
    case V1State::Absent:
    case V1State::Disabled:
        return true; // sem tarefa do v1, ou já desabilitada (por outro): sem marca
    case V1State::Unknown:
        qWarning() << "autostart: estado da tarefa do v1 desconhecido";
        rollbackOwnTask(r, ownExisted);
        return false;
    case V1State::Enabled:
        break;
    }
    const bool prevMark = v1TaskDisabledMark();
    // A marca vem antes do /disable: nunca fica um v1 desabilitado sem marca.
    if (!saveV1TaskDisabledMark(true)) {
        qWarning() << "autostart: não consegui gravar a marca";
        rollbackOwnTask(r, ownExisted);
        return false;
    }
    if (r.schtasks({QStringLiteral("/change"), QStringLiteral("/tn"), kV1TaskName, QStringLiteral("/disable")}, nullptr) != 0) {
        // O /disable pode ter valido apesar do erro ou do tempo esgotado: confere uma vez.
        const V1State again = queryV1(r);
        if (again == V1State::Disabled) {
            qInfo() << "autostart: /disable falhou mas a tarefa do v1 está desabilitada; mantida a marca";
            return true;
        }
        if (again != V1State::Enabled) {
            // Pode ter valido ou não: lado seguro. Marca true (/enable num v1 ligado é inofensivo)
            // e a tarefa do v2 fica (dois shells no logon são melhores que nenhum).
            qWarning() << "autostart: estado do v1 desconhecido após /disable; mantendo tarefa e marca";
            return false;
        }
        qWarning() << "autostart: não consegui desabilitar a tarefa do v1";
        if (!saveV1TaskDisabledMark(ownExisted ? prevMark : false))
            qWarning() << "autostart: não consegui restaurar a marca";
        rollbackOwnTask(r, ownExisted);
        return false;
    }
    return true;
}

bool uninstall(IRunner &r)
{
    // (Lacunas conhecidas: o 1 como "não existe" não depende do idioma mas é só o código; confirmar
    // com /query /fo csv /nh fica como evolução. Se a consulta estourou e a tarefa já não existia,
    // o /delete falha e devolve false à toa.)
    // Só "não existe" claro (saída 1) dispensa o /delete; timeout ou outro código = tenta apagar.
    const int q = r.schtasks({QStringLiteral("/query"), QStringLiteral("/tn"), v2::taskName()}, nullptr);
    if (q != 1) {
        if (r.schtasks({QStringLiteral("/delete"), QStringLiteral("/tn"), v2::taskName(), QStringLiteral("/f")}, nullptr) != 0) {
            // A tarefa do v2 pode continuar: não reabilita o v1 (subiriam os dois) e mantém a marca.
            qWarning() << "autostart: /delete falhou; a tarefa do v1 continua como está";
            return false;
        }
    }

    if (!v1TaskDisabledMark())
        return true;
    if (r.schtasks({QStringLiteral("/change"), QStringLiteral("/tn"), kV1TaskName, QStringLiteral("/enable")}, nullptr) == 0)
        return saveV1TaskDisabledMark(false);
    // Só a ausência confirmada do v1 tira a marca; timeout ou erro: fica, e falha.
    if (queryV1(r) == V1State::Absent)
        return saveV1TaskDisabledMark(false);
    qWarning() << "autostart: não consegui reabilitar a tarefa do v1; marca mantida";
    return false;
}

int runCommand(bool doInstall, bool admin)
{
    // QProcess e QTemporaryDir pedem um QCoreApplication (sem GUI, sem janela).
    int argc = 1;
    char name[] = "tamashi2";
    char *argv[] = {name, nullptr};
    std::optional<QCoreApplication> app;
    if (!QCoreApplication::instance())
        app.emplace(argc, argv);
    const bool ok = doInstall ? install(*realRunner(), exePathNow(), admin) : uninstall(*realRunner());
    QFile log(QDir(v2::stateDir()).filePath(QStringLiteral("autostart.log")));
    if (log.size() > 256 * 1024)
        log.remove();
    if (log.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        log.write(QStringLiteral("%1 %2 result=%3 pid=%4\n")
                      .arg(QDateTime::currentDateTime().toString(Qt::ISODateWithMs),
                           doInstall ? (admin ? QStringLiteral("--install-autostart --admin") : QStringLiteral("--install-autostart"))
                                     : QStringLiteral("--uninstall-autostart"),
                           ok ? QStringLiteral("ok") : QStringLiteral("failed"))
                      .arg(GetCurrentProcessId())
                      .toUtf8());
    }
    return ok ? 0 : 1;
}

} // namespace v2::autostart
