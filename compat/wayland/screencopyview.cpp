#include "screencopyview.h"
#include "screenshotsystem.h"

#include <QCoreApplication>
#include <QDebug>
#include <QElapsedTimer>
#include <QPainter>
#include <QQuickWindow>
#include <QScreen>
#include <QTimer>

#include <memory>
#include <QtQuick/private/qquickscreen_p.h>
#include <qpa/qplatformscreen.h>

// As rotas do area picker (cursorpos, wl-copy de imagem) entram no CommandRouter quando
// o app sobe: este arquivo vem junto sempre que o Quickshell.Wayland é ligado.
static void registerScreenshotRoutes()
{
    installScreenshotRoutes();
}
Q_COREAPP_STARTUP_FUNCTION(registerScreenshotRoutes)

ScreencopyView::ScreencopyView(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
}

QRect ScreencopyView::nativeRectFor(QObject *source)
{
    QScreen *screen = qobject_cast<QScreen *>(source);
    if (!screen)
        if (auto *info = qobject_cast<QQuickScreenInfo *>(source))
            screen = info->wrappedScreen();
    if (!screen)
        return {};
    if (QPlatformScreen *ps = screen->handle())
        return ps->geometry();
    const qreal dpr = screen->devicePixelRatio();
    const QRect g = screen->geometry();
    return QRect(g.topLeft(), g.size() * dpr);
}

void ScreencopyView::setCaptureSource(QObject *source)
{
    if (m_source == source)
        return;
    m_source = source;
    emit captureSourceChanged();
    if (isComponentComplete())
        captureFrame();
}

void ScreencopyView::componentComplete()
{
    QQuickPaintedItem::componentComplete();
    // Picker.qml sem congelar esconde a moldura e só então ativa a captura (invisível):
    // espera a janela desenhar um quadro sem ela, senão a moldura sai na foto. Visível
    // (modo congelado) captura já.
    QQuickWindow *win = window();
    if (isVisible() || !win || !win->isExposed()) {
        captureFrame();
        return;
    }
    auto done = std::make_shared<bool>(false);
    auto once = [this, done] {
        if (*done)
            return;
        *done = true;
        captureFrame();
    };
    connect(win, &QQuickWindow::frameSwapped, this, once, Qt::QueuedConnection);
    win->update();
    QTimer::singleShot(150, this, once);
}

void ScreencopyView::captureFrame()
{
    const QRect rect = nativeRectFor(m_source);
    if (rect.isEmpty()) {
        qWarning() << "[screencopy] sem tela para capturar:" << m_source;
        return;
    }
    const bool had = hasContent();
    const QSize oldSize = m_image.size();
    QElapsedTimer t;
    t.start();
    QImage img = IScreenshotSystem::instance().capture(rect);
    if (img.isNull()) {
        qWarning() << "[screencopy] captura falhou:" << rect;
        return;
    }
    qInfo().noquote() << QStringLiteral("[screencopy] %1x%2 em %3 ms").arg(img.width()).arg(img.height()).arg(t.elapsed());
    m_image = std::move(img);
    setImplicitSize(m_image.width(), m_image.height());
    update();
    if (oldSize != m_image.size())
        emit sourceSizeChanged();
    if (!had)
        emit hasContentChanged();
}

void ScreencopyView::paint(QPainter *painter)
{
    if (m_image.isNull())
        return;
    painter->setRenderHint(QPainter::SmoothPixmapTransform);
    painter->drawImage(boundingRect(), m_image);
}
