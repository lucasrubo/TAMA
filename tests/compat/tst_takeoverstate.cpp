// Arquivo de estado do takeover (src/v2/takeoverstate.*): a memória da rede de
// segurança. Ler nunca pode lançar nem cair, seja o que for que esteja no disco.
#include "v2/takeoverstate.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

using namespace v2;

namespace {
void writeRaw(const QString &dir, const QByteArray &data)
{
    QFile f(takeoverStatePath(dir));
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(data);
}

TakeoverState sample()
{
    TakeoverState s;
    s.pid = 4242;
    s.startedUtc = QDateTime(QDate(2026, 11, 17), QTime(13, 5, 9, 123), Qt::UTC);
    s.explorerWasRunning = true;
    s.separateProcessOriginal = 1u;
    s.workAreas = {
        {QStringLiteral("\\\\.\\DISPLAY1"), QRect(0, 0, 2560, 1440), QRect(0, 0, 2560, 1400)},
        {QStringLiteral("\\\\.\\DISPLAY2"), QRect(-1920, -200, 1920, 1080), QRect(-1920, -200, 1920, 1040)},
    };
    s.killedProcesses = {QStringLiteral("explorer.exe"), QStringLiteral("Widgets.exe")};
    return s;
}
} // namespace

class tst_takeoverstate : public QObject
{
    Q_OBJECT
    QTemporaryDir m_tmp;

    static void compare(const TakeoverState &a, const TakeoverState &b)
    {
        QCOMPARE(a.version, b.version);
        QCOMPARE(a.pid, b.pid);
        QCOMPARE(a.startedUtc, b.startedUtc);
        QCOMPARE(a.explorerWasRunning, b.explorerWasRunning);
        QCOMPARE(a.separateProcessOriginal, b.separateProcessOriginal);
        QCOMPARE(a.workAreas.size(), b.workAreas.size());
        for (int i = 0; i < a.workAreas.size(); ++i) {
            QCOMPARE(a.workAreas[i].device, b.workAreas[i].device);
            QCOMPARE(a.workAreas[i].monitor, b.workAreas[i].monitor);
            QCOMPARE(a.workAreas[i].work, b.workAreas[i].work);
        }
        QCOMPARE(a.killedProcesses, b.killedProcesses);
        QCOMPARE(a.shellPids, b.shellPids);
    }

private slots:
    void init()
    {
        QVERIFY(m_tmp.isValid());
        QFile::remove(takeoverStatePath(m_tmp.path()));
    }

    void pathName()
    {
        QCOMPARE(takeoverStatePath(m_tmp.path()), QDir(m_tmp.path()).filePath("takeover.json"));
    }

    void roundTrip()
    {
        const TakeoverState s = sample();
        QVERIFY(saveTakeoverState(s, m_tmp.path()));
        const LoadResult r = loadTakeoverState(m_tmp.path());
        QCOMPARE(r.status, LoadStatus::Ok);
        compare(r.state, s);
        QCOMPARE(r.state.workAreas[1].monitor.x(), -1920);
    }

    void roundTripEmptyOptional()
    {
        TakeoverState s = sample();
        s.separateProcessOriginal.reset();
        QVERIFY(saveTakeoverState(s, m_tmp.path()));
        const LoadResult r = loadTakeoverState(m_tmp.path());
        QCOMPARE(r.status, LoadStatus::Ok);
        QVERIFY(!r.state.separateProcessOriginal.has_value());
        compare(r.state, s);
    }

    void optionalZeroAndMax()
    {
        for (const quint32 v : {0u, 0xFFFFFFFFu}) {
            TakeoverState s = sample();
            s.separateProcessOriginal = v;
            QVERIFY(saveTakeoverState(s, m_tmp.path()));
            const LoadResult r = loadTakeoverState(m_tmp.path());
            QCOMPARE(r.status, LoadStatus::Ok);
            QVERIFY(r.state.separateProcessOriginal.has_value());
            QCOMPARE(*r.state.separateProcessOriginal, v);
        }
    }

    void emptyLists()
    {
        TakeoverState s;
        s.startedUtc = QDateTime(QDate(2026, 1, 1), QTime(0, 0), Qt::UTC);
        QVERIFY(saveTakeoverState(s, m_tmp.path()));
        const LoadResult r = loadTakeoverState(m_tmp.path());
        QCOMPARE(r.status, LoadStatus::Ok);
        compare(r.state, s);
    }

