// Área de trabalho sem Explorer (compat/wayland/workarea.*, reservationhub.*): a
// conta pura e o ReservationHub com um sistema falso. Nenhum teste aqui chama o
// SPI_SETWORKAREA de verdade nem cria AppBar real.
#include "wayland/reservationhub.h"
#include "wayland/workarea.h"

#include <QGuiApplication>
#include <QScreen>
#include <QtTest>

#include <atomic>
#include <memory>
#include <windows.h>

using namespace v2;

namespace {

struct SetCall {
    QRect monitor;
    QRect work;
};

class FakeWorkAreaSystem : public IWorkAreaSystem
{
public:
    QList<MonitorWorkArea> mons;
    bool explorer = true;       // a barra do Explorer existe
    bool trayResponsive = true; // e responde (falso = barra travada)
    bool failWrites = false;   // SPI_SETWORKAREA falha
    bool ignoreWrites = false; // "funciona", mas a área lida depois não muda
    QList<SetCall> calls;

    QList<MonitorWorkArea> monitors() override { return mons; }
    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        calls << SetCall{monitor, work};
        if (failWrites)
            return false;
        if (ignoreWrites)
            return true;
        // Como o Windows: a área vale para o monitor que contém o retângulo.
        for (MonitorWorkArea &m : mons) {
            if (m.monitor == monitor)
                m.work = work;
        }
        return true;
    }
    // Como o real: "de pé" = a barra existe E responde.
    bool explorerShellRunning() override { return explorer && trayResponsive; }

    int callsTo(const QRect &monitor) const
    {
        int n = 0;
        for (const SetCall &c : calls)
            n += c.monitor == monitor;
        return n;
    }
};

// Troca o escritor do SPI_SETWORKAREA do sistema real por um falso que trava
// (até 5 s) enquanto o portão estiver fechado.
class WriterGate
{
public:
    WriterGate()
    {
        auto gate = m_gate;
        auto calls = m_calls;
        v2::setWorkAreaWriterForTest([gate, calls](const QRect &) {
            ++*calls;
            WaitForSingleObject(gate->h, 5000);
            return true;
        });
    }
    ~WriterGate()
    {
        open();
        for (int i = 0; i < 600 && v2::workAreaWritesInFlight() > 0; ++i)
            Sleep(10);
        v2::setWorkAreaWriterForTest({});
    }
    void open() { SetEvent(m_gate->h); }
    int calls() const { return *m_calls; }

private:
    struct Gate {
        HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Gate() { CloseHandle(h); }
    };
    std::shared_ptr<Gate> m_gate = std::make_shared<Gate>();
    std::shared_ptr<std::atomic<int>> m_calls = std::make_shared<std::atomic<int>>(0);
};

// Monitores e Explorer falsos; a escrita é a do sistema real (com o escritor falso).
class MixedSystem : public FakeWorkAreaSystem
{
public:
    std::unique_ptr<IWorkAreaSystem> real = createWin32WorkAreaSystem();
    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        calls << SetCall{monitor, work};
        return real->setWorkArea(monitor, work);
    }
};

struct AppBarLog {
    int created = 0;
    int alive = 0;
    QList<QRect> monitors;
    QList<Qt::Edge> edges;
    QList<int> thickness;
};

class FakeAppBar : public IAppBarBackend
{
public:
    explicit FakeAppBar(AppBarLog *log)
        : m_log(log)
    {
        ++m_log->created;
        ++m_log->alive;
    }
    ~FakeAppBar() override { --m_log->alive; }
    void reserve(const QRect &monitor, Qt::Edge edge, int thickness) override
    {
        m_log->monitors << monitor;
        m_log->edges << edge;
        m_log->thickness << thickness;
    }
    int setPosCount() const override { return 0; }

private:
    AppBarLog *m_log;
};

const QString kD1 = QStringLiteral("\\\\.\\DISPLAY1");
const QString kD2 = QStringLiteral("\\\\.\\DISPLAY2");
const QRect kMon1(0, 0, 3440, 1440);
const QRect kWork1(0, 0, 3440, 1400); // barra do Windows embaixo (40)
const QRect kMon2(-1920, 0, 1920, 1080);
const QRect kWork2(-1920, 0, 1920, 1040);

