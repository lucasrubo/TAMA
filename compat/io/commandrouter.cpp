#include "commandrouter.h"

#include "launchsystem.h"

#include <QDebug>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>

#include <optional>

#include <windows.h>

#ifndef TAMASHI_VERSION
#define TAMASHI_VERSION "2.0.0"
#endif

namespace {

std::function<void()> &lockAction()
{
    static std::function<void()> action = [] { LockWorkStation(); };
    return action;
}

QSet<QString> &warnedCommands()
{
    static QSet<QString> set;
    return set;
}

QMutex &warnedMutex()
{
    static QMutex m;
    return m;
}

// Um aviso por comando distinto (o Caelestia repete `nmcli monitor` a cada 2 s);
// TAMASHI2_TRACE_CMDS=1 volta a avisar em toda execução.
bool shouldWarn(const QString &command)
{
    if (qEnvironmentVariableIntValue("TAMASHI2_TRACE_CMDS") != 0)
        return true;
    QMutexLocker lock(&warnedMutex());
    if (warnedCommands().contains(command))
        return false;
    warnedCommands().insert(command);
    return true;
}

QString version()
{
    return QStringLiteral(TAMASHI_VERSION);
}

// `caelestia --version` direto ou pelo wrapper `sh -c "caelestia --version 2>/dev/null"`.
bool isCaelestiaVersion(const QStringList &args)
{
    if (args.size() == 2 && args[0] == u"caelestia" && args[1] == u"--version")
        return true;
    if (args.size() >= 3 && args[0] == u"sh" && args[1] == u"-c") {
        const QString script = args[2].trimmed();
        return script == u"caelestia --version" || script.startsWith(u"caelestia --version ");
    }
    return false;
}

RouteResult unrouted(const QStringList &args)
{
    const QString command = args.join(u' ');
    if (shouldWarn(command))
        qWarning().noquote() << "[cmd] sem rota:" << command;
    return {false, 127, {}};
}

QMutex &extraMutex()
{
    static QMutex m;
    return m;
}

QHash<QString, CommandRouter::ExtraRoute> &extraRoutes()
{
    static QHash<QString, CommandRouter::ExtraRoute> routes;
    return routes;
}

std::optional<RouteResult> routeExtra(const QStringList &args, bool detached)
{
    QList<CommandRouter::ExtraRoute> routes;
    {
        QMutexLocker lock(&extraMutex());
        routes = extraRoutes().values();
    }
    for (const auto &r : routes)
        if (auto result = r(args, detached))
            return result;
    return std::nullopt;
}

// O que roda dentro do v2; nullopt = sem rota aqui (sem avisar).
std::optional<RouteResult> routeInternal(const QStringList &args, bool detached)
{
    if (auto r = routeExtra(args, detached))
        return r;
    if (args.size() == 2 && (args[0] == u"quickshell" || args[0] == u"qs") && args[1] == u"--version")
        return RouteResult{true, 0, QStringLiteral("Quickshell %1 (Tamashi2)\n").arg(version())};
    if (isCaelestiaVersion(args))
        return RouteResult{true, 0, QStringLiteral("caelestia-cli %1 (Tamashi2)\n").arg(version())};
    if (args == QStringList{QStringLiteral("loginctl"), QStringLiteral("lock-session")}) {
        if (const auto &action = lockAction())
            action();
        return RouteResult{true, 0, {}};
    }
    return std::nullopt;
}

// A mesma normalização do SessionManager::exec upstream
// (caelestia/plugin/src/Caelestia/Services/sessionmanager.cpp).
std::optional<SessionAction> sessionActionFor(const QStringList &command)
{
    if (command.isEmpty())
        return std::nullopt;
    QString cmd = command.first();
    if ((cmd == u"systemctl" || cmd == u"loginctl") && command.size() == 2)
        cmd = command.at(1);
    else if (cmd == u"loginctl" && command.size() == 3 && command.at(1) == u"terminate-user"
             && command.at(2).isEmpty())
        cmd = QStringLiteral("logout");
    // Como o upstream: systemctl/loginctl só com o comando exato (size 2); o resto pelo
    // primeiro token ("systemctl poweroff now" fica "systemctl" e não casa).
    cmd =cmd.remove(u'-').remove(u'_').toLower();
    static const QHash<QString, SessionAction> actions = {
        {QStringLiteral("logout"), SessionAction::Logout},
        {QStringLiteral("poweroff"), SessionAction::PowerOff},
        {QStringLiteral("reboot"), SessionAction::Reboot},
        {QStringLiteral("suspend"), SessionAction::Suspend},
        {QStringLiteral("hibernate"), SessionAction::Hibernate},
        {QStringLiteral("suspendthenhibernate"), SessionAction::SuspendThenHibernate},
    };
    const auto it = actions.constFind(cmd);
    if (it == actions.constEnd())
        return std::nullopt;
    return *it;
}

bool isTerminalAlias(const QString &name)
{
    static const QStringList aliases = {QStringLiteral("foot"),    QStringLiteral("kitty"),
                                        QStringLiteral("alacritty"), QStringLiteral("wezterm"),
                                        QStringLiteral("ghostty"), QStringLiteral("xdg-terminal-exec")};
    return aliases.contains(name);
}

bool isTermWrapper(const QString &arg)
{
    return arg == u"wrap_term_launch.sh" || arg.endsWith(u"/wrap_term_launch.sh")
        || arg.endsWith(u"\\wrap_term_launch.sh");
}

// Caminho absoluto do Windows (C:\..., C:/..., \\servidor\...); "/usr/bin/x" não é.
bool isWindowsAbsolute(const QString &s)
{
    if (s.size() >= 3 && s[0].isLetter() && s[1] == u':' && (s[2] == u'\\' || s[2] == u'/'))
        return true;
    return s.startsWith(u"\\\\");
}

bool hasWindowsExeSuffix(const QString &s)
{
    for (const char *ext : {".exe", ".com", ".bat", ".cmd"})
        if (s.endsWith(QLatin1String(ext), Qt::CaseInsensitive) && s.size() > 4)
            return true;
    return false;
}

} // namespace

