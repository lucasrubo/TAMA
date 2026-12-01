#include "floatingwindow.h"

FloatingWindow::FloatingWindow(QWindow *parent)
    : QsWindow(parent)
{
}

void FloatingWindow::setMinimumSize(const QSize &size)
{
    if (QWindow::minimumSize() == size)
        return;
    QWindow::setMinimumSize(size);
    emit minimumSizeChanged();
}

void FloatingWindow::setMaximumSize(const QSize &size)
{
    if (QWindow::maximumSize() == size)
        return;
    QWindow::setMaximumSize(size);
    emit maximumSizeChanged();
}

void FloatingWindow::setParentWindow(QObject *window)
{
    if (m_parentWindow == window)
        return;
    m_parentWindow = window;
    setTransientParent(qobject_cast<QWindow *>(window));
    emit parentWindowChanged();
}

void FloatingWindow::relayout()
{
    // Tamanho implícito só até a janela aparecer; depois quem manda é o usuário.
    if (m_sized && isExposed())
        return;
    resize(QSize(implicitWidth(), implicitHeight()).expandedTo(QSize(1, 1)));
    m_sized = isVisible();
}
