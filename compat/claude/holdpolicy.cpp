#include "holdpolicy.h"

#include <cstdlib>

namespace claude {

QString alertType(Kind kind)
{
    switch (kind) {
    case Kind::Permission: return QStringLiteral("permission");
    case Kind::Question: return QStringLiteral("question");
    case Kind::Stop: return QStringLiteral("done");
    default: return {};
    }
}

int holdSeconds(Kind kind, int holdAsk, int holdDone)
{
    switch (kind) {
    case Kind::Permission:
    case Kind::Question: return holdAsk;
    case Kind::Stop: return holdDone;
    default: return 0;
    }
}

int clampHold(int sec)
{
    static const int allowed[] = {0, 10, 20, 30, 60, 120};
    int best = 0;
    for (int a : allowed)
        if (std::abs(a - sec) < std::abs(best - sec))
            best = a;
    return best;
}

bool isLoud(const HoldInput &in)
{
    return !in.sessionFocused && !(in.quiet && in.fullscreenApp);
}

bool shouldHold(const HoldInput &in)
{
    if (!waitsForAnswer(in.kind) || in.holdSec <= 0)
        return false;
    if (in.mode != QLatin1String("open") || in.hiddenProject)
        return false;
    if (in.kind == Kind::Stop && in.stopHookActive) // evita laço de Stop
        return false;
    if (in.sessionFocused) // a janela da sessão já está na frente (e não conta como tela cheia)
        return false;
    if (in.quiet && in.fullscreenApp)
        return false;
    if (in.desktop && !in.interactiveDesktop)
        return false;
    return true;
}

bool isDesktopChain(const QStringList &exePaths)
{
    bool seenCli = false;
    for (const QString &p : exePaths) {
        const QString path = QString(p).replace(u'/', u'\\');
        const QString name = path.mid(path.lastIndexOf(u'\\') + 1);
        if (name.compare(QLatin1String("claude.exe"), Qt::CaseInsensitive) != 0)
            continue;
        if (path.contains(QLatin1String("\\WindowsApps\\Claude_"), Qt::CaseInsensitive)
            || path.contains(QLatin1String("\\AnthropicClaude\\"), Qt::CaseInsensitive))
            return true;
        if (seenCli)
            return true;
        seenCli = true;
    }
    return false;
}

bool isShellHost(const QString &exePath)
{
    const QString path = QString(exePath).replace(u'/', u'\\');
    const QString name = path.mid(path.lastIndexOf(u'\\') + 1);
    return name.compare(QLatin1String("explorer.exe"), Qt::CaseInsensitive) == 0
        || name.compare(QLatin1String("sihost.exe"), Qt::CaseInsensitive) == 0;
}

bool sessionFocused(qint64 fgPid, const QList<qint64> &ancestors, const QStringList &exePaths)
{
    if (fgPid <= 0)
        return false;
    const qsizetype i = ancestors.indexOf(fgPid);
    if (i < 0)
        return false;
    return i >= exePaths.size() || !isShellHost(exePaths.at(i));
}

}