RouteResult CommandRouter::route(const QStringList &args)
{
    if (auto r = routeInternal(args, false))
        return *r;
    return unrouted(args);
}

RouteResult CommandRouter::routeDetached(const QStringList &args, const QString &workingDirectory)
{
    if (auto r = routeInternal(args, true))
        return *r;
    if (args.isEmpty())
        return unrouted(args);
    ILaunchSystem &sys = ILaunchSystem::instance();
    if (const auto action = sessionActionFor(args)) {
        sys.sessionLater(*action);
        return {true, 0, {}};
    }
    const QString &first = args.first();
    if (isTerminalAlias(first)) {
        QStringList rest = args.mid(1);
        if (!rest.isEmpty() && isTermWrapper(rest.first()))
            rest.removeFirst();
        // Opção do terminal do Linux (`kitty -e x`, `wezterm start -- x`): não traduzimos.
        if (!rest.isEmpty() && (rest.first().startsWith(u'-') || rest.first() == u"start"))
            return unrouted(args);
        const QString terminal = sys.terminalExecutable();
        if (!rest.isEmpty() && !isWindowsTerminal(terminal)) {
            // Sem wt o programa abre direto pelo ShellExecute: só um .exe de verdade,
            // achado pelo findExecutable, e pelo caminho resolvido (nunca um nome nu do
            // Linux, .bat/.cmd, .vbs, URL ou outra associação de arquivo).
            const QString &prog = rest.first();
            const QString path = prog.contains(u"://") ? QString() : sys.findExecutable(prog);
            if (path.isEmpty() || !isWindowsAbsolute(path)
                || !path.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive))
                return unrouted(args);
            rest.first() = path;
        }
        const TerminalLaunch t = terminalLaunch(terminal, rest, workingDirectory);
        sys.openLater(t.file, t.args, workingDirectory);
        return {true, 0, {}};
    }
    if (first == u"xdg-open" && args.size() == 2 && !args[1].isEmpty()) {
        sys.openLater(args[1]);
        return {true, 0, {}};
    }
    if (isWindowsAbsolute(first) || hasWindowsExeSuffix(first)) {
        const QString path = sys.findExecutable(first);
        if (!path.isEmpty()) {
            sys.openLater(path, quoteWindowsArgs(args.mid(1)), workingDirectory);
            return {true, 0, {}};
        }
    }
    return unrouted(args);
}

std::function<void()> CommandRouter::setLockAction(std::function<void()> action)
{
    std::function<void()> old = std::move(lockAction());
    lockAction() = std::move(action);
    return old;
}

void CommandRouter::setExtraRoute(const QString &key, ExtraRoute route)
{
    QMutexLocker lock(&extraMutex());
    if (route)
        extraRoutes().insert(key, std::move(route));
    else
        extraRoutes().remove(key);
}

void CommandRouter::resetWarnings()
{
    QMutexLocker lock(&warnedMutex());
    warnedCommands().clear();
}
