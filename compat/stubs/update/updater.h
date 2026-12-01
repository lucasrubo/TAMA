#pragma once

// Updater (módulo Tamashi.Update): atualização automática pelos GitHub Releases do repositório
// público (TAMA_UPDATE_REPO, "dono/nome").
//
//   Updater.status        "idle" | "checking" | "upToDate" | "available" | "downloading"
//                         | "installing" | "error"
//   Updater.check()       consulta releases/latest
//   Updater.install()     baixa o TAMA-Setup.exe, confere o SHA-256 e roda o instalador em
//                         silêncio (/VERYSILENT /RELAUNCH); o instalador fecha este TAMA
//                         (--quit) e abre o novo no fim
//   Updater.autoCheck     consulta 2 min depois de subir e a cada 6 h
//   Updater.autoInstall   achou versão nova na consulta automática = instala sozinho
//
// O hash vem do campo `digest` do asset ("sha256:<hex>") ou, sem ele, do asset
// TAMA-Setup.exe.sha256. Sem hash nenhum o instalador não roda.
// As duas opções ficam em <stateDir>/update.json. Num processo de teste (TAMASHI2_TESTING)
// nada é consultado sozinho.

#include <QObject>
#include <QString>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

class QNetworkAccessManager;
class QNetworkReply;
class QFile;
class QCryptographicHash;
class QQmlEngine;
class QJSEngine;

class Updater : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString currentVersion READ currentVersion CONSTANT)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY changed)
    Q_PROPERTY(QString notes READ notes NOTIFY changed)
    Q_PROPERTY(QString releaseUrl READ releaseUrl NOTIFY changed)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(qreal progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString lastChecked READ lastChecked NOTIFY changed)
    Q_PROPERTY(bool autoCheck READ autoCheck WRITE setAutoCheck NOTIFY settingsChanged)
    Q_PROPERTY(bool autoInstall READ autoInstall WRITE setAutoInstall NOTIFY settingsChanged)

public:
    static constexpr int kFirstCheckMs = 2 * 60 * 1000;
    static constexpr int kIntervalMs = 6 * 60 * 60 * 1000;

    explicit Updater(QObject *parent = nullptr);
    ~Updater() override;
    static Updater *create(QQmlEngine *, QJSEngine *);

    QString currentVersion() const;
    QString latestVersion() const { return m_latest; }
    QString notes() const { return m_notes; }
    QString releaseUrl() const { return m_releaseUrl; }
    QString status() const { return m_status; }
    QString error() const { return m_error; }
    qreal progress() const { return m_progress; }
    QString lastChecked() const { return m_lastChecked; }
    bool autoCheck() const { return m_autoCheck; }
    bool autoInstall() const { return m_autoInstall; }
    void setAutoCheck(bool on);
    void setAutoInstall(bool on);

    Q_INVOKABLE void check();
    Q_INVOKABLE void install();

    // "v2.1.0" / "2.1.0" > atual? (exposto para testes)
    static bool isNewer(const QString &tag, const QString &current);

signals:
    void changed();
    void progressChanged();
    void settingsChanged();

private:
    void check(bool automatic);
    void onReleaseReply(QNetworkReply *reply, bool automatic);
    void fetchHashFile(const QString &url);
    void startDownload();
    void finishDownload(QNetworkReply *reply);
    void runInstaller(const QString &path);
    void fail(const QString &message);
    void setStatus(const QString &status);
    void loadSettings();
    void saveSettings() const;
    void armTimer();

    QNetworkAccessManager *m_net = nullptr;
    QTimer m_timer;
    QString m_status = QStringLiteral("idle");
    QString m_error;
    QString m_latest;
    QString m_notes;
    QString m_releaseUrl;
    QString m_assetUrl;
    QString m_hashUrl;
    QString m_expectedSha; // hex minúsculo
    QString m_lastChecked;
    qreal m_progress = 0;
    bool m_autoCheck = true;
    bool m_autoInstall = false;
    bool m_testing = false;
    QFile *m_file = nullptr;
    QCryptographicHash *m_hash = nullptr;
};
