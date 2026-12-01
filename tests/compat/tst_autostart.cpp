// Partida automática do v2 (src/v2/autostartv2.*): só com FakeRunner, nunca o schtasks real.
#include "v2/autostartv2.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace v2::autostart;

namespace {

const QString kExe = QStringLiteral("C:\\Program Files\\Tamashi2\\tamashi2.exe");

QString v1Xml(bool enabled)
{
    return QStringLiteral("<?xml version=\"1.0\" encoding=\"UTF-16\"?><Task><Triggers><LogonTrigger>"
                          "<Enabled>true</Enabled></LogonTrigger></Triggers><Settings>"
                          "<MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><Enabled>%1</Enabled>"
                          "</Settings></Task>").arg(enabled ? "true" : "false");
}

class FakeRunner : public IRunner
{
public:
    enum V1 { Absent, Enabled, Disabled };
    V1 v1 = Absent;
    bool ownExists = false;
    bool createFails = false;
    bool disableFails = false;
    bool enableFails = false;
    bool deleteFails = false;
    bool disableTakesEffectDespiteError = false;
    bool v1UnknownAfterChange = false; // consultas do v1 dão -1 depois de um /change
    bool changed = false;
    int ownQueryCode = 99;  // 99 = normal; senão devolve este código (ex.: -1 = timeout)
    int v1QueryCode = 99;
    QList<QStringList> calls;
    QString createdXml; // conteúdo do arquivo passado a /create

    int schtasks(const QStringList &a, QString *out) override
    {
        calls << a;
        const QString verb = a.value(0), tn = a.value(2);
        if (verb == "/query") {
            if (tn == "Tamashi2")
                return ownQueryCode != 99 ? ownQueryCode : (ownExists ? 0 : 1);
            if (tn == "Tamashi") {
                if (v1QueryCode != 99 || (v1UnknownAfterChange && changed))
                    return v1QueryCode != 99 ? v1QueryCode : -1;
                if (v1 == Absent)
                    return 1;
                if (out)
                    *out = v1Xml(v1 == Enabled);
                return 0;
            }
        } else if (verb == "/create") {
            const int i = a.indexOf("/xml");
            QFile f(a.value(i + 1));
            if (f.open(QIODevice::ReadOnly)) {
                const QByteArray raw = f.readAll().mid(2);
                createdXml = QString::fromUtf16(reinterpret_cast<const char16_t *>(raw.constData()), raw.size() / 2);
            }
            if (createFails)
                return 1;
            ownExists = true;
            return 0;
        } else if (verb == "/delete") {
            if (deleteFails || !ownExists)
                return 1;
            ownExists = false;
            return 0;
        } else if (verb == "/change" && tn == "Tamashi") {
            changed = true;
            if (a.contains("/disable")) {
                if (disableTakesEffectDespiteError) {
                    v1 = Disabled;
                    return -1;
                }
                if (disableFails)
                    return 1;
                v1 = Disabled;
                return 0;
            }
            if (a.contains("/enable")) {
                if (enableFails || v1 == Absent)
                    return 1;
                v1 = Enabled;
                return 0;
            }
        }
        return 1;
    }
    int countCalls(const QString &verb, const QString &tn = {}) const
    {
        int n = 0;
        for (const auto &c : calls)
            if (c.value(0) == verb && (tn.isEmpty() || c.value(2) == tn))
                ++n;
        return n;
    }
    bool touchedV1Task() const
    {
        for (const auto &c : calls)
            if (c.value(2) == "Tamashi")
                return true;
        return false;
    }
    QStringList firstMutating() const
    {
        for (const auto &c : calls)
            if (c.value(0) != "/query")
                return c;
        return {};
    }
    bool changedV1() const { return countCalls("/change") > 0; }
};

class TstAutostart : public QObject
{
    Q_OBJECT
    QTemporaryDir m_dir;
    QString stateFile() const { return QDir(m_dir.path()).filePath(QStringLiteral("autostart.json")); }
    bool marked() const
    {
        QFile f(stateFile());
        if (!f.open(QIODevice::ReadOnly))
            return false;
        return QJsonDocument::fromJson(f.readAll()).object().value("v1TaskDisabled").toBool();
    }
    void setMark(const QByteArray &raw)
    {
        QFile f(stateFile());
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(raw);
    }

private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        qputenv("TAMASHI2_STATE_DIR", m_dir.path().toUtf8());
        QFile::remove(stateFile());
    }
    void cleanupTestCase() { qunsetenv("TAMASHI2_STATE_DIR"); }