// Barra do Caelestia (60 à esquerda) + borda (10 em cada lado) no monitor `dev`.
void reserveCaelestia(ReservationHub &hub, const QString &dev)
{
    hub.reserve(dev, Qt::LeftEdge, 60);
    hub.reserve(dev, Qt::LeftEdge, 10);
    hub.reserve(dev, Qt::TopEdge, 10);
    hub.reserve(dev, Qt::RightEdge, 10);
    hub.reserve(dev, Qt::BottomEdge, 10);
}

} // namespace

class TstWorkArea : public QObject
{
    Q_OBJECT

private slots:
    void computeWorkArea_data()
    {
        QTest::addColumn<QRect>("monitor");
        QTest::addColumn<QMargins>("reserved");
        QTest::addColumn<QRect>("expected");
        QTest::newRow("ultrawide") << QRect(0, 0, 3440, 1440) << QMargins(60, 10, 10, 10) << QRect(60, 10, 3370, 1420);
        QTest::newRow("left monitor") << QRect(-1920, 0, 1920, 1080) << QMargins(60, 0, 0, 0)
                                      << QRect(-1860, 0, 1860, 1080);
        QTest::newRow("nothing") << QRect(0, 0, 1920, 1080) << QMargins() << QRect(0, 0, 1920, 1080);
    }
    void computeWorkArea()
    {
        QFETCH(QRect, monitor);
        QFETCH(QMargins, reserved);
        QFETCH(QRect, expected);
        QCOMPARE(v2::computeWorkArea(monitor, reserved), expected);
    }

    void computeWorkAreaNeverNegative()
    {
        const QRect mon(100, 50, 800, 600);
        for (const QMargins &m : {QMargins(900, 0, 0, 0), QMargins(500, 400, 500, 400), QMargins(0, 0, 0, 5000),
                                  QMargins(-30, -30, -30, -30)}) {
            const QRect r = v2::computeWorkArea(mon, m);
            QVERIFY2(r.width() >= 0 && r.height() >= 0, qPrintable(QStringLiteral("%1x%2").arg(r.width()).arg(r.height())));
            QVERIFY(r.left() >= mon.left() && r.top() >= mon.top());
            QVERIFY(r.x() + r.width() <= mon.x() + mon.width());
            QVERIFY(r.y() + r.height() <= mon.y() + mon.height());
        }
        // Negativo vale 0.
        QCOMPARE(v2::computeWorkArea(mon, QMargins(-30, -30, -30, -30)), mon);
    }

    void workAreaInsets()
    {
        QCOMPARE(v2::workAreaInsets(kMon1, kWork1), QMargins(0, 0, 0, 40));
        QCOMPARE(v2::computeWorkArea(kMon1, v2::workAreaInsets(kMon1, QRect(60, 10, 3370, 1420))),
                 QRect(60, 10, 3370, 1420));
    }

    void hubSafeWithNothing()
    {
        FakeWorkAreaSystem sys;
        sys.explorer = false;
        {
            ReservationHub hub(&sys);
            hub.setPollInterval(0);
            hub.poll();
            hub.restoreOriginalWorkAreas();
            hub.release(12345);
            hub.update(12345, 3);
            QCOMPARE(hub.appBarSetPosCount(12345), 0);
        }
        QVERIFY(sys.calls.isEmpty());
    }

