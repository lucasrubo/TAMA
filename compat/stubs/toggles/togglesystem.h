#pragma once

// Controles rápidos do Windows (os do painel de Configurações rápidas) atrás de uma interface,
// no padrão do IMediaSystem/INotificationSystem: o singleton QML WinToggles (wintoggles.h) só
// fala com IToggleSystem, então os testes usam o FakeToggleSystem e nunca ligam nem desligam
// rádio, luz noturna, energia etc. de verdade.
//
// IToggleSystem::create():
//  - sem TAMASHI2_SYSTEM e fora de teste: o real (togglesystem_win.cpp: uma thread própria
//    que lê tudo a cada 2 s e aplica os pedidos, nunca na thread do QML);
//  - com TAMASHI2_SYSTEM: o falso, com o estado de TAMASHI2_FAKE_TOGGLES=<json>;
//  - processo de teste (TAMASHI2_TESTING ou markToggleTestProcess): o falso. Nenhum processo de
//    teste constrói o real (realToggleSystemsCreated() == 0).

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QtGlobal>

#include <functional>
#include <memory>

// Chaves dos controles liga/desliga (as mesmas do QML: WinToggles.state[chave]).
namespace togglekeys {
inline const QString Wifi = QStringLiteral("wifi");
inline const QString Bluetooth = QStringLiteral("bluetooth");
inline const QString Airplane = QStringLiteral("airplane");
inline const QString Hotspot = QStringLiteral("hotspot");
inline const QString EnergySaver = QStringLiteral("energySaver");
inline const QString NightLight = QStringLiteral("nightLight");
inline const QString NearbyShare = QStringLiteral("nearbyShare");
inline const QString LiveCaptions = QStringLiteral("liveCaptions");
inline const QString Magnifier = QStringLiteral("magnifier");
inline const QString Narrator = QStringLiteral("narrator");
inline const QString StickyKeys = QStringLiteral("stickyKeys");
inline const QString ColorFilter = QStringLiteral("colorFilter");
QStringList all();
} // namespace togglekeys

// Modos de projeção (Win+P): os mesmos do SetDisplayConfig.
enum class Projection { Unknown = 0, Internal = 1, Clone = 2, Extend = 3, External = 4 };

struct ToggleSnapshot
{
    QHash<QString, bool> on;   // chave → ligado
    QSet<QString> available;   // chaves que existem neste PC
    int projection = 0;        // Projection
    int displays = 1;          // telas conectadas
    int ethernet = 0;          // 0 sem placa com fio, 1 desconectada, 2 conectada
    bool bluetoothAdapter = false; // há adaptador Bluetooth (mesmo sem a API de rádio)
    QStringList keyboardIds;   // layouts instalados (HKL em hexa), na ordem do Windows
    QStringList keyboardNames; // nome de cada um ("Português (Brasil ABNT2)")
    QString keyboard;          // id do layout em uso

    bool operator==(const ToggleSnapshot &) const = default;
};

// Item das sublistas (Bluetooth pareado, placa com fio, rede Wi-Fi), lido só quando a
// sublista abre.
struct ToggleDevice
{
    QString id;      // Bluetooth: id do aparelho; rede: "eth:<guid>" ou "wifi:<ssid>"
    QString name;
    QString detail;
    bool connected = false;
    bool canConnect = false; // Bluetooth de áudio, Wi-Fi
    bool wifi = false;
    bool secured = false;
    int bars = 0;

    bool operator==(const ToggleDevice &) const = default;
};

enum class DeviceKind { Bluetooth = 0, Network = 1 };

class IToggleSystem
{
public:
    using Listener = std::function<void(ToggleSnapshot)>;
    // kind, itens; na thread principal.
    using DevicesListener = std::function<void(int, QList<ToggleDevice>)>;
    // Wi-Fi que pede senha (o painel abre o do Windows).
    using NeedsPasswordListener = std::function<void(QString)>;

    virtual ~IToggleSystem() = default;

    // Chamado na thread principal com o estado completo a cada leitura.
    virtual void setListener(Listener listener) = 0;
    // Liga/desliga. Só enfileira e volta; o estado novo chega pelo listener.
    virtual void set(const QString &key, bool on) = 0;
    virtual void setProjection(int mode) = 0;
    // Troca o layout do teclado (id de keyboardIds). O falso não faz nada.
    virtual void setKeyboard(const QString &id) { Q_UNUSED(id) }
    // Sublistas (o falso não faz nada): lê os itens de kind (scan = busca Wi-Fi nova) e
    // conecta/desconecta um item; a lista nova chega pelo listener.
    virtual void setDevicesListener(DevicesListener listener, NeedsPasswordListener password)
    {
        Q_UNUSED(listener)
        Q_UNUSED(password)
    }
    virtual void requestDevices(int kind, bool scan)
    {
        Q_UNUSED(kind)
        Q_UNUSED(scan)
    }
    virtual void connectDevice(int kind, const QString &id, bool connect)
    {
        Q_UNUSED(kind)
        Q_UNUSED(id)
        Q_UNUSED(connect)
    }
    // Lê de novo já (ao abrir o painel).
    virtual void refresh() = 0;

    static std::unique_ptr<IToggleSystem> create();
};

std::unique_ptr<IToggleSystem> createWinToggleSystem();

// JSON de TAMASHI2_FAKE_TOGGLES → estado: {on:{wifi:true,...}, available:["wifi",...],
// projection, displays}. Sem "available": todas as chaves de "on".
ToggleSnapshot toggleSnapshotFromJson(const QByteArray &json);

// --- Luz noturna (blob do CloudStore, sem API pública) -----------------------------------
// HKCU\...\CloudStore\Store\DefaultAccount\Current\default$windows.data.bluelightreduction.
// bluelightreductionstate\windows.data.bluelightreduction.bluelightreductionstate, valor Data.
// Formato (Bond compacto): cabeçalho 43 42 01 00 0A 02 01 00 2A 06, carimbo varint de 5 bytes
// (segundos), 2A 2B 0E, tamanho do bloco interno, 43 42 01 00 e, quando ligada, o campo
// 10 00 logo depois (bloco 2 bytes maior). Funções puras, testadas sem tocar o registro.

// 1 ligada, 0 desligada, -1 formato desconhecido (aí não mexemos).
int nightLightState(const QByteArray &data);
// Blob com a luz noturna `on` e carimbo novo (> antigo, >= nowSecs). Vazio se o formato
// for desconhecido.
QByteArray nightLightWithState(const QByteArray &data, bool on, quint64 nowSecs);

// Daqui em diante create() sempre devolve o falso.
void markToggleTestProcess();
// Quantas vezes este processo construiu o real (os testes conferem 0).
int realToggleSystemsCreated();
