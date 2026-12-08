#pragma once

#include <QList>

namespace claude {

// Pids dos ancestrais de `pid`, do pai até a raiz (no máximo `max`).
QList<qint64> processAncestors(qint64 pid, int max = 12);

} // namespace claude
