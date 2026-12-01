#pragma once

// IScreenshotSystem falso: a "tela" é uma imagem de uma cor só, o cursor é um ponto fixo e
// a área de transferência é uma lista de arquivos. Nunca lê a tela nem o clipboard real.
#include "screenshotsystem.h"

#include <QColor>
#include <QStringList>

class FakeScreenshotSystem : public IScreenshotSystem
{
public:
    QColor color = QColor(10, 20, 30);
    QPoint cursor;
    QList<QRect> captures;  // cada capture() pedido
    QStringList copied;     // cada copyImageFile() pedido
    bool failCapture = false;

    QImage capture(const QRect &nativeRect) override
    {
        captures << nativeRect;
        if (failCapture || nativeRect.isEmpty())
            return {};
        QImage img(nativeRect.size(), QImage::Format_RGB32);
        img.fill(color);
        return img;
    }

    bool copyImageFile(const QString &path) override
    {
        copied << path;
        return true;
    }

    QPoint cursorPos() override { return cursor; }
};
