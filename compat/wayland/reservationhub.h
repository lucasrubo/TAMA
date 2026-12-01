#pragma once

// Ponto único das zonas exclusivas dos painéis (PanelWindow). Dois backends:
// - AppBar: enquanto o Explorer roda, cada reserva é uma AppBar (SHAppBarMessage,
//   atendido pelo Explorer), como sempre foi;
// - WorkArea: sem o Explorer ninguém atende AppBar; o hub aplica ele mesmo a área
//   de trabalho de cada monitor (computeWorkArea + SPI_SETWORKAREA).
// poll() (a cada 1 s, em WM_DISPLAYCHANGE e em TaskbarCreated) troca de backend
// quando o Explorer cai ou volta e acompanha monitores que entram e saem.
// Barra do Explorer travada (existe mas não responde, ou uma chamada de AppBar
// estourou o tempo: ver taskbar::appBarCall) conta como "sem Explorer".

#include "workarea.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QRect>
#include <QString>
#include <QTimer>

#include <functional>
#include <map>
#include <memory>

class QScreen;

namespace v2 {

// Uma AppBar de uma reserva (a real fica em panelwindow.cpp; falsa nos testes).
class IAppBarBackend
{
public:
    virtual ~IAppBarBackend() = default;
    // monitor em px físicos; thickness em px físicos (> 0). Repetir o mesmo
    // pedido não pode mandar SETPOS de novo.
    virtual void reserve(const QRect &monitor, Qt::Edge edge, int thickness) = 0;
    virtual int setPosCount() const = 0;
};
using AppBarFactory = std::function<std::unique_ptr<IAppBarBackend>()>;

// A AppBar de verdade (panelwindow.cpp): ABM_NEW/SETPOS/REMOVE, HWND salvo em
// panel/appBars para panelAppBars::removeStale.
std::unique_ptr<IAppBarBackend> createWin32AppBarBackend();
// ABM_REMOVE das AppBars salvas que ficaram registradas (panelAppBars::removeStale).
void removeStaleWin32AppBars();

class ReservationHub : public QObject
{
    Q_OBJECT

public:
    enum class Backend { AppBar, WorkArea };
    Q_ENUM(Backend)

    // Não toma posse de `sys`. Sem fábrica de AppBar (setAppBarFactory), o backend
    // AppBar só guarda as reservas.
    explicit ReservationHub(IWorkAreaSystem *sys, QObject *parent = nullptr);
    ~ReservationHub() override;

    // O do processo: sistema Win32 real, AppBars reais, poll a cada 1 s e nas
    // mensagens WM_DISPLAYCHANGE/TaskbarCreated. nullptr depois que o app acabou.
    // Com o sistema falso (TAMASHI2_SYSTEM): área pelo ISystem falso, sem AppBars nem
    // mensagens do sistema (só o poll de 1 s).
    static ReservationHub *instance();

    // Devolve um id (> 0) para update/release. Espessura em px físicos.
    int reserve(QScreen *screen, Qt::Edge edge, int thicknessPhysicalPx);
    // Mesmo, com o nome do dispositivo do monitor (MONITORINFOEX::szDevice).
    int reserve(const QString &device, Qt::Edge edge, int thicknessPhysicalPx);
    void update(int id, int thicknessPhysicalPx);
    void release(int id);

    Backend backend() const { return m_backend; }
    // Quem chama (takeover, Tasks 5/7) DEVE passar as áreas de ANTES de fechar o
    // Explorer (TakeoverState::workAreas). Sem elas o hub tira uma foto ao assumir
    // a área, já sem o Explorer: ela ainda pode ter a faixa da barra do Windows e
    // das nossas AppBars (as nossas, quando batem exatamente com a reserva naquela
    // borda, são descontadas; o resto não tem como saber). Avisa no log ao usar a foto.
    void setOriginalWorkAreas(const QList<MonitorWorkArea> &originals);
    QList<MonitorWorkArea> originalWorkAreas() const { return m_originals; }
    // Devolve a área original de cada monitor que ainda existe (o que saiu é
    // pulado) e para de mexer na área de trabalho até a próxima reserva nova ou
    // espessura nova (release não conta: é o que os painéis fazem ao fechar).
    // Com o backend AppBar ou com o Explorer de pé não escreve nada (a área é do
    // Explorer; SPI_SETWORKAREA brigaria com ele): só suspende.
    // O destrutor chama sozinho quando a área ainda é nossa (WorkArea, sem suspensão).
    void restoreOriginalWorkAreas();
    // Para de mexer na área de trabalho SEM escrever nada (fim de sessão: o broadcast
    // do SPI_SETWORKAREA pode travar o logoff; a área morre com a sessão). O destrutor
    // também não restaura depois disso.
    void suspend();

