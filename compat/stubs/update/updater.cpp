#include "updater.h"

#include "v2/paths.h"
#include "v2/winproc.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QVersionNumber>

#include <string>

#include <windows.h>

#ifndef TAMA_UPDATE_REPO
#define TAMA_UPDATE_REPO "lucasrubo/TAMA"
#endif
#ifndef TAMA_VERSION
#define TAMA_VERSION "0.0.0"
#endif

namespace {

const QString kAssetName = QStringLiteral("TAMA-Setup.exe");

QNetworkRequest githubRequest(const QUrl &url, const char *accept)
{
    QNetworkRequest req(url);
    // Nome genérico: nada do usuário vai no cabeçalho.
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("TAMA-Updater"));
    req.setRawHeader("Accept", accept);
    req.setTransferTimeout(30000);
    return req;
}

QString settingsPath()
{
    return v2::stateDir() + QStringLiteral("/update.json");
}

bool isSha256Hex(const QString &s)
{
    if (s.size() != 64)
        return false;
    for (const QChar c : s)
        if (!c.isDigit() && !(c >= u'a' && c <= u'f'))
            return false;
    return true;
}

} // namespace

Updater::Updater(QObject *parent)
    : QObject(parent)
    , m_net(new QNetworkAccessManager(this))
    , m_testing(qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
{
    loadSettings();
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        check(true);
        armTimer();
    });
    if (m_autoCheck && !m_testing)
        m_timer.start(kFirstCheckMs);
}

Updater::~Updater()
{
    delete m_hash;
}

Updater *Updater::create(QQmlEngine *, QJSEngine *)
{
    return new Updater;
}

QString Updater::currentVersion() const
{
    return QStringLiteral(TAMA_VERSION);
}

bool Updater::isNewer(const QString &tag, const QString &current)
{
    QString t = tag.trimmed();
    if (t.startsWith(u'v') || t.startsWith(u'V'))
        t.remove(0, 1);
    const QVersionNumber latest = QVersionNumber::fromString(t);
    const QVersionNumber cur = QVersionNumber::fromString(current);
    return !latest.isNull() && QVersionNumber::compare(latest, cur) > 0;
}

void Updater::setAutoCheck(bool on)
{
    if (m_autoCheck == on)
        return;
    m_autoCheck = on;
    saveSettings();
    emit settingsChanged();
    if (m_testing)
        return;
    if (on)
        m_timer.start(kFirstCheckMs);
    else
        m_timer.stop();
}

void Updater::setAutoInstall(bool on)
{
    if (m_autoInstall == on)
        return;
    m_autoInstall = on;
    saveSettings();
    emit settingsChanged();
}

void Updater::armTimer()
{
    if (m_autoCheck && !m_testing)
        m_timer.start(kIntervalMs);
}

void Updater::check()
{
    check(false);
}

void Updater::check(bool automatic)
{
    if (m_status == u"checking" || m_status == u"downloading" || m_status == u"installing")
        return;
    m_error.clear();
    setStatus(QStringLiteral("checking"));
    const QUrl url(QStringLiteral("https://api.github.com/repos/" TAMA_UPDATE_REPO "/releases/latest"));
    QNetworkReply *reply = m_net->get(githubRequest(url, "application/vnd.github+json"));
    connect(reply, &QNetworkReply::finished, this, [this, reply, automatic] { onReleaseReply(reply, automatic); });
}

void Updater::onReleaseReply(QNetworkReply *reply, bool automatic)
{
    reply->deleteLater();
    m_lastChecked = QDateTime::currentDateTime().toString(QStringLiteral("dd/MM HH:mm"));
    const int http = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (http == 404) { // repositório sem release publicada ainda
        setStatus(QStringLiteral("upToDate"));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        fail(tr("Could not reach GitHub (%1)").arg(reply->errorString()));
        return;
    }
    const QJsonObject rel = QJsonDocument::fromJson(reply->readAll()).object();
    const QString tag = rel.value(u"tag_name").toString();
    if (tag.isEmpty() || rel.value(u"draft").toBool() || rel.value(u"prerelease").toBool()) {
        setStatus(QStringLiteral("upToDate"));
        return;
    }

    m_latest = tag.startsWith(u'v') ? tag.mid(1) : tag;
    m_notes = rel.value(u"body").toString().trimmed();
    m_releaseUrl = rel.value(u"html_url").toString();
    m_assetUrl.clear();
    m_hashUrl.clear();
    m_expectedSha.clear();
    for (const QJsonValue v : rel.value(u"assets").toArray()) {
        const QJsonObject a = v.toObject();
        const QString name = a.value(u"name").toString();
        if (name == kAssetName) {
            m_assetUrl = a.value(u"browser_download_url").toString();
            const QString digest = a.value(u"digest").toString();
            if (digest.startsWith(u"sha256:"))
                m_expectedSha = digest.mid(7).toLower();
        } else if (name == kAssetName + QStringLiteral(".sha256")) {
            m_hashUrl = a.value(u"browser_download_url").toString();
        }
    }

    if (!isNewer(tag, currentVersion())) {
        setStatus(QStringLiteral("upToDate"));
        return;
    }
    if (m_assetUrl.isEmpty()) {
        fail(tr("Release %1 has no %2").arg(tag, kAssetName));
        return;
    }
    setStatus(QStringLiteral("available"));
    qInfo().noquote() << "[Update] versão nova:" << m_latest << "(atual" << currentVersion() + u')';
    if (automatic && m_autoInstall)
        install();
}

