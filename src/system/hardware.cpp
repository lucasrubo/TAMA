#include "hardware.h"

#include <QCoreApplication>

#include <winsock2.h>
#include <windows.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <cfgmgr32.h>
#include <combaseapi.h>
#include <highlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <setupapi.h>
#include <winioctl.h>

#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Devices.WiFi.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.NetworkOperators.h>
#include <winrt/Windows.Security.Credentials.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <vector>

namespace wr = winrt::Windows::Devices::Radios;
namespace ww = winrt::Windows::Devices::WiFi;
namespace wn = winrt::Windows::Networking::Connectivity;
namespace wb = winrt::Windows::Devices::Bluetooth;
namespace we = winrt::Windows::Devices::Enumeration;
namespace wno = winrt::Windows::Networking::NetworkOperators;

// Gerenciador de rádios do Windows (sem header público): é por ele que as
// Configurações rápidas ligam e desligam o modo avião.
MIDL_INTERFACE("db3afbfb-08e6-46c6-aa70-bf9a34c30ab7")
IRadioManager : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE IsRMSupported(DWORD *state) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetUIRadioInstances(IUnknown **instances) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetSystemRadioState(int *enabled, int *unused, int *reason) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetSystemRadioState(int enabled) = 0;
    virtual HRESULT STDMETHODCALLTYPE Refresh() = 0;
    virtual HRESULT STDMETHODCALLTYPE OnHardwareSliderChange(int a, int b) = 0;
};

namespace {

// Monitores físicos do monitor principal (um HMONITOR pode ter vários).
struct PhysicalMonitors {
    std::vector<PHYSICAL_MONITOR> list;
    PhysicalMonitors()
    {
        const HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        DWORD count = 0;
        if (!GetNumberOfPhysicalMonitorsFromHMONITOR(mon, &count) || count == 0)
            return;
        list.resize(count);
        if (!GetPhysicalMonitorsFromHMONITOR(mon, count, list.data()))
            list.clear();
    }
    ~PhysicalMonitors()
    {
        if (!list.empty())
            DestroyPhysicalMonitors(DWORD(list.size()), list.data());
    }
};

// Cada thread de trabalho entra no apartamento multi-thread do WinRT.
void ensureApartment()
{
    thread_local bool ready = false;
    if (!ready) {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
        } catch (...) {
            // Já inicializado com outro modelo: segue assim mesmo.
        }
        ready = true;
    }
}

} // namespace

