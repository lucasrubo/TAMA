#include "claudeusage.h"
#include "claudeconfig.h"
#include "oauthrefresh.h"
#include "v2/paths.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThreadPool>

#include <algorithm>

namespace {

constexpr qint64 kHour = 3600LL * 1000;
constexpr qint64 kDay = 24 * kHour;

QString claudeDir()
{
    return QDir::homePath() + QStringLiteral("/.claude");
}

qint64 isoMs(const QString &text)
{
    const QDateTime t = QDateTime::fromString(text, Qt::ISODateWithMs);
    return t.isValid() ? t.toMSecsSinceEpoch() : 0;
}

QString credentialsPath()
{
    return claudeDir() + QStringLiteral("/.credentials.json");
}


} // namespace

ClaudeUsage::ClaudeUsage(QObject *parent)
    : QObject(parent)
{
    m_timer.setInterval(60 * 1000);
    m_timer.callOnTimeout(this, [this] { poll(false); });
    // Os últimos limites que deram certo aparecem (como antigos) até a
    // primeira consulta.
    loadLastLimits();
    m_hasLimits = m_stale = m_limitsAt > 0 && limitsOn();
    // Ligar/desligar os limites na Config vale na hora.
    connect(ClaudeConfig::instance(), &ClaudeConfig::changed, this, [this] {
        if (limitsOn() == m_lastLimitsOn)
            return;
        m_lastLimitsOn = limitsOn();
        m_lastFetch = 0;
        if (!m_lastLimitsOn)
            m_hasLimits = m_stale = false;
        else
            m_hasLimits = m_stale = m_limitsAt > 0;
        emit changed();
        if (m_active)
            fetchLimits();
    });
    m_lastLimitsOn = limitsOn();
}

ClaudeUsage::~ClaudeUsage()
{
    // A leitura no pool usa m_records/m_offsets: espera ela acabar.
    QThreadPool::globalInstance()->waitForDone(2000);
}

bool ClaudeUsage::available() const
{
    return QFileInfo::exists(claudeDir());
}

bool ClaudeUsage::limitsOn() const
{
    return ClaudeConfig::instance()->value(QStringLiteral("limits")).toBool();
}

void ClaudeUsage::setActive(bool active)
{
    if (active == m_active)
        return;
    m_active = active;
    emit activeChanged();
    if (active) {
        poll(false);
        m_timer.start();
    } else {
        m_timer.stop();
    }
}

void ClaudeUsage::refresh()
{
    poll(true);
}

void ClaudeUsage::poll(bool force)
{
    scan();
    fetchLimits();
    Q_UNUSED(force);
}

