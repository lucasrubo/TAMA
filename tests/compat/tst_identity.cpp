// Identidade do v2: QSettings, pasta de estado e tarefa agendada são do Tamashi2,
// nunca as do v1 (Tamashi/Tamashi, %LOCALAPPDATA%\Tamashi, tarefa "Tamashi").
#include "v2/identity.h"
#include "v2/paths.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <windows.h>

class tst_identity : public QObject
{
    Q_OBJECT

private slots:
    void settingsNames()
    {
        qunsetenv("TAMASHI2_SETTINGS_SCOPE");
        {
            const QSettings s = v2::settings();
            QCOMPARE(s.format(), QSettings::NativeFormat);
            QCOMPARE(s.scope(), QSettings::UserScope);
            QCOMPARE(s.organizationName(), QStringLiteral("Tamashi"));
            QCOMPARE(s.applicationName(), QStringLiteral("Tamashi2"));
            QCOMPARE(s.fileName(), QStringLiteral(R"(\HKEY_CURRENT_USER\Software\Tamashi\Tamashi2)"));
        }

        qputenv("TAMASHI2_SETTINGS_SCOPE", "T");
        {
            QSettings s = v2::settings();
            QCOMPARE(s.organizationName(), QStringLiteral("Tamashi"));
            QCOMPARE(s.applicationName(), QStringLiteral("Tamashi2T"));
            QCOMPARE(s.fileName(), QStringLiteral(R"(\HKEY_CURRENT_USER\Software\Tamashi\Tamashi2T)"));
            s.clear(); // chave descartável
        }
        qunsetenv("TAMASHI2_SETTINGS_SCOPE");
        // Remove a chave vazia que o QSettings criou.
        RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Tamashi\\Tamashi2T");
    }

    void stateDirOverride()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dir = tmp.filePath(QStringLiteral("state/sub"));
        QVERIFY(!QFileInfo::exists(dir));
        qputenv("TAMASHI2_STATE_DIR", QDir::toNativeSeparators(dir).toLocal8Bit());
        const QString got = v2::stateDir();
        qunsetenv("TAMASHI2_STATE_DIR");
        QCOMPARE(got, QDir::toNativeSeparators(dir));
        QVERIFY(QFileInfo(dir).isDir());
    }

    void stateDirDefault()
    {
        qunsetenv("TAMASHI2_STATE_DIR");
        const QString dir = QDir::fromNativeSeparators(v2::stateDir());
        QVERIFY(dir.endsWith(QStringLiteral("/Tamashi2")));
    }

    void taskName()
    {
        QCOMPARE(v2::taskName(), QStringLiteral("Tamashi2"));
        QCOMPARE(v2::appId(), QStringLiteral("Tamashi2"));
    }
};

QTEST_GUILESS_MAIN(tst_identity)
#include "tst_identity.moc"
