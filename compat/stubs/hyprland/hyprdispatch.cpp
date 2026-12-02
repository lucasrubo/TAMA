#include "hyprdispatch.h"

#include <QRegularExpression>

namespace {

// "address:0x<hex>" → hwnd; ok = false se o texto não é um endereço válido.
quintptr parseAddress(const QString &s, bool *ok)
{
    static const QRegularExpression re(QStringLiteral("^address:0x([0-9a-fA-F]+)$"));
    const QRegularExpressionMatch m = re.match(s.trimmed());
    *ok = false;
    if (!m.hasMatch())
        return 0;
    const qulonglong n = m.captured(1).toULongLong(ok, 16);
    if (!*ok || n == 0) {
        *ok = false;
        return 0;
    }
    return quintptr(n);
}

// Janela opcional: vazio = ativa (0); senão tem de ser address:0x<hex>.
bool optionalWindow(const QString &arg, quintptr *window)
{
    if (arg.isEmpty()) {
        *window = 0;
        return true;
    }
    bool ok = false;
    *window = parseAddress(arg, &ok);
    return ok;
}

} // namespace

HyprDispatch parseDispatch(const QString &request)
{
    HyprDispatch d;
    const QString req = request.trimmed();
    const qsizetype sp = req.indexOf(QLatin1Char(' '));
    const QString name = sp < 0 ? req : req.left(sp);
    d.arg = sp < 0 ? QString() : req.mid(sp + 1).trimmed();
    const QString &arg = d.arg;

    if (name == QLatin1String("workspace")) {
        static const QRegularExpression rel(QStringLiteral("^r([+-]\\d+)$"));
        static const QRegularExpression abs(QStringLiteral("^\\d+$"));
        if (const QRegularExpressionMatch m = rel.match(arg); m.hasMatch()) {
            d.kind = HyprDispatch::WorkspaceRelative;
            d.number = m.captured(1).toInt();
        } else if (abs.match(arg).hasMatch()) {
            d.kind = HyprDispatch::Workspace;
            d.number = arg.toInt();
        }
        return d;
    }
    if (name == QLatin1String("movetoworkspace")) {
        const qsizetype comma = arg.indexOf(QLatin1Char(','));
        const QString num = (comma < 0 ? arg : arg.left(comma)).trimmed();
        static const QRegularExpression abs(QStringLiteral("^\\d+$"));
        quintptr w = 0;
        if (abs.match(num).hasMatch() && optionalWindow(comma < 0 ? QString() : arg.mid(comma + 1).trimmed(), &w)) {
            d.kind = HyprDispatch::MoveToWorkspace;
            d.number = num.toInt();
            d.window = w;
        }
        return d;
    }
    const struct {
        const char *name;
        HyprDispatch::Kind kind;
    } windowOps[] = {
        {"focuswindow", HyprDispatch::FocusWindow},
        {"killwindow", HyprDispatch::KillWindow},
        {"minimizewindow", HyprDispatch::MinimizeWindow},
        {"pin", HyprDispatch::Pin},
        {"focusalone", HyprDispatch::FocusAlone},
        {"togglefloating", HyprDispatch::ToggleFloating},
    };
    for (const auto &op : windowOps) {
        if (name != QLatin1String(op.name))
            continue;
        // focus/kill sem endereço não caem na ativa (fechar a janela errada): Unknown.
        const bool needsAddress = op.kind == HyprDispatch::FocusWindow || op.kind == HyprDispatch::KillWindow
            || op.kind == HyprDispatch::MinimizeWindow
            || op.kind == HyprDispatch::FocusAlone;
        quintptr w = 0;
        if (!(needsAddress && arg.isEmpty()) && optionalWindow(arg, &w)) {
            d.kind = op.kind;
            d.window = w;
        }
        return d;
    }
    if (name == QLatin1String("togglespecialworkspace")) {
        d.kind = HyprDispatch::ToggleSpecial;
        return d;
    }
    if (name == QLatin1String("dpms")) {
        d.kind = HyprDispatch::Dpms;
        return d;
    }
    // Tamashi v2: Win+seta (tiling). Mesma sintaxe do Hyprland; só a janela ativa.
    if (name == QLatin1String("movewindow")) {
        static const QString dirs = QStringLiteral("lrud");
        const qsizetype i = arg.size() == 1 ? dirs.indexOf(arg.at(0)) : -1;
        if (i >= 0) {
            d.kind = HyprDispatch::MoveWindow;
            d.number = int(i);
        }
        return d;
    }
    return d;
}