void ClaudeUsage::scan()
{
    if (m_scanning.exchange(true))
        return;
    emit loadingChanged();
    QThreadPool::globalInstance()->start([this] {
        QMutexLocker lock(&m_scanLock);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 since = now - 8 * kDay;
        const qint64 yearSince = now - 372 * kDay;

        // Os arquivos da última semana primeiro (hoje / 5 h / 7 dias aparecem logo); o resto do
        // ano depois (na primeira vez é muita coisa).
        QList<QFileInfo> recent, older;
        QDirIterator it(claudeDir() + QStringLiteral("/projects"), {QStringLiteral("*.jsonl")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            it.next();
            const QFileInfo info = it.fileInfo();
            const qint64 modified = info.lastModified().toMSecsSinceEpoch();
            // Só as sessões mexidas no último ano (o gráfico de 53 semanas).
            if (modified < yearSince)
                continue;
            if (info.size() == m_offsets.value(info.filePath()))
                continue;
            (modified >= since ? recent : older).append(info);
        }

        auto read = [&](const QFileInfo &info) {
            qint64 &offset = m_offsets[info.filePath()];
            if (info.size() < offset)
                offset = 0;
            QFile f(info.filePath());
            if (!f.open(QIODevice::ReadOnly) || !f.seek(offset))
                return;
            const QByteArray chunk = f.readAll();
            // Só linhas completas: a última pode estar sendo escrita.
            const qsizetype end = chunk.lastIndexOf('\n');
            if (end < 0)
                return;
            offset += end + 1;
            for (const QByteArray &line : chunk.left(end).split('\n')) {
                if (!line.contains("\"usage\""))
                    continue;
                const QJsonObject o = QJsonDocument::fromJson(line).object();
                if (o.value(QStringLiteral("type")).toString() != u"assistant")
                    continue;
                const QJsonObject msg = o.value(QStringLiteral("message")).toObject();
                const QJsonObject u = msg.value(QStringLiteral("usage")).toObject();
                if (u.isEmpty())
                    continue;
                // A mesma resposta aparece numa linha por bloco de conteúdo,
                // com o uso repetido: conta uma vez por id.
                QString id = msg.value(QStringLiteral("id")).toString();
                if (id.isEmpty())
                    id = o.value(QStringLiteral("requestId")).toString();
                if (id.isEmpty())
                    id = o.value(QStringLiteral("uuid")).toString();
                const qint64 at = isoMs(o.value(QStringLiteral("timestamp")).toString());
                if (id.isEmpty() || at < yearSince)
                    continue;
                if (m_folded.contains(qHash(id)))
                    continue;
                Usage &r = m_records[id];
                r.at = r.at ? std::min(r.at, at) : at;
                r.input = std::max(r.input, u.value(QStringLiteral("input_tokens")).toDouble());
                r.output = std::max(r.output, u.value(QStringLiteral("output_tokens")).toDouble());
                r.cacheRead = std::max(r.cacheRead, u.value(QStringLiteral("cache_read_input_tokens")).toDouble());
                r.cacheWrite = std::max(r.cacheWrite, u.value(QStringLiteral("cache_creation_input_tokens")).toDouble());
            }
        };

        // O que passou de 8 dias vira total do dia (fica só o hash do id) e vai pra tela.
        auto publish = [&](bool last) {
            for (auto i = m_records.begin(); i != m_records.end();) {
                if (i->at < since) {
                    const qint64 jd = QDateTime::fromMSecsSinceEpoch(i->at).date().toJulianDay();
                    m_dayTotals[jd] += i->input + i->output + i->cacheRead + i->cacheWrite;
                    m_folded.insert(qHash(i.key()));
                    i = m_records.erase(i);
                } else {
                    ++i;
                }
            }
            QMetaObject::invokeMethod(this, [this, copy = m_records, dayTotals = m_dayTotals, last] {
                applyScan(copy, dayTotals);
                if (!last)
                    return;
                if (!m_yearReady) {
                    m_yearReady = true;
                    emit changed();
                }
                m_scanning = false;
                emit loadingChanged();
            }, Qt::QueuedConnection);
        };

        for (const QFileInfo &info : std::as_const(recent))
            read(info);
        if (!older.isEmpty())
            publish(false);
        for (const QFileInfo &info : std::as_const(older))
            read(info);
        publish(true);
    });
}

void ClaudeUsage::applyScan(const QHash<QString, Usage> &records, QHash<qint64, double> perDate)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const QDate today = QDate::currentDate();
    // Meia-noite (hora local) de cada um dos 7 dias, do mais antigo a hoje.
    qint64 starts[8];
    for (int i = 0; i < 7; ++i)
        starts[i] = QDateTime(today.addDays(i - 6), QTime(0, 0)).toMSecsSinceEpoch();
    starts[7] = QDateTime(today.addDays(1), QTime(0, 0)).toMSecsSinceEpoch();

    double perDay[7] = {};
    Totals t;
    double last5h = 0, week = 0;
    int weekResponses = 0;
    for (const Usage &r : records) {
        const double total = r.input + r.output + r.cacheRead + r.cacheWrite;
        if (r.at >= now - 5 * kHour)
            last5h += total;
        for (int i = 0; i < 7; ++i) {
            if (r.at >= starts[i] && r.at < starts[i + 1]) {
                perDay[i] += total;
                week += total;
                ++weekResponses;
                if (i == 6) {
                    t.input += r.input;
                    t.output += r.output;
                    t.cacheRead += r.cacheRead;
                    t.cacheWrite += r.cacheWrite;
                    ++t.responses;
                }
                break;
            }
        }
    }
    m_today = t;
    m_tokens5h = last5h;
    m_tokens7d = week;
    m_responses7d = weekResponses;
    m_days.clear();
    for (int i = 0; i < 7; ++i)
        m_days.append(QVariantMap{{QStringLiteral("day"), starts[i]}, {QStringLiteral("tokens"), perDay[i]}});

    // O ano: os dias velhos (perDate) mais os recentes; 52 semanas cheias + a atual, de domingo.
    for (const Usage &r : records)
        perDate[QDateTime::fromMSecsSinceEpoch(r.at).date().toJulianDay()] += r.input + r.output + r.cacheRead + r.cacheWrite;
    const QDate first = today.addDays(-(today.dayOfWeek() % 7) - 52 * 7);
    m_year.clear();
    m_tokensYear = 0;
    for (QDate d = first; d <= today; d = d.addDays(1)) {
        const double tokens = perDate.value(d.toJulianDay());
        m_tokensYear += tokens;
        m_year.append(QVariantMap{{QStringLiteral("day"), QDateTime(d, QTime(0, 0)).toMSecsSinceEpoch()},
                                  {QStringLiteral("tokens"), tokens}});
    }
    m_updatedAt = now;
    emit changed();
}

