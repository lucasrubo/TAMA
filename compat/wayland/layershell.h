#pragma once

#include "wayland/panelwindow.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

// Enums `WlrLayer` e `WlrKeyboardFocus` do Quickshell.Wayland (valores iguais
// aos de PanelWindow::Layer / PanelWindow::KeyboardFocus).
namespace WlrLayer {
Q_NAMESPACE
QML_ELEMENT
enum Enum { Background, Bottom, Top, Overlay };
Q_ENUM_NS(Enum)
}

namespace WlrKeyboardFocus {
Q_NAMESPACE
QML_ELEMENT
enum Enum { None, Exclusive, OnDemand };
Q_ENUM_NS(Enum)
}

// Attached `WlrLayershell` sobre um PanelWindow: no Windows, a camada vira
// z-order (Background/Bottom no fundo, Top/Overlay topmost) e o foco de teclado
// tira o WS_EX_NOACTIVATE. O estado mora no PanelWindow; preso a outro objeto,
// só guarda os valores.
class WlrLayershell : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("WlrLayershell é só attached (WlrLayershell.layer etc.) num PanelWindow")
    QML_ATTACHED(WlrLayershell)
    Q_PROPERTY(QString namespace READ layerNamespace WRITE setLayerNamespace NOTIFY namespaceChanged)
    Q_PROPERTY(WlrLayer::Enum layer READ layer WRITE setLayer NOTIFY layerChanged)
    Q_PROPERTY(WlrKeyboardFocus::Enum keyboardFocus READ keyboardFocus WRITE setKeyboardFocus NOTIFY keyboardFocusChanged)
    Q_PROPERTY(ExclusionMode::Enum exclusionMode READ exclusionMode WRITE setExclusionMode NOTIFY exclusionModeChanged)
    Q_PROPERTY(int exclusiveZone READ exclusiveZone WRITE setExclusiveZone NOTIFY exclusiveZoneChanged)

public:
    explicit WlrLayershell(QObject *attachee);
    static WlrLayershell *qmlAttachedProperties(QObject *object);

    QString layerNamespace() const;
    void setLayerNamespace(const QString &ns);
    WlrLayer::Enum layer() const;
    void setLayer(WlrLayer::Enum layer);
    WlrKeyboardFocus::Enum keyboardFocus() const;
    void setKeyboardFocus(WlrKeyboardFocus::Enum focus);
    ExclusionMode::Enum exclusionMode() const;
    void setExclusionMode(ExclusionMode::Enum mode);
    int exclusiveZone() const;
    void setExclusiveZone(int zone);

signals:
    void namespaceChanged();
    void layerChanged();
    void keyboardFocusChanged();
    void exclusionModeChanged();
    void exclusiveZoneChanged();

private:
    QPointer<PanelWindow> m_window;
    // Sem PanelWindow por trás.
    QString m_namespace = QStringLiteral("quickshell");
    WlrLayer::Enum m_layer = WlrLayer::Top;
    WlrKeyboardFocus::Enum m_keyboardFocus = WlrKeyboardFocus::None;
    ExclusionMode::Enum m_exclusionMode = ExclusionMode::Auto;
    int m_exclusiveZone = 0;
};