void Updater::install()
{
    if (m_status != u"available" && m_status != u"error")
        return;
    if (m_assetUrl.isEmpty())
        return;
    m_error.clear();
    m_progress = 0;
    emit progressChanged();
    setStatus(QStringLiteral("downloading"));
    if (m_expectedSha.isEmpty() && !m_hashUrl.isEmpty())
        fetchHashFile(m_hashUrl);
    else
        startDownload();
}

// TAMA-Setup.exe.sha256: "<hex>  TAMA-Setup.exe" (ou só o hex).
void Updater::fetchHashFile(const QString &url)
{
    QNetworkReply *reply = m_net->get(githubRequest(QUrl(url), "application/octet-stream"));
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            fail(tr("Could not download the checksum (%1)").arg(reply->errorString()));
            return;
        }
        const QString hex = QString::fromLatin1(reply->read(4096)).trimmed().section(u' ', 0, 0).toLower();
        if (!isSha256Hex(hex)) {
            fail(tr("Invalid checksum file"));
            return;
        }
        m_expectedSha = hex;
        startDownload();
    });
}

void Updater::startDownload()
{
    if (!isSha256Hex(m_expectedSha)) {
        fail(tr("The release has no SHA-256 checksum; not installing"));
        return;
    }
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + QStringLiteral("/TAMA-update");
    QDir().mkpath(dir);
    delete m_file;
    m_file = new QFile(dir + QStringLiteral("/TAMA-Setup-%1.exe").arg(m_latest), this);
    if (!m_file->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        fail(tr("Could not write %1").arg(m_file->fileName()));
        return;
    }
    delete m_hash;
    m_hash = new QCryptographicHash(QCryptographicHash::Sha256);

    QNetworkReply *reply = m_net->get(githubRequest(QUrl(m_assetUrl), "application/octet-stream"));
    reply->setReadBufferSize(1 << 20);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply] {
        const QByteArray chunk = reply->readAll();
        m_hash->addData(chunk);
        m_file->write(chunk);
    });
    connect(reply, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        if (total > 0) {
            m_progress = qreal(got) / qreal(total);
            emit progressChanged();
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] { finishDownload(reply); });
}

void Updater::finishDownload(QNetworkReply *reply)
{
    reply->deleteLater();
    const QByteArray rest = reply->readAll();
    m_hash->addData(rest);
    m_file->write(rest);
    const QString path = m_file->fileName();
    m_file->close();
    if (reply->error() != QNetworkReply::NoError) {
        QFile::remove(path);
        fail(tr("Download failed (%1)").arg(reply->errorString()));
        return;
    }
    const QString got = QString::fromLatin1(m_hash->result().toHex());
    if (got != m_expectedSha) {
        QFile::remove(path);
        qWarning().noquote() << "[Update] SHA-256 não confere:" << got << "esperado" << m_expectedSha;
        fail(tr("Checksum mismatch; the download was discarded"));
        return;
    }
    m_progress = 1;
    emit progressChanged();
    runInstaller(path);
}

void Updater::runInstaller(const QString &path)
{
    setStatus(QStringLiteral("installing"));
    qInfo().noquote() << "[Update] instalando" << m_latest << "de" << QDir::toNativeSeparators(path);
    // Fora do handler QML e numa volta posterior do laço. O instalador manda --quit para este
    // processo antes de trocar os arquivos e, com /RELAUNCH, abre o TAMA novo no fim.
    // Fora do job: o TAMA da inicialização roda no job da tarefa agendada, que mata os filhos
    // quando o TAMA sai. O instalador fecha o TAMA (--quit) antes de copiar; dentro do job ele
    // morria junto e a atualização ficava pela metade (TAMA fechado e na versão antiga).
    QTimer::singleShot(0, this, [this, path] {
        const QString native = QDir::toNativeSeparators(path);
        // Log do Inno ao lado do instalador baixado (TAMA-update\install-<versão>.log).
        const QString logPath = QDir::toNativeSeparators(QFileInfo(path).absolutePath()
                                                         + QStringLiteral("/install-%1.log").arg(m_latest));
        std::wstring cmd = QStringLiteral("\"%1\" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /RELAUNCH /LOG=\"%2\"")
                               .arg(native, logPath)
                               .toStdWString();
        const std::wstring app = native.toStdWString();
        PROCESS_INFORMATION pi{};
        bool brokeAway = false;
        DWORD firstError = 0;
        if (!v2::sys::createProcessBreakaway(app.c_str(), cmd.data(), CREATE_NO_WINDOW, nullptr, nullptr, &pi,
                                             &brokeAway, &firstError)) {
            fail(tr("Could not start the installer (error %1)").arg(GetLastError()));
            return;
        }
        qInfo("[Update] instalador pid %lu %s", pi.dwProcessId,
              brokeAway ? "fora do job" : "DENTRO do job (o job não deixou sair)");
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    });
}

void Updater::fail(const QString &message)
{
    qWarning().noquote() << "[Update]" << message;
    m_error = message;
    setStatus(QStringLiteral("error"));
}

void Updater::setStatus(const QString &status)
{
    m_status = status;
    emit changed();
}

void Updater::loadSettings()
{
    QFile f(settingsPath());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
    m_autoCheck = o.value(u"autoCheck").toBool(true);
    m_autoInstall = o.value(u"autoInstall").toBool(false);
}

void Updater::saveSettings() const
{
    QSaveFile f(settingsPath());
    if (!f.open(QIODevice::WriteOnly))
        return;
    f.write(QJsonDocument(QJsonObject{{QStringLiteral("autoCheck"), m_autoCheck}, {QStringLiteral("autoInstall"), m_autoInstall}}).toJson());
    f.commit();
}