    void nullOptionalIsNullopt()
    {
        writeRaw(m_tmp.path(), R"({"version":1,"pid":1,"startedUtc":"2026-11-17T13:05:09.123Z","explorerWasRunning":true,"separateProcessOriginal":null,"workAreas":[],"killedProcesses":[]})");
        const LoadResult r = loadTakeoverState(m_tmp.path());
        QCOMPARE(r.status, LoadStatus::Ok);
        QVERIFY(!r.state.separateProcessOriginal.has_value());
    }

    // Fase 2b: os pids dos shells originais (chave opcional, mesma versão do arquivo).
    void statePidsRoundTrip()
    {
        TakeoverState s = sample();
        s.shellPids = {11528u, 4u, 0xFFFFFFFFu};
        QVERIFY(saveTakeoverState(s, m_tmp.path()));
        LoadResult r = loadTakeoverState(m_tmp.path());
        QCOMPARE(r.status, LoadStatus::Ok);
        compare(r.state, s);
        QCOMPARE(r.state.shellPids, (QList<quint32>{11528u, 4u, 0xFFFFFFFFu}));

        // Arquivo antigo (sem a chave): carrega, lista vazia.
        const QByteArray base = R"({"version":1,"pid":1,"startedUtc":"2026-11-17T13:05:09.123Z","explorerWasRunning":true,"workAreas":[],"killedProcesses":[])";
        writeRaw(m_tmp.path(), base + "}");
        r = loadTakeoverState(m_tmp.path());
        QCOMPARE(r.status, LoadStatus::Ok);
        QVERIFY(r.state.shellPids.isEmpty());

        // Lista vazia explícita: também Ok.
        writeRaw(m_tmp.path(), base + R"(,"shellPids":[]})");
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Ok);

