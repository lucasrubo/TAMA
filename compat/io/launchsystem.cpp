// Instância do ILaunchSystem, o falso do app (TAMASHI2_SYSTEM) e as funções puras.
#include "io/launchsystem.h"
#include "io/launchsystem_fake.h"

#include "v2/system.h"

#include <QCollator>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QSet>

#include <algorithm>
#include <atomic>

QString appClassFor(const QString &exePath, const QString &aumid)
{
    if (!aumid.trimmed().isEmpty())
        return aumid.trimmed();
    QString file = exePath.trimmed();
    if (file.isEmpty())
        return {};
    file.replace(QLatin1Char('\\'), QLatin1Char('/'));
    file = file.mid(file.lastIndexOf(QLatin1Char('/')) + 1);
    if (file.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
        file.chop(4);
    return file.toLower();
}

QList<AppInfo> cleanApps(const QList<AppInfo> &apps)
{
    QList<AppInfo> out;
    QSet<QString> seen;
    for (const AppInfo &a : apps) {
        // Aspas quebrariam a linha de comando do explorer.exe (launch.cpp, elevado);
        // nenhum AUMID nem caminho do Windows tem aspas.
        const bool quoted = a.id.contains(QLatin1Char('"')) || a.target.contains(QLatin1Char('"'));
        if (a.id.isEmpty() || quoted || a.name.trimmed().isEmpty() || seen.contains(a.id))
            continue;
        seen.insert(a.id);
        out << a;
    }
    QCollator coll;
    coll.setCaseSensitivity(Qt::CaseInsensitive);
    coll.setNumericMode(true);
    std::stable_sort(out.begin(), out.end(),
                     [&coll](const AppInfo &a, const AppInfo &b) { return coll.compare(a.name, b.name) < 0; });
    return out;
}

QList<AppInfo> appsFromJson(const QByteArray &json)
{
    QList<AppInfo> out;
    const QJsonArray arr = QJsonDocument::fromJson(json).array();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        AppInfo a;
        a.id = o.value(QLatin1String("id")).toString();
        a.name = o.value(QLatin1String("name")).toString();
        a.icon = o.contains(QLatin1String("icon")) ? o.value(QLatin1String("icon")).toString() : a.id;
        a.execString = o.value(QLatin1String("execString")).toString();
        a.startupClass = o.contains(QLatin1String("startupClass"))
            ? o.value(QLatin1String("startupClass")).toString()
            : appClassFor(a.execString, QString());
        a.comment = o.value(QLatin1String("comment")).toString();
        a.target = o.value(QLatin1String("target")).toString();
        for (const QJsonValue &k : o.value(QLatin1String("keywords")).toArray())
            a.keywords << k.toString();
        out << a;
    }
    return out;
}

QString sessionActionName(SessionAction a)
{
    switch (a) {
    case SessionAction::Logout: return QStringLiteral("logout");
    case SessionAction::PowerOff: return QStringLiteral("poweroff");
    case SessionAction::Reboot: return QStringLiteral("reboot");
    case SessionAction::Suspend: return QStringLiteral("suspend");
    case SessionAction::Hibernate: return QStringLiteral("hibernate");
    case SessionAction::SuspendThenHibernate: return QStringLiteral("suspendthenhibernate");
    }
    return {};
}

