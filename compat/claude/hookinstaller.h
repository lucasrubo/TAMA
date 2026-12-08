// Instala/remove os hooks do Tamashi no ~/.claude/settings.json sem tocar nos de terceiros, só QtCore.
// Testes: tests/claude/claude_test.cpp.
#pragma once

#include <QJsonObject>
#include <QString>

namespace claude {

// hookExe = caminho absoluto do tamashi2-hook.exe. Cada entrada do TAMA é reconhecida pelo
// comando contendo "tamashi2-hook" (ou "tamashi-hook", do Tamashi v1, que é trocada);
// instalar de novo troca as entradas, não duplica.
QJsonObject installHooks(QJsonObject settings, const QString &hookExe);
QJsonObject removeHooks(QJsonObject settings);

enum class InstallState { Missing, Installed, Outdated }; // Outdated = caminho do exe ou eventos diferentes
InstallState installState(const QJsonObject &settings, const QString &hookExe);

// Grava <path>.tama-bak com o conteúdo anterior (se havia), cria a pasta, UTF-8 sem BOM.
bool writeSettings(const QString &path, const QJsonObject &settings);
// Ausente/vazio/BOM → {}. *ok = false se o arquivo existe e não abre, ou não vazio e não é um
// objeto JSON válido (quem chama não deve sobrescrever nesse caso).
QJsonObject readSettings(const QString &path, bool *ok = nullptr);

// Tira as entradas do Tamashi do arquivo (Config > Remover e o desinstalador, --claude-hooks off).
// Sem entradas do Tamashi não grava nada; arquivo ilegível não é tocado.
enum class RemoveResult { Removed, Unchanged, Unreadable, WriteFailed };
RemoveResult removeHooksFile(const QString &path);

}
