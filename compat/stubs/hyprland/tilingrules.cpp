#include "tilingrules.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtLogging>
#include <QStandardPaths>

TilingRulesData defaultTilingRules()
{
    TilingRulesData d;
    d.floats = {
        {QStringLiteral("CalculatorApp.exe"), {}, {}},
        {QStringLiteral("Taskmgr.exe"), {}, {}},
        {{}, {}, QStringLiteral("Picture-in-Picture")},
        {{}, {}, QStringLiteral("Picture in picture")},
        {{}, {}, QStringLiteral("Imagem em imagem")},
    };
    return d;
}

TilingRulesData parseTilingRules(const QByteArray &json, bool *ok)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        if (ok)
            *ok = false;
        return defaultTilingRules();
    }
    const QJsonObject o = doc.object();
    TilingRulesData d;
    d.enabled = o.value(QLatin1String("enabled")).toBool(true);
    const auto readRules = [&o](const char *key) {
        QList<TilingRule> out;
        const QJsonArray arr = o.value(QLatin1String(key)).toArray();
        for (const QJsonValue &v : arr) {
            const QJsonObject r = v.toObject();
            TilingRule rule{r.value(QLatin1String("exe")).toString(), r.value(QLatin1String("class")).toString(),
                            r.value(QLatin1String("title")).toString()};
            if (!rule.exe.isEmpty() || !rule.cls.isEmpty() || !rule.title.isEmpty())
                out << rule;
        }
        return out;
    };
    d.floats = readRules("float");
    d.opaque = readRules("opaque");
    // Fora de 0..1 (ou não numérico) vale o padrão; 1.0 desliga.
    const QJsonValue op = o.value(QLatin1String("inactiveOpacity"));
    if (op.isDouble() && op.toDouble() >= 0.0 && op.toDouble() <= 1.0)
        d.inactiveOpacity = op.toDouble();
    if (ok)
        *ok = true;
    return d;
}

bool ruleMatches(const TilingRule &r, const WindowInfo &w)
{
    if (r.exe.isEmpty() && r.cls.isEmpty() && r.title.isEmpty())
        return false;
    if (!r.exe.isEmpty()) {
        QString name = w.exePath;
        const int cut = qMax(name.lastIndexOf(QLatin1Char('/')), name.lastIndexOf(QLatin1Char('\\')));
        if (cut >= 0)
            name = name.mid(cut + 1);
        if (name.compare(r.exe, Qt::CaseInsensitive) != 0)
            return false;
    }
    if (!r.cls.isEmpty() && w.windowClass != r.cls)
        return false;
    if (!r.title.isEmpty() && !w.title.contains(r.title, Qt::CaseInsensitive))
        return false;
    return true;
}

bool shouldTile(const WindowInfo &w, const TilingRulesData &rules, bool userFloating)
{
    // Jogo nunca: ele troca barra de título/borda sozinho ao entrar e sair da tela cheia
    // exclusiva, e um SetWindowPos no meio disso o tira dela.
    if (userFloating || w.game || w.fullscreen || w.topmost || !w.resizable || !w.hasCaption || w.elevated)
        return false;
    for (const TilingRule &r : rules.floats)
        if (ruleMatches(r, w))
            return false;
    return true;
}

static QJsonArray rulesToJson(const QList<TilingRule> &rules)
{
    QJsonArray arr;
    for (const TilingRule &r : rules) {
        QJsonObject o;
        if (!r.exe.isEmpty())
            o.insert(QStringLiteral("exe"), r.exe);
        if (!r.cls.isEmpty())
            o.insert(QStringLiteral("class"), r.cls);
        if (!r.title.isEmpty())
            o.insert(QStringLiteral("title"), r.title);
        arr << o;
    }
    return arr;
}

static QByteArray serialize(const TilingRulesData &d)
{
    return QJsonDocument(QJsonObject{{QStringLiteral("enabled"), d.enabled},
                                     {QStringLiteral("inactiveOpacity"), d.inactiveOpacity},
                                     {QStringLiteral("float"), rulesToJson(d.floats)},
                                     {QStringLiteral("opaque"), rulesToJson(d.opaque)}})
        .toJson(QJsonDocument::Indented);
}

static void writeDefaultRules(const QString &path)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(serialize(defaultTilingRules()));
}

TilingRules::TilingRules(const QString &path, QObject *parent) : QObject(parent), m_path(path)
{
    if (!QFile::exists(m_path))
        writeDefaultRules(m_path);
    load(true);
    m_retry.setSingleShot(true);
    m_retry.setInterval(150);
    // Editores salvam por troca atômica (o arquivo some e volta): o caminho é re-adicionado.
    const auto onChange = [this] {
        m_tries = 0;
        if (load(false))
            emit changed();
    };
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, onChange);
    // O QFileSystemWatcher do Windows perde avisos logo depois de uma troca atômica: uma
    // verificação lenta de tamanho/data cobre esse buraco.
    m_poll.setInterval(kPollMs);
    connect(&m_poll, &QTimer::timeout, this, [this, onChange] {
        if (!m_retry.isActive() && signature() != m_sig)
            onChange();
    });
    m_poll.start();
    connect(&m_retry, &QTimer::timeout, this, [this] {
        if (load(false))
            emit changed();
    });
}

QString TilingRules::signature() const
{
    const QFileInfo fi(m_path);
    return fi.exists() ? QString::number(fi.lastModified().toMSecsSinceEpoch()) + QLatin1Char('/') + QString::number(fi.size())
                       : QString();
}

// Devolve true quando os dados ficaram definitivos (lidos ou padrão). Numa recarga, arquivo
// ausente ou inválido (salvamento pela metade) mantém os dados anteriores e tenta de novo em
// 150 ms, até 5 vezes; só então cai nos padrões.
bool TilingRules::load(bool initial)
{
    const auto rewatch = [this] {
        if (!m_watcher.files().contains(m_path) && QFile::exists(m_path))
            m_watcher.addPath(m_path);
    };
    QFile f(m_path);
    bool exists = f.open(QIODevice::ReadOnly);
    bool ok = false;
    TilingRulesData data;
    if (exists) {
        data = parseTilingRules(f.readAll(), &ok); // inválido já vem com os padrões
        f.close();
    }
    if (ok) {
        m_sig = signature();
        m_data = data;
        m_tries = 0;
        m_retry.stop();
        rewatch();
        return true;
    }
    if (!initial && m_tries < kMaxReloadTries) {
        ++m_tries;
        m_retry.start();
        rewatch();
        return false;
    }
    if (exists) {
        qWarning("[tiling] tiling-rules.json inválido; usando as regras padrão");
    } else if (!QFile::exists(m_path)) {
        writeDefaultRules(m_path);
    }
    m_data = defaultTilingRules();
    m_sig = signature();
    m_tries = 0;
    m_retry.stop();
    rewatch();
    return true;
}

QString tilingRulesPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/Tamashi2/tiling-rules.json");
}
