#pragma once

#include "panelwindow.h"

#include <QPointer>
#include <QSize>

// `FloatingWindow` do Quickshell: janela comum (com moldura, no Alt+Tab).
// implicitWidth/implicitHeight dão o tamanho inicial; depois o usuário redimensiona
// dentro de minimumSize/maximumSize.
class FloatingWindow : public QsWindow
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QSize minimumSize READ minimumSize WRITE setMinimumSize NOTIFY minimumSizeChanged)
    Q_PROPERTY(QSize maximumSize READ maximumSize WRITE setMaximumSize NOTIFY maximumSizeChanged)
    Q_PROPERTY(QObject *parentWindow READ parentWindow WRITE setParentWindow NOTIFY parentWindowChanged)

public:
    explicit FloatingWindow(QWindow *parent = nullptr);

    QSize minimumSize() const { return QWindow::minimumSize(); }
    void setMinimumSize(const QSize &size);
    QSize maximumSize() const { return QWindow::maximumSize(); }
    void setMaximumSize(const QSize &size);
    QObject *parentWindow() const { return m_parentWindow; }
    void setParentWindow(QObject *window);

signals:
    void minimumSizeChanged();
    void maximumSizeChanged();
    void parentWindowChanged();

protected:
    void relayout() override;

private:
    QPointer<QObject> m_parentWindow;
    bool m_sized = false;
};
