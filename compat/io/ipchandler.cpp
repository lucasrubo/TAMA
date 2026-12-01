#include "ipchandler.h"

#include "ipcregistry.h"

IpcHandler::~IpcHandler()
{
    if (m_complete)
        v2::ipc::IpcRegistry::instance()->remove(this);
}

void IpcHandler::setTarget(const QString &target)
{
    if (m_target == target)
        return;
    m_target = target;
    if (m_complete)
        v2::ipc::IpcRegistry::instance()->update(this);
    emit targetChanged();
}

void IpcHandler::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    if (m_complete)
        v2::ipc::IpcRegistry::instance()->update(this);
    emit enabledChanged();
}

void IpcHandler::componentComplete()
{
    if (m_complete)
        return;
    m_complete = true;
    v2::ipc::IpcRegistry::instance()->add(this);
}
