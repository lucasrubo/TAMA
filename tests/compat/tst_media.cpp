// Mídia do Windows (SMTC) no lugar do stub do Mpris (compat/stubs/mpris/mediasystem.*):
// funções puras, cache de capas e o FakeMediaSystem. Nenhum teste lê ou controla sessões de
// mídia ou players reais; o IMediaSystem real nunca é construído.
#include "mediabackend.h"
#include "mediasystem.h"
#include "mediasystem_fake.h"
#include "mpris.h"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QTemporaryDir>
#include <QUrl>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <limits>
#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_MprisPlugin)

namespace {

qint64 g_now = 1000; // relógio falso do MediaBackend (epoch ms)

MediaSession session(const char *aumid, int ordinal, const char *title, const char *artist)
{
    MediaSession m;
    m.aumid = QString::fromUtf8(aumid);
    m.key = sessionKey(m.aumid, ordinal);
    m.identity = identityFromAumid(m.aumid);
    m.title = QString::fromUtf8(title);
    m.artist = QString::fromUtf8(artist);
    m.album = QStringLiteral("LP");
    m.playbackState = 1;
    m.canPlay = m.canPause = m.canToggle = m.canNext = m.canPrevious = m.canStop = m.canSeek = true;
    m.loopSupported = m.shuffleSupported = true;
    m.positionSec = 10;
    m.positionAtMs = 1000;
    m.lengthSec = 200;
    m.trackKey = mediaTrackKey(m.title, m.artist, m.album);
    return m;
}

MediaSnapshot fixture()
{
    MediaSnapshot s;
    s.sessions << session("Spotify.exe", 0, "Song", "Band") << session("Chrome", 0, "Video", "Channel");
    s.currentKey = s.sessions[0].key;
    return s;
}

FakeMediaSystem *install(const MediaSnapshot &s)
{
    auto f = std::make_unique<FakeMediaSystem>();
    f->state = s;
    FakeMediaSystem *p = f.get();
    MediaBackend::setSystemForTest(std::move(f));
    MediaBackend::instance();
    return p;
}

QList<MprisPlayer *> players()
{
    QList<MprisPlayer *> out;
    for (QObject *o : MediaBackend::instance()->players()->values())
        out << qobject_cast<MprisPlayer *>(o);
    return out;
}

MprisPlayer *player(const QString &key)
{
    for (MprisPlayer *p : players())
        if (p && p->uniqueId() == key)
            return p;
    return nullptr;
}

bool waitPlayers(int n)
{
    return QTest::qWaitFor([n] { return players().size() == n; }, 2000);
}

// Entrega um instantâneo de fora e espera ele ser aplicado.
void deliver(FakeMediaSystem *f, const MediaSnapshot &s)
{
    QSignalSpy applied(MediaBackend::instance(), &MediaBackend::snapshotApplied);
    f->emitExternal(s);
    QTRY_VERIFY(applied.size() >= 1);
}

void writeFile(const QString &path, const QByteArray &data, const QDateTime &mtime)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(data);
    QVERIFY(f.setFileTime(mtime, QFileDevice::FileModificationTime));
}

} // namespace

class TstMedia : public QObject
{
    Q_OBJECT

private slots:
    void cleanupTestCase() { QCOMPARE(realMediaSystemsCreated(), 0); }

    void sessionKeyOrdinal()
    {
        QCOMPARE(sessionKey(QStringLiteral("Spotify.exe"), 0), QStringLiteral("Spotify.exe#0"));
        QCOMPARE(sessionKey(QStringLiteral("Spotify.exe"), 1), QStringLiteral("Spotify.exe#1"));
        QCOMPARE(mediaTrackKey(QStringLiteral("t"), QStringLiteral("a"), QStringLiteral("b")),
                 QStringLiteral("t\x1f" "a\x1f" "b"));
    }

    void identityFromAumid_data()
    {
        QTest::addColumn<QString>("aumid");
        QTest::addColumn<QString>("identity");
        QTest::newRow("exe") << "Spotify.exe" << "Spotify";
        QTest::newRow("exe maiúsculo") << "Chrome.EXE" << "Chrome";
        QTest::newRow("uwp") << "Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic" << "Microsoft.ZuneMusic";
        QTest::newRow("outro") << "308046B0AF4A39CB" << "308046B0AF4A39CB";
    }

    void identityFromAumid()
    {
        QFETCH(QString, aumid);
        QFETCH(QString, identity);
        QCOMPARE(::identityFromAumid(aumid), identity);
    }