namespace hardware {

bool readBrightness(int *percent)
{
    PhysicalMonitors monitors;
    for (const PHYSICAL_MONITOR &m : monitors.list) {
        DWORD min = 0, cur = 0, max = 0;
        if (GetMonitorBrightness(m.hPhysicalMonitor, &min, &cur, &max) && max > min) {
            *percent = int((cur - min) * 100 / (max - min));
            return true;
        }
    }
    return false;
}

bool writeBrightness(int percent)
{
    PhysicalMonitors monitors;
    bool ok = false;
    for (const PHYSICAL_MONITOR &m : monitors.list) {
        DWORD min = 0, cur = 0, max = 0;
        if (!GetMonitorBrightness(m.hPhysicalMonitor, &min, &cur, &max) || max <= min)
            continue;
        ok = SetMonitorBrightness(m.hPhysicalMonitor, min + (max - min) * DWORD(percent) / 100) || ok;
    }
    return ok;
}

Radios readRadios()
{
    ensureApartment();
    Radios out;
    try {
        if (wr::Radio::RequestAccessAsync().get() != wr::RadioAccessStatus::Allowed)
            return out;
        for (const wr::Radio &radio : wr::Radio::GetRadiosAsync().get()) {
            const bool on = radio.State() == wr::RadioState::On;
            if (radio.Kind() == wr::RadioKind::WiFi) {
                out.wifiAvailable = true;
                out.wifiOn = out.wifiOn || on;
            } else if (radio.Kind() == wr::RadioKind::Bluetooth) {
                out.bluetoothAvailable = true;
                out.bluetoothOn = out.bluetoothOn || on;
            }
        }
    } catch (...) {
    }
    return out;
}

bool setRadio(hardware::RadioKind kind, bool on)
{
    ensureApartment();
    const wr::RadioKind wanted = kind == hardware::WiFi ? wr::RadioKind::WiFi : wr::RadioKind::Bluetooth;
    bool ok = false;
    try {
        for (const wr::Radio &radio : wr::Radio::GetRadiosAsync().get()) {
            if (radio.Kind() == wanted)
                ok = radio.SetStateAsync(on ? wr::RadioState::On : wr::RadioState::Off).get()
                         == wr::RadioAccessStatus::Allowed
                     || ok;
        }
    } catch (...) {
    }
    return ok;
}

namespace {

winrt::com_ptr<IRadioManager> radioManager()
{
    static const CLSID clsid = {0x581333f6, 0x28db, 0x41be, {0xbc, 0x7a, 0xff, 0x20, 0x1f, 0x12, 0xf3, 0xf6}};
    winrt::com_ptr<IRadioManager> manager;
    CoCreateInstance(clsid, nullptr, CLSCTX_ALL, __uuidof(IRadioManager), manager.put_void());
    return manager;
}

wno::NetworkOperatorTetheringManager tetheringManager()
{
    const auto profile = wn::NetworkInformation::GetInternetConnectionProfile();
    if (!profile)
        return nullptr;
    if (wno::NetworkOperatorTetheringManager::GetTetheringCapabilityFromConnectionProfile(profile)
        != wno::TetheringCapability::Enabled)
        return nullptr;
    return wno::NetworkOperatorTetheringManager::CreateFromConnectionProfile(profile);
}

} // namespace

bool readAirplaneMode(bool *on)
{
    ensureApartment();
    if (auto manager = radioManager()) {
        int enabled = 1, unused = 0, reason = 0;
        if (SUCCEEDED(manager->GetSystemRadioState(&enabled, &unused, &reason))) {
            *on = enabled == 0;
            return true;
        }
    }
    const Radios r = readRadios();
    *on = (r.wifiAvailable || r.bluetoothAvailable) && !r.wifiOn && !r.bluetoothOn;
    return false;
}

bool setAirplaneMode(bool on)
{
    ensureApartment();
    if (auto manager = radioManager()) {
        if (SUCCEEDED(manager->SetSystemRadioState(on ? 0 : 1)))
            return true;
    }
    // Sem o gerenciador: desliga (ou religa) cada rádio.
    const bool a = setRadio(WiFi, !on);
    const bool b = setRadio(Bluetooth, !on);
    return a || b;
}

Hotspot readHotspot()
{
    ensureApartment();
    Hotspot out;
    try {
        if (const auto manager = tetheringManager()) {
            out.available = true;
            out.on = manager.TetheringOperationalState() == wno::TetheringOperationalState::On;
        }
    } catch (...) {
    }
    return out;
}

bool setHotspot(bool on)
{
    ensureApartment();
    try {
        const auto manager = tetheringManager();
        if (!manager)
            return false;
        const auto result = on ? manager.StartTetheringAsync().get() : manager.StopTetheringAsync().get();
        return result.Status() == wno::TetheringOperationStatus::Success;
    } catch (...) {
    }
    return false;
}

namespace {

// Endereço como aparece no ID do dispositivo (BTHENUM\...\..._A1133B80BFA9).
std::wstring addressText(uint64_t address)
{
    wchar_t buf[16];
    swprintf(buf, 16, L"%012llX", static_cast<unsigned long long>(address));
    return buf;
}

std::wstring instanceId(DEVINST dev)
{
    wchar_t buf[MAX_DEVICE_ID_LEN];
    if (CM_Get_Device_IDW(dev, buf, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS)
        return {};
    return buf;
}

// O filtro de áudio é do fone se ele (A2DP, em BTHENUM) ou o pai dele
// (viva-voz, em BTHHFENUM) carrega o endereço Bluetooth no ID.
bool belongsTo(DEVINST dev, const std::wstring &address)
{
    for (int depth = 0; depth < 2; ++depth) {
        const std::wstring id = instanceId(dev);
        if (id.rfind(L"BTHENUM\\", 0) == 0 && id.find(address) != std::wstring::npos)
            return true;
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, dev, 0) != CR_SUCCESS)
            return false;
        dev = parent;
    }
    return false;
}

// Pede ao driver de áudio Bluetooth do Windows para (re)conectar ou
// desconectar: KSPROPERTY_ONESHOT_RECONNECT / _DISCONNECT do conjunto
// KSPROPSETID_BtAudio, mandado a cada filtro de áudio do aparelho.
bool sendBtAudio(const std::wstring &address, bool connect)
{
    static const GUID kCategoryAudio = {0x6994ad04, 0x93ef, 0x11d0, {0xa3, 0xcc, 0x00, 0xa0, 0xc9, 0x22, 0x31, 0x96}};
    static const GUID kBtAudioSet = {0x7fa06c40, 0xb8f6, 0x4c7e, {0x85, 0x56, 0xe8, 0xc3, 0x3a, 0x12, 0xe5, 0x4d}};
    struct KsProperty { GUID set; ULONG id; ULONG flags; };
    constexpr ULONG kReconnect = 0, kDisconnect = 1, kTypeGet = 1;
    constexpr DWORD kIoctlKsProperty = CTL_CODE(0x2f /* FILE_DEVICE_KS */, 0, METHOD_NEITHER, FILE_ANY_ACCESS);

    const HDEVINFO set = SetupDiGetClassDevsW(&kCategoryAudio, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return false;
    bool ok = false;
    SP_DEVICE_INTERFACE_DATA iface{sizeof(iface)};
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &kCategoryAudio, i, &iface); ++i) {
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &size, nullptr);
        if (size == 0)
            continue;
        std::vector<BYTE> buf(size);
        auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W *>(buf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA info{sizeof(info)};
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, size, nullptr, &info)
            || !belongsTo(info.DevInst, address))
            continue;

        const HANDLE h = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                                     FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        KsProperty prop{kBtAudioSet, connect ? kReconnect : kDisconnect, kTypeGet};
        DWORD returned = 0;
        ok = DeviceIoControl(h, kIoctlKsProperty, &prop, sizeof(prop), nullptr, 0, &returned, nullptr) || ok;
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(set);
    return ok;
}

} // namespace

