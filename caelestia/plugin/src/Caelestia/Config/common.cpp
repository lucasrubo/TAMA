#include "common.hpp"

#include <qdir.h>
#include <qstandardpaths.h>

namespace caelestia::shell::config {

using Qt::StringLiterals::operator""_s;

Q_LOGGING_CATEGORY(lcConfig, "caelestia.config", QtInfoMsg)

QString configDir() {
#ifdef Q_OS_WIN
    // No Windows o GenericConfigLocation ignora XDG_CONFIG_HOME (o tamashi2 o define).
    if (const auto xdg = qEnvironmentVariable("XDG_CONFIG_HOME"); !xdg.isEmpty())
        return QDir::fromNativeSeparators(xdg) + u"/caelestia"_s;
#endif
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/caelestia"_s;
}

QString monitorConfigDir() {
    return configDir() + u"/monitors"_s;
}

} // namespace caelestia::shell::config
