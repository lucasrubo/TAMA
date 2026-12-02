#pragma once

#include "layergeometry.h"
#include "region.h"

#include <QObject>
#include <QPointer>
#include <QRegion>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/private/qquickwindowmodule_p.h>

#include <memory>
#include <optional>

class QScreen;
class QQuickItem;
class QQuickWindow;

// Enum `ExclusionMode` do Quickshell.
namespace ExclusionMode {
Q_NAMESPACE
QML_ELEMENT
enum Enum { Normal, Ignore, Auto };
Q_ENUM_NS(Enum)
}

// `anchors { top; bottom; left; right }` do PanelWindow.
class PanelAnchors : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(bool top READ top WRITE setTop NOTIFY changed)
    Q_PROPERTY(bool bottom READ bottom WRITE setBottom NOTIFY changed)
    Q_PROPERTY(bool left READ left WRITE setLeft NOTIFY changed)
    Q_PROPERTY(bool right READ right WRITE setRight NOTIFY changed)

public:
    using QObject::QObject;
    LayerGeometry::Anchors value() const { return m_value; }
    bool top() const { return m_value.top; }
    bool bottom() const { return m_value.bottom; }
    bool left() const { return m_value.left; }
    bool right() const { return m_value.right; }
    void setTop(bool v) { set(m_value.top, v); }
    void setBottom(bool v) { set(m_value.bottom, v); }
    void setLeft(bool v) { set(m_value.left, v); }
    void setRight(bool v) { set(m_value.right, v); }

signals:
    void changed();

private:
    void set(bool &field, bool v)
    {
        if (field == v)
            return;
        field = v;
        emit changed();
    }
    LayerGeometry::Anchors m_value;
};

// `margins { top; bottom; left; right }` do PanelWindow (só valem no lado ancorado).
class PanelMargins : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(int top READ top WRITE setTop NOTIFY changed)
    Q_PROPERTY(int bottom READ bottom WRITE setBottom NOTIFY changed)
    Q_PROPERTY(int left READ left WRITE setLeft NOTIFY changed)
    Q_PROPERTY(int right READ right WRITE setRight NOTIFY changed)

public:
    using QObject::QObject;
    LayerGeometry::Margins value() const { return m_value; }
    int top() const { return m_value.top; }
    int bottom() const { return m_value.bottom; }
    int left() const { return m_value.left; }
    int right() const { return m_value.right; }
    void setTop(int v) { set(m_value.top, v); }
    void setBottom(int v) { set(m_value.bottom, v); }
    void setLeft(int v) { set(m_value.left, v); }
    void setRight(int v) { set(m_value.right, v); }

signals:
    void changed();

private:
    void set(int &field, int v)
    {
        if (field == v)
            return;
        field = v;
        emit changed();
    }
    LayerGeometry::Margins m_value;
};

// `surfaceFormat { opaque }`: sem valor explícito, opaco = cor sem transparência
// quando a janela é criada (igual ao Quickshell).
class SurfaceFormat : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(bool opaque READ opaque WRITE setOpaque NOTIFY changed)

public:
    using QObject::QObject;
    bool opaque() const { return m_opaque; }
    bool isSet() const { return m_set; }
    void setOpaque(bool v)
    {
        m_set = true;
        if (m_opaque == v)
            return;
        m_opaque = v;
        emit changed();
    }

signals:
    void changed();

private:
    bool m_opaque = true;
    bool m_set = false;
};

// Attached `QsWindow.window`: a janela que contém o objeto.
class QsWindowAttached : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(QObject *window READ window NOTIFY windowChanged)

public:
    explicit QsWindowAttached(QObject *attachee);
    QObject *window() const;

signals:
    void windowChanged();

private:
    QPointer<QObject> m_attachee;
};

// Base comum das janelas do Quickshell (`QsWindow`): tela, tamanho implícito,
// máscara de clique e formato da superfície. Visível por padrão.
class QsWindow : public QQuickWindowQmlImpl
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("QsWindow é a base de PanelWindow")
    QML_ATTACHED(QsWindowAttached)
    // `screen` aceita o ShellScreen de Quickshell.screens (QQuickScreenInfo) ou um
    // QScreen e devolve o mesmo objeto da lista de Quickshell.screens.
    Q_PROPERTY(QObject *screen READ shellScreen WRITE setShellScreen NOTIFY screenChanged)
    Q_PROPERTY(int implicitWidth READ implicitWidth WRITE setImplicitWidth NOTIFY implicitWidthChanged)
    Q_PROPERTY(int implicitHeight READ implicitHeight WRITE setImplicitHeight NOTIFY implicitHeightChanged)
    Q_PROPERTY(Region *mask READ mask WRITE setMask NOTIFY maskChanged)
    Q_PROPERTY(SurfaceFormat *surfaceFormat READ surfaceFormat CONSTANT)
    Q_PROPERTY(qreal devicePixelRatio READ devicePixelRatio NOTIFY devicePixelRatioChanged)

