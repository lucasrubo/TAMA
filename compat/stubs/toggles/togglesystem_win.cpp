// IToggleSystem real: uma thread própria lê o estado a cada 2 s e aplica os pedidos na ordem.
// Nada aqui roda na thread do QML (ShellExecute, WinRT .get() e registro ficam na thread).
//
// De onde vem cada controle:
//  - Wi-Fi, Bluetooth, modo avião, hotspot: hardware:: do v1 (Windows.Devices.Radios,
//    IRadioManager, NetworkOperatorTetheringManager);
//  - economia de energia: estado por GUID_ENERGY_SAVER_STATUS (aviso de energia, documentado);
//    ligar = limite de bateria do esquema ativo em 100% ("sempre"), desligar = volta;
//  - luz noturna: blob do CloudStore (sem API pública; ver nightLightWithState);
//  - compartilhamento por proximidade: HKCU\...\CDP NearShareChannelUserAuthzPolicy;
//  - legendas ao vivo, lupa, narrador: o processo do Windows (LiveCaptions/Magnify/Narrator);
//  - teclas de aderência: SystemParametersInfo(SPI_SETSTICKYKEYS);
//  - filtro de cor: HKCU\Software\Microsoft\ColorFiltering\Active, alternado por
//    atbroker.exe /colorfiltershortcut (o mesmo do Win+Ctrl+C);
//  - projeção: QueryDisplayConfig / SetDisplayConfig (o mesmo do Win+P).
#include "togglesystem.h"
#include "system/hardware.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QMetaObject>
#include <QObject>
#include <QPointer>

#include <windows.h>
#include <objbase.h>
#include <powrprof.h>
#include <winsock2.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <tlhelp32.h>
#include <iphlpapi.h>
#include <bluetoothapis.h>

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace {

// GUID_ENERGY_SAVER_STATUS / subgrupo e limite da economia de energia (winnt.h do SDK 26100;
// definidos aqui para não depender do SDK novo).
constexpr GUID kEnergySaverStatus = {0x550e8400, 0xe29b, 0x41d4, {0xa7, 0x16, 0x44, 0x66, 0x55, 0x44, 0x00, 0x00}};
constexpr GUID kEnergySaverSubgroup = {0xDE830923, 0xA562, 0x41AF, {0xA0, 0x86, 0xE3, 0xA2, 0xC6, 0xBA, 0xD2, 0xDA}};
constexpr GUID kEnergySaverThreshold = {0xE69653CA, 0xCF7F, 0x4F05, {0xAA, 0x73, 0xCB, 0x83, 0x3F, 0xA9, 0x0A, 0xD4}};

const wchar_t *kNightLightKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\CloudStore\\Store\\DefaultAccount\\Current\\"
    L"default$windows.data.bluelightreduction.bluelightreductionstate\\"
    L"windows.data.bluelightreduction.bluelightreductionstate";
const wchar_t *kCdpKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\CDP";
const wchar_t *kColorFilterKey = L"Software\\Microsoft\\ColorFiltering";

// --- registro ---------------------------------------------------------------------------

bool readDword(const wchar_t *key, const wchar_t *name, DWORD *out)
{
    DWORD size = sizeof(DWORD);
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, nullptr, out, &size) == ERROR_SUCCESS;
}

bool writeDword(const wchar_t *key, const wchar_t *name, DWORD value)
{
    return RegSetKeyValueW(HKEY_CURRENT_USER, key, name, REG_DWORD, &value, sizeof value) == ERROR_SUCCESS;
}

QByteArray readBinary(const wchar_t *key, const wchar_t *name)
{
    DWORD size = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_BINARY, nullptr, nullptr, &size) != ERROR_SUCCESS
        || size == 0)
        return {};
    QByteArray out(int(size), Qt::Uninitialized);
    if (RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_BINARY, nullptr, out.data(), &size) != ERROR_SUCCESS)
        return {};
    out.resize(int(size));
    return out;
}

// --- processos ----------------------------------------------------------------------------

std::set<DWORD> pidsOf(const wchar_t *exe)
{
    std::set<DWORD> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return out;
    PROCESSENTRY32W e{sizeof e};
    for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e))
        if (_wcsicmp(e.szExeFile, exe) == 0)
            out.insert(e.th32ProcessID);
    CloseHandle(snap);
    return out;
}