void ClaudeUsage::fetchLimits()
{
    if (!limitsOn()) {
        if (m_hasLimits || !m_limitsError.isEmpty()) {
            m_hasLimits = m_stale = false;
            m_limitsError.clear();
            emit changed();
        }
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // No máximo uma consulta a cada 30 s, mesmo com o botão de atualizar.
    if (m_fetching || now - m_lastFetch < 30 * 1000)
        return;

    auto fail = [this](const QString &why) { limitsFailed(why); };

    const QJsonObject oauth = claude::readCredentials(credentialsPath())
                                  .value(QStringLiteral("claudeAiOauth")).toObject();
    const QString token = oauth.value(QStringLiteral("accessToken")).toString();
    const qint64 expires = qint64(oauth.value(QStringLiteral("expiresAt")).toDouble());
    m_plan = oauth.value(QStringLiteral("subscriptionType")).toString();
    if (token.isEmpty())
        return fail(tr("Sem login do Claude neste PC"));
    // Vencido (só o Claude Code do terminal renova o arquivo): renova aqui.
    // Com folga de 1 min para não mandar um token que vence no caminho.
    if (expires > 0 && expires < now + 60 * 1000) {
        if (m_renewing || renewLogin(oauth))
            return;
        return fail(tr("Login do Claude expirou: rode o Claude Code no terminal para renovar"));
    }

    QNetworkRequest req(QUrl(QStringLiteral("https://api.anthropic.com/api/oauth/usage")));
    req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
    req.setRawHeader("anthropic-beta", "oauth-2025-04-20");
    req.setRawHeader("Accept", "application/json");
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("TAMA"));
    req.setTransferTimeout(15000);
    m_fetching = true;
    m_lastFetch = now;
    emit loadingChanged();
    QNetworkReply *reply = m_net.get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        m_fetching = false;
        emit loadingChanged();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (reply->error() != QNetworkReply::NoError) {
            limitsFailed(status == 401 || status == 403
                ? tr("Login recusado: rode o Claude Code no terminal para renovar")
                : status > 0 ? tr("A consulta falhou (%1)").arg(status)
                             : tr("Sem conexão com a Anthropic"));
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object();
        // {"five_hour": {"utilization": 38.0, "resets_at": "..."}, "seven_day": {...}}
        // utilization vem em porcentagem.
        auto read = [&o](const char *key, qreal &value, qint64 &resets) {
            const QJsonObject w = o.value(QLatin1StringView(key)).toObject();
            if (w.isEmpty())
                return false;
            value = qBound(0.0, w.value(QStringLiteral("utilization")).toDouble() / 100.0, 1.0);
            resets = isoMs(w.value(QStringLiteral("resets_at")).toString());
            return true;
        };
        const bool five = read("five_hour", m_session, m_sessionResets);
        const bool seven = read("seven_day", m_week, m_weekResets);
        if (!(five || seven))
            return limitsFailed(tr("A resposta não trouxe os limites"));
        m_hasLimits = true;
        m_stale = false;
        m_limitsError.clear();
        m_limitsAt = QDateTime::currentMSecsSinceEpoch();
        saveLastLimits();
        emit changed();
    });
}