std::vector<BtDevice> listBluetooth()
{
    ensureApartment();
    std::vector<BtDevice> out;
    try {
        const auto found = we::DeviceInformation::FindAllAsync(
            wb::BluetoothDevice::GetDeviceSelectorFromPairingState(true)).get();
        for (const we::DeviceInformation &info : found) {
            const wb::BluetoothDevice dev = wb::BluetoothDevice::FromIdAsync(info.Id()).get();
            if (!dev)
                continue;
            BtDevice d;
            d.id = info.Id().c_str();
            d.name = dev.Name().c_str();
            d.connected = dev.ConnectionStatus() == wb::BluetoothConnectionStatus::Connected;
            d.audio = dev.ClassOfDevice().MajorClass() == wb::BluetoothMajorClass::AudioVideo;
            out.push_back(std::move(d));
        }
    } catch (...) {
    }
    return out;
}

namespace {

std::wstring guidText(const GUID &g)
{
    wchar_t buf[40];
    StringFromGUID2(g, buf, 40);
    return buf;
}

std::wstring speedText(ULONG64 bitsPerSecond)
{
    wchar_t buf[32];
    if (bitsPerSecond >= 1000000000ULL)
        swprintf(buf, 32, L"%llu Gbps", bitsPerSecond / 1000000000ULL);
    else
        swprintf(buf, 32, L"%llu Mbps", bitsPerSecond / 1000000ULL);
    return buf;
}

std::vector<ww::WiFiAdapter> wifiAdapters()
{
    if (ww::WiFiAdapter::RequestAccessAsync().get() != ww::WiFiAccessStatus::Allowed)
        return {};
    std::vector<ww::WiFiAdapter> out;
    for (const ww::WiFiAdapter &a : ww::WiFiAdapter::FindAllAdaptersAsync().get())
        out.push_back(a);
    return out;
}

std::wstring connectedSsid(const ww::WiFiAdapter &adapter)
{
    const wn::ConnectionProfile p = adapter.NetworkAdapter().GetConnectedProfileAsync().get();
    if (!p || !p.IsWlanConnectionProfile())
        return {};
    return p.WlanConnectionProfileDetails().GetConnectedSsid().c_str();
}

} // namespace