public:
    explicit QsWindow(QWindow *parent = nullptr);
    ~QsWindow() override;

    static QsWindowAttached *qmlAttachedProperties(QObject *object);

    QObject *shellScreen() const;
    void setShellScreen(QObject *screen);
    // Tela pedida (ou a atual, se nenhuma foi pedida).
    QScreen *targetScreen() const;

    int implicitWidth() const { return m_implicitWidth; }
    void setImplicitWidth(int v);
    int implicitHeight() const { return m_implicitHeight; }
    void setImplicitHeight(int v);

    Region *mask() const { return m_mask; }
    void setMask(Region *mask);
    // Região de clique, em coordenadas lógicas da janela. Sem máscara: vazia
    // (= janela inteira).
    QRegion effectiveMask() const;
    // Máscara definida mas de área zero: nenhum ponto recebe clique.
    bool clicksThrough() const;
    // Última região aplicada (applyMask), usada pelo poller de entrada.
    QRegion inputRegion() const { return m_inputRegion; }

    // Testes: cursor fingido (px físicos de tela) para o poller, e um giro já.
    static void setInputCursorOverride(std::optional<QPoint> physical);
    static void pollInputNow();
    // O timer compartilhado do poller está rodando (alguma janela com máscara parcial).
    static bool isInputPolling();

    SurfaceFormat *surfaceFormat() const { return m_surfaceFormat; }
    qreal devicePixelRatio() const { return QWindow::devicePixelRatio(); }

    // Plataforma "windows" (HWND de verdade); offscreen nos testes não é.
    static bool isNativeWindows();

signals:
    void implicitWidthChanged();
    void implicitHeightChanged();
    void maskChanged();
    void devicePixelRatioChanged();

protected:
    void classBegin() override;
    void componentComplete() override;
    bool event(QEvent *event) override;
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;

    // Recalcula geometria (e o que depender dela) já, ou no próximo giro do laço.
    virtual void relayout() {}
    // HWND criado/mostrado: aplica estilos e z-order nativos.
    virtual void applyNative() {}
    virtual bool handleNativeMessage(void *msg, qintptr *result);
    void scheduleLayout();
    bool isComplete() const { return m_complete; }

private:
    void scheduleMask();
    void applyMask();
    void watchScreen(QScreen *screen);

    QPointer<QScreen> m_targetScreen;
    QPointer<QScreen> m_watchedScreen;
    QList<QMetaObject::Connection> m_screenConnections;
    int m_implicitWidth = 100;
    int m_implicitHeight = 100;
    QPointer<Region> m_mask;
    QMetaObject::Connection m_maskConnection;
    QRegion m_inputRegion;
    SurfaceFormat *m_surfaceFormat = nullptr;
    bool m_complete = false;
    bool m_layoutPending = false;
    bool m_maskPending = false;
};

// AppBars das zonas exclusivas, salvas em QSettings (Tamashi/Tamashi2,
// panel/appBars) enquanto existem.
namespace panelAppBars {
// Chamar no início do main: faz ABM_REMOVE das AppBars que uma execução que
// caiu deixou registradas no Explorer e limpa a lista. Devolve quantas.
// Pula HWND salvo que hoje é janela viva de outra classe (valor reaproveitado);
// *skipped (opcional) recebe quantos pulou, e o retorno conta só os removidos.
// QSettings de v2::settings() (Tamashi2 + TAMASHI2_SETTINGS_SCOPE nos testes).
int removeStale(int *skipped = nullptr);
QList<quintptr> saved();
}

