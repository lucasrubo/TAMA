#include "layershell.h"

WlrLayershell::WlrLayershell(QObject *attachee)
    : QObject(attachee)
    , m_window(qobject_cast<PanelWindow *>(attachee))
{
    if (!m_window)
        return;
    connect(m_window, &PanelWindow::namespaceChanged, this, &WlrLayershell::namespaceChanged);
    connect(m_window, &PanelWindow::layerChanged, this, &WlrLayershell::layerChanged);
    connect(m_window, &PanelWindow::keyboardFocusChanged, this, &WlrLayershell::keyboardFocusChanged);
    connect(m_window, &PanelWindow::exclusionModeChanged, this, &WlrLayershell::exclusionModeChanged);
    connect(m_window, &PanelWindow::exclusiveZoneChanged, this, &WlrLayershell::exclusiveZoneChanged);
}

WlrLayershell *WlrLayershell::qmlAttachedProperties(QObject *object)
{
    return new WlrLayershell(object);
}

QString WlrLayershell::layerNamespace() const
{
    return m_window ? m_window->layerNamespace() : m_namespace;
}

void WlrLayershell::setLayerNamespace(const QString &ns)
{
    if (m_window)
        return m_window->setLayerNamespace(ns);
    if (m_namespace != ns) {
        m_namespace = ns;
        emit namespaceChanged();
    }
}

WlrLayer::Enum WlrLayershell::layer() const
{
    return m_window ? WlrLayer::Enum(m_window->layer()) : m_layer;
}

void WlrLayershell::setLayer(WlrLayer::Enum layer)
{
    if (m_window)
        return m_window->setLayer(PanelWindow::Layer(layer));
    if (m_layer != layer) {
        m_layer = layer;
        emit layerChanged();
    }
}

WlrKeyboardFocus::Enum WlrLayershell::keyboardFocus() const
{
    return m_window ? WlrKeyboardFocus::Enum(m_window->keyboardFocus()) : m_keyboardFocus;
}

void WlrLayershell::setKeyboardFocus(WlrKeyboardFocus::Enum focus)
{
    if (m_window)
        return m_window->setKeyboardFocus(PanelWindow::KeyboardFocus(focus));
    if (m_keyboardFocus != focus) {
        m_keyboardFocus = focus;
        emit keyboardFocusChanged();
    }
}

ExclusionMode::Enum WlrLayershell::exclusionMode() const
{
    return m_window ? m_window->exclusionMode() : m_exclusionMode;
}

void WlrLayershell::setExclusionMode(ExclusionMode::Enum mode)
{
    if (m_window)
        return m_window->setExclusionMode(mode);
    if (m_exclusionMode != mode) {
        m_exclusionMode = mode;
        emit exclusionModeChanged();
    }
}

int WlrLayershell::exclusiveZone() const
{
    return m_window ? m_window->exclusiveZone() : m_exclusiveZone;
}

void WlrLayershell::setExclusiveZone(int zone)
{
    if (m_window)
        return m_window->setExclusiveZone(zone);
    if (m_exclusiveZone != zone) {
        m_exclusiveZone = zone;
        emit exclusiveZoneChanged();
    }
}
