#include "v2/usersid.h"

#include <windows.h>
#include <sddl.h>

#include <vector>

namespace v2::usersid {

QString processUserSid(quint32 pid)
{
    HANDLE process = pid == 0 ? GetCurrentProcess() : OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    QString out;
    HANDLE token = nullptr;
    if (OpenProcessToken(process, TOKEN_QUERY, &token)) {
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        if (size > 0) {
            std::vector<BYTE> buf(size);
            if (GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
                LPWSTR text = nullptr;
                if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER *>(buf.data())->User.Sid, &text)) {
                    out = QString::fromWCharArray(text);
                    LocalFree(text);
                }
            }
        }
        CloseHandle(token);
    }
    if (pid != 0)
        CloseHandle(process);
    return out;
}

quint32 pipeServerProcessId(qintptr pipeHandle)
{
    const HANDLE h = reinterpret_cast<HANDLE>(pipeHandle);
    if (!h || h == INVALID_HANDLE_VALUE)
        return 0;
    ULONG pid = 0;
    return GetNamedPipeServerProcessId(h, &pid) ? quint32(pid) : 0;
}

bool sameUser(const QString &a, const QString &b)
{
    return !a.isEmpty() && !b.isEmpty() && a.compare(b, Qt::CaseInsensitive) == 0;
}

} // namespace v2::usersid