        // Presente mas inválida: corrompido (nunca um pid inventado).
        for (const char *bad : {R"(,"shellPids":5})", R"(,"shellPids":["5"]})", R"(,"shellPids":[-1]})",
                 R"(,"shellPids":[0]})", R"(,"shellPids":[1.5]})", R"(,"shellPids":[4294967296]})",
                 R"(,"shellPids":null})"}) {
            writeRaw(m_tmp.path(), base + bad);
            QVERIFY2(loadTakeoverState(m_tmp.path()).status == LoadStatus::Corrupt, bad);
        }
    }

    void missingFile()
    {
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Missing);
        QCOMPARE(loadTakeoverState(m_tmp.path() + "/nao/existe").status, LoadStatus::Missing);
    }

    void corruptJson()
    {
        writeRaw(m_tmp.path(), "isto nao e json {{{");
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Corrupt);
    }

    void corruptInputs_data()
    {
        QTest::addColumn<QByteArray>("data");
        QTest::newRow("empty") << QByteArray();
        QTest::newRow("binary") << QByteArray("\x00\xff\xfe\x01\x80garbage\x00\x00", 15);
        QTest::newRow("array") << QByteArray("[1,2,3]");
        QTest::newRow("scalar") << QByteArray("42");
        QTest::newRow("null") << QByteArray("null");
        QTest::newRow("emptyObject") << QByteArray("{}");
        QTest::newRow("missingKeys") << QByteArray(R"({"version":1,"pid":1})");
        QTest::newRow("versionString") << QByteArray(R"({"version":"1","pid":1})");
        QTest::newRow("versionNull") << QByteArray(R"({"version":null})");
        QTest::newRow("versionFraction") << QByteArray(R"({"version":1.5})");
        QTest::newRow("pidString") << QByteArray(R"({"version":1,"pid":"abc"})");
        QTest::newRow("startedNumber") << QByteArray(R"({"version":1,"startedUtc":12})");
        QTest::newRow("startedGarbage") << QByteArray(R"({"version":1,"startedUtc":"ontem"})");
        QTest::newRow("explorerString") << QByteArray(R"({"version":1,"explorerWasRunning":"yes"})");
        QTest::newRow("separateString") << QByteArray(R"({"version":1,"separateProcessOriginal":"1"})");
        QTest::newRow("separateNegative") << QByteArray(R"({"version":1,"separateProcessOriginal":-1})");
        QTest::newRow("separateTooBig") << QByteArray(R"({"version":1,"separateProcessOriginal":4294967296})");
        QTest::newRow("workAreasObject") << QByteArray(R"({"version":1,"workAreas":{}})");
        QTest::newRow("workAreaNumber") << QByteArray(R"({"version":1,"workAreas":[5]})");
        QTest::newRow("workAreaMissingRect") << QByteArray(R"({"version":1,"workAreas":[{"device":"x"}]})");
        QTest::newRow("rectStrings") << QByteArray(
            R"({"version":1,"workAreas":[{"device":"x","monitor":{"x":"a","y":0,"width":1,"height":1},"work":{"x":0,"y":0,"width":1,"height":1}}]})");
        QTest::newRow("killedNotArray") << QByteArray(R"({"version":1,"killedProcesses":"explorer.exe"})");
        QTest::newRow("killedNumbers") << QByteArray(R"({"version":1,"killedProcesses":[1,2]})");
        QTest::newRow("truncated") << QByteArray("{\"version\":1,\"pid\":12,\"workAreas\":[{\"dev");
        QTest::newRow("huge") << QByteArray(5 * 1024 * 1024, 'x');
        QTest::newRow("hugeArray") << (QByteArray("[") + QByteArray(5 * 1024 * 1024, '1') + "]");
    }

    void corruptInputs()
    {
        QFETCH(QByteArray, data);
        writeRaw(m_tmp.path(), data);
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Corrupt);
    }

    void unknownVersion()
    {
        writeRaw(m_tmp.path(), R"({"version": 99, "pid": 1})");
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::UnknownVersion);
        writeRaw(m_tmp.path(), R"({"version": 0})");
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::UnknownVersion);
        // Versão desconhecida vale mesmo com o resto do conteúdo inútil.
        writeRaw(m_tmp.path(), R"({"version": 2, "workAreas": "lixo"})");
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::UnknownVersion);
    }

    void saveIsAtomic()
    {
        TakeoverState a = sample();
        TakeoverState b = sample();
        b.pid = 7;
        QVERIFY(saveTakeoverState(a, m_tmp.path()));
        for (int i = 0; i < 20; ++i) {
            const TakeoverState &next = (i % 2) ? a : b;
            const TakeoverState &prev = (i % 2) ? b : a;
            LoadResult r = loadTakeoverState(m_tmp.path());
            QCOMPARE(r.status, LoadStatus::Ok);
            QCOMPARE(r.state.pid, prev.pid);
            QVERIFY(saveTakeoverState(next, m_tmp.path()));
            r = loadTakeoverState(m_tmp.path());
            QCOMPARE(r.status, LoadStatus::Ok);
            QCOMPARE(r.state.pid, next.pid);
        }
        // Nenhum temporário sobra ao lado do arquivo.
        QCOMPARE(QDir(m_tmp.path()).entryList(QDir::Files).size(), 1);
    }

    void saveFailureKeepsOldFile()
    {
        QVERIFY(saveTakeoverState(sample(), m_tmp.path()));
        // Um arquivo ocupa o nome da pasta: não dá para criar o destino.
        QFile blocker(m_tmp.path() + "/bloqueio");
        QVERIFY(blocker.open(QIODevice::WriteOnly));
        blocker.close();
        QVERIFY(!saveTakeoverState(sample(), m_tmp.path() + "/bloqueio/sub"));
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Ok);
    }

    void saveCreatesDir()
    {
        const QString d = m_tmp.path() + "/novo/aninhado";
        QVERIFY(saveTakeoverState(sample(), d));
        QCOMPARE(loadTakeoverState(d).status, LoadStatus::Ok);
    }

    void clearIsIdempotent()
    {
        QVERIFY(saveTakeoverState(sample(), m_tmp.path()));
        clearTakeoverState(m_tmp.path());
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Missing);
        clearTakeoverState(m_tmp.path());
        clearTakeoverState(m_tmp.path() + "/nao/existe");
        QCOMPARE(loadTakeoverState(m_tmp.path()).status, LoadStatus::Missing);
    }
};

QTEST_GUILESS_MAIN(tst_takeoverstate)
#include "tst_takeoverstate.moc"
