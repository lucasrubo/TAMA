#include "v2/fonts.h"

#include <QDebug>
#include <QDir>
#include <QFontDatabase>

namespace v2 {

int loadBundledFonts(const QString &dir)
{
    const QDir fonts(dir);
    const QStringList files = fonts.entryList({ QStringLiteral("*.ttf"), QStringLiteral("*.otf") }, QDir::Files, QDir::Name);
    if (files.isEmpty())
        qWarning().noquote() << "nenhuma fonte embutida em" << QDir::toNativeSeparators(dir);
    int loaded = 0;
    for (const QString &file : files) {
        const QString path = fonts.filePath(file);
        if (QFontDatabase::addApplicationFont(path) < 0)
            qWarning().noquote() << "falha ao carregar a fonte" << QDir::toNativeSeparators(path);
        else
            ++loaded;
    }
    return loaded;
}

} // namespace v2
