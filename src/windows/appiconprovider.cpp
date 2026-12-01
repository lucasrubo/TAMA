#include "appiconprovider.h"
#include "appwindows.h"
#include "media/mediaservice.h"
#include "system/trayhost.h"

#include <objbase.h>

AppIconProvider::AppIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image, ForceAsynchronousImageLoading)
{
}

QImage AppIconProvider::requestImage(const QString &request, QSize *size, const QSize &requestedSize)
{
    // O "?r=" do AppIcon.qml só faz o Qt pedir de novo um ícone que veio vazio.
    const QString id = request.section(u'?', 0, 0);
    const int px = requestedSize.isValid() ? qMax(requestedSize.width(), requestedSize.height()) : 64;
    // Bem pequeno, o Windows devolve a versão de bloco do app (com fundo
    // quadrado): pede pelo menos 32 e reduz aqui, com filtro de qualidade.
    const int fetch = qMax(px, 32);

    // Chamado numa thread de carregamento do Qt, que não inicializou COM.
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    // "app/<item de shell:AppsFolder>", "file/<caminho>" (pesquisa) ou "<hwnd>" (janelas)
    QImage img;
    auto decoded = [&id](qsizetype from) {
        return QString::fromUtf8(QByteArray::fromBase64(id.mid(from).toLatin1(), QByteArray::Base64UrlEncoding));
    };
    if (id.startsWith(QLatin1StringView("app/")))
        img = appwin::appsFolderIcon(decoded(4), fetch);
    else if (id.startsWith(QLatin1StringView("file/")))
        img = appwin::fileIcon(decoded(5), fetch);
    else
        img = appwin::icon(reinterpret_cast<HWND>(id.toULongLong()), fetch);
    if (SUCCEEDED(com))
        CoUninitialize();
    if (!img.isNull() && px < fetch && qMax(img.width(), img.height()) > px)
        img = img.scaled(px, px, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    if (size)
        *size = img.size();
    return img;
}

TrayIconProvider::TrayIconProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage TrayIconProvider::requestImage(const QString &id, QSize *size, const QSize &)
{
    // O "?v=" só serve para o Qt não reaproveitar a imagem antiga do cache.
    const QString encoded = id.section(u'?', 0, 0);
    const QString key = QString::fromUtf8(QByteArray::fromBase64(encoded.toLatin1(), QByteArray::Base64UrlEncoding));
    QImage img = TrayHost::instance() ? TrayHost::instance()->image(key) : QImage();
    if (size)
        *size = img.size();
    return img;
}

MediaCoverProvider::MediaCoverProvider()
    : QQuickImageProvider(QQuickImageProvider::Image)
{
}

QImage MediaCoverProvider::requestImage(const QString &, QSize *size, const QSize &)
{
    // A revisão no id só serve para o Qt não reaproveitar a capa antiga.
    QImage img = MediaService::instance() ? MediaService::instance()->coverImage() : QImage();
    if (size)
        *size = img.size();
    return img;
}
