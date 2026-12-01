#pragma once

#include <QSettings>
#include <QString>

namespace v2 {

// QSettings do v2: HKCU\Software\Tamashi\Tamashi2<escopo>, com o escopo vindo de
// TAMASHI2_SETTINGS_SCOPE (vazio fora dos testes). Nunca Tamashi/Tamashi (v1).
QSettings settings();

// Nome da tarefa agendada do v2 ("Tamashi2"; a "Tamashi" é do v1).
QString taskName();

// Identificador do app (organização/app do Qt, AppUserModelID).
QString appId();

} // namespace v2