void startExe(const wchar_t *exe, const wchar_t *args = nullptr)
{
    // ShellExecuteEx (não CreateProcess): Lupa e Narrador têm uiAccess e só sobem pelo AppInfo.
    wchar_t path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat_s(path, L"\\");
    wcscat_s(path, exe);
    SHELLEXECUTEINFOW info{sizeof info};
    info.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpFile = path;
    info.lpParameters = args;
    info.nShow = SW_SHOWNORMAL;
    if (!ShellExecuteExW(&info))
        qWarning("[Toggles] não abriu %ls (erro %lu)", exe, GetLastError());
}

BOOL CALLBACK closeWindowsOf(HWND hwnd, LPARAM lp)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (static_cast<const std::set<DWORD> *>(reinterpret_cast<void *>(lp))->count(pid))
        PostMessageW(hwnd, WM_CLOSE, 0, 0);
    return TRUE;
}

// Fecha pedindo (WM_CLOSE nas janelas); quem não saiu em 2 s é terminado.
void stopExe(const wchar_t *exe, bool askFirst)
{
    std::set<DWORD> pids = pidsOf(exe);
    if (pids.empty())
        return;
    if (askFirst) {
        EnumWindows(closeWindowsOf, reinterpret_cast<LPARAM>(&pids));
        for (int i = 0; i < 20 && !pidsOf(exe).empty(); ++i)
            Sleep(100);
        pids = pidsOf(exe);
    }
    for (DWORD pid : pids) {
        if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
            TerminateProcess(h, 0);
            CloseHandle(h);
        }
    }
}

// --- economia de energia ------------------------------------------------------------------

std::atomic<int> g_energySaver{-1}; // ENERGY_SAVER_STATUS; -1 = sem aviso ainda

ULONG CALLBACK energySaverChanged(PVOID, ULONG type, PVOID setting)
{
    if (type == PBT_POWERSETTINGCHANGE) {
        const auto *s = static_cast<const POWERBROADCAST_SETTING *>(setting);
        if (s && s->PowerSetting == kEnergySaverStatus && s->DataLength >= sizeof(DWORD))
            g_energySaver = int(*reinterpret_cast<const DWORD *>(s->Data));
    }
    return 0;
}

bool energySaverOn()
{
    const int s = g_energySaver.load();
    if (s >= 0)
        return s != 0;
    SYSTEM_POWER_STATUS power{};
    return GetSystemPowerStatus(&power) && power.SystemStatusFlag == 1;
}

bool setEnergySaver(bool on)
{
    GUID *scheme = nullptr;
    if (PowerGetActiveScheme(nullptr, &scheme) != ERROR_SUCCESS)
        return false;
    DWORD dc = 0;
    PowerReadDCValueIndex(nullptr, scheme, &kEnergySaverSubgroup, &kEnergySaverThreshold, &dc);
    // Ligar: "sempre" (100%) na tomada e na bateria. Desligar: tomada 0, bateria volta a 20%
    // se estava em "sempre".
    const DWORD ac = on ? 100 : 0;
    const DWORD newDc = on ? 100 : (dc >= 100 ? 20 : dc);
    bool ok = PowerWriteACValueIndex(nullptr, scheme, &kEnergySaverSubgroup, &kEnergySaverThreshold, ac) == ERROR_SUCCESS;
    ok = PowerWriteDCValueIndex(nullptr, scheme, &kEnergySaverSubgroup, &kEnergySaverThreshold, newDc) == ERROR_SUCCESS && ok;
    PowerSetActiveScheme(nullptr, scheme);
    LocalFree(scheme);
    return ok;
}

// --- projeção -----------------------------------------------------------------------------