void ClaudeUsage::limitsFailed(const QString &why)
{
    m_limitsError = why;
    // Com um valor que já deu certo, ele continua na tela, marcado como antigo.
    m_hasLimits = m_limitsAt > 0;
    m_stale = m_hasLimits;
    emit changed();
}

bool ClaudeUsage::renewLogin(const QJsonObject &oauth)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Uma tentativa a cada 5 min: falhando, não fica batendo no servidor.
    if (!claude::canRefresh(oauth, now) || now - m_lastRenew < 5 * 60 * 1000)
        return false;
    m_lastRenew = now;
    m_renewing = true;
    m_fetching = true;
    emit loadingChanged();
    const QString sent = oauth.value(QStringLiteral("refreshToken")).toString();
    QNetworkRequest req(QUrl(QString::fromLatin1(claude::kTokenUrl)));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("TAMA"));
    req.setTransferTimeout(30000);
    QNetworkReply *reply = m_net.post(req, QJsonDocument(claude::refreshBody(oauth)).toJson(QJsonDocument::Compact));
    connect(reply, &QNetworkReply::finished, this, [this, reply, sent] {
        reply->deleteLater();
        m_renewing = false;
        m_fetching = false;
        emit loadingChanged();
        if (reply->error() != QNetworkReply::NoError)
            return limitsFailed(tr("Não deu para renovar o login: rode o Claude Code no terminal"));
        const QJsonObject response = QJsonDocument::fromJson(reply->readAll()).object();
        // Relê antes de gravar: se o Claude Code renovou no meio, o arquivo
        // dele vale e a nossa resposta fica de lado.
        bool ok = false;
        QJsonObject root = claude::readCredentials(credentialsPath(), &ok);
        if (!ok)
            return limitsFailed(tr("Não deu para ler o login do Claude"));
        const QJsonObject current = root.value(QStringLiteral("claudeAiOauth")).toObject();
        if (current.value(QStringLiteral("refreshToken")).toString() == sent) {
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            if (!claude::applyRefresh(root, response, now) || !claude::writeCredentials(credentialsPath(), root))
                return limitsFailed(tr("Não deu para renovar o login: rode o Claude Code no terminal"));
        }
        m_lastFetch = 0;
        fetchLimits();
    });
    return true;
}

namespace {

QString lastLimitsPath()
{
    return v2::stateDir() + QStringLiteral("/claude-limits.json");
}

} // namespace

void ClaudeUsage::loadLastLimits()
{
    QFile f(lastLimitsPath());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    m_limitsAt = qint64(o.value(QStringLiteral("at")).toDouble());
    m_session = o.value(QStringLiteral("session")).toDouble();
    m_week = o.value(QStringLiteral("week")).toDouble();
    m_sessionResets = qint64(o.value(QStringLiteral("sessionResets")).toDouble());
    m_weekResets = qint64(o.value(QStringLiteral("weekResets")).toDouble());
}

void ClaudeUsage::saveLastLimits()
{
    QDir().mkpath(QFileInfo(lastLimitsPath()).path());
    QSaveFile f(lastLimitsPath());
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(QJsonObject{
        {QStringLiteral("at"), double(m_limitsAt)},
        {QStringLiteral("session"), m_session},
        {QStringLiteral("week"), m_week},
        {QStringLiteral("sessionResets"), double(m_sessionResets)},
        {QStringLiteral("weekResets"), double(m_weekResets)},
    }).toJson(QJsonDocument::Compact));
    f.commit();
}
