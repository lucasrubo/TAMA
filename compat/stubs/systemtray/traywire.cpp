#include "traywire.h"

#include <QUuid>

#include <cstddef>
#include <cstring>
#include <cwchar>

namespace {

#pragma pack(push, 1)
struct Guid16
{
    quint32 d1;
    quint16 d2, d3;
    quint8 d4[8];
};
struct NotifyIconData32
{
    quint32 cbSize;
    quint32 hWnd;
    quint32 uID;
    quint32 uFlags;
    quint32 uCallbackMessage;
    quint32 hIcon;
    wchar_t szTip[128];
    quint32 dwState;
    quint32 dwStateMask;
    wchar_t szInfo[256];
    quint32 uVersion; // união com uTimeout
    wchar_t szInfoTitle[64];
    quint32 dwInfoFlags;
    Guid16 guidItem;
    quint32 hBalloonIcon;
};
#pragma pack(pop)

constexpr quint32 kHeader = 8; // dwSignature + dwMessage
constexpr quint32 kMinNid = offsetof(NotifyIconData32, szTip); // até o hIcon

} // namespace

std::optional<TrayEvent> parseTrayCopyData(quintptr dwData, const void *data, quint32 size)
{
    if (dwData != 1 || !data || size < kHeader + kMinNid)
        return std::nullopt;
    quint32 sig = 0, msg = 0;
    std::memcpy(&sig, data, 4);
    std::memcpy(&msg, static_cast<const char *>(data) + 4, 4);
    if (sig != traywire::kSignature || msg > 4)
        return std::nullopt;

    const quint32 nidSize = size - kHeader;
    NotifyIconData32 nid{};
    std::memcpy(&nid, static_cast<const char *>(data) + kHeader, qMin<size_t>(nidSize, sizeof(nid)));

    TrayEvent e;
    e.kind = TrayEvent::Kind(msg); // NIM_ADD 0, MODIFY 1, DELETE 2, SETFOCUS 3, SETVERSION 4
    e.owner = nid.hWnd;
    e.uid = nid.uID;
    e.flags = nid.uFlags;
    e.callback = nid.uCallbackMessage;
    e.hIcon = nid.hIcon;
    e.version = nid.uVersion;
    if (nid.uFlags & traywire::kNifTip)
        e.tip = QString::fromWCharArray(nid.szTip, int(wcsnlen(nid.szTip, 128)));
    if (nid.uFlags & traywire::kNifState)
        e.hidden = (nid.dwState & nid.dwStateMask & 0x1 /* NIS_HIDDEN */) != 0;
    if ((nid.uFlags & traywire::kNifGuid) && nidSize >= offsetof(NotifyIconData32, hBalloonIcon)) {
        const Guid16 &g = nid.guidItem;
        const QUuid u(g.d1, g.d2, g.d3, g.d4[0], g.d4[1], g.d4[2], g.d4[3], g.d4[4], g.d4[5], g.d4[6], g.d4[7]);
        if (!u.isNull())
            e.guid = u.toString(QUuid::WithoutBraces);
    }
    return e;
}

QString trayKey(quint32 owner, uint uid, const QString &guid)
{
    if (!guid.isEmpty())
        return guid;
    return QStringLiteral("%1:%2").arg(owner).arg(uid);
}
