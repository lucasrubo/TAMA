// Windows: substitui caelestia/plugin/src/Caelestia/Services/sessionmanager.cpp
// (logind via DBus de sistema, que não existe no Windows). Mesma API QML; nada usa
// DBus aqui (o header upstream ainda inclui <qdbusconnection.h>, por isso o alvo
// continua ligando Qt::DBus, mas nenhuma conexão é aberta).
//  - exec() devolve false: o QML upstream (Actions.qml) cai em
//    Quickshell.execDetached(command), e o CommandRouter::routeDetached do compat
//    (compat/io/commandrouter) faz a ação de sessão (logout/poweroff/reboot/suspend/
//    hibernate/suspendthenhibernate, mesma normalização deste exec upstream) pelo
//    ILaunchSystem::sessionLater (ExitWindowsEx/InitiateShutdownW/SetSuspendState).
//  - logout/suspend/hibernate/poweroff/reboot chamados direto: só avisam no log (as
//    ações do launcher/sessão vão pelo roteador; só o BatteryMonitor chama hibernate()).
//  - aboutToSleep/resumed/lockRequested/unlockRequested nunca são emitidos.
// Fase futura: WM_POWERBROADCAST / WTS_SESSION_LOCK para os sinais.
#include "sessionmanager.hpp"

#include <qloggingcategory.h>

namespace {

Q_LOGGING_CATEGORY(lcSessionManager, "caelestia.services.sessionmanager", QtInfoMsg)

void notImplemented(const char* method) {
    qCWarning(lcSessionManager) << method << "is not implemented on Windows yet";
}

} // namespace

namespace caelestia::shell::services {

SessionManager::SessionManager(QObject* parent)
    : QObject(parent) {}

bool SessionManager::exec(const QStringList& command) {
    Q_UNUSED(command)
    return false;
}

void SessionManager::logout() {
    notImplemented("logout");
}

void SessionManager::suspend() {
    notImplemented("suspend");
}

void SessionManager::suspendThenHibernate() {
    notImplemented("suspendThenHibernate");
}

void SessionManager::hibernate() {
    notImplemented("hibernate");
}

void SessionManager::poweroff() {
    notImplemented("poweroff");
}

void SessionManager::reboot() {
    notImplemented("reboot");
}

void SessionManager::handlePrepareForSleep(bool sleep) {
    if (sleep) {
        emit aboutToSleep();
    } else {
        emit resumed();
    }
}

void SessionManager::handleLockRequested() {
    emit lockRequested();
}

void SessionManager::handleUnlockRequested() {
    emit unlockRequested();
}

} // namespace caelestia::shell::services