void readDisplays(int *projection, int *displays)
{
    *projection = int(Projection::Unknown);
    *displays = 1;
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_DATABASE_CURRENT, &paths, &modes) == ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> p(paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> m(modes);
        DISPLAYCONFIG_TOPOLOGY_ID topology{};
        if (QueryDisplayConfig(QDC_DATABASE_CURRENT, &paths, p.data(), &modes, m.data(), &topology) == ERROR_SUCCESS) {
            switch (topology) {
            case DISPLAYCONFIG_TOPOLOGY_INTERNAL: *projection = int(Projection::Internal); break;
            case DISPLAYCONFIG_TOPOLOGY_CLONE: *projection = int(Projection::Clone); break;
            case DISPLAYCONFIG_TOPOLOGY_EXTEND: *projection = int(Projection::Extend); break;
            case DISPLAYCONFIG_TOPOLOGY_EXTERNAL: *projection = int(Projection::External); break;
            default: break;
            }
        }
    }
    paths = modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ALL_PATHS, &paths, &modes) == ERROR_SUCCESS) {
        std::vector<DISPLAYCONFIG_PATH_INFO> p(paths);
        std::vector<DISPLAYCONFIG_MODE_INFO> m(modes);
        if (QueryDisplayConfig(QDC_ALL_PATHS, &paths, p.data(), &modes, m.data(), nullptr) == ERROR_SUCCESS) {
            std::set<std::pair<LONGLONG, UINT32>> targets;
            for (UINT32 i = 0; i < paths; ++i) {
                const auto &t = p[i].targetInfo;
                if (t.targetAvailable)
                    targets.insert({(LONGLONG(t.adapterId.HighPart) << 32) | t.adapterId.LowPart, t.id});
            }
            *displays = std::max(1, int(targets.size()));
        }
    }
}

void applyProjection(int mode)
{
    UINT32 flag = 0;
    switch (Projection(mode)) {
    case Projection::Internal: flag = SDC_TOPOLOGY_INTERNAL; break;
    case Projection::Clone: flag = SDC_TOPOLOGY_CLONE; break;
    case Projection::Extend: flag = SDC_TOPOLOGY_EXTEND; break;
    case Projection::External: flag = SDC_TOPOLOGY_EXTERNAL; break;
    default: return;
    }
    const LONG r = SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | flag);
    if (r != ERROR_SUCCESS)
        qWarning("[Toggles] SetDisplayConfig(%u) falhou: %ld", flag, r);
}

// --- rede com fio, adaptador Bluetooth e teclado (2026-11-26) ------------------------------

// Placa com fio de verdade (fora TAP/Wintun de VPN, rede Bluetooth e as virtuais).
int readEthernet()
{
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf(size);
    ULONG r = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &size);
    if (r == ERROR_BUFFER_OVERFLOW) {
        buf.resize(size);
        r = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()), &size);
    }
    if (r != ERROR_SUCCESS)
        return 0;
    int best = 0;
    for (auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buf.data()); a; a = a->Next) {
        if (a->IfType != IF_TYPE_ETHERNET_CSMACD || a->PhysicalAddressLength == 0)
            continue;
        const QString desc = QString::fromWCharArray(a->Description);
        static const char *virt[] = {"TAP", "Wintun", "Bluetooth", "Virtual", "Hyper-V", "VMware", "VirtualBox",
                                     "VPN", "Loopback", "Tunnel", "Offload"};
        bool skip = false;
        for (const char *v : virt)
            skip = skip || desc.contains(QLatin1String(v), Qt::CaseInsensitive);
        if (skip)
            continue;
        best = std::max(best, a->OperStatus == IfOperStatusUp ? 2 : 1);
    }
    return best;
}

bool hasBluetoothAdapter()
{
    BLUETOOTH_FIND_RADIO_PARAMS p{sizeof p};
    HANDLE radio = nullptr;
    HBLUETOOTH_RADIO_FIND f = BluetoothFindFirstRadio(&p, &radio);
    if (!f)
        return false;
    CloseHandle(radio);
    BluetoothFindRadioClose(f);
    return true;
}