    void extrapolatedPosition_data()
    {
        QTest::addColumn<double>("pos");
        QTest::addColumn<qint64>("at");
        QTest::addColumn<qint64>("now");
        QTest::addColumn<double>("rate");
        QTest::addColumn<bool>("playing");
        QTest::addColumn<double>("length");
        QTest::addColumn<double>("out");
        QTest::newRow("tocando") << 10.0 << qint64(1000) << qint64(3500) << 1.0 << true << 100.0 << 12.5;
        QTest::newRow("rate 2") << 10.0 << qint64(1000) << qint64(3500) << 2.0 << true << 100.0 << 15.0;
        QTest::newRow("parado") << 10.0 << qint64(1000) << qint64(3500) << 1.0 << false << 100.0 << 10.0;
        QTest::newRow("passa do fim") << 10.0 << qint64(1000) << qint64(30000) << 1.0 << true << 20.0 << 20.0;
        QTest::newRow("sem duração") << 10.0 << qint64(1000) << qint64(31000) << 1.0 << true << 0.0 << 40.0;
        QTest::newRow("relógio à frente") << 10.0 << qint64(5000) << qint64(3000) << 1.0 << true << 100.0 << 10.0;
        QTest::newRow("rate NaN") << 10.0 << qint64(1000) << qint64(3500)
                                  << std::numeric_limits<double>::quiet_NaN() << true << 100.0 << 12.5;
        QTest::newRow("rate inf") << 10.0 << qint64(1000) << qint64(3500)
                                  << std::numeric_limits<double>::infinity() << true << 100.0 << 12.5;
    }

    void extrapolatedPosition()
    {
        QFETCH(double, pos);
        QFETCH(qint64, at);
        QFETCH(qint64, now);
        QFETCH(double, rate);
        QFETCH(bool, playing);
        QFETCH(double, length);
        QFETCH(double, out);
        QCOMPARE(::extrapolatedPosition(pos, at, now, rate, playing, length), out);
    }

    void playbackFromSmtc_data()
    {
        QTest::addColumn<int>("status");
        QTest::addColumn<int>("out");
        // GlobalSystemMediaTransportControlsSessionPlaybackStatus: Closed 0, Opened 1,
        // Changing 2, Stopped 3, Playing 4, Paused 5.
        QTest::newRow("closed") << 0 << 0;
        QTest::newRow("changing") << 2 << 0;
        QTest::newRow("stopped") << 3 << 0;
        QTest::newRow("playing") << 4 << 1;
        QTest::newRow("paused") << 5 << 2;
    }

    void playbackFromSmtc()
    {
        QFETCH(int, status);
        QFETCH(int, out);
        QCOMPARE(::playbackFromSmtc(status), out);
    }

    void mediaArtDirFromEnv()
    {
        QTemporaryDir dir;
        qputenv("TAMASHI2_MEDIA_ART_DIR", dir.path().toUtf8());
        QCOMPARE(mediaArtDir(), dir.path());
        qunsetenv("TAMASHI2_MEDIA_ART_DIR");
    }

