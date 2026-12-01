#include "shellroot.h"

void ShellSettings::setWatchFiles(bool watch)
{
    if (m_watchFiles == watch)
        return;
    m_watchFiles = watch;
    emit watchFilesChanged();
}

ShellRoot::ShellRoot(QObject *parent)
    : ObjectContainer(parent)
    , m_settings(new ShellSettings(this))
{
}
