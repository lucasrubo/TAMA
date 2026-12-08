#pragma once

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QJsonObject>
#include <QMutex>
#include <QNetworkAccessManager>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <atomic>

// Uso do Claude neste PC, para a barra e a aba Claude do Dashboard (TAMA):
//  - tokens (hoje, últimas 5 h, 7 dias) somados dos transcripts que o Claude
//    Code e o Claude Desktop gravam em ~/.claude/projects;
//  - limites do plano (sessão de 5 h e semana), pela mesma consulta do
//    /usage do Claude Code, com o login de ~/.claude/.credentials.json. Só
//    com Config > Claude > Limites ligado; o token só vai para a Anthropic.
//    O Claude Desktop não renova esse arquivo: com o token vencido, o
//    TAMA renova como o Claude Code faz. Falhando, mostra os últimos
//    limites que deram certo.
// Só lê enquanto active (a cada minuto); refresh() lê na hora.
class ClaudeUsage : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    // Há ~/.claude (o Claude Code ou o Desktop já rodou aqui).
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(qint64 updatedAt READ updatedAt NOTIFY changed)

    // Limites: 0..1 e quando reinicia (epoch ms, 0 = sem dado).
    Q_PROPERTY(bool limitsOn READ limitsOn NOTIFY changed)
    Q_PROPERTY(bool hasLimits READ hasLimits NOTIFY changed)
    Q_PROPERTY(qreal session READ session NOTIFY changed)
    Q_PROPERTY(qreal week READ week NOTIFY changed)
    Q_PROPERTY(qint64 sessionResetsAt READ sessionResetsAt NOTIFY changed)
    Q_PROPERTY(qint64 weekResetsAt READ weekResetsAt NOTIFY changed)
    Q_PROPERTY(QString plan READ plan NOTIFY changed)
    Q_PROPERTY(QString limitsError READ limitsError NOTIFY changed)
    // Os limites mostrados são os últimos que deram certo (a consulta de
    // agora falhou): limitsAt diz de quando (epoch ms).
    Q_PROPERTY(bool limitsStale READ limitsStale NOTIFY changed)
    Q_PROPERTY(qint64 limitsAt READ limitsAt NOTIFY changed)

    // Tokens (entrada + saída + cache lido + cache escrito) e respostas.
    Q_PROPERTY(qreal tokensToday READ tokensToday NOTIFY changed)
    Q_PROPERTY(int responsesToday READ responsesToday NOTIFY changed)
    Q_PROPERTY(qreal inputToday READ inputToday NOTIFY changed)
    Q_PROPERTY(qreal outputToday READ outputToday NOTIFY changed)
    Q_PROPERTY(qreal cacheReadToday READ cacheReadToday NOTIFY changed)
    Q_PROPERTY(qreal cacheWriteToday READ cacheWriteToday NOTIFY changed)
    Q_PROPERTY(qreal tokens5h READ tokens5h NOTIFY changed)
    Q_PROPERTY(qreal tokens7d READ tokens7d NOTIFY changed)
    Q_PROPERTY(int responses7d READ responses7d NOTIFY changed)
    // Os 7 dias, do mais antigo a hoje: {day (epoch ms da meia-noite), tokens}.
    Q_PROPERTY(QVariantList days READ days NOTIFY changed)
    // O ano (gráfico estilo GitHub): 53 semanas de domingo a sábado, até hoje, do mais antigo ao
    // mais novo: {day (epoch ms da meia-noite), tokens}. Mais o total e o maior dia.
    Q_PROPERTY(QVariantList year READ year NOTIFY changed)
    Q_PROPERTY(qreal tokensYear READ tokensYear NOTIFY changed)
    // O ano já foi lido inteiro uma vez (antes disso o gráfico mostra "carregando").
    Q_PROPERTY(bool yearReady READ yearReady NOTIFY changed)