    void storeMediaArtWritesOnce()
    {
        QTemporaryDir dir;
        const QByteArray png("\x89PNG\r\n\x1a\nfake");
        const QString a = storeMediaArt(png, QStringLiteral("image/png"), dir.path());
        const QString b = storeMediaArt(png, QStringLiteral("image/png"), dir.path());
        QVERIFY(!a.isEmpty());
        QCOMPARE(a, b);
        QVERIFY(a.endsWith(QLatin1String(".png")));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1);
        QFile f(a);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QCOMPARE(f.readAll(), png);
        QVERIFY(storeMediaArt("x", QStringLiteral("image/jpeg"), dir.path()).endsWith(QLatin1String(".jpg")));
        QVERIFY(storeMediaArt("y", QString(), dir.path()).endsWith(QLatin1String(".jpg")));
        QVERIFY(storeMediaArt("z", QStringLiteral("image/webp"), dir.path()).endsWith(QLatin1String(".webp")));
        QVERIFY(storeMediaArt("w", QStringLiteral("image/bmp"), dir.path()).endsWith(QLatin1String(".bmp")));
    }

    void storeMediaArtPrunes()
    {
        QTemporaryDir dir;
        const QDateTime base = QDateTime::currentDateTime().addSecs(-1000);
        QStringList paths;
        for (int i = 0; i < 70; ++i) {
            const QString p = storeMediaArt(QByteArray("cover ") + QByteArray::number(i), QStringLiteral("image/png"),
                                            dir.path());
            QVERIFY(!p.isEmpty());
            paths << p;
            // Ordem de idade determinística (escritas no mesmo instante teriam o mesmo mtime).
            QFile f(p);
            QVERIFY(f.open(QIODevice::ReadWrite));
            QVERIFY(f.setFileTime(base.addSecs(i), QFileDevice::FileModificationTime));
        }
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 64);
        for (int i = 0; i < 6; ++i)
            QVERIFY2(!QFileInfo::exists(paths[i]), qPrintable(paths[i]));
        for (int i = 6; i < 70; ++i)
            QVERIFY2(QFileInfo::exists(paths[i]), qPrintable(paths[i]));
    }

    void pruneKeepsReferenced()
    {
        QTemporaryDir dir;
        const QDateTime base = QDateTime::currentDateTime().addSecs(-1000);
        QStringList paths;
        for (int i = 0; i < 10; ++i) {
            paths << dir.filePath(QStringLiteral("c%1.png").arg(i));
            writeFile(paths.last(), QByteArray(10, 'x'), base.addSecs(i));
        }
        // Os 2 mais velhos estão em uso (players vivos): ficam; das outras, as mais novas.
        pruneMediaArt(dir.path(), {paths[0], paths[1]}, 5, 1 << 20);
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 5);
        QVERIFY(QFileInfo::exists(paths[0]) && QFileInfo::exists(paths[1]));
        for (int i = 2; i < 7; ++i)
            QVERIFY2(!QFileInfo::exists(paths[i]), qPrintable(paths[i]));
        for (int i = 7; i < 10; ++i)
            QVERIFY(QFileInfo::exists(paths[i]));
    }

    void pruneByBytes()
    {
        QTemporaryDir dir;
        const QDateTime base = QDateTime::currentDateTime().addSecs(-1000);
        QStringList paths;
        for (int i = 0; i < 6; ++i) {
            paths << dir.filePath(QStringLiteral("c%1.jpg").arg(i));
            writeFile(paths.last(), QByteArray(1000, 'x'), base.addSecs(i));
        }
        // Teto de 3500 bytes: cabem 3 (a em uso conta), as mais velhas não usadas saem.
        pruneMediaArt(dir.path(), {paths[0]}, 64, 3500);
        QVERIFY(QFileInfo::exists(paths[0]));
        QVERIFY(QFileInfo::exists(paths[5]) && QFileInfo::exists(paths[4]));
        for (int i = 1; i < 4; ++i)
            QVERIFY(!QFileInfo::exists(paths[i]));
    }

    void artTrackerNewTrackWithoutArtClears()
    {
        MediaArtTracker t;
        QVERIFY(t.shouldRead(QStringLiteral("k"), QStringLiteral("t1"), 1000));
        QCOMPARE(t.result(QStringLiteral("k"), QStringLiteral("t1"), true, 1000), MediaSession::ArtState::Set);
        QVERIFY(!t.shouldRead(QStringLiteral("k"), QStringLiteral("t1"), 2000));
        QCOMPARE(t.nextDueMs(), qint64(0));
        // Faixa nova sem miniatura: limpa (não fica a capa da anterior).
        QVERIFY(t.shouldRead(QStringLiteral("k"), QStringLiteral("t2"), 10000));
        QCOMPARE(t.result(QStringLiteral("k"), QStringLiteral("t2"), false, 10000), MediaSession::ArtState::Cleared);
        QCOMPARE(t.nextDueMs(), qint64(11500));
        // Faixa trocou antes da releitura: lê a nova, sem releituras herdadas.
        QVERIFY(t.shouldRead(QStringLiteral("k"), QStringLiteral("t3"), 10500));
        QCOMPARE(t.result(QStringLiteral("k"), QStringLiteral("t3"), true, 10500), MediaSession::ArtState::Set);
        QCOMPARE(t.nextDueMs(), qint64(0));
    }

    void artTrackerLateThumbnailSets()
    {
        MediaArtTracker t;
        const QString k = QStringLiteral("k");
        const QString tk = QStringLiteral("t");
        QVERIFY(t.shouldRead(k, tk, 0));
        QCOMPARE(t.result(k, tk, false, 0), MediaSession::ArtState::Cleared);
        QVERIFY(!t.shouldRead(k, tk, 1000));
        QVERIFY(t.shouldRead(k, tk, 1500)); // ~1,5 s
        QCOMPARE(t.result(k, tk, false, 1500), MediaSession::ArtState::Keep);
        QCOMPARE(t.nextDueMs(), qint64(4000));
        // Propriedades estouraram na hora da releitura: descarta, segue para a próxima.
        t.skipDue(k, 4100);
        QCOMPARE(t.nextDueMs(), qint64(9000));
        QVERIFY(t.shouldRead(k, tk, 9000)); // ~9 s: a miniatura chegou
        QCOMPARE(t.result(k, tk, true, 9000), MediaSession::ArtState::Set);
        QVERIFY(!t.shouldRead(k, tk, 20000));
        // Esgotou sem achar: para.
        MediaArtTracker u;
        QVERIFY(u.shouldRead(k, tk, 0));
        u.result(k, tk, false, 0);
        for (qint64 at : {1500, 4000, 9000}) {
            QVERIFY(u.shouldRead(k, tk, at));
            QCOMPARE(u.result(k, tk, false, at), MediaSession::ArtState::Keep);
        }
        QCOMPARE(u.nextDueMs(), qint64(0));
        QVERIFY(!u.shouldRead(k, tk, 100000));
        // Sessão fechada: esquecida.
        MediaArtTracker v;
        v.shouldRead(k, tk, 0);
        v.result(k, tk, false, 0);
        v.retain({});
        QCOMPARE(v.nextDueMs(), qint64(0));
    }

    void fakeArtIsOneShot()
    {
        FakeMediaSystem fake;
        QList<MediaSnapshot> got;
        fake.setListener([&](MediaSnapshot s) { got << s; });
        MediaSnapshot s;
        MediaSession m;
        m.key = QStringLiteral("x#0");
        m.artState = MediaSession::ArtState::Set;
        m.artBytes = "PNG";
        m.artMime = QStringLiteral("image/png");
        s.sessions << m;
        fake.emitExternal(s);
        QTRY_COMPARE(got.size(), 1);
        QCOMPARE(got[0].sessions[0].artState, MediaSession::ArtState::Set);
        QCOMPARE(got[0].sessions[0].artBytes, QByteArray("PNG"));
        fake.requestRefresh();
        QTRY_COMPARE(got.size(), 2);
        QCOMPARE(got[1].sessions[0].artState, MediaSession::ArtState::Keep);
        QVERIFY(got[1].sessions[0].artBytes.isEmpty());
        // Faixa nova sem capa: Cleared uma vez.
        s.sessions[0].title = QStringLiteral("nova");
        s.sessions[0].artState = MediaSession::ArtState::Cleared;
        s.sessions[0].artBytes.clear();
        fake.emitExternal(s);
        QTRY_COMPARE(got.size(), 3);
        QCOMPARE(got[2].sessions[0].artState, MediaSession::ArtState::Cleared);
        fake.requestRefresh();
        QTRY_COMPARE(got.size(), 4);
        QCOMPARE(got[3].sessions[0].artState, MediaSession::ArtState::Keep);
    }

    void storeMediaArtEmpty()
    {
        QTemporaryDir dir;
        QVERIFY(storeMediaArt(QByteArray(), QStringLiteral("image/png"), dir.path()).isEmpty());
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 0);
    }

    void commandQueueCoalesces()
    {
        MediaCommandQueue q;
        q.push(QStringLiteral("a"), MediaCommand::SeekTo, 1);
        q.push(QStringLiteral("a"), MediaCommand::Toggle, 0);
        q.push(QStringLiteral("a"), MediaCommand::SeekTo, 2);
        q.push(QStringLiteral("a"), MediaCommand::Next, 0);
        q.push(QStringLiteral("a"), MediaCommand::Next, 0);
        q.push(QStringLiteral("b"), MediaCommand::SeekTo, 3);
        const QList<MediaCommandQueue::Job> jobs = q.takeAll();
        QCOMPARE(jobs.size(), 5);
        QCOMPARE(jobs[0].command, MediaCommand::SeekTo);
        QCOMPARE(jobs[0].value, 2.0);
        QCOMPARE(jobs[1].command, MediaCommand::Toggle);
        QCOMPARE(jobs[2].command, MediaCommand::Next); // pulos não se juntam: cada um conta
        QCOMPARE(jobs[3].command, MediaCommand::Next);
        QCOMPARE(jobs[4].key, QStringLiteral("b"));
        QVERIFY(q.takeAll().isEmpty());
    }

    void healthResets()
    {
        QVERIFY(isDeadMediaBackendError(long(0x80010108u)));
        QVERIFY(isDeadMediaBackendError(long(0x800706BAu)));
        QVERIFY(!isDeadMediaBackendError(long(0x80004005u)));
        MediaHealth h;
        QCOMPARE(h.record(long(0x80004005u)), MediaHealth::Retry);
        QCOMPARE(h.record(0), MediaHealth::Ok);
        QCOMPARE(h.record(long(0x80004005u)), MediaHealth::Retry);
        QCOMPARE(h.record(long(0x80004005u)), MediaHealth::Retry);
        QCOMPARE(h.record(long(0x80004005u)), MediaHealth::Reset);
        QCOMPARE(h.record(long(0x80010108u)), MediaHealth::Reset);
        QVERIFY(mediaStalled(1000, 6000, 5000));
        QVERIFY(!mediaStalled(1000, 5999, 5000));
        QVERIFY(!mediaStalled(0, 999999, 5000));
    }

    void deadBackendInCommandResets()
    {
        struct Dead
        {
            long hr;
        };
        auto code = [](std::exception_ptr ep) -> long {
            try {
                std::rethrow_exception(ep);
            } catch (const Dead &d) {
                return d.hr;
            } catch (...) {
                return long(0x80004005u);
            }
        };
        bool readCalled = false;
        // Servidor morto num comando: o lote para, o erro volta (nada escapa) e vira Reset.
        const long hr = runMediaBatch({[] { throw Dead{long(0x80010108u)}; }, [&] { readCalled = true; }}, code);
        QCOMPARE(hr, long(0x80010108u));
        QVERIFY(!readCalled);
        MediaHealth h;
        QCOMPARE(h.record(hr), MediaHealth::Reset);
        // Exceção desconhecida = E_FAIL (Retry); lote bom = 0 e a leitura roda.
        QCOMPARE(runMediaBatch({[] { throw 1; }}, code), long(0x80004005u));
        QCOMPARE(runMediaBatch({[] {}, [&] { readCalled = true; }}, code), 0l);
        QVERIFY(readCalled);
    }

    void mediaSnapshotFromJson()
    {
        QTemporaryDir dir;
        const QString art = dir.filePath(QStringLiteral("c.png"));
        {
            QFile f(art);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("PNGDATA");
        }
        const QByteArray json = QStringLiteral(R"({
            "currentKey": "Spotify.exe#0",
            "sessions": [
              {"key": "Spotify.exe#0", "aumid": "Spotify.exe", "identity": "Spotify",
               "title": "Song", "artist": "Band", "album": "LP", "albumArtist": "Band",
               "playbackState": 1, "canPlay": true, "canPause": true, "canToggle": true,
               "canNext": true, "canPrevious": false, "canStop": true, "canSeek": true,
               "loopState": 2, "loopSupported": true, "shuffle": true, "shuffleSupported": true,
               "rate": 1.5, "positionSec": 12.5, "lengthSec": 200, "positionAtMs": 1700000000000,
               "artFile": "%1"},
              {"aumid": "sem chave"},
              {"key": "Chrome#0", "aumid": "Chrome", "title": "Video"}
            ]})").arg(QString(art).replace(QLatin1Char('\\'), QLatin1Char('/'))).toUtf8();
        const MediaSnapshot s = ::mediaSnapshotFromJson(json);
        QCOMPARE(s.currentKey, QStringLiteral("Spotify.exe#0"));
        QVERIFY(s.available);
        QCOMPARE(s.sessions.size(), 2);
        const MediaSession &a = s.sessions[0];
        QCOMPARE(a.identity, QStringLiteral("Spotify"));
        QCOMPARE(a.title, QStringLiteral("Song"));
        QCOMPARE(a.albumArtist, QStringLiteral("Band"));
        QCOMPARE(a.playbackState, 1);
        QVERIFY(a.canToggle && a.canSeek && !a.canPrevious);
        QCOMPARE(a.loopState, 2);
        QVERIFY(a.shuffle && a.shuffleSupported && a.loopSupported);
        QCOMPARE(a.rate, 1.5);
        QCOMPARE(a.positionSec, 12.5);
        QCOMPARE(a.lengthSec, 200.0);
        QCOMPARE(a.positionAtMs, qint64(1700000000000));
        QCOMPARE(a.trackKey, mediaTrackKey(QStringLiteral("Song"), QStringLiteral("Band"), QStringLiteral("LP")));
        QCOMPARE(a.artBytes, QByteArray("PNGDATA"));
        QCOMPARE(a.artMime, QStringLiteral("image/png"));
        QCOMPARE(a.artState, MediaSession::ArtState::Set);
        QCOMPARE(s.sessions[1].artState, MediaSession::ArtState::Keep);
        const MediaSession &b = s.sessions[1];
        QCOMPARE(b.identity, QStringLiteral("Chrome")); // sem identity: pelo AUMID
        QCOMPARE(b.rate, 1.0);
        QVERIFY(b.artBytes.isEmpty());
    }

    void fakeCommandRecorded()
    {
        FakeMediaSystem fake;
        MediaSession m;
        m.key = QStringLiteral("k");
        m.playbackState = 1;
        m.canSeek = true;
        m.lengthSec = 100;
        fake.state.sessions << m;
        fake.state.currentKey = m.key;
        QList<MediaSnapshot> got;
        fake.setListener([&](MediaSnapshot s) { got << s; });

        fake.command(QStringLiteral("k"), MediaCommand::SeekTo, 12.5);
        QCOMPARE(fake.calls, QStringList{QStringLiteral("seek k 12.50")});
        QTRY_COMPARE(got.size(), 1);
        QCOMPARE(got[0].sessions[0].positionSec, 12.5);

        fake.command(QStringLiteral("k"), MediaCommand::Toggle);
        fake.command(QStringLiteral("k"), MediaCommand::SetLoop, 1);
        fake.command(QStringLiteral("k"), MediaCommand::SetShuffle, 1);
        fake.command(QStringLiteral("k"), MediaCommand::Next);
        fake.command(QStringLiteral("k"), MediaCommand::SetRate, 1.5);
        QCOMPARE(fake.calls, (QStringList{QStringLiteral("seek k 12.50"), QStringLiteral("toggle k"),
                                          QStringLiteral("loop k 1"), QStringLiteral("shuffle k 1"),
                                          QStringLiteral("next k"), QStringLiteral("rate k 1.50")}));
        QTRY_COMPARE(got.size(), 6);
        QCOMPARE(got.last().sessions[0].playbackState, 2); // tocando → pausado
        QCOMPARE(got.last().sessions[0].loopState, 1);
        QVERIFY(got.last().sessions[0].shuffle);

        // Chave que não existe mais: ignorado.
        fake.command(QStringLiteral("sumiu"), MediaCommand::Toggle);
        QCOMPARE(fake.calls.size(), 6);
    }

    void fakeEmitExternalAndUnavailable()
    {
        FakeMediaSystem fake;
        QList<MediaSnapshot> got;
        fake.setListener([&](MediaSnapshot s) { got << s; });
        MediaSnapshot s;
        MediaSession m;
        m.key = QStringLiteral("x#0");
        s.sessions << m;
        fake.emitExternal(s);
        QTRY_COMPARE(got.size(), 1);
        QCOMPARE(got[0].sessions.size(), 1);
        fake.setAvailable(false);
        QTRY_COMPARE(got.size(), 2);
        QVERIFY(!got[1].available);
    }

    void createIsFakeInTests()
    {
        QVERIFY(qEnvironmentVariableIsSet("TAMASHI2_TESTING"));
        QTest::ignoreMessage(QtWarningMsg, "[Mpris] IMediaSystem: usando FAKE porque TAMASHI2_TESTING está definido");
        std::unique_ptr<IMediaSystem> sys = IMediaSystem::create();
        QVERIFY(dynamic_cast<FakeMediaSystem *>(sys.get()) != nullptr);
        QCOMPARE(realMediaSystemsCreated(), 0);
        std::shared_ptr<IMediaSystem> shared = shareOnMainThread(std::move(sys));
        QVERIFY(shared);
    }

    // ---- MediaBackend / tipos QML ------------------------------------------------

    void init()
    {
        g_now = 1000;
        MediaBackend::setClockForTest([] { return g_now; });
    }

    void playersFromSnapshot()
    {
        install(fixture());
        QVERIFY(waitPlayers(2));
        MprisPlayer *a = player(QStringLiteral("Spotify.exe#0"));
        QVERIFY(a);
        QCOMPARE(a->identity(), QStringLiteral("Spotify"));
        QCOMPARE(a->trackTitle(), QStringLiteral("Song"));
        QCOMPARE(a->trackArtist(), QStringLiteral("Band"));
        QCOMPARE(a->desktopEntry(), QStringLiteral("Spotify.exe"));
        QCOMPARE(a->dbusName(), QString());
        QVERIFY(a->canControl() && a->canTogglePlaying() && a->isPlaying());
        QCOMPARE(a->playbackState(), 1);
        QCOMPARE(a->length(), 200.0);
        QVERIFY(a->lengthSupported() && a->positionSupported());
        const QVariantMap md = a->metadata();
        QCOMPARE(md.value(QStringLiteral("xesam:title")).toString(), QStringLiteral("Song"));
        QCOMPARE(md.value(QStringLiteral("xesam:artist")).toStringList(), QStringList{QStringLiteral("Band")});
        QCOMPARE(md.value(QStringLiteral("mpris:length")).toLongLong(), 200000000ll);
        QVERIFY(!md.contains(QStringLiteral("xesam:url")));
        MprisPlayer *b = player(QStringLiteral("Chrome#0"));
        QVERIFY(b);
        QCOMPARE(b->trackTitle(), QStringLiteral("Video"));
    }

    void currentSessionFirst()
    {
        MediaSnapshot s = fixture();
        s.currentKey = s.sessions[1].key;
        FakeMediaSystem *f = install(s);
        QVERIFY(waitPlayers(2));
        QCOMPARE(players()[0]->uniqueId(), QStringLiteral("Chrome#0"));
        MprisPlayer *spotify = players()[1];
        s.currentKey = s.sessions[0].key;
        deliver(f, s);
        QCOMPARE(players()[0], spotify); // o mesmo objeto, movido
        QCOMPARE(players()[1]->uniqueId(), QStringLiteral("Chrome#0"));
    }

    void sameAumidTwoPlayers()
    {
        MediaSnapshot s;
        s.sessions << session("Chrome", 0, "A", "x") << session("Chrome", 1, "B", "y");
        install(s);
        QVERIFY(waitPlayers(2));
        QCOMPARE(players()[0]->uniqueId(), QStringLiteral("Chrome#0"));
        QCOMPARE(players()[1]->uniqueId(), QStringLiteral("Chrome#1"));
        QCOMPARE(players()[1]->trackTitle(), QStringLiteral("B"));
    }

    void newPlayerDoesNotEmitTrackChanged()
    {
        FakeMediaSystem *f = install(MediaSnapshot());
        QTest::qWait(50);
        QCOMPARE(players().size(), 0);
        std::vector<std::unique_ptr<QSignalSpy>> spies;
        bool filled = false;
        QMetaObject::Connection conn = connect(MediaBackend::instance()->players(), &ObjectModel::valuesChanged, this, [&] {
            MprisPlayer *p = players().value(0);
            if (!p || !spies.empty())
                return;
            filled = p->trackTitle() == QLatin1String("Song") && p->trackArtist() == QLatin1String("Band");
            spies.push_back(std::make_unique<QSignalSpy>(p, &MprisPlayer::trackChanged));
            spies.push_back(std::make_unique<QSignalSpy>(p, &MprisPlayer::postTrackChanged));
            spies.push_back(std::make_unique<QSignalSpy>(p, &MprisPlayer::trackTitleChanged));
        });
        MediaSnapshot s = fixture();
        deliver(f, s);
        disconnect(conn);
        QVERIFY(filled);
        QCOMPARE(spies.size(), size_t(3));
        deliver(f, s); // igual
        for (auto &spy : spies)
            QCOMPARE(spy->size(), 0);
    }

    void trackChangeEmitsSignalsInOrder()
    {
        FakeMediaSystem *f = install(fixture());
        QVERIFY(waitPlayers(2));
        MprisPlayer *p = player(QStringLiteral("Spotify.exe#0"));
        QStringList order;
        connect(p, &MprisPlayer::trackChanged, this, [&] { order << QStringLiteral("track:") + p->trackTitle(); });
        connect(p, &MprisPlayer::trackTitleChanged, this, [&] { order << QStringLiteral("title"); });
        connect(p, &MprisPlayer::postTrackChanged, this, [&] { order << QStringLiteral("post:") + p->trackTitle(); });
        MediaSnapshot s = f->state;
        s.sessions[0].title = QStringLiteral("Next");
        s.sessions[0].trackKey = mediaTrackKey(s.sessions[0].title, s.sessions[0].artist, s.sessions[0].album);
        deliver(f, s);
        QCOMPARE(order, (QStringList{QStringLiteral("track:Song"), QStringLiteral("title"), QStringLiteral("post:Next")}));
    }

    void artStoredAndExposed()
    {
        QTemporaryDir dir;
        qputenv("TAMASHI2_MEDIA_ART_DIR", dir.path().toUtf8());
        MediaSnapshot s = fixture();
        s.sessions[0].artState = MediaSession::ArtState::Set;
        s.sessions[0].artBytes = QByteArray("\x89PNG\r\n\x1a\ncover");
        s.sessions[0].artMime = QStringLiteral("image/png");
        FakeMediaSystem *f = install(s);
        QVERIFY(waitPlayers(2));
        MprisPlayer *p = player(QStringLiteral("Spotify.exe#0"));
        QTRY_VERIFY(p->trackArtUrl().startsWith(QLatin1String("file:///")));
        const QString path = QUrl(p->trackArtUrl()).toLocalFile();
        QVERIFY2(QFileInfo::exists(path), qPrintable(path));
        QCOMPARE(p->metadata().value(QStringLiteral("mpris:artUrl")).toString(), p->trackArtUrl());
        QVERIFY(player(QStringLiteral("Chrome#0"))->trackArtUrl().isEmpty());

        // Mesma faixa, Keep: mantém.
        deliver(f, f->state);
        QVERIFY(!p->trackArtUrl().isEmpty());

        // Faixa nova sem capa: vazio.
        MediaSnapshot n = f->state;
        n.sessions[0].title = QStringLiteral("Other");
        n.sessions[0].trackKey = mediaTrackKey(n.sessions[0].title, n.sessions[0].artist, n.sessions[0].album);
        deliver(f, n);
        QVERIFY(p->trackArtUrl().isEmpty());

        // Capa atrasada (Set na mesma faixa) e depois Cleared.
        n.sessions[0].artState = MediaSession::ArtState::Set;
        n.sessions[0].artBytes = QByteArray("\x89PNG\r\n\x1a\nlate");
        n.sessions[0].artMime = QStringLiteral("image/png");
        deliver(f, n);
        QTRY_VERIFY(!p->trackArtUrl().isEmpty());
        n.sessions[0].artState = MediaSession::ArtState::Cleared;
        n.sessions[0].artBytes.clear();
        deliver(f, n);
        QVERIFY(p->trackArtUrl().isEmpty());
        qunsetenv("TAMASHI2_MEDIA_ART_DIR");
    }

    void positionExtrapolatesWhilePlaying()
    {
        FakeMediaSystem *f = install(fixture());
        QVERIFY(waitPlayers(2));
        MprisPlayer *p = player(QStringLiteral("Spotify.exe#0"));
        QCOMPARE(p->position(), 10.0);
        g_now += 3000;
        QCOMPARE(p->position(), 13.0);
        MediaSnapshot s = f->state;
        s.sessions[0].playbackState = 2;
        s.sessions[0].positionSec = 13;
        s.sessions[0].positionAtMs = g_now;
        deliver(f, s);
        QVERIFY(!p->isPlaying());
        g_now += 3000;
        QCOMPARE(p->position(), 13.0);
    }

    void positionWriteSeeks()
    {
        FakeMediaSystem *f = install(fixture());
        QVERIFY(waitPlayers(2));
        MprisPlayer *p = player(QStringLiteral("Spotify.exe#0"));
        QSignalSpy pos(p, &MprisPlayer::positionChanged);
        p->setPosition(30);
        QCOMPARE(f->calls, QStringList{QStringLiteral("seek Spotify.exe#0 30.00")});
        QCOMPARE(p->position(), 30.0); // valor local na hora
        QVERIFY(pos.size() >= 1);
        p->seek(5);
        QCOMPARE(f->calls.last(), QStringLiteral("seek Spotify.exe#0 35.00"));
    }

    void seekUnsupportedIgnored()
    {
        MediaSnapshot s = fixture();
        s.sessions[0].canSeek = false;
        s.sessions[1].lengthSec = 0;
        FakeMediaSystem *f = install(s);
        QVERIFY(waitPlayers(2));
        MprisPlayer *a = player(QStringLiteral("Spotify.exe#0"));
        MprisPlayer *b = player(QStringLiteral("Chrome#0"));
        QVERIFY(a->positionSupported()); // tem duração
        QVERIFY(b->positionSupported() && !b->lengthSupported());
        a->setPosition(30);
        a->seek(5);
        b->setPosition(30);
        b->seek(5);
        QVERIFY(f->calls.isEmpty());
        QCOMPARE(a->position(), 10.0);
    }

    void controlsCallSystem()
    {
        FakeMediaSystem *f = install(fixture());
        QVERIFY(waitPlayers(2));
        MprisPlayer *p = player(QStringLiteral("Spotify.exe#0"));
        const QString k = p->uniqueId();
        p->togglePlaying();
        p->next();
        p->previous();
        p->stop();
        p->play();
        p->setPlaying(false);
        p->setLoopState(1);
        p->setShuffle(true);
        p->setRate(1.5);
        p->setPlaybackState(0);
        QCOMPARE(f->calls, (QStringList{QStringLiteral("toggle ") + k, QStringLiteral("next ") + k,
                                        QStringLiteral("previous ") + k, QStringLiteral("stop ") + k,
                                        QStringLiteral("play ") + k, QStringLiteral("pause ") + k,
                                        QStringLiteral("loop ") + k + QStringLiteral(" 1"),
                                        QStringLiteral("shuffle ") + k + QStringLiteral(" 1"),
                                        QStringLiteral("rate ") + k + QStringLiteral(" 1.50"),
                                        QStringLiteral("stop ") + k}));
        QTRY_COMPARE(p->loopState(), 1);
        QTRY_VERIFY(p->shuffle());
        // Sem suporte: não chama.
        MediaSnapshot s = f->state;
        s.sessions[0].loopSupported = false;
        s.sessions[0].shuffleSupported = false;
        deliver(f, s);
        f->calls.clear();
        p->setLoopState(2);
        p->setShuffle(false);
        QVERIFY(f->calls.isEmpty());
    }

    void closedPlayerRemoved()
    {
        FakeMediaSystem *f = install(fixture());
        QVERIFY(waitPlayers(2));
        QPointer<MprisPlayer> old = player(QStringLiteral("Chrome#0"));
        MediaSnapshot s = f->state;
        const MediaSession chrome = s.sessions.takeAt(1);
        bool wasAlive = false;
        bool inModel = true;
        // Comando logo depois do instantâneo, com o player fora do modelo mas vivo (à espera
        // do deleteLater), como um handler QML que ainda o segura. A sessão volta ao falso
        // para provar que é o backend que barra.
        QMetaObject::Connection conn = connect(MediaBackend::instance(), &MediaBackend::snapshotApplied, this, [&] {
            wasAlive = !old.isNull();
            inModel = MediaBackend::instance()->players()->values().contains(old.data());
            f->state.sessions << chrome;
            if (old)
                old->togglePlaying();
        });
        f->emitExternal(s);
        QTRY_VERIFY(old.isNull());
        disconnect(conn);
        QVERIFY(wasAlive);
        QVERIFY(!inModel);
        QVERIFY(f->calls.isEmpty());
        QCOMPARE(players().size(), 1);
    }

    void hungMediaSystemDoesNotBlock()
    {
        FakeMediaSystem *f = install(fixture());
        QVERIFY(waitPlayers(2));
        f->jobDelayMs = 3000;
        MprisPlayer *p = player(QStringLiteral("Spotify.exe#0"));
        QSignalSpy applied(MediaBackend::instance(), &MediaBackend::snapshotApplied);
        QTest::ignoreMessage(QtWarningMsg, "[Mpris] sistema de mídia sem resposta");
        QElapsedTimer t;
        t.start();
        p->togglePlaying();
        p->next();
        QVERIFY(t.elapsed() < 100);
        QTest::qWait(2300); // passou kHungMs: um aviso só
        QCOMPARE(applied.size(), 0);
        QTRY_VERIFY_WITH_TIMEOUT(applied.size() >= 1, 5000);
    }

    void qmlPlayersServiceShape()
    {
        install(fixture());
        QVERIFY(waitPlayers(2));
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\nimport Quickshell.Services.Mpris\n"
                  "QtObject {\n"
                  "  readonly property list<MprisPlayer> list: Mpris.players.values\n"
                  "  property MprisPlayer p: Mpris.players.values[0]\n"
                  "  readonly property string title: Mpris.players.values[0].trackTitle\n"
                  "  readonly property bool loopTrack: MprisLoopState.Track === 1\n"
                  "  readonly property bool playing: MprisPlaybackState.Playing === 1\n"
                  "  readonly property string url: p.metadata['xesam:url'] ?? ''\n"
                  "  readonly property int count: list.length\n"
                  "}",
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QCOMPARE(o->property("title").toString(), QStringLiteral("Song"));
        QVERIFY(o->property("loopTrack").toBool());
        QVERIFY(o->property("playing").toBool());
        QVERIFY(o->property("p").value<MprisPlayer *>() == players()[0]);
        QCOMPARE(o->property("url").toString(), QString());
        QCOMPARE(o->property("count").toInt(), 2);
    }
};

QTEST_MAIN(TstMedia)
#include "tst_media.moc"
