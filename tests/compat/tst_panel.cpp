// Testes de PanelWindow / Region (Quickshell) e WlrLayershell (Quickshell.Wayland).
// A parte geométrica é a função pura LayerGeometry::compute; a parte QML roda na
// plataforma offscreen (sem HWND de verdade), então só confere o lado Qt.
#include "wayland/layergeometry.h"
#include "wayland/panelwindow.h"
#include "wayland/region.h"
#include "wayland/reservationhub.h"
#include "shell/taskbar.h"
#include "v2/identity.h"

#include <atomic>

#include <QGuiApplication>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QtQml/qqmlextensionplugin.h>
#include <QtGui/qscreen_platform.h>
#include <QSettings>
#include <QtTest>

#include <cmath>
#include <memory>
#include <windows.h>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_WaylandPlugin)

using LayerGeometry::Anchors;
using LayerGeometry::Edge;
using LayerGeometry::Margins;

namespace {

const QString kDev = QStringLiteral("\\\\.\\DISPLAY1");

// Área de trabalho falsa (nunca o SPI_SETWORKAREA de verdade).
class WorkAreaFake : public v2::IWorkAreaSystem
{
public:
    QList<v2::MonitorWorkArea> mons{{kDev, QRect(0, 0, 3440, 1440), QRect(0, 0, 3440, 1400)}};
    QList<QRect> calls;
    QList<v2::MonitorWorkArea> monitors() override { return mons; }
    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        calls << work;
        for (auto &m : mons)
            if (m.monitor == monitor)
                m.work = work;
        return true;
    }
    bool explorerShellRunning() override { return true; }
};

// Troca o transporte do SHAppBarMessage por um falso que "trava" (até 5 s)
// enquanto o portão estiver fechado. Nada chega ao Explorer de verdade.
class HungTray
{
public:
    HungTray()
    {
        auto gate = m_gate;
        auto calls = m_calls;
        auto probeHung = m_probeHung;
        taskbar::setAppBarTransportForTest([gate, calls, probeHung](DWORD, APPBARDATA *, UINT_PTR *result) {
            if (*probeHung)
                return taskbar::AppBarResult::Blocked;
            ++*calls;
            WaitForSingleObject(gate->h, 5000);
            *result = 1;
            return taskbar::AppBarResult::Done;
        });
    }
    ~HungTray()
    {
        open();
        for (int i = 0; i < 600 && !idle(); ++i)
            Sleep(10);
        taskbar::clearAppBarBlock();
        taskbar::setAppBarTransportForTest({});
        v2::settings().remove(QStringLiteral("panel/appBars"));
    }
    void open() { SetEvent(m_gate->h); }
    void close() { ResetEvent(m_gate->h); }
    void setProbeHung(bool on) { *m_probeHung = on; }
    bool idle() const { return taskbar::appBarCallsInFlight() == 0; }
    int calls() const { return *m_calls; }

private:
    struct Gate {
        HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ~Gate() { CloseHandle(h); }
    };
    std::shared_ptr<Gate> m_gate = std::make_shared<Gate>();
    std::shared_ptr<std::atomic<int>> m_calls = std::make_shared<std::atomic<int>>(0);
    std::shared_ptr<std::atomic<bool>> m_probeHung = std::make_shared<std::atomic<bool>>(false);
};

// Hub com AppBars reais (janela escondida nossa) e a saúde das chamadas real.
std::unique_ptr<v2::ReservationHub> makeHub(WorkAreaFake &sys)
{
    auto hub = std::make_unique<v2::ReservationHub>(&sys);
    hub->setPollInterval(0);
    hub->setAppBarFactory(&v2::createWin32AppBarBackend);
    hub->setAppBarHealth(v2::ReservationHub::win32AppBarHealth());
    return hub;
}

} // namespace

class TstPanel : public QObject
{
    Q_OBJECT

    std::unique_ptr<QObject> create(QQmlEngine &engine, const QByteArray &body)
    {
        QQmlComponent c(&engine);
        c.setData("import QtQuick\nimport Quickshell\nimport Quickshell.Wayland\n" + body,
                  QUrl(QStringLiteral("file:///tst_panel/inline.qml")));
        std::unique_ptr<QObject> obj(c.create());
        if (!obj)
            qWarning().noquote() << c.errorString();
        return obj;
    }

    static QRect primary() { return QGuiApplication::primaryScreen()->geometry(); }