std::vector<Network> listNetworks(bool scan)
{
    ensureApartment();
    std::vector<Network> out;

    // Nome do perfil ("Rede", nome da Wi-Fi) por adaptador.
    std::map<std::wstring, std::wstring> profiles;
    try {
        for (const wn::ConnectionProfile &p : wn::NetworkInformation::GetConnectionProfiles()) {
            if (p.NetworkAdapter() && p.GetNetworkConnectivityLevel() != wn::NetworkConnectivityLevel::None)
                profiles[guidText(p.NetworkAdapter().NetworkAdapterId())] = p.ProfileName().c_str();
        }
    } catch (...) {
    }

    // Ethernet: só placas físicas (fora VPN, Hyper-V, Bluetooth PAN...).
    MIB_IF_TABLE2 *table = nullptr;
    if (GetIfTable2(&table) == NO_ERROR) {
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const MIB_IF_ROW2 &row = table->Table[i];
            if (row.Type != IF_TYPE_ETHERNET_CSMACD || !row.InterfaceAndOperStatusFlags.HardwareInterface
                || row.InterfaceAndOperStatusFlags.FilterInterface || row.PhysicalMediumType == NdisPhysicalMediumBluetooth)
                continue;
            Network n;
            n.id = L"eth:" + guidText(row.InterfaceGuid);
            n.name = row.Alias;
            n.connected = row.OperStatus == IfOperStatusUp;
            const auto profile = profiles.find(guidText(row.InterfaceGuid));
            n.detail = !n.connected ? QCoreApplication::translate("Hardware", "Cabo desconectado").toStdWString()
                     : (profile != profiles.end() && profile->second != n.name ? profile->second + L" · " : std::wstring())
                           + speedText(row.ReceiveLinkSpeed);
            out.push_back(std::move(n));
        }
        FreeMibTable(table);
    }

    // Wi-Fi: o que o último scan viu, sem repetir nome.
    try {
        for (const ww::WiFiAdapter &adapter : wifiAdapters()) {
            if (scan)
                adapter.ScanAsync().get();
            const std::wstring current = connectedSsid(adapter);
            std::map<std::wstring, Network> bySsid;
            for (const ww::WiFiAvailableNetwork &net : adapter.NetworkReport().AvailableNetworks()) {
                const std::wstring ssid = net.Ssid().c_str();
                if (ssid.empty())
                    continue;
                Network n;
                n.id = L"wifi:" + ssid;
                n.name = ssid;
                n.wifi = true;
                n.connected = ssid == current;
                n.bars = net.SignalBars();
                const auto auth = net.SecuritySettings().NetworkAuthenticationType();
                n.secured = auth != winrt::Windows::Networking::Connectivity::NetworkAuthenticationType::Open80211
                            && auth != winrt::Windows::Networking::Connectivity::NetworkAuthenticationType::None;
                auto it = bySsid.find(ssid);
                if (it == bySsid.end() || it->second.bars < n.bars)
                    bySsid[ssid] = n;
            }
            std::vector<Network> wifi;
            for (auto &[ssid, n] : bySsid)
                wifi.push_back(n);
            // Conectada primeiro, depois pelo sinal.
            std::sort(wifi.begin(), wifi.end(), [](const Network &a, const Network &b) {
                if (a.connected != b.connected)
                    return a.connected;
                return a.bars > b.bars;
            });
            out.insert(out.end(), wifi.begin(), wifi.end());
        }
    } catch (...) {
    }
    return out;
}

std::wstring internetName(bool *wifi)
{
    ensureApartment();
    *wifi = false;
    try {
        const wn::ConnectionProfile p = wn::NetworkInformation::GetInternetConnectionProfile();
        if (!p || p.GetNetworkConnectivityLevel() == wn::NetworkConnectivityLevel::None)
            return {};
        *wifi = p.IsWlanConnectionProfile();
        return p.ProfileName().c_str();
    } catch (...) {
        return {};
    }
}

WifiResult connectWifi(const std::wstring &ssid)
{
    ensureApartment();
    try {
        for (const ww::WiFiAdapter &adapter : wifiAdapters()) {
            for (const ww::WiFiAvailableNetwork &net : adapter.NetworkReport().AvailableNetworks()) {
                if (std::wstring(net.Ssid().c_str()) != ssid)
                    continue;
                const auto r = adapter.ConnectAsync(net, ww::WiFiReconnectionKind::Automatic).get();
                if (r.ConnectionStatus() == ww::WiFiConnectionStatus::Success)
                    return WifiResult::Connected;
                // Rede protegida sem perfil salvo: a senha vai no painel do Windows.
                return r.ConnectionStatus() == ww::WiFiConnectionStatus::InvalidCredential
                           || r.ConnectionStatus() == ww::WiFiConnectionStatus::UnspecifiedFailure
                       ? WifiResult::NeedsPassword : WifiResult::Failed;
            }
        }
    } catch (...) {
    }
    return WifiResult::Failed;
}

void disconnectWifi()
{
    ensureApartment();
    try {
        for (const ww::WiFiAdapter &adapter : wifiAdapters())
            adapter.Disconnect();
    } catch (...) {
    }
}

bool setBluetoothConnected(const std::wstring &id, bool connect)
{
    ensureApartment();
    try {
        const wb::BluetoothDevice dev = wb::BluetoothDevice::FromIdAsync(id).get();
        if (!dev)
            return false;
        return sendBtAudio(addressText(dev.BluetoothAddress()), connect);
    } catch (...) {
        return false;
    }
}

} // namespace hardware