QString keyboardName(HKL hkl)
{
    const quint32 v = quint32(quintptr(hkl));
    const quint16 lang = v & 0xFFFF;
    const quint16 device = v >> 16;
    const QString base = QStringLiteral("SYSTEM\\CurrentControlSet\\Control\\Keyboard Layouts");
    // KLID do registro: o layout padrão do idioma ou a variante (00010416 = ABNT2).
    QString klid;
    if ((device & 0xF000) == 0xF000) {
        const quint16 layoutId = device & 0x0FFF;
        HKEY root;
        if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, base.toStdWString().c_str(), 0, KEY_READ, &root) == ERROR_SUCCESS) {
            wchar_t name[16];
            for (DWORD i = 0;; ++i) {
                DWORD len = 16;
                if (RegEnumKeyExW(root, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                    break;
                wchar_t idText[16] = {};
                DWORD sz = sizeof idText;
                if (RegGetValueW(root, name, L"Layout Id", RRF_RT_REG_SZ, nullptr, idText, &sz) == ERROR_SUCCESS
                    && QString::fromWCharArray(idText).toUInt(nullptr, 16) == layoutId) {
                    klid = QString::fromWCharArray(name);
                    break;
                }
            }
            RegCloseKey(root);
        }
    } else {
        klid = QStringLiteral("%1").arg(device, 8, 16, QLatin1Char('0')).toUpper();
    }
    if (!klid.isEmpty()) {
        const std::wstring key = (base + QLatin1Char('\\') + klid).toStdWString();
        wchar_t text[256] = {};
        DWORD sz = sizeof text;
        // "Layout Display Name" é um recurso (@%SystemRoot%...): o SHLoadIndirectString traduz.
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Display Name", RRF_RT_REG_SZ, nullptr, text, &sz)
            == ERROR_SUCCESS) {
            wchar_t out[256] = {};
            if (SUCCEEDED(SHLoadIndirectString(text, out, 256, nullptr)))
                return QString::fromWCharArray(out);
        }
        sz = sizeof text;
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Layout Text", RRF_RT_REG_SZ, nullptr, text, &sz) == ERROR_SUCCESS)
            return QString::fromWCharArray(text);
    }
    wchar_t locale[LOCALE_NAME_MAX_LENGTH] = {};
    wchar_t lname[128] = {};
    if (LCIDToLocaleName(lang, locale, LOCALE_NAME_MAX_LENGTH, 0)
        && GetLocaleInfoEx(locale, LOCALE_SLOCALIZEDDISPLAYNAME, lname, 128))
        return QString::fromWCharArray(lname);
    return QStringLiteral("%1").arg(v, 8, 16, QLatin1Char('0'));
}

void readKeyboards(ToggleSnapshot *s)
{
    HKL list[32];
    const int n = GetKeyboardLayoutList(32, list);
    for (int i = 0; i < n; ++i) {
        s->keyboardIds << QString::number(quint64(quintptr(list[i])), 16);
        s->keyboardNames << keyboardName(list[i]);
    }
    const HWND fg = GetForegroundWindow();
    const HKL cur = GetKeyboardLayout(fg ? GetWindowThreadProcessId(fg, nullptr) : 0);
    s->keyboard = QString::number(quint64(quintptr(cur)), 16);
}

// Como o seletor de idioma do Windows: a janela em foco e o padrão das novas.
void applyKeyboard(const QString &id)
{
    bool ok = false;
    HKL hkl = HKL(quintptr(id.toULongLong(&ok, 16)));
    if (!ok)
        return;
    qInfo("[Toggles] teclado -> %s", qPrintable(id));
    SystemParametersInfoW(SPI_SETDEFAULTINPUTLANG, 0, &hkl, SPIF_SENDCHANGE);
    if (const HWND fg = GetForegroundWindow())
        PostMessageW(fg, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(hkl));
    PostMessageW(HWND_BROADCAST, WM_INPUTLANGCHANGEREQUEST, 0, LPARAM(hkl));
}

// --- sublistas: Bluetooth pareado e redes (hardware:: da v1) -----------------------------

QList<ToggleDevice> readDevices(int kind, bool scan)
{
    QList<ToggleDevice> out;
    if (kind == int(DeviceKind::Bluetooth)) {
        for (const hardware::BtDevice &b : hardware::listBluetooth()) {
            ToggleDevice d;
            d.id = QString::fromStdWString(b.id);
            d.name = QString::fromStdWString(b.name);
            d.connected = b.connected;
            d.canConnect = b.audio;
            d.detail = b.connected ? QStringLiteral("Conectado") : QStringLiteral("Pareado");
            out << d;
        }
    } else {
        for (const hardware::Network &n : hardware::listNetworks(scan)) {
            ToggleDevice d;
            d.id = QString::fromStdWString(n.id);
            d.name = QString::fromStdWString(n.name);
            d.detail = QString::fromStdWString(n.detail);
            d.connected = n.connected;
            d.wifi = n.wifi;
            d.canConnect = n.wifi;
            d.secured = n.secured;
            d.bars = n.bars;
            out << d;
        }
    }
    return out;
}

// --- leitura e escrita de cada controle ---------------------------------------------------

