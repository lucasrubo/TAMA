#include "paths.h"

#include <QDir>
#include <QStandardPaths>

namespace v2 {

QString stateDir()
{
    // TAMASHI2_STATE_DIR: pasta de estado descartável (testes).
    const QString override = qEnvironmentVariable("TAMASHI2_STATE_DIR");
    if (!override.isEmpty()) {
        QDir().mkpath(override);
        return QDir::toNativeSeparators(override);
    }
    // GenericDataLocation = %LOCALAPPDATA% no Windows.
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/AppData/Local");
    const QString dir = base + QStringLiteral("/Tamashi2");
    QDir().mkpath(dir);
    return QDir::toNativeSeparators(dir);
}

void makeXdgDirs()
{
    for (const char *var : { "XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME", "XDG_RUNTIME_DIR" }) {
        const QString dir = qEnvironmentVariable(var);
        if (dir.isEmpty())
            continue;
        QDir().mkpath(dir);
        QDir().mkpath(dir + QStringLiteral("/caelestia"));
    }
}

} // namespace v2
