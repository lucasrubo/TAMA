#pragma once

// "Iniciar com o Windows" e "como administrador" na tela de configurações (QML: o
// singleton Tamashi.Autostart). Lê a tarefa agendada Tamashi2 e, para mudar, roda o
// próprio tamashi2.exe com --install-autostart [--admin] / --uninstall-autostart (o mesmo
// caminho da linha de comando); com admin (na tarefa nova ou na atual) ele roda elevado,
// e o Windows pede o UAC. Tudo fora da thread da tela.

#include <QObject>

namespace v2 {

// Registra o singleton QML Tamashi.Autostart (o main e o tst_stubs chamam; uma vez).
void registerAutostartQml();

class AutostartSettings : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool admin READ admin NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(bool running READ runningElevated CONSTANT)

public:
    explicit AutostartSettings(QObject *parent = nullptr);

    bool enabled() const { return m_enabled; }
    bool admin() const { return m_admin; }
    bool busy() const { return m_busy; }
    // Este processo está rodando elevado.
    bool runningElevated() const;

    Q_INVOKABLE void refresh();
    // enabled=false remove a tarefa; admin só vale com enabled.
    Q_INVOKABLE void apply(bool enabled, bool admin);

signals:
    void changed();
    void busyChanged();
    void failed(const QString &reason);

private:
    void setBusy(bool b);
    void setState(bool enabled, bool admin);

    bool m_enabled = false;
    bool m_admin = false;
    bool m_busy = false;
};

} // namespace v2
