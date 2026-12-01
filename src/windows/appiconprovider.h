#pragma once

#include <QQuickImageProvider>

// image://appicon/<hwnd> -> ícone do app dono da janela, em thread separada.
class AppIconProvider : public QQuickImageProvider
{
public:
    AppIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};

// image://mediacover/<revisão> -> capa do que está tocando.
class MediaCoverProvider : public QQuickImageProvider
{
public:
    MediaCoverProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};

// image://trayicon/<chave em base64url>?v=<revisão> -> ícone da bandeja.
class TrayIconProvider : public QQuickImageProvider
{
public:
    TrayIconProvider();
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};
