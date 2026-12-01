#pragma once

#include <string>
#include <vector>

// Acesso a hardware sem Qt: este header é incluído por quem usa Qt, e a
// implementação (hardware.cpp) usa C++/WinRT, cujos headers brigam com os
// macros do Qt. Tudo aqui bloqueia: chame fora da thread da interface.
namespace hardware {

// Brilho do monitor principal por DDC/CI, em 0..100. false = sem suporte.
bool readBrightness(int *percent);
bool writeBrightness(int percent);

struct Radios {
    bool wifiAvailable = false;
    bool wifiOn = false;
    bool bluetoothAvailable = false;
    bool bluetoothOn = false;
};

enum RadioKind { WiFi = 1, Bluetooth = 2 };

Radios readRadios();
bool setRadio(RadioKind kind, bool on);

// Modo avião do Windows (o mesmo das Configurações rápidas). false = sem
// suporte; aí *on vem de todos os rádios desligados.
bool readAirplaneMode(bool *on);
bool setAirplaneMode(bool on);

// Hotspot móvel: compartilhar a internet desta conexão por Wi-Fi.
struct Hotspot {
    bool available = false;
    bool on = false;
};
Hotspot readHotspot();
bool setHotspot(bool on);

// Aparelhos Bluetooth pareados. audio = fone, caixa ou headset: só esses o
// Tamashi conecta e desconecta (pelo driver de áudio Bluetooth).
struct BtDevice {
    std::wstring id;
    std::wstring name;
    bool connected = false;
    bool audio = false;
};

std::vector<BtDevice> listBluetooth();
bool setBluetoothConnected(const std::wstring &id, bool connect);

// Redes: adaptadores Ethernet físicos e redes Wi-Fi ao alcance (sem
// repetir nome, a de sinal mais forte). id = "eth:<guid>" ou "wifi:<ssid>".
struct Network {
    std::wstring id;
    std::wstring name;
    std::wstring detail;
    bool wifi = false;
    bool connected = false;
    bool secured = false;
    int bars = 0; // sinal 0..4 (Wi-Fi)
};

// scan = pede ao adaptador Wi-Fi uma busca nova (leva alguns segundos).
std::vector<Network> listNetworks(bool scan);
// Nome da conexão com a internet agora ("" = sem internet) e se é Wi-Fi.
std::wstring internetName(bool *wifi);

enum class WifiResult { Connected, NeedsPassword, Failed };
// Redes salvas e abertas conectam direto; as outras pedem a senha no
// painel de redes do Windows.
WifiResult connectWifi(const std::wstring &ssid);
void disconnectWifi();

} // namespace hardware