ToggleSnapshot readAll()
{
    using namespace togglekeys;
    ToggleSnapshot s;
    auto put = [&s](const QString &key, bool available, bool on) {
        if (available)
            s.available.insert(key);
        s.on.insert(key, available && on);
    };

    const hardware::Radios radios = hardware::readRadios();
    put(Wifi, radios.wifiAvailable, radios.wifiOn);
    put(Bluetooth, radios.bluetoothAvailable, radios.bluetoothOn);
    bool airplane = false;
    hardware::readAirplaneMode(&airplane);
    put(Airplane, true, airplane);
    const hardware::Hotspot hotspot = hardware::readHotspot();
    put(Hotspot, hotspot.available, hotspot.on);

    put(EnergySaver, true, energySaverOn());

    const int night = nightLightState(readBinary(kNightLightKey, L"Data"));
    put(NightLight, night >= 0, night == 1);

    DWORD nearShare = 0;
    readDword(kCdpKey, L"NearShareChannelUserAuthzPolicy", &nearShare);
    put(NearbyShare, true, nearShare != 0);

    put(LiveCaptions, true, !pidsOf(L"LiveCaptions.exe").empty());
    put(Magnifier, true, !pidsOf(L"Magnify.exe").empty());
    put(Narrator, true, !pidsOf(L"Narrator.exe").empty());

    STICKYKEYS sk{sizeof sk};
    put(StickyKeys, SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof sk, &sk, 0) != 0,
        (sk.dwFlags & SKF_STICKYKEYSON) != 0);

    DWORD filter = 0;
    readDword(kColorFilterKey, L"Active", &filter);
    put(ColorFilter, true, filter != 0);

    readDisplays(&s.projection, &s.displays);
    s.ethernet = readEthernet();
    s.bluetoothAdapter = radios.bluetoothAvailable || hasBluetoothAdapter();
    readKeyboards(&s);
    return s;
}

void applySet(const QString &key, bool on)
{
    using namespace togglekeys;
    qInfo("[Toggles] %s -> %d", qPrintable(key), on);
    if (key == Wifi) {
        hardware::setRadio(hardware::WiFi, on);
    } else if (key == Bluetooth) {
        hardware::setRadio(hardware::Bluetooth, on);
    } else if (key == Airplane) {
        hardware::setAirplaneMode(on);
    } else if (key == Hotspot) {
        hardware::setHotspot(on);
    } else if (key == EnergySaver) {
        setEnergySaver(on);
    } else if (key == NightLight) {
        const QByteArray now = readBinary(kNightLightKey, L"Data");
        const QByteArray next = nightLightWithState(now, on, quint64(QDateTime::currentSecsSinceEpoch()));
        if (next.isEmpty())
            qWarning("[Toggles] luz noturna: formato do registro desconhecido, nada mudou");
        else
            RegSetKeyValueW(HKEY_CURRENT_USER, kNightLightKey, L"Data", REG_BINARY, next.constData(), DWORD(next.size()));
    } else if (key == NearbyShare) {
        // Ligado = "só meus dispositivos" (o mesmo do botão das Configurações rápidas).
        writeDword(kCdpKey, L"NearShareChannelUserAuthzPolicy", on ? 1 : 0);
        DWORD cdp = 0;
        if (on && (!readDword(kCdpKey, L"CdpSessionUserAuthzPolicy", &cdp) || cdp == 0))
            writeDword(kCdpKey, L"CdpSessionUserAuthzPolicy", 1);
    } else if (key == LiveCaptions) {
        on ? startExe(L"LiveCaptions.exe") : stopExe(L"LiveCaptions.exe", true);
    } else if (key == Magnifier) {
        on ? startExe(L"Magnify.exe") : stopExe(L"Magnify.exe", true);
    } else if (key == Narrator) {
        on ? startExe(L"Narrator.exe") : stopExe(L"Narrator.exe", false);
    } else if (key == StickyKeys) {
        STICKYKEYS sk{sizeof sk};
        if (SystemParametersInfoW(SPI_GETSTICKYKEYS, sizeof sk, &sk, 0)) {
            sk.dwFlags = on ? (sk.dwFlags | SKF_STICKYKEYSON) : (sk.dwFlags & ~DWORD(SKF_STICKYKEYSON));
            SystemParametersInfoW(SPI_SETSTICKYKEYS, sizeof sk, &sk, SPIF_UPDATEINIFILE | SPIF_SENDCHANGE);
        }
    } else if (key == ColorFilter) {
        DWORD cur = 0;
        readDword(kColorFilterKey, L"Active", &cur);
        if ((cur != 0) != on)
            startExe(L"atbroker.exe", L"/colorfiltershortcut");
    }
}