    // Chave descartável (HKCU\Software\Tamashi\Tamashi2-Test): o painel usa
    // v2::settings(), que soma TAMASHI2_SETTINGS_SCOPE ("-Test") ao "Tamashi2", então rodar o ctest com o tamashi2 aberto não
    // apaga as reservas de AppBar dele.
    static QSettings scratch()
    {
        return QSettings(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("Tamashi"),
                         QStringLiteral("Tamashi2-Test"));
    }

private slots:
    void initTestCase() { qputenv("TAMASHI2_SETTINGS_SCOPE", "-Test"); }
    void cleanupTestCase()
    {
        scratch().clear();
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Tamashi\\Tamashi2-Test");
    }

    // --- LayerGeometry -------------------------------------------------------
    void fullScreenAnchors()
    {
        const QRect r = LayerGeometry::compute(QRect(0, 0, 2560, 1440), {true, true, true, true}, {}, QSize(100, 100));
        QCOMPARE(r, QRect(0, 0, 2560, 1440));
    }

    void leftBar()
    {
        Anchors a;
        a.left = a.top = a.bottom = true;
        const QRect r = LayerGeometry::compute(QRect(-1920, 0, 1920, 1080), a, {}, QSize(60, 0));
        QCOMPARE(r, QRect(-1920, 0, 60, 1080));
    }

    void marginsOnAnchoredSide()
    {
        Anchors a;
        a.top = a.right = true;
        Margins m;
        m.top = 10;
        m.right = 20;
        // Margens dos lados sem âncora não contam.
        m.bottom = 500;
        m.left = 500;
        const QRect r = LayerGeometry::compute(QRect(0, 0, 1920, 1080), a, m, QSize(300, 200));
        QCOMPARE(r, QRect(1600, 10, 300, 200));
    }

    void perMonitorDpi()
    {
        // 2560x1440 a 150% = 1706.67 x 960 lógicos; o Qt arredonda a tela para 1707.
        const QRect screen(1920, 0, 1707, 960);
        Anchors bar;
        bar.right = bar.top = bar.bottom = true;
        const QRect right = LayerGeometry::compute(screen, bar, {}, QSize(61, 0));
        QVERIFY2(screen.contains(right), qPrintable(QStringLiteral("%1,%2 %3x%4").arg(right.x()).arg(right.y()).arg(right.width()).arg(right.height())));
        QCOMPARE(right.right(), screen.right());
        QCOMPARE(right, QRect(1920 + 1707 - 61, 0, 61, 960));

        // Centralizado num eixo ímpar: arredonda para dentro, nunca para fora.
        const QRect centred = LayerGeometry::compute(screen, {}, {}, QSize(300, 101));
        QVERIFY(screen.contains(centred));
        QCOMPARE(centred, QRect(1920 + (1707 - 300) / 2, (960 - 101) / 2, 300, 101));

        // Maior que a tela: limitado ao espaço entre as margens.
        Anchors top;
        top.top = top.left = true;
        Margins m;
        m.left = 10;
        const QRect clamped = LayerGeometry::compute(screen, top, m, QSize(5000, 5000));
        QVERIFY(screen.contains(clamped));
        QCOMPARE(clamped, QRect(1930, 0, 1697, 960));

        // Tudo ancorado: igual à tela lógica, sem pixel a mais.
        QCOMPARE(LayerGeometry::compute(screen, {true, true, true, true}, {}, QSize()), screen);
    }

    void exclusiveEdge()
    {
        auto edge = [](bool t, bool b, bool l, bool r) { return LayerGeometry::exclusiveEdge({t, b, l, r}); };
        QCOMPARE(edge(false, false, true, false), Edge::Left);
        QCOMPARE(edge(true, true, true, false), Edge::Left);
        QCOMPARE(edge(true, false, true, true), Edge::Top);
        QCOMPARE(edge(false, true, false, false), Edge::Bottom);
        QCOMPARE(edge(true, true, false, true), Edge::Right);
        QCOMPARE(edge(false, false, false, false), Edge::None);
        QCOMPARE(edge(true, true, true, true), Edge::None);
        QCOMPARE(edge(true, false, true, false), Edge::None); // canto: ambíguo
        QCOMPARE(edge(false, false, true, true), Edge::None);
    }

    // --- PanelWindow ---------------------------------------------------------
    void panelLaysOutOnScreen()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { exclusionMode: ExclusionMode.Ignore; anchors.left: true;"
                                  " anchors.top: true; anchors.bottom: true; implicitWidth: 60;"
                                  " margins.left: 5; color: \"transparent\" }");
        QVERIFY(obj);
        auto *w = qobject_cast<QQuickWindow *>(obj.get());
        QVERIFY(w);
        const QRect s = primary();
        QTRY_COMPARE(w->geometry(), QRect(s.x() + 5, s.y(), 60, s.height()));
        QVERIFY(w->flags().testFlag(Qt::FramelessWindowHint));
        QVERIFY(w->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
        QVERIFY(w->format().hasAlpha());

        // Mudou o tamanho implícito ou as âncoras: refaz a geometria.
        obj->setProperty("implicitWidth", 80);
        QTRY_COMPARE(w->geometry(), QRect(s.x() + 5, s.y(), 80, s.height()));
        QObject *anchors = obj->property("anchors").value<QObject *>();
        QVERIFY(anchors);
        anchors->setProperty("right", true);
        QTRY_COMPARE(w->geometry(), QRect(s.x() + 5, s.y(), s.width() - 5, s.height()));
    }

