#include "v2/wallpaper.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QSaveFile>

#include <windows.h>

namespace v2 {

bool isRemotePath(const QString &path, const std::function<unsigned(const QString &root)> &driveType)
{
    if (path.startsWith(QLatin1String("\\\\")) || path.startsWith(QLatin1String("//")))
        return true; // UNC
    if (path.size() < 2 || path.at(1) != u':' || !path.at(0).isLetter())
        return false;
    const QString root = path.left(2) + QLatin1Char('\\');
    const unsigned type = driveType ? driveType(root)
                                    : GetDriveTypeW(reinterpret_cast<const wchar_t *>(root.utf16()));
    return type == DRIVE_REMOTE;
}

void seedWallpaper(const QString &stateDir, std::function<QString()> windowsWallpaper)
{
    const QString file = QDir(stateDir).filePath(QStringLiteral("state/caelestia/wallpaper/path.txt"));
    if (QFileInfo::exists(file) || !windowsWallpaper)
        return;
    const QString wall = windowsWallpaper().trimmed();
    // Rede (UNC ou unidade mapeada): conferir a existência pode travar até o timeout do
    // SMB (20-60 s); grava sem conferir (se não abrir, o Caelestia mostra o padrão).
    const bool remote = !wall.isEmpty() && isRemotePath(wall);
    if (wall.isEmpty() || (!remote && !QFileInfo(wall).isFile())) {
        qInfo().noquote() << "wallpaper: sem wallpaper do Windows utilizável (" << wall << "); fica o do Caelestia";
        return;
    }
    QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(QDir::fromNativeSeparators(wall).toUtf8()) < 0 || !out.commit()) {
        qWarning().noquote() << "wallpaper: não gravou" << file;
        return;
    }
    qInfo().noquote() << "wallpaper inicial:" << QDir::fromNativeSeparators(wall);
}

QString currentWindowsWallpaper()
{
    wchar_t buf[MAX_PATH * 4] = {};
    if (!SystemParametersInfoW(SPI_GETDESKWALLPAPER, UINT(std::size(buf)), buf, 0))
        return {};
    return QString::fromWCharArray(buf);
}

} // namespace v2