// `PanelWindow` do Quickshell no Windows: janela sem moldura presa às bordas da
// tela (regras do layer-shell em LayerGeometry), fora do Alt+Tab, com camada
// (z-order), foco de teclado e zona exclusiva (AppBar) como no wlr-layer-shell.
// O attached `WlrLayershell` (Quickshell.Wayland) lê e escreve o mesmo estado.
class PanelWindow : public QsWindow
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(PanelAnchors *anchors READ anchors CONSTANT)
    Q_PROPERTY(PanelMargins *margins READ margins CONSTANT)
    Q_PROPERTY(int exclusiveZone READ exclusiveZone WRITE setExclusiveZone NOTIFY exclusiveZoneChanged)
    Q_PROPERTY(ExclusionMode::Enum exclusionMode READ exclusionMode WRITE setExclusionMode NOTIFY exclusionModeChanged)
    Q_PROPERTY(bool focusable READ focusable WRITE setFocusable NOTIFY keyboardFocusChanged)
    Q_PROPERTY(bool aboveWindows READ aboveWindows WRITE setAboveWindows NOTIFY layerChanged)
    // Tamashi: só reserva a zona exclusiva (ReservationHub) e nunca aparece na tela. Sem
    // isso cada janela vazia de exclusão ganhava thread de render e dispositivo D3D11
    // (dezenas de MB no driver de vídeo cada). Só vale antes do componentComplete.
    Q_PROPERTY(bool reserveOnly READ reserveOnly WRITE setReserveOnly)

public:
    // Mesmos valores de WlrLayer / WlrKeyboardFocus (Quickshell.Wayland).
    enum Layer { Background, Bottom, Top, Overlay };
    enum KeyboardFocus { NoFocus, Exclusive, OnDemand };

    explicit PanelWindow(QWindow *parent = nullptr);
    ~PanelWindow() override;

    PanelAnchors *anchors() const { return m_anchors; }
    PanelMargins *margins() const { return m_margins; }
    int exclusiveZone() const { return m_exclusiveZone; }
    void setExclusiveZone(int zone);
    ExclusionMode::Enum exclusionMode() const { return m_exclusionMode; }
    void setExclusionMode(ExclusionMode::Enum mode);
    bool focusable() const { return m_keyboardFocus != NoFocus; }
    void setFocusable(bool on) { setKeyboardFocus(on ? OnDemand : NoFocus); }
    bool aboveWindows() const { return m_layer >= Top; }
    void setAboveWindows(bool on) { setLayer(on ? Top : Bottom); }

    bool reserveOnly() const { return m_reserveOnly; }
    void setReserveOnly(bool on) { m_reserveOnly = on; }

    Layer layer() const { return m_layer; }
    void setLayer(Layer layer);
    KeyboardFocus keyboardFocus() const { return m_keyboardFocus; }
    void setKeyboardFocus(KeyboardFocus focus);
    QString layerNamespace() const { return m_namespace; }
    void setLayerNamespace(const QString &ns);

    // Zona exclusiva efetiva (px lógicos a partir da borda, margem incluída)
    // para a geometria `rect`; 0 = não reserva.
    int effectiveExclusiveZone(const QRect &rect) const;
    // Testes: quantos ABM_SETPOS a AppBar deste painel já mandou (0 sem AppBar,
    // inclusive no backend de área de trabalho do ReservationHub).
    int appBarSetPosCount() const;

signals:
    void exclusiveZoneChanged();
    void exclusionModeChanged();
    void keyboardFocusChanged();
    void layerChanged();
    void namespaceChanged();

protected:
    void componentComplete() override;
    void relayout() override;
    void applyNative() override;
    bool handleNativeMessage(void *msg, qintptr *result) override;

private:
    void updateFlags();
    void applyZOrder();
    // Devolve as camadas Top/Overlay ao topo: a cada troca de foco (gancho) e a cada 1 s.
    static void raiseAll(bool onlyIfLost);
    void takeKeyboard();
    void giveKeyboardBack(); // devolve o foco à janela que estava na frente antes do takeKeyboard
    void releaseReservation();

    PanelAnchors *m_anchors;
    PanelMargins *m_margins;
    int m_exclusiveZone = 0;
    ExclusionMode::Enum m_exclusionMode = ExclusionMode::Auto;
    Layer m_layer = Top;
    bool m_reserveOnly = false;
    KeyboardFocus m_keyboardFocus = NoFocus;
    quintptr m_prevForeground = 0; // HWND na frente antes de pegarmos o teclado (de outro processo)
    QString m_namespace = QStringLiteral("quickshell");
    // Reserva da zona exclusiva no v2::ReservationHub (0 = nenhuma).
    int m_reservation = 0;
    QString m_reservedDevice;
    Qt::Edge m_reservedEdge = Qt::LeftEdge;
};
