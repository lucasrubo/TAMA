#include "persistentproperties.h"

void PersistentProperties::setReloadableId(const QString &id)
{
    if (m_reloadableId == id)
        return;
    m_reloadableId = id;
    emit reloadableIdChanged();
}
