#pragma once

// Formato do Shell_NotifyIcon no WM_COPYDATA que a barra (Shell_TrayWnd) recebe
// (dwData = 1). Puro, sem Win32 vivo: testável com buffers montados à mão.

#include <QString>
#include <QtGlobal>

#include <optional>

struct TrayEvent
{
    enum Kind { Add, Modify, Delete, SetFocus, SetVersion };
    Kind kind = Add;
    quint32 owner = 0;   // HWND do app (32 bits no fio, vale entre 32 e 64 bits)
    uint uid = 0;
    QString guid;        // NIF_GUID; vazio se não houver
    uint flags = 0;      // NIF_*
    uint callback = 0;   // uCallbackMessage (NIF_MESSAGE)
    uint version = 0;    // uVersion (NIM_SETVERSION)
    QString tip;         // NIF_TIP
    quint32 hIcon = 0;   // NIF_ICON
    bool hidden = false; // NIF_STATE com NIS_HIDDEN
    QString exe;         // nome do exe do dono (o host preenche; o fio não traz)
};

namespace traywire {
constexpr uint kNifMessage = 0x1;
constexpr uint kNifIcon = 0x2;
constexpr uint kNifTip = 0x4;
constexpr uint kNifState = 0x8;
constexpr uint kNifGuid = 0x20;
constexpr quint32 kSignature = 0x34753423;
constexpr uint kVersion4 = 4; // NOTIFYICON_VERSION_4
} // namespace traywire

// nullopt: não é Shell_NotifyIcon (dwData != 1), assinatura errada, curto demais ou NIM_* desconhecido.
std::optional<TrayEvent> parseTrayCopyData(quintptr dwData, const void *data, quint32 size);

// Chave do ícone: o GUID quando há, senão dono + uid.
QString trayKey(quint32 owner, uint uid, const QString &guid);
