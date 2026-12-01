// Fixture do check_identity: QSettings fora de src/v2/identity.* (deve falhar).
#include <QVariant>

QVariant recent()
{
    return QSettings().value(QStringLiteral("search/recent"));
}
