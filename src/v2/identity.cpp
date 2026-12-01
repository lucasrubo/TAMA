#include "identity.h"

namespace v2 {

QSettings settings()
{
    // O escopo só existe nos testes (chave descartável): fora deles é vazio.
    const QString scope = qEnvironmentVariable("TAMASHI2_SETTINGS_SCOPE");
    return QSettings(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("Tamashi"),
                     appId() + scope);
}

QString taskName()
{
    return QStringLiteral("Tamashi2");
}

QString appId()
{
    return QStringLiteral("Tamashi2");
}

} // namespace v2
