#pragma once

#include <QString>

namespace v2 {

// Carrega todos os .ttf/.otf de `dir` com QFontDatabase::addApplicationFont. Falhas
// vão para o log (qWarning). Devolve quantos arquivos carregaram.
int loadBundledFonts(const QString &dir);

} // namespace v2
