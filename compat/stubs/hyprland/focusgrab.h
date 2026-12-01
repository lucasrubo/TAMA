#pragma once

// HyprlandFocusGrab (Quickshell.Hyprland) no Windows. No Hyprland o compositor avisa
// quando o usuário clica fora das janelas do grab; aqui um gancho de mouse de baixo
// nível (WH_MOUSE_LL, só instalado enquanto algum grab está ativo) olha cada botão
// apertado: se o ponto não cai em nenhuma das `windows` (visível, dentro do retângulo e
// sem WS_EX_TRANSPARENT, que o PanelWindow liga fora da máscara de entrada), `cleared`
// é emitido na fila (nunca de dentro do gancho).

#include <QList>
#include <QObject>
#include <QPointer>
#include <QQmlListProperty>
#include <QtQml/qqmlregistration.h>

class HyprlandFocusGrab : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    Q_PROPERTY(QQmlListProperty<QObject> windows READ windows NOTIFY windowsChanged)

public:
    explicit HyprlandFocusGrab(QObject *parent = nullptr);
    ~HyprlandFocusGrab() override;

    bool active() const { return m_active; }
    void setActive(bool active);

    QQmlListProperty<QObject> windows();

    // Testa um clique em px físicos da tela (o gancho chama; público para os testes).
    bool containsScreenPoint(int x, int y) const;
    void handleOutsideClick();

signals:
    void activeChanged();
    void windowsChanged();
    void cleared();

private:
    static void appendWindow(QQmlListProperty<QObject> *list, QObject *w);
    static qsizetype windowCount(QQmlListProperty<QObject> *list);
    static QObject *windowAt(QQmlListProperty<QObject> *list, qsizetype i);
    static void clearWindows(QQmlListProperty<QObject> *list);

    bool m_active = false;
    QList<QPointer<QObject>> m_windows;
};