class WinToggleSystem : public IToggleSystem
{
public:
    WinToggleSystem()
        : m_ctx(new QObject)
    {
        m_thread = std::thread([this] { run(); });
    }

    ~WinToggleSystem() override
    {
        {
            std::lock_guard lock(m_mutex);
            m_quit = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable())
            m_thread.join();
        delete m_ctx;
    }

    void setListener(Listener listener) override
    {
        m_listener = std::move(listener);
        refresh();
    }

    void set(const QString &key, bool on) override
    {
        post([key, on] { applySet(key, on); });
    }

    void setProjection(int mode) override
    {
        post([mode] { applyProjection(mode); });
    }

    void setKeyboard(const QString &id) override
    {
        post([id] { applyKeyboard(id); });
    }

    void setDevicesListener(DevicesListener listener, NeedsPasswordListener password) override
    {
        m_devicesListener = std::move(listener);
        m_passwordListener = std::move(password);
    }

    void requestDevices(int kind, bool scan) override
    {
        post([this, kind, scan] { deliverDevices(kind, readDevices(kind, scan)); });
    }

    void connectDevice(int kind, const QString &id, bool connect) override
    {
        post([this, kind, id, connect] {
            qInfo("[Toggles] %s %s", connect ? "conectar" : "desconectar", qPrintable(id));
            if (kind == int(DeviceKind::Bluetooth)) {
                hardware::setBluetoothConnected(id.toStdWString(), connect);
            } else if (id.startsWith(QLatin1String("wifi:"))) {
                if (!connect) {
                    hardware::disconnectWifi();
                } else if (hardware::connectWifi(id.mid(5).toStdWString()) == hardware::WifiResult::NeedsPassword) {
                    QMetaObject::invokeMethod(m_ctx, [this, id] {
                        if (m_passwordListener)
                            m_passwordListener(id);
                    }, Qt::QueuedConnection);
                }
            }
            deliverDevices(kind, readDevices(kind, false));
        });
    }

    void refresh() override
    {
        post({});
    }

private:
    void deliverDevices(int kind, QList<ToggleDevice> list)
    {
        QMetaObject::invokeMethod(m_ctx, [this, kind, list = std::move(list)] {
            if (m_devicesListener)
                m_devicesListener(kind, list);
        }, Qt::QueuedConnection);
    }

    void post(std::function<void()> job)
    {
        {
            std::lock_guard lock(m_mutex);
            m_jobs.push_back(std::move(job));
        }
        m_wake.notify_all();
    }

    void run()
    {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        DEVICE_NOTIFY_SUBSCRIBE_PARAMETERS params{energySaverChanged, nullptr};
        HPOWERNOTIFY energy = nullptr;
        PowerSettingRegisterNotification(&kEnergySaverStatus, DEVICE_NOTIFY_CALLBACK, &params, &energy);

        for (;;) {
            std::deque<std::function<void()>> jobs;
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait_for(lock, std::chrono::seconds(2), [this] { return m_quit || !m_jobs.empty(); });
                if (m_quit)
                    break;
                jobs.swap(m_jobs);
            }
            for (auto &job : jobs)
                if (job)
                    job();
            ToggleSnapshot snap = readAll();
            QMetaObject::invokeMethod(m_ctx, [this, snap = std::move(snap)] {
                if (m_listener)
                    m_listener(snap);
            }, Qt::QueuedConnection);
        }

        if (energy)
            PowerSettingUnregisterNotification(energy);
        CoUninitialize();
    }

    QObject *m_ctx; // contexto da entrega na thread principal; morre com o sistema
    Listener m_listener;
    DevicesListener m_devicesListener;
    NeedsPasswordListener m_passwordListener;
    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<std::function<void()>> m_jobs;
    bool m_quit = false;
};

} // namespace

std::unique_ptr<IToggleSystem> createWinToggleSystem()
{
    return std::make_unique<WinToggleSystem>();
}
