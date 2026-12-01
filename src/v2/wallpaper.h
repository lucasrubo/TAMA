#pragma once

// Wallpaper inicial do Caelestia: na primeira subida o v2 mostra o wallpaper que o
// Windows já usa, em vez do assets/wallpaper.webp do Caelestia.

#include <QString>

#include <functional>

namespace v2 {

// Se <stateDir>/state/caelestia/wallpaper/path.txt não existe, grava nele o caminho
// devolvido por `windowsWallpaper` (barras '/'). Caminho vazio ou arquivo inexistente:
// não grava (o Caelestia cai no assets/wallpaper.webp dele). Caminho de rede
// (isRemotePath) é gravado sem conferir: a conferência é o que trava com o servidor
// fora. Nunca
// sobrescreve um path.txt que já existe (a escolha do usuário no Caelestia vale mais).
// Roda antes do watchdog e do engage (main.cpp): nada aqui conta como travamento.
void seedWallpaper(const QString &stateDir, std::function<QString()> windowsWallpaper);

// Caminho de rede, cuja conferência pode travar: UNC (\\... ou //...) ou letra de
// unidade com driveType(raiz "X:\\") == DRIVE_REMOTE (unidade mapeada). driveType
// vazio = GetDriveTypeW (não fala com o servidor).
bool isRemotePath(const QString &path, const std::function<unsigned(const QString &root)> &driveType = {});

// SystemParametersInfo(SPI_GETDESKWALLPAPER); vazio se não houver (cor sólida).
QString currentWindowsWallpaper();

} // namespace v2