    void hubUsesAppBarWhileExplorerRuns()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        AppBarLog log;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        const int id = hub.reserve(kD1, Qt::LeftEdge, 60);
        QVERIFY(id > 0);
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::AppBar);
        QVERIFY(sys.calls.isEmpty());
        QCOMPARE(log.created, 1);
        QCOMPARE(log.monitors.last(), kMon1);
        QCOMPARE(log.edges.last(), Qt::LeftEdge);
        QCOMPARE(log.thickness.last(), 60);
        hub.update(id, 70); // AppBar: na hora, como antes
        QCOMPARE(log.thickness.last(), 70);
        hub.release(id);
        QCOMPARE(log.alive, 0);
        QVERIFY(sys.calls.isEmpty());
    }

    void hubSwitchesToWorkAreaWithoutExplorer()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        AppBarLog log;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        reserveCaelestia(hub, kD1);
        QCOMPARE(log.alive, 5);
        QSignalSpy changed(&hub, &ReservationHub::backendChanged);

        sys.explorer = false;
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(log.alive, 0); // AppBars removidas
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].monitor, kMon1);
        // Duas reservas na esquerda (60 e 10): vale a maior.
        QCOMPARE(sys.calls[0].work, QRect(60, 10, 3370, 1420));
    }

    void hubDoesNotRepeatSetWorkArea()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        reserveCaelestia(hub, kD1);
        hub.poll();
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        // Mudou de verdade (alguém mexeu): volta a aplicar, uma vez.
        sys.mons[0].work = kWork1;
        hub.poll();
        hub.poll();
        QCOMPARE(sys.calls.size(), 2);
        // Reserva nova: só a diferença.
        const int id = hub.reserve(kD1, Qt::TopEdge, 40);
        hub.poll();
        QCOMPARE(sys.calls.size(), 3);
        QCOMPARE(sys.calls.last().work, QRect(60, 40, 3370, 1390));
        hub.update(id, 40); // igual: nada
        hub.poll();
        QCOMPARE(sys.calls.size(), 3);
        hub.release(id);
        hub.poll();
        QCOMPARE(sys.calls.size(), 4);
        QCOMPARE(sys.calls.last().work, QRect(60, 10, 3370, 1420));
    }

    void hubMultiMonitorAndHotplug()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}, {kD2, kMon2, kWork2}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        reserveCaelestia(hub, kD1);
        reserveCaelestia(hub, kD2);
        hub.poll();
        QCOMPARE(sys.callsTo(kMon1), 1);
        QCOMPARE(sys.callsTo(kMon2), 1);
        QCOMPARE(sys.mons[1].work, QRect(-1860, 10, 1850, 1060));

        // O segundo sai; o Windows recalcula a área do primeiro.
        sys.mons.removeLast();
        sys.mons[0].work = kMon1;
        sys.calls.clear();
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.callsTo(kMon1), 1);
        QCOMPARE(sys.calls[0].work, QRect(60, 10, 3370, 1420));

        // Volta com outra resolução (e em outro lugar): a reserva é recalculada.
        const QRect mon2b(3440, 0, 2560, 1440);
        sys.mons << MonitorWorkArea{kD2, mon2b, mon2b};
        sys.calls.clear();
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].monitor, mon2b);
        QCOMPARE(sys.calls[0].work, QRect(3500, 10, 2490, 1420));
    }

    void hubRestoresOriginalOnExplorerReturn()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        AppBarLog log;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        hub.setOriginalWorkAreas({{kD1, kMon1, QRect(0, 0, 3440, 1400)}});
        reserveCaelestia(hub, kD1);

        sys.explorer = false;
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(log.alive, 0);

        sys.explorer = true;
        sys.calls.clear();
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::AppBar);
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].monitor, kMon1);
        QCOMPARE(sys.calls[0].work, QRect(0, 0, 3440, 1400));
        QCOMPARE(log.alive, 5); // AppBars de volta
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
    }

    // Sem originais do TakeoverState: o hub guarda os que viu ao assumir a área.
    void hubRemembersOriginalsWhenNoneGiven()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        reserveCaelestia(hub, kD1);
        sys.explorer = false;
        hub.poll();
        QCOMPARE(hub.originalWorkAreas().size(), 1);
        QCOMPARE(hub.originalWorkAreas()[0].work, kWork1);
        sys.calls.clear();
        hub.restoreOriginalWorkAreas();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].work, kWork1);
    }

    void restoreOriginalWorkAreasIncludesGoneMonitor()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}, {kD2, kMon2, kWork2}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}, {kD2, kMon2, kWork2}});
        reserveCaelestia(hub, kD1);
        reserveCaelestia(hub, kD2);
        hub.poll();
        sys.mons.removeLast(); // DISPLAY2 saiu
        sys.calls.clear();
        hub.restoreOriginalWorkAreas();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].monitor, kMon1);
        QCOMPARE(sys.calls[0].work, kWork1);
    }

    // Original de um monitor que voltou com outra resolução: as mesmas bordas.
    void restoreOriginalOnResizedMonitorKeepsInsets()
    {
        FakeWorkAreaSystem sys;
        const QRect smaller(0, 0, 2560, 1440);
        sys.mons = {{kD1, smaller, smaller}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.restoreOriginalWorkAreas();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].work, QRect(0, 0, 2560, 1400));
    }

    // Depois do restore da saída o hub não briga: poll e os painéis fechando
    // (release) não mexem mais; uma reserva nova volta a valer.
    void restoreStopsTouchingUntilReservationChanges()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        const int id = hub.reserve(kD1, Qt::LeftEdge, 60);
        hub.poll();
        QCOMPARE(sys.mons[0].work, QRect(60, 0, 3380, 1440));
        hub.restoreOriginalWorkAreas();
        QCOMPARE(sys.mons[0].work, kWork1);
        sys.calls.clear();
        hub.poll();
        hub.release(id);
        hub.poll();
        QVERIFY(sys.calls.isEmpty());
        hub.reserve(kD1, Qt::TopEdge, 10);
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].work, QRect(0, 10, 3440, 1430));
    }

    // QScreen: casa com o monitor pelo nome do dispositivo.
    void hubReserveByScreen()
    {
        QScreen *screen = QGuiApplication::primaryScreen();
        QVERIFY(screen);
        FakeWorkAreaSystem sys;
        // Offscreen: sem HMONITOR, vale o nome da tela (vazio nessa plataforma).
        const QString dev = ReservationHub::deviceOf(screen);
        QCOMPARE(dev, screen->name());
        sys.mons = {{dev, kMon1, kMon1}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.reserve(screen, Qt::BottomEdge, 30);
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].work, QRect(0, 0, 3440, 1410));
    }

    // Explorer de pé (backend AppBar): o restore da saída não escreve nada.
    void restoreSkippedWhileExplorerAlive()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, QRect(60, 0, 3380, 1400)}};
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.reserve(kD1, Qt::LeftEdge, 60);
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::AppBar);
        hub.restoreOriginalWorkAreas();
        QVERIFY(sys.calls.isEmpty());
        // WorkArea, mas o Explorer voltou antes do poll: também não.
        FakeWorkAreaSystem sys2;
        sys2.mons = {{kD1, kMon1, kMon1}};
        sys2.explorer = false;
        ReservationHub hub2(&sys2);
        hub2.setPollInterval(0);
        hub2.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        sys2.explorer = true;
        hub2.restoreOriginalWorkAreas();
        QVERIFY(sys2.calls.isEmpty());
    }

    // Barra do Explorer que existe mas não responde: para o hub é "sem Explorer"
    // (AppBar nenhuma chega a ela; a área de trabalho passa a ser do v2).
    void hubTreatsHungTrayAsNoExplorer()
    {
        // Já travada quando o hub nasce.
        {
            FakeWorkAreaSystem sys;
            sys.mons = {{kD1, kMon1, kWork1}};
            sys.trayResponsive = false;
            AppBarLog log;
            ReservationHub hub(&sys);
            hub.setPollInterval(0);
            hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
            QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
            reserveCaelestia(hub, kD1);
            hub.poll();
            QCOMPARE(log.created, 0);
            QCOMPARE(sys.calls.size(), 1);
            QCOMPARE(sys.calls[0].work, QRect(60, 10, 3370, 1420));
        }
        // Trava com o hub no backend AppBar.
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        AppBarLog log;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        reserveCaelestia(hub, kD1);
        QCOMPARE(log.alive, 5);
        sys.trayResponsive = false;
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(log.alive, 0);
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].work, QRect(60, 10, 3370, 1420));
        // Saída com a barra travada: a área é nossa, devolve.
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.restoreOriginalWorkAreas();
        QCOMPARE(sys.calls.last().work, kWork1);
    }

    // A barra volta a responder: devolve a área original e volta às AppBars.
    void hubSwitchesBackWhenTrayResponds()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.trayResponsive = false;
        AppBarLog log;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        reserveCaelestia(hub, kD1);
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(log.created, 0);

        sys.trayResponsive = true;
        sys.calls.clear();
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::AppBar);
        QCOMPARE(sys.calls.size(), 1);
        QCOMPARE(sys.calls[0].work, kWork1);
        QCOMPARE(log.alive, 5);
    }

    // Uma chamada de AppBar estourou o tempo (a barra travou no meio): o hub passa
    // à área de trabalho na hora e só volta quando a barra responde E a chamada
    // presa terminou; aí limpa as AppBars que ficaram registradas.
    void hubWaitsForStuckAppBarCall()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        AppBarLog log;
        bool blocked = false;
        bool stuck = true;
        int cleanups = 0;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log, &blocked] {
            // A AppBar nova "estoura o tempo" no ABM_NEW.
            blocked = true;
            return std::make_unique<FakeAppBar>(&log);
        });
        ReservationHub::AppBarHealth health;
        health.blocked = [&blocked] { return blocked; };
        health.unblock = [&blocked, &stuck] {
            if (stuck)
                return false;
            blocked = false;
            return true;
        };
        health.cleanup = [&cleanups] { ++cleanups; };
        hub.setAppBarHealth(health);

        QSignalSpy changed(&hub, &ReservationHub::backendChanged);
        hub.reserve(kD1, Qt::LeftEdge, 60);
        // Na hora, sem esperar o poll.
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(changed.size(), 1);
        QCOMPARE(log.alive, 0);
        QCOMPARE(sys.calls.size(), 1);

        // A barra responde, mas a chamada ainda está presa: fica na área.
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(cleanups, 0);

        stuck = false;
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::AppBar);
        QCOMPARE(cleanups, 1);
        QCOMPARE(log.alive, 1);
        QVERIFY(!blocked);
    }

    // A limpeza (ABM_REMOVE das que ficaram) trava de novo: não volta às AppBars
    // (nem emite backendChanged à toa).
    void hubCleanupThatHangsStaysOnWorkArea()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        AppBarLog log;
        bool blocked = true;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setAppBarFactory([&log] { return std::make_unique<FakeAppBar>(&log); });
        ReservationHub::AppBarHealth health;
        health.blocked = [&blocked] { return blocked; };
        health.unblock = [&blocked] {
            blocked = false;
            return true;
        };
        health.cleanup = [&blocked] { blocked = true; }; // o ABM_REMOVE estourou
        hub.setAppBarHealth(health);
        hub.reserve(kD1, Qt::LeftEdge, 60); // travada: vai para a área
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QSignalSpy changed(&hub, &ReservationHub::backendChanged);
        hub.poll();
        QCOMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(changed.size(), 0);
        QCOMPARE(log.created, 1);
    }

    // SPI_SETWORKAREA (com o broadcast WM_SETTINGCHANGE) que trava na barra do
    // Explorer: o setWorkArea real volta em < 1,5 s e falha; enquanto a escrita
    // presa não volta, as seguintes nem saem. O escritor real é trocado por um
    // falso: nada escreve a área de trabalho de verdade.
    void workAreaWriteNeverBlocks()
    {
        WriterGate gate;
        auto real = createWin32WorkAreaSystem();
        const QRect mon(0, 0, 1920, 1080);
        QElapsedTimer t;
        t.start();
        QVERIFY(!real->setWorkArea(mon, QRect(60, 0, 1860, 1080)));
        QVERIFY2(t.elapsed() < 1500, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(gate.calls(), 1);
        QCOMPARE(v2::workAreaWritesInFlight(), 1);
        // Ainda presa: a próxima nem sai, e não espera.
        t.restart();
        QVERIFY(!real->setWorkArea(mon, QRect(70, 0, 1850, 1080)));
        QVERIFY2(t.elapsed() < 200, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(gate.calls(), 1);
        // Voltou: escreve de novo, na hora.
        gate.open();
        QTRY_COMPARE(v2::workAreaWritesInFlight(), 0);
        QVERIFY(real->setWorkArea(mon, QRect(70, 0, 1850, 1080)));
        QCOMPARE(gate.calls(), 2);
    }

    // O hub com a escrita real travando: poll e restore voltam em < 1,5 s.
    void hubWorkAreaWriteWithHungTrayDoesNotBlock()
    {
        WriterGate gate;
        MixedSystem sys;
        sys.mons = {{kD1, kMon1, kMon1}}; // o restore tem o que escrever
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        reserveCaelestia(hub, kD1);
        QElapsedTimer t;
        t.start();
        hub.poll();
        QVERIFY2(t.elapsed() < 1500, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(gate.calls(), 1);
        t.restart();
        hub.poll();
        hub.restoreOriginalWorkAreas();
        QVERIFY2(t.elapsed() < 200, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(gate.calls(), 1);
    }

    // O sistema do processo com o sistema falso: barra travada (TAMASHI2_FAKE_TRAY_HUNG)
    // = sem Explorer.
    void processSystemHungTrayIsNoExplorer()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        qputenv("TAMASHI2_SYSTEM", ("log:" + dir.filePath(QStringLiteral("sys.log"))).toUtf8());
        const auto restoreEnv = qScopeGuard([] {
            qunsetenv("TAMASHI2_SYSTEM");
            qunsetenv("TAMASHI2_FAKE_TRAY_HUNG");
        });
        auto s = createProcessWorkAreaSystem();
        qputenv("TAMASHI2_FAKE_TRAY_HUNG", "0");
        QVERIFY(s->explorerShellRunning());
        qputenv("TAMASHI2_FAKE_TRAY_HUNG", "1");
        QVERIFY(!s->explorerShellRunning());
    }

    // SPI_SETWORKAREA falhando: o mesmo pedido só se repete com backoff (2 s,
    // dobrando, até 30 s), não a cada poll.
    void failedSetWorkAreaBacksOff_data()
    {
        QTest::addColumn<bool>("fail");
        QTest::newRow("fails") << true;
        QTest::newRow("readback never matches") << false;
    }
    void failedSetWorkAreaBacksOff()
    {
        QFETCH(bool, fail);
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        (fail ? sys.failWrites : sys.ignoreWrites) = true;
        qint64 t = 1000000;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setClock([&t] { return t; });
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.reserve(kD1, Qt::LeftEdge, 60);
        for (int i = 0; i < 10; ++i)
            hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        t += 1999;
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        t += 1;
        hub.poll();
        QCOMPARE(sys.calls.size(), 2); // 2 s depois
        t += 3999;
        hub.poll();
        QCOMPARE(sys.calls.size(), 2);
        t += 1;
        hub.poll();
        QCOMPARE(sys.calls.size(), 3); // mais 4 s
        // Dez minutos com poll a cada segundo: o intervalo para em 30 s.
        QList<qint64> at{t};
        for (int i = 0; i < 600; ++i) {
            t += 1000;
            const int before = int(sys.calls.size());
            hub.poll();
            if (sys.calls.size() != before)
                at << t;
        }
        QVERIFY2(sys.calls.size() < 30, qPrintable(QString::number(sys.calls.size())));
        for (int i = 1; i < at.size(); ++i)
            QVERIFY(at[i] - at[i - 1] <= 30000);
        QCOMPARE(at.last() - at[at.size() - 2], 30000);
        hub.setOriginalWorkAreas({}); // nada a restaurar no fim
    }

    // Alguém desfaz a nossa área logo depois de cada SPI_SETWORKAREA (que fica
    // na hora): não vira um pedido por segundo; o intervalo também chega a 30 s.
    void driftFightBacksOff()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        qint64 t = 1000000;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setClock([&t] { return t; });
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.reserve(kD1, Qt::LeftEdge, 60);
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        // Hotplug/mudança de fora uma vez: reaplica na hora.
        sys.mons[0].work = kWork1;
        hub.poll();
        QCOMPARE(sys.calls.size(), 2);
        for (int i = 0; i < 600; ++i) {
            t += 1000;
            sys.mons[0].work = kWork1; // desfeita
            hub.poll();
        }
        QVERIFY2(sys.calls.size() < 30, qPrintable(QString::number(sys.calls.size())));
        hub.setOriginalWorkAreas({});
    }

    // Reserva que muda zera o backoff: tenta já, mesmo com o mesmo retângulo.
    void reservationChangeResetsBackoff()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        sys.failWrites = true;
        qint64 t = 1000000;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setClock([&t] { return t; });
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.reserve(kD1, Qt::LeftEdge, 60);
        hub.poll();
        hub.poll();
        QCOMPARE(sys.calls.size(), 1);
        // Mais fina na mesma borda: o máximo (e o retângulo) não muda.
        const int id = hub.reserve(kD1, Qt::LeftEdge, 10);
        hub.poll();
        QCOMPARE(sys.calls.size(), 2);
        QCOMPARE(sys.calls[1].work, sys.calls[0].work);
        hub.poll();
        QCOMPARE(sys.calls.size(), 2);
        hub.release(id);
        hub.poll();
        QCOMPARE(sys.calls.size(), 3);
        hub.setOriginalWorkAreas({});
    }

    // Reservas maiores que o monitor: nunca manda retângulo vazio.
    void reservationsLargerThanMonitorSendNothing()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
        hub.reserve(kD1, Qt::LeftEdge, 3000);
        hub.reserve(kD1, Qt::RightEdge, 3000);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("reservas maiores que o monitor")));
        for (int i = 0; i < 5; ++i)
            hub.poll();
        QVERIFY(sys.calls.isEmpty());
        QVERIFY(v2::computeWorkArea(kMon1, QMargins(3000, 0, 3000, 0)).isEmpty());
    }

    // Hub que morre com a área ainda nossa devolve os originais sozinho.
    void destructorRestoresInWorkAreaMode()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        sys.explorer = false;
        {
            ReservationHub hub(&sys);
            hub.setPollInterval(0);
            hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
            hub.reserve(kD1, Qt::LeftEdge, 60);
            hub.poll();
            QCOMPARE(sys.calls.size(), 1);
        }
        QCOMPARE(sys.calls.size(), 2);
        QCOMPARE(sys.calls.last().work, kWork1);

        // Já restaurado (suspenso): não repete.
        sys.calls.clear();
        {
            ReservationHub hub(&sys);
            hub.setPollInterval(0);
            hub.setOriginalWorkAreas({{kD1, kMon1, kWork1}});
            hub.reserve(kD1, Qt::LeftEdge, 60);
            hub.poll();
            hub.restoreOriginalWorkAreas();
            QCOMPARE(sys.calls.size(), 2);
        }
        QCOMPARE(sys.calls.size(), 2);

        // Backend AppBar (Explorer de pé): nada.
        sys.calls.clear();
        sys.explorer = true;
        {
            ReservationHub hub(&sys);
            hub.setPollInterval(0);
            hub.setOriginalWorkAreas({{kD1, kMon1, QRect(0, 0, 100, 100)}});
            hub.reserve(kD1, Qt::LeftEdge, 60);
            hub.poll();
        }
        QVERIFY(sys.calls.isEmpty());
    }

    // Foto de reserva (sem originais do takeover): avisa, e a faixa das nossas
    // AppBars que sobrou na área (recuo igual à nossa reserva) é descontada.
    void fallbackSnapshotSubtractsOwnStrips()
    {
        FakeWorkAreaSystem sys;
        // Nossa AppBar de 60 à esquerda + barra do Windows de 40 embaixo.
        sys.mons = {{kD1, kMon1, QRect(60, 0, 3380, 1400)}};
        ReservationHub hub(&sys);
        hub.setPollInterval(0);
        hub.reserve(kD1, Qt::LeftEdge, 60);
        sys.explorer = false;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("sem as áreas originais")));
        hub.poll();
        QCOMPARE(hub.originalWorkAreas().size(), 1);
        QCOMPARE(hub.originalWorkAreas()[0].work, QRect(0, 0, 3440, 1400));
        hub.poll(); // não avisa de novo (ignoreMessage falharia com dois)
    }

    void pollTimerRuns()
    {
        FakeWorkAreaSystem sys;
        sys.mons = {{kD1, kMon1, kWork1}};
        ReservationHub hub(&sys);
        hub.setPollInterval(10);
        hub.reserve(kD1, Qt::LeftEdge, 60);
        sys.explorer = false;
        QTRY_COMPARE(hub.backend(), ReservationHub::Backend::WorkArea);
        QCOMPARE(sys.calls.size(), 1);
    }
};

QTEST_MAIN(TstWorkArea)
#include "tst_workarea.moc"
