#pragma once

// WinToggles (módulo Tamashi.Toggles): os controles rápidos do Windows para o card de quick
// toggles do Caelestia (modules/utilities/cards/Toggles.qml).
//
//   WinToggles.state.wifi        ligado?          (chaves em togglesystem.h, togglekeys)
//   WinToggles.available.wifi    existe neste PC?
//   WinToggles.toggle("wifi")    alterna; o botão muda na hora (pendente) e o Windows confirma
//   WinToggles.projection        1 só PC, 2 duplicar, 3 estender, 4 só segunda tela
//   WinToggles.setProjection(n)
//
// Pendente: depois de um pedido, leituras que ainda mostram o valor antigo são ignoradas
// por alguns segundos (o rádio e o hotspot demoram), para o botão não "piscar".
#include "togglesystem.h"

#include <QHash>
#include <QObject>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <memory>

class QQmlEngine;
class QJSEngine;

class WinToggles : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantMap state READ state NOTIFY changed)
    Q_PROPERTY(QVariantMap available READ available NOTIFY changed)
    Q_PROPERTY(int projection READ projection NOTIFY changed)
    Q_PROPERTY(int displayCount READ displayCount NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    // Tamashi v2 (2026-11-26): blocos de rede, Bluetooth e teclado do card de controles.
    Q_PROPERTY(int ethernet READ ethernet NOTIFY changed)               // 0 sem, 1 desconectada, 2 conectada
    Q_PROPERTY(bool bluetoothAdapter READ bluetoothAdapter NOTIFY changed)
    Q_PROPERTY(QVariantList keyboards READ keyboards NOTIFY changed)    // [{id, name}]
    Q_PROPERTY(QString keyboard READ keyboard NOTIFY changed)           // id em uso
    Q_PROPERTY(QString keyboardName READ keyboardName NOTIFY changed)
    // Sublistas (lidas ao abrir): [{id, name, detail, connected, canConnect, wifi, secured, bars}]
    Q_PROPERTY(QVariantList bluetoothDevices READ bluetoothDevices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList networks READ networks NOTIFY devicesChanged)
    Q_PROPERTY(bool loadingDevices READ loadingDevices NOTIFY devicesChanged)

public:
    static WinToggles *instance();
    static WinToggles *create(QQmlEngine *, QJSEngine *);
    // Testes: troca o sistema (e marca o processo como de teste).
    static void setSystemForTest(std::unique_ptr<IToggleSystem> sys);
    // Testes: quanto tempo um pedido fica pendente (padrão 4 s; hotspot 10 s).
    static void setPendingMsForTest(int ms);

    QVariantMap state() const { return m_state; }
    QVariantMap available() const { return m_available; }
    int projection() const { return m_projection; }
    int displayCount() const { return m_displays; }
    bool ready() const { return m_ready; }
    int ethernet() const { return m_snap.ethernet; }
    bool bluetoothAdapter() const { return m_snap.bluetoothAdapter; }
    QVariantList keyboards() const;
    QString keyboard() const { return m_keyboard; }
    QString keyboardName() const;
    QVariantList bluetoothDevices() const { return m_btDevices; }
    QVariantList networks() const { return m_networks; }
    bool loadingDevices() const { return m_loading > 0; }

    Q_INVOKABLE bool isOn(const QString &key) const;
    Q_INVOKABLE bool isAvailable(const QString &key) const;
    Q_INVOKABLE void toggle(const QString &key);
    Q_INVOKABLE void set(const QString &key, bool on);
    Q_INVOKABLE void setProjection(int mode);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setKeyboard(const QString &id);
    Q_INVOKABLE void nextKeyboard();
    // kind: 0 Bluetooth, 1 redes.
    Q_INVOKABLE void loadDevices(int kind, bool scan = false);
    Q_INVOKABLE void connectDevice(int kind, const QString &id, bool connect);

signals:
    void changed();
    void devicesChanged();
    // Wi-Fi que precisa de senha: o QML abre o painel de redes do Windows.
    void needsPassword(const QString &id);

private:
    explicit WinToggles(std::unique_ptr<IToggleSystem> sys);
    void attach(std::unique_ptr<IToggleSystem> sys);
    void apply(const ToggleSnapshot &snap);

    std::unique_ptr<IToggleSystem> m_sys;
    QVariantMap m_state;
    QVariantMap m_available;
    int m_projection = 0;
    int m_displays = 1;
    bool m_ready = false;
    ToggleSnapshot m_snap;  // última leitura (rede com fio, Bluetooth, teclados)
    QString m_keyboard;     // id em uso (pedido pendente aparece já)
    qint64 m_keyboardPendingUntil = 0;
    QVariantList m_btDevices;
    QVariantList m_networks;
    int m_loading = 0;
    QHash<QString, qint64> m_pendingUntil; // chave → até quando vale o pedido (ms)
    qint64 m_projectionPendingUntil = 0;
};
