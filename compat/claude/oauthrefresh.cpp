#include "oauthrefresh.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>

namespace claude {

namespace {

const QString kOauth = QStringLiteral("claudeAiOauth");

} // namespace

bool canRefresh(const QJsonObject &oauth, qint64 now)
{
    if (oauth.value(QStringLiteral("refreshToken")).toString().isEmpty())
        return false;
    const qint64 until = qint64(oauth.value(QStringLiteral("refreshTokenExpiresAt")).toDouble());
    return until <= 0 || until > now;
}

QJsonObject refreshBody(const QJsonObject &oauth)
{
    QStringList scopes;
    for (const QJsonValue &s : oauth.value(QStringLiteral("scopes")).toArray())
        scopes << s.toString();
    QJsonObject body{
        {QStringLiteral("grant_type"), QStringLiteral("refresh_token")},
        {QStringLiteral("refresh_token"), oauth.value(QStringLiteral("refreshToken")).toString()},
        {QStringLiteral("client_id"), QString::fromLatin1(kClientId)},
    };
    if (!scopes.isEmpty())
        body.insert(QStringLiteral("scope"), scopes.join(QLatin1Char(' ')));
    return body;
}

bool applyRefresh(QJsonObject &root, const QJsonObject &response, qint64 now)
{
    const QString access = response.value(QStringLiteral("access_token")).toString();
    const double expiresIn = response.value(QStringLiteral("expires_in")).toDouble();
    if (access.isEmpty() || expiresIn <= 0)
        return false;
    QJsonObject oauth = root.value(kOauth).toObject();
    oauth.insert(QStringLiteral("accessToken"), access);
    // Sem refresh_token novo, o de antes continua valendo (como no Claude Code).
    const QString refresh = response.value(QStringLiteral("refresh_token")).toString();
    if (!refresh.isEmpty())
        oauth.insert(QStringLiteral("refreshToken"), refresh);
    oauth.insert(QStringLiteral("expiresAt"), double(now + qint64(expiresIn * 1000)));
    const QJsonValue refreshIn = response.value(QStringLiteral("refresh_token_expires_in"));
    if (refreshIn.isDouble())
        oauth.insert(QStringLiteral("refreshTokenExpiresAt"), double(now + qint64(refreshIn.toDouble() * 1000)));
    const QStringList scopes = response.value(QStringLiteral("scope")).toString().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (!scopes.isEmpty())
        oauth.insert(QStringLiteral("scopes"), QJsonArray::fromStringList(scopes));
    root.insert(kOauth, oauth);
    return true;
}

QJsonObject readCredentials(const QString &path, bool *ok)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (ok)
            *ok = false;
        return {};
    }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (ok)
        *ok = err.error == QJsonParseError::NoError && doc.isObject();
    return doc.object();
}

bool writeCredentials(const QString &path, const QJsonObject &root)
{
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly))
        return false;
    // Compacto, como o Claude Code grava.
    f.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
    return f.commit();
}

} // namespace claude