    void buildTaskXmlContent()
    {
        const QString x = buildTaskXml(kExe);
        QVERIFY(!x.contains("<Arguments>")); // modo Explorer: sem --takeover
        QVERIFY(x.contains(kExe));
        QVERIFY(x.contains("<LogonTrigger>"));
        // 10 s depois do logon (I5): dentro do LogonTrigger, depois do UserId.
        QVERIFY(x.contains("</UserId><Delay>PT10S</Delay></LogonTrigger>"));
        QVERIFY(!x.contains("RunLevel>HighestAvailable"));
        QVERIFY(x.contains("<RunLevel>LeastPrivilege</RunLevel>"));
        QVERIFY(x.contains("<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"));
        QVERIFY(x.contains("<MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"));
        QVERIFY(x.contains("<LogonType>InteractiveToken</LogonType>"));
        QVERIFY(x.contains("<Command>\"" + kExe + "\"</Command>"));
    }
    void xmlEscapesPathWithSpacesAndAmpersand()
    {
        const QString exe = QStringLiteral("C:\\R&D <x>\\Meu App\\tamashi2.exe");
        const QString x = buildTaskXml(exe);
        QVERIFY(x.contains("R&amp;D &lt;x&gt;\\Meu App\\tamashi2.exe"));
        QVERIFY(!x.contains("R&D"));
        QVERIFY(x.contains("<Command>\"C:\\R&amp;D"));
    }
    void installCreatesOwnTask()
    {
        FakeRunner r;
        QVERIFY(install(r, kExe));
        QCOMPARE(r.countCalls("/create", "Tamashi2"), 1);
        QCOMPARE(r.countCalls("/create", "Tamashi"), 0);
        QCOMPARE(r.firstMutating().value(0), QString("/create"));
        QVERIFY(r.firstMutating().contains("/f"));
        QVERIFY(!r.createdXml.contains("--takeover"));
        QVERIFY(r.createdXml.contains("<RunLevel>LeastPrivilege</RunLevel>"));
        QVERIFY(r.ownExists);
    }
    void installAdminCreatesElevatedTask()
    {
        FakeRunner r;
        QVERIFY(install(r, kExe, true));
        QVERIFY(r.createdXml.contains("<RunLevel>HighestAvailable</RunLevel>"));
    }
    void installDisablesV1WhenPresent()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        QVERIFY(install(r, kExe));
        QVERIFY(r.calls.contains(QStringList{"/change", "/tn", "Tamashi", "/disable"}));
        QVERIFY(marked());
        QCOMPARE(r.firstMutating().value(0), QString("/create")); // a própria antes de mexer na do v1
    }
    void installLeavesAbsentV1Alone()
    {
        FakeRunner r;
        QVERIFY(install(r, kExe));
        QVERIFY(!r.changedV1());
        QVERIFY(!marked());
    }
    void installLeavesAlreadyDisabledV1Alone()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Disabled;
        QVERIFY(install(r, kExe));
        QVERIFY(!r.changedV1());
        QVERIFY(!marked()); // não fomos nós que desabilitamos
    }
    void installFailsLeavesV1Alone()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        r.createFails = true;
        QVERIFY(!install(r, kExe));
        QVERIFY(!r.changedV1());
        QVERIFY(!r.touchedV1Task());
        QVERIFY(!marked());
        QCOMPARE(r.v1, FakeRunner::Enabled);
    }
    void installDisableFailsRollsBack()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        r.disableFails = true;
        QVERIFY(!install(r, kExe));
        QVERIFY(!r.ownExists); // Tamashi2 desfeita
        QVERIFY(r.calls.contains(QStringList{"/delete", "/tn", "Tamashi2", "/f"}));
        QVERIFY(!marked());
        QCOMPARE(r.v1, FakeRunner::Enabled);
    }
    void installMarkSaveFailsRollsBack()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        // Uma pasta no lugar do arquivo de estado: o QSaveFile não consegue gravar.
        QVERIFY(QDir().mkdir(stateFile()));
        QVERIFY(!install(r, kExe));
        QVERIFY(!r.ownExists);
        QCOMPARE(r.countCalls("/change"), 0);
        QCOMPARE(r.v1, FakeRunner::Enabled);
        QDir().rmdir(stateFile());
    }
    void installRollbackDeleteFailsStillFalse()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        r.disableFails = true;
        r.deleteFails = true;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("não consegui desabilitar"));
        QTest::ignoreMessage(QtWarningMsg, "autostart: rollback failed: Tamashi2 remains");
        QVERIFY(!install(r, kExe));
        QVERIFY(r.ownExists);
        QVERIFY(!marked()); // marca nunca fica velha
    }
    void installReinstallV1UnknownKeepsWorkingTask()
    {
        FakeRunner r;
        r.ownExists = true; // instalação anterior em pé
        r.v1 = FakeRunner::Disabled;
        r.v1QueryCode = -1;
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(!install(r, kExe));
        QVERIFY(r.ownExists);
        QCOMPARE(r.countCalls("/delete"), 0);
        QVERIFY(marked());
    }
    void installOwnPreQueryTimeoutTreatedAsExisted()
    {
        FakeRunner r;
        r.ownExists = true;
        r.ownQueryCode = -1;
        r.v1QueryCode = -1;
        QVERIFY(!install(r, kExe));
        QVERIFY(r.ownExists);
        QCOMPARE(r.countCalls("/delete"), 0);
    }
    void installReinstallDisableFailsKeepsTaskAndMark()
    {
        FakeRunner r;
        r.ownExists = true;
        r.v1 = FakeRunner::Enabled; // o usuário religou o v1
        r.disableFails = true;
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(!install(r, kExe));
        QVERIFY(r.ownExists);
        QVERIFY(marked());
    }
    void installDisableErrorButTookEffect()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        r.disableTakesEffectDespiteError = true;
        QVERIFY(install(r, kExe));
        QVERIFY(r.ownExists);
        QVERIFY(marked());
        QCOMPARE(r.v1, FakeRunner::Disabled);
    }
    void installDisableFailsRequeryUnknownFresh()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        r.disableFails = true;
        r.v1UnknownAfterChange = true; // o /disable falha e a reconsulta também
        QVERIFY(!install(r, kExe));
        QVERIFY(r.ownExists);
        QCOMPARE(r.countCalls("/delete"), 0);
        QVERIFY(marked());
    }
    void installDisableFailsRequeryUnknownReinstall()
    {
        FakeRunner r;
        r.ownExists = true;
        r.v1 = FakeRunner::Enabled;
        r.disableFails = true;
        r.v1UnknownAfterChange = true;
        setMark("{\"v1TaskDisabled\": false}");
        QVERIFY(!install(r, kExe));
        QVERIFY(r.ownExists);
        QCOMPARE(r.countCalls("/delete"), 0);
        QVERIFY(marked());
    }
    void installV1UnknownRollsBack()
    {
        FakeRunner r;
        r.v1QueryCode = -1;
        QVERIFY(!install(r, kExe));
        QVERIFY(!r.ownExists);
        QCOMPARE(r.countCalls("/change"), 0);
        QVERIFY(!marked());
    }
    void installIsIdempotent()
    {
        FakeRunner r;
        r.v1 = FakeRunner::Enabled;
        QVERIFY(install(r, kExe));
        QVERIFY(install(r, kExe));
        QCOMPARE(r.countCalls("/change"), 1);
        QVERIFY(marked()); // a segunda não apaga a marca
        QCOMPARE(r.countCalls("/create", "Tamashi2"), 2);
    }
    void uninstallReenablesOnlyIfWeDisabled()
    {
        {
            FakeRunner r;
            r.ownExists = true;
            r.v1 = FakeRunner::Disabled;
            setMark("{\"v1TaskDisabled\": true}");
            QVERIFY(uninstall(r));
            QVERIFY(r.calls.contains(QStringList{"/change", "/tn", "Tamashi", "/enable"}));
            QCOMPARE(r.v1, FakeRunner::Enabled);
            QVERIFY(!marked());
        }
        {
            FakeRunner r;
            r.ownExists = true;
            r.v1 = FakeRunner::Disabled;
            setMark("{\"v1TaskDisabled\": false}");
            QVERIFY(uninstall(r));
            QVERIFY(!r.touchedV1Task());
            QCOMPARE(r.v1, FakeRunner::Disabled);
        }
    }
    void uninstallDeletesOwnTask()
    {
        FakeRunner r;
        r.ownExists = true;
        QVERIFY(uninstall(r));
        QVERIFY(r.calls.contains(QStringList{"/delete", "/tn", "Tamashi2", "/f"}));
        QVERIFY(!r.ownExists);
    }
    void uninstallWhenOwnTaskMissing()
    {
        FakeRunner r;
        r.ownExists = false;
        r.v1 = FakeRunner::Disabled;
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(uninstall(r));
        QCOMPARE(r.countCalls("/delete"), 0);
        QCOMPARE(r.v1, FakeRunner::Enabled);
        QVERIFY(!marked());
    }
    void uninstallEnableFailsKeepsMark()
    {
        FakeRunner r;
        r.ownExists = true;
        r.v1 = FakeRunner::Disabled;
        r.enableFails = true;
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(!uninstall(r));
        QVERIFY(marked());
    }
    void uninstallV1GoneClearsMark()
    {
        FakeRunner r;
        r.ownExists = true;
        r.v1 = FakeRunner::Absent; // o usuário apagou a tarefa do v1 nesse meio-tempo
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(uninstall(r));
        QVERIFY(!marked());
    }
    void uninstallOwnQueryTimeoutStillDeletes()
    {
        FakeRunner r;
        r.ownExists = true;
        r.ownQueryCode = -1;
        QVERIFY(uninstall(r));
        QCOMPARE(r.countCalls("/delete", "Tamashi2"), 1);
        QVERIFY(!r.ownExists);
    }
    void uninstallDeleteFailsKeepsV1AndMark()
    {
        FakeRunner r;
        r.ownExists = true;
        r.deleteFails = true;
        r.v1 = FakeRunner::Disabled;
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(!uninstall(r));
        QVERIFY(!r.touchedV1Task());
        QVERIFY(marked());
    }
    void uninstallV1QueryTimeoutKeepsMark()
    {
        FakeRunner r;
        r.ownExists = true;
        r.v1 = FakeRunner::Disabled;
        r.enableFails = true;
        r.v1QueryCode = -1;
        setMark("{\"v1TaskDisabled\": true}");
        QVERIFY(!uninstall(r));
        QVERIFY(marked());
    }
    void userIdFallsBackWhenEnvEmpty()
    {
        const QString expected = QStringLiteral("PC\\alguem");
        const auto fb = [&] { return expected; };
        QCOMPARE(userIdFrom("", "", fb), expected);
        QCOMPARE(userIdFrom("PC", "", fb), expected);
        QCOMPARE(userIdFrom("", "u", fb), expected);
        QCOMPARE(userIdFrom("D", "u", fb), QString("D\\u"));
        // Sem argumentos de fallback, o do sistema nunca dá só "\\".
        const QString sys = userIdFrom("", "");
        QVERIFY(!sys.isEmpty() && sys != "\\");
    }
    void stateFileCorruptTreatedAsFalse()
    {
        FakeRunner r;
        r.ownExists = true;
        r.v1 = FakeRunner::Disabled;
        setMark("{ not json ][");
        QVERIFY(uninstall(r));
        QVERIFY(!r.touchedV1Task());
        setMark("{\"v1TaskDisabled\": \"yes\"}");
        QVERIFY(uninstall(r));
        QVERIFY(!r.touchedV1Task());
    }
};

} // namespace

QTEST_GUILESS_MAIN(TstAutostart)
#include "tst_autostart.moc"
