#include "ancestors.h"

#include <QHash>
#include <QSet>

#include <windows.h>
#include <tlhelp32.h>

namespace claude {

QList<qint64> processAncestors(qint64 pid, int max)
{
    QHash<qint64, qint64> parentOf;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return {};
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL ok = Process32FirstW(snap, &entry); ok; ok = Process32NextW(snap, &entry))
        parentOf.insert(qint64(entry.th32ProcessID), qint64(entry.th32ParentProcessID));
    CloseHandle(snap);

    QList<qint64> out;
    QSet<qint64> seen{pid};
    qint64 cur = pid;
    while (out.size() < max) {
        const qint64 parent = parentOf.value(cur, 0);
        if (parent <= 0 || seen.contains(parent))
            break;
        out.append(parent);
        seen.insert(parent);
        cur = parent;
    }
    return out;
}

} // namespace claude
