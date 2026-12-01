#pragma once

#include <QImage>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QtQml/qqmlregistration.h>

// `ScreencopyView` do Quickshell.Wayland no Windows: um quadro da tela do captureSource
// (ShellScreen/QScreen) tirado pelo IScreenshotSystem ao ficar pronto (componentComplete)
// ou ao trocar a fonte, e por captureFrame(). Sem captura contínua: `live` só é guardado
// (o area picker do Caelestia, único uso, quer um quadro congelado).
class ScreencopyView : public QQuickPaintedItem
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(QObject *captureSource READ captureSource WRITE setCaptureSource NOTIFY captureSourceChanged)
    Q_PROPERTY(bool live MEMBER m_live NOTIFY liveChanged)
    Q_PROPERTY(bool paintCursor MEMBER m_paintCursor NOTIFY paintCursorChanged)
    Q_PROPERTY(bool hasContent READ hasContent NOTIFY hasContentChanged)
    Q_PROPERTY(QSize sourceSize READ sourceSize NOTIFY sourceSizeChanged)
    Q_PROPERTY(QSize constraintSize MEMBER m_constraintSize NOTIFY constraintSizeChanged)

public:
    explicit ScreencopyView(QQuickItem *parent = nullptr);

    QObject *captureSource() const { return m_source; }
    void setCaptureSource(QObject *source);
    bool hasContent() const { return !m_image.isNull(); }
    QSize sourceSize() const { return m_image.size(); }

    Q_INVOKABLE void captureFrame();

    void paint(QPainter *painter) override;

    // Retângulo em pixels físicos da tela da fonte (vazio sem fonte/tela).
    static QRect nativeRectFor(QObject *source);

signals:
    void captureSourceChanged();
    void liveChanged();
    void paintCursorChanged();
    void hasContentChanged();
    void sourceSizeChanged();
    void constraintSizeChanged();
    void stopped();

protected:
    void componentComplete() override;

private:
    QPointer<QObject> m_source;
    QImage m_image;
    bool m_live = false;
    bool m_paintCursor = false;
    QSize m_constraintSize;
};