    void panelDefaults()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false }");
        QVERIFY(obj);
        auto *w = qobject_cast<QQuickWindow *>(obj.get());
        QVERIFY(w);
        // Sem âncoras: centralizado na área livre, tamanho implícito padrão.
        const QRect avail = QGuiApplication::primaryScreen()->availableGeometry();
        QTRY_COMPARE(w->size(), QSize(100, 100));
        QCOMPARE(w->geometry().center(), avail.center());
        QCOMPARE(obj->property("exclusionMode").toInt(), 2); // Auto
        QCOMPARE(obj->property("aboveWindows").toBool(), true);
        QCOMPARE(obj->property("focusable").toBool(), false);
        QVERIFY(!w->isVisible());
        // Cor opaca padrão (branco) -> superfície opaca.
        QVERIFY(!w->format().hasAlpha());
    }

    void exclusiveZoneSetsNormal()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false; anchors.left: true; exclusiveZone: 12 }");
        QVERIFY(obj);
        QCOMPARE(obj->property("exclusionMode").toInt(), 0); // Normal
        QCOMPARE(obj->property("exclusiveZone").toInt(), 12);
    }

    void screenAcceptsShellScreen()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false; screen: Quickshell.screens[0];"
                                  " property bool same: screen === Quickshell.screens[0];"
                                  " property string n: screen.name }");
        QVERIFY(obj);
        auto *w = qobject_cast<QQuickWindow *>(obj.get());
        QCOMPARE(w->screen(), QGuiApplication::screens().first());
        QCOMPARE(obj->property("same").toBool(), true);
        QCOMPARE(obj->property("n").toString(), QGuiApplication::screens().first()->name());
    }

    void layershellAttached()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false; WlrLayershell.namespace: \"caelestia-x\";"
                                  " WlrLayershell.layer: WlrLayer.Bottom;"
                                  " WlrLayershell.keyboardFocus: WlrKeyboardFocus.OnDemand;"
                                  " WlrLayershell.exclusionMode: ExclusionMode.Ignore;"
                                  " property string ns: WlrLayershell.namespace;"
                                  " property int layer: WlrLayershell.layer }");
        QVERIFY(obj);
        auto *w = qobject_cast<QQuickWindow *>(obj.get());
        QCOMPARE(obj->property("ns").toString(), QStringLiteral("caelestia-x"));
        QCOMPARE(obj->property("layer").toInt(), 1); // Bottom
        QCOMPARE(obj->property("aboveWindows").toBool(), false);
        QCOMPARE(obj->property("focusable").toBool(), true);
        QCOMPARE(obj->property("exclusionMode").toInt(), 1); // Ignore
        QVERIFY(!w->flags().testFlag(Qt::WindowDoesNotAcceptFocus));

        // focusable / aboveWindows escrevem no mesmo estado do layershell.
        obj->setProperty("focusable", false);
        obj->setProperty("aboveWindows", true);
        QCOMPARE(obj->property("layer").toInt(), 2); // Top
        QVERIFY(w->flags().testFlag(Qt::WindowDoesNotAcceptFocus));
    }

    // --- Region / mask -------------------------------------------------------
    void maskNullIsWholeWindow()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false }");
        QVERIFY(obj);
        auto *w = qobject_cast<QsWindow *>(obj.get());
        QVERIFY(w->inputRegion().isEmpty());
        QVERIFY(static_cast<QWindow *>(w)->mask().isEmpty());
        QVERIFY(!w->flags().testFlag(Qt::WindowTransparentForInput));
    }

    void maskEmptyRegionClicksThrough()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false; mask: Region {} }");
        QVERIFY(obj);
        auto *w = qobject_cast<QsWindow *>(obj.get());
        // Região vazia = nada recebe clique. setMask(QRegion()) tiraria a máscara
        // (janela inteira clicável): vale a flag de transparente para entrada.
        QVERIFY(static_cast<QWindow *>(w)->mask().isEmpty());
        QVERIFY(w->flags().testFlag(Qt::WindowTransparentForInput));
        QVERIFY(w->flags().testFlag(Qt::FramelessWindowHint));

        // Volta a ter área: sai a flag, entra a máscara.
        auto *region = obj->property("mask").value<Region *>();
        QVERIFY(region);
        region->setWidth(10);
        region->setHeight(10);
        QTRY_VERIFY(!w->flags().testFlag(Qt::WindowTransparentForInput));
        QCOMPARE(w->inputRegion(), QRegion(0, 0, 10, 10));
        // Máscara só de entrada: nunca corta o desenho (sem SetWindowRgn).
        QVERIFY(static_cast<QWindow *>(w)->mask().isEmpty());
        // Mudar a camada não derruba a flag da máscara.
        region->setWidth(0);
        QTRY_VERIFY(w->flags().testFlag(Qt::WindowTransparentForInput));
        obj->setProperty("aboveWindows", false);
        QVERIFY(w->flags().testFlag(Qt::WindowTransparentForInput));
    }

    void maskCombinesChildren()
    {
        QQmlEngine engine;
        // Mesma forma das drawers do Caelestia: Xor com a janela inverte a
        // região (fica a moldura), Subtract nos filhos abre as gavetas.
        auto obj = create(engine, "PanelWindow { id: win; visible: false; implicitWidth: 200; implicitHeight: 100;"
                                  " mask: Region { x: 10; y: 10; width: 180; height: 80; intersection: Intersection.Xor;"
                                  "   Region { x: 10; y: 10; width: 50; height: 20; intersection: Intersection.Subtract } } }");
        QVERIFY(obj);
        auto *w = qobject_cast<QsWindow *>(obj.get());
        QTRY_COMPARE(w->size(), QSize(200, 100));
        const QRegion inner = QRegion(10, 10, 180, 80) - QRegion(10, 10, 50, 20);
        QCOMPARE(w->inputRegion(), QRegion(0, 0, 200, 100).xored(inner));
        QVERIFY(static_cast<QWindow *>(w)->mask().isEmpty());

        // Combine (padrão) usa a região como está, sem a janela.
        auto plain = create(engine, "PanelWindow { visible: false; mask: Region { x: 5; y: 6; width: 7; height: 8 } }");
        QVERIFY(plain);
        QCOMPARE(qobject_cast<QsWindow *>(plain.get())->inputRegion(), QRegion(5, 6, 7, 8));
    }

    void maskFollowsItem()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { visible: false; implicitWidth: 300; implicitHeight: 300;"
                                  " property alias box: box;"
                                  " Item { x: 20; y: 30; Rectangle { id: box; x: 5; y: 5; width: 40; height: 50 } }"
                                  " mask: Region { item: box } }");
        QVERIFY(obj);
        auto *w = qobject_cast<QsWindow *>(obj.get());
        QTRY_COMPARE(w->inputRegion(), QRegion(25, 35, 40, 50));
        auto *box = obj->property("box").value<QQuickItem *>();
        QVERIFY(box);
        box->setX(100);
        box->setHeight(10);
        QTRY_COMPARE(w->inputRegion(), QRegion(120, 35, 40, 10));
    }

    // --- Nativo (só na plataforma "windows"; o ctest roda offscreen) ----------
    // Rodar à mão: QT_QPA_PLATFORM=windows tst_panel.exe
    static bool isWindows() { return QGuiApplication::platformName() == QLatin1String("windows"); }

    // Cor do pixel (x, y) do cliente, pelo PrintWindow (o BitBlt da tela não vê
    // janelas compostas pelo DWM).
    static QRgb clientPixel(HWND hwnd, int x, int y)
    {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        HDC screen = GetDC(nullptr);
        HDC dc = CreateCompatibleDC(screen);
        HBITMAP bmp = CreateCompatibleBitmap(screen, rc.right, rc.bottom);
        HGDIOBJ old = SelectObject(dc, bmp);
        PrintWindow(hwnd, dc, PW_CLIENTONLY | 2 /* PW_RENDERFULLCONTENT */);
        const COLORREF c = GetPixel(dc, x, y);
        SelectObject(dc, old);
        DeleteObject(bmp);
        DeleteDC(dc);
        ReleaseDC(nullptr, screen);
        return qRgb(GetRValue(c), GetGValue(c), GetBValue(c));
    }

    void nativeStylesAndMask()
    {
        if (!isWindows())
            QSKIP("precisa de HWND de verdade (QT_QPA_PLATFORM=windows)");
        QQmlEngine engine;
        // Translúcida (como as drawers), com um retângulo opaco na metade direita,
        // fora da máscara (metade esquerda).
        auto obj = create(engine, "PanelWindow { color: \"#40000000\"; anchors.top: true; anchors.left: true;"
                                  " margins.top: 100; margins.left: 100; implicitWidth: 200; implicitHeight: 200;"
                                  " exclusionMode: ExclusionMode.Ignore;"
                                  " Rectangle { x: 100; width: 100; height: 200; color: \"#ff0000\" }"
                                  " mask: Region { width: 100; height: 200 } }");
        QVERIFY(obj);
        auto *w = qobject_cast<QsWindow *>(obj.get());
        QVERIFY(QTest::qWaitForWindowExposed(w));
        const HWND hwnd = reinterpret_cast<HWND>(w->winId());
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        qInfo("exstyle 0x%llx (layered: %d)", qulonglong(ex), int((ex & WS_EX_LAYERED) != 0));
        QVERIFY(ex & WS_EX_LAYERED); // translúcida: o Qt já cria em camadas
        QVERIFY(ex & WS_EX_TOOLWINDOW);
        QVERIFY(ex & WS_EX_NOACTIVATE);
        QVERIFY(!(ex & WS_EX_APPWINDOW));
        QVERIFY(ex & WS_EX_TOPMOST); // Top
        QVERIFY(GetForegroundWindow() != hwnd);

        RECT rc{};
        GetWindowRect(hwnd, &rc);
        const int midY = (rc.top + rc.bottom) / 2;
        const POINT inside{rc.left + (rc.right - rc.left) / 4, midY};
        const POINT outside{rc.left + 3 * (rc.right - rc.left) / 4, midY};

        // Máscara só de entrada: sem região de janela, o desenho fora dela fica.
        HRGN probe = CreateRectRgn(0, 0, 0, 0);
        QCOMPARE(GetWindowRgn(hwnd, probe), ERROR); // ERROR = nenhuma região
        DeleteObject(probe);
        QTRY_COMPARE(qRed(clientPixel(hwnd, (rc.right - rc.left) * 3 / 4, (rc.bottom - rc.top) / 2)), 255);
        QVERIFY(QsWindow::isInputPolling());

        // Cursor fora da região: a janela inteira deixa o clique passar.
        QsWindow::setInputCursorOverride(QPoint(outside.x, outside.y));
        QsWindow::pollInputNow();
        QVERIFY(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT);
        QVERIFY(WindowFromPoint(outside) != hwnd);
        QVERIFY(WindowFromPoint(inside) != hwnd);
        // O desenho fora da máscara continua lá.
        QCOMPARE(qRed(clientPixel(hwnd, (rc.right - rc.left) * 3 / 4, (rc.bottom - rc.top) / 2)), 255);
        // Cursor dentro: recebe o clique.
        QsWindow::setInputCursorOverride(QPoint(inside.x, inside.y));
        QsWindow::pollInputNow();
        QVERIFY(!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT));
        QCOMPARE(WindowFromPoint(inside), hwnd);
        // A região andou para baixo do cursor parado: o próximo giro já vale.
        auto *region = w->mask();
        region->setX(100);
        QTRY_VERIFY(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT);
        region->setX(0);
        QTRY_VERIFY(!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT));

        // Sem máscara: a janela inteira recebe clique, o poller solta a janela
        // (e para, sem outra janela com máscara parcial).
        QsWindow::setInputCursorOverride(QPoint(outside.x, outside.y));
        QVERIFY(obj->setProperty("mask", QVariant::fromValue<Region *>(nullptr)));
        QTRY_VERIFY(!QsWindow::isInputPolling());
        QsWindow::pollInputNow();
        QCOMPARE(WindowFromPoint(outside), hwnd);
        QVERIFY(!(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT));

        // Região vazia: o clique passa em todo lugar (flag do Qt), sem esconder o
        // desenho, e o poller não mexe nela.
        QQmlComponent empty(&engine);
        empty.setData("import Quickshell\nRegion {}", QUrl());
        std::unique_ptr<QObject> zero(empty.create());
        QVERIFY(obj->setProperty("mask", QVariant::fromValue(qobject_cast<Region *>(zero.get()))));
        QTRY_VERIFY(WindowFromPoint(inside) != hwnd);
        QVERIFY(WindowFromPoint(outside) != hwnd);
        QVERIFY(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TRANSPARENT);
        QVERIFY(GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_NOACTIVATE);
        QVERIFY(!QsWindow::isInputPolling());
        QCOMPARE(qRed(clientPixel(hwnd, (rc.right - rc.left) * 3 / 4, (rc.bottom - rc.top) / 2)), 255);
        QsWindow::setInputCursorOverride(std::nullopt);

        // Camada de baixo: sai do topmost; foco sob demanda: tira o NOACTIVATE.
        QVERIFY(obj->setProperty("aboveWindows", false));
        QVERIFY(obj->setProperty("focusable", true));
        const LONG_PTR ex2 = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        QVERIFY(!(ex2 & WS_EX_TOPMOST));
        QVERIFY(!(ex2 & WS_EX_NOACTIVATE));
        QVERIFY(ex2 & WS_EX_TOOLWINDOW);
        QVERIFY(ex2 & WS_EX_TRANSPARENT); // a troca de flags não derrubou a da máscara
    }

    // Janela opaca (sem WS_EX_LAYERED): o bit transparente não vale nela, então
    // a máscara parcial cai no setMask.
    void nativeOpaqueMaskFallsBack()
    {
        if (!isWindows())
            QSKIP("precisa de HWND de verdade (QT_QPA_PLATFORM=windows)");
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { exclusionMode: ExclusionMode.Ignore; implicitWidth: 50;"
                                  " implicitHeight: 50; mask: Region { width: 10; height: 10 } }");
        QVERIFY(obj);
        auto *w = qobject_cast<QsWindow *>(obj.get());
        QVERIFY(QTest::qWaitForWindowExposed(w));
        const HWND hwnd = reinterpret_cast<HWND>(w->winId());
        if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED)
            QSKIP("o Qt criou a janela opaca em camadas: o poller vale nela também");
        QCOMPARE(static_cast<QWindow *>(w)->mask(), QRegion(0, 0, 10, 10));
        QVERIFY(!QsWindow::isInputPolling());
    }

    // Uma execução que caiu deixou AppBars: removeStale limpa a lista salva.
    void appBarsStaleListCleared()
    {
        QSettings s = scratch();
        // HWNDs que não existem (ABM_REMOVE só compara o valor: inofensivo).
        s.setValue(QStringLiteral("panel/appBars"),
                   QVariantList{QVariant::fromValue(quintptr(0x7ffff0)), QVariant::fromValue(quintptr(0x7ffff2))});
        s.sync();
        QCOMPARE(panelAppBars::saved().size(), 2);
        QCOMPARE(panelAppBars::removeStale(), 2);
        QVERIFY(panelAppBars::saved().isEmpty());
        QCOMPARE(panelAppBars::removeStale(), 0);
    }

    // Valor de HWND reaproveitado por janela viva de outro app: removeStale pula
    // (ABM_REMOVE nele tiraria a AppBar alheia) e só limpa a lista.
    void removeStaleSkipsForeignWindow()
    {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"TamashiTestForeign";
        RegisterClassW(&wc);
        const HWND foreign = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
        QVERIFY(foreign);
        const auto cleanup = qScopeGuard([&] {
            DestroyWindow(foreign);
            UnregisterClassW(wc.lpszClassName, wc.hInstance);
        });
        QSettings s = scratch();
        s.setValue(QStringLiteral("panel/appBars"),
                   QVariantList{QVariant::fromValue(reinterpret_cast<quintptr>(foreign)), QVariant::fromValue(quintptr(0x7ffff4))});
        s.sync();
        int skipped = 0;
        QCOMPARE(panelAppBars::removeStale(&skipped), 1); // só a morta é removida
        QCOMPARE(skipped, 1);
        QVERIFY(panelAppBars::saved().isEmpty());
    }

    // --- Barra do Explorer travada ----------------------------------------------
    // A AppBar real (createWin32AppBarBackend: janela escondida de verdade) com o
    // transporte do SHAppBarMessage trocado por um falso: nenhuma chamada chega ao
    // Explorer. O falso "trava" (até 5 s) enquanto o portão estiver fechado.

    // AppBar que estoura o tempo: reserve()/poll() voltam em < 1,5 s, a barra fica
    // marcada travada e o hub passa à área de trabalho.
    void appBarCallsNeverBlockMainThread()
    {
        HungTray hung;
        WorkAreaFake sys;
        auto hub = makeHub(sys);

        QElapsedTimer t;
        t.start();
        hub->reserve(kDev, Qt::LeftEdge, 60);
        QVERIFY2(t.elapsed() < 1500, qPrintable(QString::number(t.elapsed())));
        QVERIFY(taskbar::appBarBlocked());
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::WorkArea);
        QVERIFY(!sys.calls.isEmpty()); // setWorkArea no lugar da AppBar

        // Outra reserva e o poll: nada espera a barra (a marca pula a chamada).
        t.restart();
        hub->reserve(kDev, Qt::TopEdge, 10);
        hub->poll();
        QVERIFY2(t.elapsed() < 200, qPrintable(QString::number(t.elapsed())));

        // A barra responde, mas a chamada presa ainda não voltou: fica na área.
        hub->poll();
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::WorkArea);

        // A chamada presa termina: volta às AppBars.
        hung.open();
        QTRY_VERIFY(hung.idle());
        hub->poll();
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::AppBar);
        QVERIFY(!taskbar::appBarBlocked());
    }

    // poll() no backend AppBar que precisa de SETPOS (o monitor mudou) com a barra
    // travada: volta em < 1,5 s e passa à área de trabalho.
    void pollWithHungTrayDoesNotBlock()
    {
        HungTray hung;
        hung.open(); // por ora responde
        WorkAreaFake sys;
        auto hub = makeHub(sys);
        hub->reserve(kDev, Qt::LeftEdge, 60);
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::AppBar);
        QVERIFY(hung.calls() > 0);

        hung.close();
        sys.mons[0].monitor = QRect(0, 0, 2560, 1440);
        sys.mons[0].work = sys.mons[0].monitor;
        QElapsedTimer t;
        t.start();
        hub->poll();
        QVERIFY2(t.elapsed() < 1500, qPrintable(QString::number(t.elapsed())));
        QVERIFY(taskbar::appBarBlocked());
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::WorkArea);
        hung.open();
        QTRY_VERIFY(hung.idle());
    }

    // Soltar reservas (painel fechando, saída) com a barra travada não bloqueia; a
    // AppBar que não deu para tirar fica salva e sai na volta da barra.
    void releaseWithHungTrayDoesNotBlock()
    {
        HungTray hung;
        hung.open();
        WorkAreaFake sys;
        auto hub = makeHub(sys);
        const int a = hub->reserve(kDev, Qt::LeftEdge, 60);
        const int b = hub->reserve(kDev, Qt::TopEdge, 10);
        hub->reserve(kDev, Qt::RightEdge, 10);
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::AppBar);
        QCOMPARE(panelAppBars::saved().size(), 3);

        hung.close();
        QElapsedTimer t;
        t.start();
        hub->release(a);
        hub->release(b);
        QVERIFY2(t.elapsed() < 1500, qPrintable(QString::number(t.elapsed())));
        QVERIFY(taskbar::appBarBlocked());
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::WorkArea);
        // Nenhum ABM_REMOVE chegou: as três continuam salvas para a limpeza.
        QCOMPARE(panelAppBars::saved().size(), 3);

        // Fim do app com a barra ainda travada: também não espera.
        t.restart();
        hub.reset();
        QVERIFY2(t.elapsed() < 200, qPrintable(QString::number(t.elapsed())));

        // A barra volta: a limpeza tira as que ficaram.
        hung.open();
        QTRY_VERIFY(hung.idle());
        QVERIFY(taskbar::clearAppBarBlock());
        QCOMPARE(panelAppBars::removeStale(), 3);
        QVERIFY(panelAppBars::saved().isEmpty());
    }

    // A sondagem antes da chamada diz que a barra não responde: nem chama, e não espera.
    void hungProbeSkipsCall()
    {
        HungTray hung;
        hung.setProbeHung(true);
        WorkAreaFake sys;
        auto hub = makeHub(sys);
        QElapsedTimer t;
        t.start();
        hub->reserve(kDev, Qt::LeftEdge, 60);
        QVERIFY2(t.elapsed() < 500, qPrintable(QString::number(t.elapsed())));
        QCOMPARE(hung.calls(), 0);
        QVERIFY(taskbar::appBarBlocked());
        QCOMPARE(hub->backend(), v2::ReservationHub::Backend::WorkArea);
    }

    // Chamada de AppBar aninhada (o Explorer manda uma mensagem a uma janela nossa
    // no meio da chamada e ela chama de novo): o prazo é o da de fora, então a
    // thread principal nunca fica mais que ~1 s parada no total.
    void nestedAppBarCallSharesDeadline()
    {
        struct Gate {
            HANDLE h = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            ~Gate() { CloseHandle(h); }
        };
        auto gate = std::make_shared<Gate>();
        static constexpr UINT kNested = WM_APP + 77;
        WNDCLASSW wc{};
        wc.lpfnWndProc = [](HWND h, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
            if (msg == kNested) {
                APPBARDATA abd{sizeof(abd)};
                taskbar::appBarCall(ABM_SETPOS, &abd); // aninhada: trava
                return 1;
            }
            return DefWindowProcW(h, msg, wp, lp);
        };
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"TamashiTestNestedAppBar";
        RegisterClassW(&wc);
        const HWND target = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                            wc.hInstance, nullptr);
        QVERIFY(target);
        taskbar::setAppBarTransportForTest([gate, target](DWORD message, APPBARDATA *, UINT_PTR *result) {
            if (message == ABM_QUERYPOS) {
                // De fora: 700 ms depois manda à janela da thread principal.
                Sleep(700);
                DWORD_PTR r = 0;
                SendMessageTimeoutW(target, kNested, 0, 0, SMTO_NORMAL, 10000, &r);
            } else {
                WaitForSingleObject(gate->h, 5000);
            }
            *result = 1;
            return taskbar::AppBarResult::Done;
        });
        const auto cleanup = qScopeGuard([&] {
            SetEvent(gate->h);
            for (int i = 0; i < 600 && taskbar::appBarCallsInFlight() > 0; ++i)
                QTest::qWait(10); // a de fora espera a janela responder
            taskbar::clearAppBarBlock();
            taskbar::setAppBarTransportForTest({});
            DestroyWindow(target);
            UnregisterClassW(wc.lpszClassName, wc.hInstance);
        });
        QElapsedTimer t;
        t.start();
        APPBARDATA abd{sizeof(abd)};
        taskbar::appBarCall(ABM_QUERYPOS, &abd);
        // Prazo próprio na aninhada daria ~1,7 s.
        QVERIFY2(t.elapsed() < 1300, qPrintable(QString::number(t.elapsed())));
        QVERIFY(taskbar::appBarBlocked());
    }

    // O escopo vem de TAMASHI2_SETTINGS_SCOPE: nada disto toca a chave real do app.
    void usesScratchScope()
    {
        QCOMPARE(qEnvironmentVariable("TAMASHI2_SETTINGS_SCOPE"), QStringLiteral("-Test"));
        QSettings real(QSettings::NativeFormat, QSettings::UserScope, QStringLiteral("Tamashi"), QStringLiteral("Tamashi2"));
        QVERIFY(!scratch().fileName().isEmpty());
        QVERIFY(scratch().fileName() != real.fileName());
    }

    // Mexe na área de trabalho de verdade (janelas maximizadas se reacomodam):
    // só com TST_PANEL_APPBAR=1.
    void nativeExclusiveZone()
    {
        if (!isWindows() || !qEnvironmentVariableIsSet("TST_PANEL_APPBAR"))
            QSKIP("precisa de QT_QPA_PLATFORM=windows e TST_PANEL_APPBAR=1");
        QScreen *screen = QGuiApplication::primaryScreen();
        auto *native = screen->nativeInterface<QNativeInterface::QWindowsScreen>();
        QVERIFY(native);
        auto work = [&] {
            MONITORINFO mi{sizeof(mi)};
            GetMonitorInfoW(native->handle(), &mi);
            return mi.rcWork;
        };
        const RECT before = work();
        const int px = int(std::ceil(10 * screen->devicePixelRatio() - 0.001));
        QQmlEngine engine;
        // Dois painéis na mesma borda: cada SETPOS avisa o outro (ABN_POSCHANGED);
        // sem a comparação do retângulo eles ficavam trocando SETPOS para sempre.
        const QByteArray bar = "PanelWindow { color: \"transparent\"; anchors.right: true; anchors.top: true;"
                               " anchors.bottom: true; implicitWidth: 1; exclusiveZone: 10; mask: Region {} }";
        auto a = create(engine, bar);
        auto b = create(engine, bar);
        QVERIFY(a && b);
        QTRY_COMPARE(work().right, before.right - 2 * px);
        auto *pa = qobject_cast<PanelWindow *>(a.get());
        auto *pb = qobject_cast<PanelWindow *>(b.get());
        // Salvas para a limpeza depois de uma queda.
        QCOMPARE(panelAppBars::saved().size(), 2);
        QTest::qWait(1000);
        const int settled = pa->appBarSetPosCount() + pb->appBarSetPosCount();
        QTest::qWait(1000);
        qInfo("SETPOS: %d / %d", pa->appBarSetPosCount(), pb->appBarSetPosCount());
        QCOMPARE(pa->appBarSetPosCount() + pb->appBarSetPosCount(), settled);
        QVERIFY(settled <= 6);

        b->setProperty("visible", false);
        QTRY_COMPARE(work().right, before.right - px);
        QCOMPARE(panelAppBars::saved().size(), 1);

        // Queda: a AppBar fica registrada no Explorer sem ninguém para tirar.
        // removeStale (o que o main chama na próxima execução) devolve a área.
        const auto bars = panelAppBars::saved();
        QCOMPARE(panelAppBars::removeStale(), 1);
        QTRY_COMPARE(work().right, before.right);
        Q_UNUSED(bars);
        a.reset();
        b.reset();
        QVERIFY(panelAppBars::saved().isEmpty());
        QCOMPARE(work().right, before.right);
    }

    void qsWindowAttached()
    {
        QQmlEngine engine;
        auto obj = create(engine, "PanelWindow { id: win; visible: false;"
                                  " property alias inner: inner;"
                                  " Item { id: inner; property var w: QsWindow.window } }");
        QVERIFY(obj);
        auto *inner = obj->property("inner").value<QObject *>();
        QVERIFY(inner);
        QCOMPARE(inner->property("w").value<QObject *>(), obj.get());
        QVERIFY(obj->property("devicePixelRatio").toReal() > 0);
    }
};

QTEST_MAIN(TstPanel)
#include "tst_panel.moc"
