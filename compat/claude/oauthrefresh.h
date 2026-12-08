#pragma once

#include <QJsonObject>
#include <QString>

// Renovar o login do Claude Code em ~/.claude/.credentials.json, do mesmo
// jeito que o próprio Claude Code faz quando o token vence (o Claude Desktop
// não mexe nesse arquivo). Só QtCore; a rede fica com quem chama.
namespace claude {

// Mesmo endpoint e client_id do Claude Code.
inline constexpr const char *kTokenUrl = "https://platform.claude.com/v1/oauth/token";
inline constexpr const char *kClientId = "9d1c250a-e61b-44d9-88ed-5944d1962f5e";

// O login do arquivo dá para renovar: tem refreshToken e ele não venceu.
bool canRefresh(const QJsonObject &oauth, qint64 now);

// Corpo do POST: grant_type, refresh_token, client_id e os scopes de antes.
QJsonObject refreshBody(const QJsonObject &oauth);

// Põe a resposta do servidor no arquivo inteiro (root), mexendo só em
// claudeAiOauth: accessToken, refreshToken (o novo, se veio), expiresAt,
// refreshTokenExpiresAt e scopes. Falso sem access_token/expires_in.
bool applyRefresh(QJsonObject &root, const QJsonObject &response, qint64 now);

// Lê o arquivo (vazio se não der) e grava de forma atômica. Nunca grava se
// a leitura falhou: o arquivo também guarda outros logins (MCP).
QJsonObject readCredentials(const QString &path, bool *ok = nullptr);
bool writeCredentials(const QString &path, const QJsonObject &root);

} // namespace claude