public:
    explicit ClaudeUsage(QObject *parent = nullptr);
    ~ClaudeUsage() override;

    bool active() const { return m_active; }
    void setActive(bool active);
    bool available() const;
    bool loading() const { return m_scanning || m_fetching; }
    qint64 updatedAt() const { return m_updatedAt; }

    bool limitsOn() const;
    bool hasLimits() const { return m_hasLimits; }
    qreal session() const { return m_session; }
    qreal week() const { return m_week; }
    qint64 sessionResetsAt() const { return m_sessionResets; }
    qint64 weekResetsAt() const { return m_weekResets; }
    QString plan() const { return m_plan; }
    QString limitsError() const { return m_limitsError; }
    bool limitsStale() const { return m_stale; }
    qint64 limitsAt() const { return m_limitsAt; }

    qreal tokensToday() const { return m_today.total(); }
    int responsesToday() const { return m_today.responses; }
    qreal inputToday() const { return m_today.input; }
    qreal outputToday() const { return m_today.output; }
    qreal cacheReadToday() const { return m_today.cacheRead; }
    qreal cacheWriteToday() const { return m_today.cacheWrite; }
    qreal tokens5h() const { return m_tokens5h; }
    qreal tokens7d() const { return m_tokens7d; }
    int responses7d() const { return m_responses7d; }
    QVariantList days() const { return m_days; }
    QVariantList year() const { return m_year; }
    qreal tokensYear() const { return m_tokensYear; }
    bool yearReady() const { return m_yearReady; }

    Q_INVOKABLE void refresh();

    // Uma resposta do modelo, como aparece no transcript.
    struct Usage {
        qint64 at = 0;
        double input = 0, output = 0, cacheRead = 0, cacheWrite = 0;
    };
    struct Totals {
        double input = 0, output = 0, cacheRead = 0, cacheWrite = 0;
        int responses = 0;
        double total() const { return input + output + cacheRead + cacheWrite; }
    };

signals:
    void activeChanged();
    void changed();
    void loadingChanged();

private:
    void poll(bool force);
    void scan();
    void applyScan(const QHash<QString, Usage> &records, QHash<qint64, double> perDate);
    void fetchLimits();
    // Falhou: mostra os últimos limites (marcados como antigos) ou o motivo.
    void limitsFailed(const QString &why);
    // Token vencido: renova pelo refreshToken, como o Claude Code faz.
    bool renewLogin(const QJsonObject &oauth);
    void loadLastLimits();
    void saveLastLimits();

    bool m_active = false;
    QTimer m_timer;
    QNetworkAccessManager m_net;

    // Leitura dos transcripts (numa thread do pool, uma por vez).
    std::atomic_bool m_scanning = false;
    QMutex m_scanLock;
    QHash<QString, qint64> m_offsets;      // arquivo -> até onde já leu
    QHash<QString, Usage> m_records;       // id da mensagem -> uso (últimos 8 dias)
    // Mais antigas que 8 dias viram total por dia (QDate::toJulianDay); o hash do id fica pra
    // não contar de novo a mesma resposta (sessão retomada repete o histórico).
    QHash<qint64, double> m_dayTotals;
    QSet<size_t> m_folded;

    bool m_fetching = false;
    qint64 m_lastFetch = 0;
    qint64 m_updatedAt = 0;

    bool m_hasLimits = false;
    qreal m_session = 0, m_week = 0;
    qint64 m_sessionResets = 0, m_weekResets = 0;
    QString m_plan;
    QString m_limitsError;
    bool m_stale = false;
    qint64 m_limitsAt = 0;
    bool m_renewing = false;
    bool m_lastLimitsOn = false;
    qint64 m_lastRenew = 0;

    Totals m_today;
    qreal m_tokens5h = 0, m_tokens7d = 0;
    int m_responses7d = 0;
    QVariantList m_days;
    QVariantList m_year;
    qreal m_tokensYear = 0;
    bool m_yearReady = false;
};
