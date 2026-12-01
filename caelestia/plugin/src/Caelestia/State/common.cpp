#include "common.hpp"

#include <qdir.h>
#include <qstandardpaths.h>

namespace caelestia::shell::state {

using Qt::StringLiterals::operator""_s;

Q_LOGGING_CATEGORY(lcState, "caelestia.state", QtInfoMsg)

QString stateDir() {
#ifdef Q_OS_WIN
    // No Windows o GenericStateLocation ignora XDG_STATE_HOME (o tamashi2 o define).
    if (const auto xdg = qEnvironmentVariable("XDG_STATE_HOME"); !xdg.isEmpty())
        return QDir::fromNativeSeparators(xdg) + u"/caelestia"_s;
#endif
    return QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation) + u"/caelestia"_s;
}

QString monitorStateDir() {
    return stateDir() + u"/monitors"_s;
}

QString runtimeDir() {
#ifdef Q_OS_WIN
    // No Windows o RuntimeLocation e a pasta do usuario e ignora XDG_RUNTIME_DIR.
    if (const auto xdg = qEnvironmentVariable("XDG_RUNTIME_DIR"); !xdg.isEmpty())
        return QDir::fromNativeSeparators(xdg) + u"/caelestia"_s;
#endif
    return QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation) + u"/caelestia"_s;
}

QString monitorRuntimeDir() {
    return runtimeDir() + u"/monitors"_s;
}

} // namespace caelestia::shell::state
