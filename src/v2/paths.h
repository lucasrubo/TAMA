#pragma once

#include <QString>

namespace v2 {

// %LOCALAPPDATA%\Tamashi2, ou TAMASHI2_STATE_DIR se definida (criada se faltar).
QString stateDir();

// Cria as pastas que o Caelestia espera nas XDG_* já definidas (config, cache,
// state, runtime e a subpasta "caelestia" de cada uma): o plugin abre o SQLite em
// Paths.state e não cria a pasta sozinho.
void makeXdgDirs();

} // namespace v2