    void setAppBarFactory(AppBarFactory factory) { m_appBarFactory = std::move(factory); }

    // Saúde das chamadas de AppBar (barra do Explorer travada). Uma chamada que
    // estourou o tempo marca a barra travada: o hub passa na hora à área de
    // trabalho e só volta às AppBars quando a barra responde (explorerShellRunning)
    // E `unblock` consegue tirar a marca (nenhuma chamada presa); antes de recriar
    // as AppBars roda `cleanup` (as que não deu para tirar enquanto travada).
    // Sem `blocked`: nunca travada.
    struct AppBarHealth {
        std::function<bool()> blocked;
        std::function<bool()> unblock;
        std::function<void()> cleanup;
    };
    void setAppBarHealth(AppBarHealth health) { m_health = std::move(health); }
    // A real: taskbar::appBarBlocked/clearAppBarBlock e removeStaleWin32AppBars.
    static AppBarHealth win32AppBarHealth();
    // Intervalo do poll automático em ms; 0 desliga (testes chamam poll()).
    void setPollInterval(int ms);
    // Testes: relógio (ms) do backoff das tentativas de SPI_SETWORKAREA.
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }
    // Testes: quantos ABM_SETPOS a AppBar da reserva já mandou.
    int appBarSetPosCount(int id) const;

    // Nome do dispositivo (szDevice) do monitor da tela; o nome da tela fora do Windows.
    static QString deviceOf(QScreen *screen);

public slots:
    // Reavalia: o Explorer caiu/voltou? algum monitor mudou?
    void poll();

signals:
    void backendChanged();

private:
    struct Reservation {
        QString device;
        Qt::Edge edge = Qt::LeftEdge;
        int thickness = 0;
        std::unique_ptr<IAppBarBackend> appBar;
    };

    void enableSystemNotifications();
    bool appBarsBlocked() const { return m_health.blocked && m_health.blocked(); }
    // O Explorer atende AppBar: a barra responde e nenhuma chamada está travada
    // (tenta tirar a marca quando a barra voltou).
    bool explorerUsable();
    void enterWorkArea(const char *why);
    void enterAppBar();
    // Depois de mexer nas AppBars: se alguma chamada travou, passa à área.
    void checkAppBarHealth();
    void scheduleRefresh();
    void refresh();
    void placeAppBars(const QList<MonitorWorkArea> &monitors);
    void placeAppBar(Reservation &r, const QList<MonitorWorkArea> &monitors);
    void applyWorkAreas(const QList<MonitorWorkArea> &monitors);
    void restoreOriginals(const QList<MonitorWorkArea> &monitors);
    QMargins reservedOn(const QString &device) const;
    void snapshotOriginals(const QList<MonitorWorkArea> &monitors);
    void resetAttempts() { m_attempts.clear(); }
    qint64 now() const;

    // Último pedido de área por monitor: o mesmo pedido (que falhou ou que o
    // Windows não deixou como pedimos, ou que alguém desfaz logo depois) só se
    // repete com backoff, de 2 s até 30 s; reserva ou monitor que muda zera.
    struct Attempt {
        QRect monitor;
        QRect want;
        qint64 at = 0;
        int backoffMs = 0;
        qint64 heldAt = 0;   // última vez que a área ficou como pedida
        bool logged = false; // um aviso por pedido
    };
    QHash<QString, Attempt> m_attempts;
    std::function<qint64()> m_clock;

    IWorkAreaSystem *m_sys = nullptr;
    std::unique_ptr<IWorkAreaSystem> m_ownedSys;
    AppBarFactory m_appBarFactory;
    AppBarHealth m_health;
    std::map<int, Reservation> m_reservations;
    int m_nextId = 1;
    Backend m_backend = Backend::AppBar;
    QList<MonitorWorkArea> m_originals;
    bool m_suspended = false; // depois de restoreOriginalWorkAreas
    QTimer m_timer;   // poll()
    QTimer m_refresh; // aplica a área uma vez depois de várias reservas seguidas
    void *m_notifyWindow = nullptr; // HWND das mensagens do sistema (só o instance())
};

} // namespace v2