bool sessionActionsEnabled()
{
    // Ligado por padrão (2026-11-26: desligar/reiniciar/sair têm de funcionar no uso real);
    // nunca num processo de teste, e TAMASHI2_SESSION_ACTIONS=0 desliga.
    if (qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        return false;
    return qEnvironmentVariable("TAMASHI2_SESSION_ACTIONS") != QLatin1String("0");
}

namespace {

// Um argumento pelas regras do CommandLineToArgvW; force = sempre entre aspas.
QString quoteArg(const QString &arg, bool force)
{
    if (!force && !arg.isEmpty() && !arg.contains(QLatin1Char(' ')) && !arg.contains(QLatin1Char('\t'))
        && !arg.contains(QLatin1Char('\n')) && !arg.contains(QLatin1Char('\v')) && !arg.contains(QLatin1Char('"')))
        return arg;
    QString out = QStringLiteral("\"");
    int backslashes = 0;
    for (const QChar c : arg) {
        if (c == QLatin1Char('\\')) {
            ++backslashes;
            continue;
        }
        if (c == QLatin1Char('"')) {
            out += QString(backslashes * 2 + 1, QLatin1Char('\\'));
            out += c;
        } else {
            out += QString(backslashes, QLatin1Char('\\'));
            out += c;
        }
        backslashes = 0;
    }
    out += QString(backslashes * 2, QLatin1Char('\\')); // a aspa final não fica escapada
    out += QLatin1Char('"');
    return out;
}

} // namespace

QString quoteWindowsArgs(const QStringList &args)
{
    QStringList parts;
    parts.reserve(args.size());
    for (const QString &a : args)
        parts << quoteArg(a, false);
    return parts.join(QLatin1Char(' '));
}

namespace {

// O wt.exe separa subcomandos em todo ';' solto, mesmo dentro de um argumento entre
// aspas (a divisão é depois do CommandLineToArgvW); '\;' é o ';' literal.
QString escapeWtSemicolons(QString s)
{
    return s.replace(QLatin1Char(';'), QStringLiteral("\\;"));
}

} // namespace

bool isWindowsTerminal(const QString &terminalExe)
{
    const QString name = QFileInfo(QString(terminalExe).replace(QLatin1Char('\\'), QLatin1Char('/'))).fileName();
    return name.compare(QLatin1String("wt.exe"), Qt::CaseInsensitive) == 0;
}

TerminalLaunch terminalLaunch(const QString &terminalExe, const QStringList &command, const QString &dir)
{
    TerminalLaunch t{terminalExe, {}};
    if (isWindowsTerminal(terminalExe)) {
        // `new-tab [-d "<dir>"] -- <comando>`: o subcomando explícito e o `--` impedem que
        // um primeiro token como new-tab, split-pane, -p ou --help vire opção do wt.
        if (dir.isEmpty() && command.isEmpty())
            return t;
        QStringList parts{QStringLiteral("new-tab")};
        if (!dir.isEmpty())
            parts << QStringLiteral("-d") << quoteArg(escapeWtSemicolons(dir), true);
        if (!command.isEmpty()) {
            QStringList escaped;
            for (const QString &a : command)
                escaped << escapeWtSemicolons(a);
            parts << QStringLiteral("--") << quoteWindowsArgs(escaped);
        }
        t.args = parts.join(QLatin1Char(' '));
    } else if (!command.isEmpty()) {
        // Sem wt o comando nunca passa pela linha do cmd (a expansão de %…% roda antes de
        // qualquer escape e o valor expandido é reanalisado com & | < >): o próprio
        // programa abre direto, com os argumentos só nas aspas do CRT. Um programa de
        // console aberto pelo v2 (GUI, sem console) ganha um console novo.
        t.file = command.first();
        t.args = quoteWindowsArgs(command.mid(1));
    }
    // Sem comando: o cmd.exe sozinho (terminal vazio), sem argumentos.
    return t;
}

namespace {

QMutex g_instanceMu;
std::atomic<int> g_realCreated{0};
bool g_testInstalled = false; // algum setInstanceForTest(): processo de teste

// Processo de teste ou sistema falso: nunca o real. TAMASHI2_TESTING vem do CMake de
// todos os testes (tests/compat/CMakeLists.txt), inclusive os que carregam o shell inteiro.
bool mustBeFake()
{
    return g_testInstalled || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}
std::shared_ptr<ILaunchSystem> g_instance;

std::shared_ptr<ILaunchSystem> createDefault()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[launch] usando o ILaunchSystem real");
        return createWinLaunchSystem();
    }
    static std::atomic<bool> warned{false};
    if (!v2::sys::usingFakeSystem() && qEnvironmentVariableIsSet("TAMASHI2_TESTING") && !warned.exchange(true))
        qWarning("[launch] ILaunchSystem: usando FAKE porque TAMASHI2_TESTING está definido");
    // Sistema falso (TAMASHI2_SYSTEM) ou teste: nunca o real, nem com valor desconhecido.
    auto fake = std::make_shared<FakeLaunchSystem>();
    fake->apps = appsFromJson(qgetenv("TAMASHI2_FAKE_APPS"));
    fake->logToFakeSystem = v2::sys::usingFakeSystem();
    return fake;
}

} // namespace

std::shared_ptr<ILaunchSystem> ILaunchSystem::shared()
{
    QMutexLocker l(&g_instanceMu);
    if (!g_instance)
        g_instance = createDefault();
    return g_instance;
}

int realLaunchSystemsCreated()
{
    return g_realCreated.load();
}

ILaunchSystem &ILaunchSystem::instance()
{
    return *shared();
}

void ILaunchSystem::setInstanceForTest(std::unique_ptr<ILaunchSystem> system)
{
    QMutexLocker l(&g_instanceMu);
    g_testInstalled = true; // daqui em diante a volta à escolha normal é sempre o falso
    g_instance = std::move(system);
}
