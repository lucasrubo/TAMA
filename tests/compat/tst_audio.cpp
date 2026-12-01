// Áudio do Windows no lugar do stub do Pipewire (compat/stubs/pipewire/audiosystem.*):
// funções puras, fila de pedidos e o FakeAudioSystem. Nenhum teste lê ou muda volume, mudo,
// dispositivo padrão ou sessão de áudio reais; o IAudioSystem real nunca é construído.
#include "audiobackend.h"
#include "audiosystem.h"
#include "audiosystem_fake.h"
#include "pipewire.h"

#include <QPointer>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <cmath>
#include <limits>
#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_Services_PipewirePlugin)

class TstAudio : public QObject
{
    Q_OBJECT

private slots:
    void cleanupTestCase() { QCOMPARE(realAudioSystemsCreated(), 0); }

    void clampVolume_data()
    {
        QTest::addColumn<double>("in");
        QTest::addColumn<float>("out");
        QTest::newRow("negativo") << -0.2 << 0.0f;
        QTest::newRow("meio") << 0.37 << 0.37f;
        QTest::newRow("acima") << 1.5 << 1.0f;
        QTest::newRow("nan") << std::numeric_limits<double>::quiet_NaN() << 0.0f;
    }

    void clampVolume()
    {
        QFETCH(double, in);
        QFETCH(float, out);
        QCOMPARE(::clampVolume(in), out);
    }

    void streamAppName_data()
    {
        QTest::addColumn<QString>("display");
        QTest::addColumn<QString>("fileDesc");
        QTest::addColumn<QString>("exe");
        QTest::addColumn<QString>("out");
        QTest::newRow("nome da sessão") << QStringLiteral("Discord") << QStringLiteral("Discord.exe desc")
                                        << QStringLiteral("C:/D/Discord.exe") << QStringLiteral("Discord");
        QTest::newRow("indireto") << QStringLiteral("@%SystemRoot%\\x.dll,-1") << QStringLiteral("Spotify")
                                  << QStringLiteral("C:/S/Spotify.exe") << QStringLiteral("Spotify");
        QTest::newRow("arquivo") << QString() << QString() << QStringLiteral("C:/A/chrome.exe")
                                 << QStringLiteral("chrome");
    }

    void streamAppName()
    {
        QFETCH(QString, display);
        QFETCH(QString, fileDesc);
        QFETCH(QString, exe);
        QFETCH(QString, out);
        QCOMPARE(::streamAppName(display, fileDesc, exe), out);
    }

    void defaultSetForAllRoles()
    {
        QList<int> roles;
        // Multimídia falha: comunicação ainda é tentada; volta a primeira falha.
        const long hr = setDefaultForAllRoles([&](int role) {
            roles << role;
            return role == 1 ? long(0x80070005u) : 0l;
        });
        QCOMPARE(roles, (QList<int>{0, 1, 2}));
        QCOMPARE(hr, long(0x80070005u));
        QCOMPARE(setDefaultForAllRoles([](int) { return 0l; }), 0l);
    }

    void jobQueueKeepsLatestPerTarget()
    {
        AudioJobQueue q;
        q.push(AudioJobQueue::Volume, QStringLiteral("a"), 0.1);
        q.push(AudioJobQueue::Mute, QStringLiteral("a"), true);
        q.push(AudioJobQueue::Volume, QStringLiteral("a"), 0.2);
        q.push(AudioJobQueue::Volume, QStringLiteral("b"), 0.5);
        const QList<AudioJobQueue::Job> jobs = q.takeAll();
        QCOMPARE(jobs.size(), 3);
        QCOMPARE(jobs[0].kind, AudioJobQueue::Volume);
        QCOMPARE(jobs[0].target, QStringLiteral("a"));
        QCOMPARE(jobs[0].value.toDouble(), 0.2);
        QCOMPARE(jobs[1].kind, AudioJobQueue::Mute);
        QCOMPARE(jobs[1].target, QStringLiteral("a"));
        QCOMPARE(jobs[1].value.toBool(), true);
        QCOMPARE(jobs[2].kind, AudioJobQueue::Volume);
        QCOMPARE(jobs[2].target, QStringLiteral("b"));
        QCOMPARE(jobs[2].value.toDouble(), 0.5);
        QVERIFY(q.takeAll().isEmpty());
    }

    void audioSnapshotFromJson()
    {
        const QByteArray json = R"({
            "devices": [
                {"id": "spk", "description": "Alto-falantes", "nickname": "Realtek", "isSink": true,
                 "volume": 0.5, "muted": false, "channels": 2},
                {"id": "hp", "description": "Fones", "nickname": "USB", "isSink": true,
                 "volume": 0.25, "muted": true, "channels": 2},
                {"id": "mic", "description": "Microfone", "nickname": "Array", "isSink": false,
                 "volume": 0.8, "muted": false, "channels": 1}
            ],
            "defaultSink": "spk", "defaultSource": "mic",
            "streams": [{"key": "s1", "pid": 42, "appName": "Spotify", "exePath": "C:/S/Spotify.exe",
                         "volume": 0.3, "muted": false}]
        })";
        const AudioSnapshot s = ::audioSnapshotFromJson(json);
        QCOMPARE(s.devices.size(), 3);
        QCOMPARE(s.devices[0].id, QStringLiteral("spk"));
        QCOMPARE(s.devices[0].description, QStringLiteral("Alto-falantes"));
        QCOMPARE(s.devices[0].nickname, QStringLiteral("Realtek"));
        QVERIFY(s.devices[0].isSink);
        QCOMPARE(s.devices[0].volume, 0.5f);
        QVERIFY(s.devices[1].muted);
        QVERIFY(!s.devices[2].isSink);
        QCOMPARE(s.devices[2].channels, 1);
        QCOMPARE(s.defaultSink, QStringLiteral("spk"));
        QCOMPARE(s.defaultSource, QStringLiteral("mic"));
        QCOMPARE(s.streams.size(), 1);
        QCOMPARE(s.streams[0].key, QStringLiteral("s1"));
        QCOMPARE(s.streams[0].pid, quint32(42));
        QCOMPARE(s.streams[0].appName, QStringLiteral("Spotify"));
        QCOMPARE(s.streams[0].exePath, QStringLiteral("C:/S/Spotify.exe"));
        QCOMPARE(s.streams[0].volume, 0.3f);
        QVERIFY(!s.streams[0].muted);
    }

    void fakeAppliesAndNotifies()
    {
        FakeAudioSystem f;
        AudioDevice d;
        d.id = QStringLiteral("spk");
        d.isSink = true;
        d.volume = 0.2f;
        f.state.devices << d;
        f.state.defaultSink = d.id;
        AudioSnapshot got;
        int n = 0;
        f.setListener([&](AudioSnapshot s) {
            got = std::move(s);
            ++n;
        });
        f.setVolume(QStringLiteral("spk"), 0.5f);
        QTRY_COMPARE(n, 1);
        QCOMPARE(got.devices.size(), 1);
        QCOMPARE(got.devices[0].volume, 0.5f);
        QCOMPARE(f.calls, (QStringList{QStringLiteral("volume spk 0.50")}));
    }

    void deadBackendErrors()
    {
        QVERIFY(isDeadAudioBackendError(long(0x88890004u))); // AUDCLNT_E_DEVICE_INVALIDATED
        QVERIFY(isDeadAudioBackendError(long(0x80010108u))); // RPC_E_DISCONNECTED
        QVERIFY(isDeadAudioBackendError(long(0x800706BAu))); // RPC_S_SERVER_UNAVAILABLE
        QVERIFY(!isDeadAudioBackendError(long(0x80004005u))); // E_FAIL
        QVERIFY(!isDeadAudioBackendError(0));
    }

    void healthResetsAfterRepeatedFailures()
    {
        AudioHealth h;
        const long eFail = long(0x80004005u);
        QCOMPARE(h.record(eFail), AudioHealth::Retry);
        QCOMPARE(h.record(eFail), AudioHealth::Retry);
        QCOMPARE(h.record(eFail), AudioHealth::Reset);
        QCOMPARE(h.failures(), 0);
        // Sucesso no meio zera a contagem.
        QCOMPARE(h.record(eFail), AudioHealth::Retry);
        QCOMPARE(h.record(0), AudioHealth::Ok);
        QCOMPARE(h.record(eFail), AudioHealth::Retry);
        QCOMPARE(h.record(eFail), AudioHealth::Retry);
    }

    void healthResetsOnDeadBackendAtOnce()
    {
        AudioHealth h;
        QCOMPARE(h.record(long(0x88890004u)), AudioHealth::Reset);
        QCOMPARE(h.record(long(0x80010108u)), AudioHealth::Reset);
    }

    void reconnectBackoffGrowsAndCaps()
    {
        AudioHealth h;
        QList<int> got;
        for (int i = 0; i < 7; ++i)
            got << h.nextReconnectDelayMs();
        QCOMPARE(got, (QList<int>{500, 1000, 2000, 4000, 8000, 8000, 8000}));
        h.connected();
        QCOMPARE(h.nextReconnectDelayMs(), 500);
    }

    void repollWhileDisconnectedOrFailing()
    {
        AudioHealth h;
        QVERIFY(h.shouldRepoll(false));  // desconectado
        QVERIFY(!h.shouldRepoll(true));  // conectado e saudável: só por evento
        QCOMPARE(h.record(long(0x80004005u)), AudioHealth::Retry);
        QVERIFY(h.shouldRepoll(true));   // falha não fatal pendente: lê de novo sozinho
        QCOMPARE(h.record(long(0x80004005u)), AudioHealth::Retry);
        QCOMPARE(h.record(long(0x80004005u)), AudioHealth::Reset);
        QCOMPARE(h.record(0), AudioHealth::Ok);
        QVERIFY(!h.shouldRepoll(true));
    }

    // O worker: conecta (CoCreate ok), o instantâneo dá erro de backend morto → Reset →
    // espera; sem instantâneo Ok no meio a espera continua crescendo.
    void backoffKeepsGrowingUntilSnapshotOk()
    {
        AudioHealth h;
        const long dead = long(0x800706BAu);
        QList<int> delays;
        for (int i = 0; i < 3; ++i) {
            QCOMPARE(h.record(dead), AudioHealth::Reset);
            delays << h.nextReconnectDelayMs();
        }
        QCOMPARE(delays, (QList<int>{500, 1000, 2000}));
        QCOMPARE(h.record(0), AudioHealth::Ok);
        h.connected(); // só depois do instantâneo Ok
        QCOMPARE(h.record(dead), AudioHealth::Reset);
        QCOMPARE(h.nextReconnectDelayMs(), 500);
    }

    void stalledAfterLimit()
    {
        QVERIFY(!audioStalled(0, 10000, 3000));      // ociosa
        QVERIFY(!audioStalled(8000, 10000, 3000));   // lote em andamento há 2 s
        QVERIFY(audioStalled(7000, 10000, 3000));    // preso há 3 s
    }

    void fakeUnavailableAndRecovers()
    {
        FakeAudioSystem f;
        AudioDevice d;
        d.id = QStringLiteral("spk");
        d.isSink = true;
        d.volume = 0.2f;
        f.state.devices << d;
        QList<AudioSnapshot> got;
        f.setListener([&](AudioSnapshot s) { got << std::move(s); });
        f.setAvailable(false);
        QTRY_COMPARE(got.size(), 1);
        QVERIFY(!got.last().available);
        f.setVolume(QStringLiteral("spk"), 0.9f); // sem efeito com o backend fora
        QTRY_COMPARE(got.size(), 2);
        QCOMPARE(got.last().devices[0].volume, 0.2f);
        f.setAvailable(true);
        QTRY_COMPARE(got.size(), 3);
        QVERIFY(got.last().available);
        QCOMPARE(f.calls, (QStringList{QStringLiteral("volume spk 0.90")}));
    }

    void jsonAvailableFlag()
    {
        QVERIFY(::audioSnapshotFromJson("{}").available);
        QVERIFY(!::audioSnapshotFromJson(R"({"available": false})").available);
    }

    void createIsFakeInTests()
    {
        QVERIFY(qEnvironmentVariableIsSet("TAMASHI2_TESTING"));
        QTest::ignoreMessage(QtWarningMsg, "[Pipewire] IAudioSystem: usando FAKE porque TAMASHI2_TESTING está definido");
        std::unique_ptr<IAudioSystem> sys = IAudioSystem::create();
        QVERIFY(dynamic_cast<FakeAudioSystem *>(sys.get()) != nullptr);
        QCOMPARE(realAudioSystemsCreated(), 0);
    }

    // ---- AudioBackend + tipos QML (Quickshell.Services.Pipewire) ----

    void nodesFromSnapshot()
    {
        install(fixture());
        QVERIFY(waitReady());
        ObjectModel *m = AudioBackend::instance()->nodes();
        QCOMPARE(m->values().size(), 4);
        PwNode *spk = node("spk"), *hp = node("hp"), *mic = node("mic"), *s1 = streamNode();
        QVERIFY(spk && hp && mic && s1);
        QVERIFY(spk->isSink() && !spk->isStream());
        QVERIFY(!mic->isSink() && !mic->isStream());
        QVERIFY(!s1->isSink() && s1->isStream());
        QCOMPARE(spk->properties().value("media.class").toString(), QStringLiteral("Audio/Sink"));
        QCOMPARE(mic->properties().value("media.class").toString(), QStringLiteral("Audio/Source"));
        QCOMPARE(s1->properties().value("media.class").toString(), QStringLiteral("Stream/Output/Audio"));
        QCOMPARE(s1->properties().value("application.name").toString(), QStringLiteral("Spotify"));
        QCOMPARE(s1->description(), QStringLiteral("Spotify"));
        QCOMPARE(spk->description(), QStringLiteral("Alto-falantes"));
        QCOMPARE(spk->name(), QStringLiteral("spk"));
        QVERIFY(spk->ready());
        QCOMPARE(spk->audio()->channels().size(), 2);
        QCOMPARE(float(spk->audio()->volume()), 0.5f);
    }

    void nodesKeepIdentityAcrossSnapshots()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        PwNode *spk = node("spk"), *s1 = streamNode();
        const int spkId = spk->id(), s1Id = s1->id();
        QSet<int> ids;
        for (QObject *o : AudioBackend::instance()->nodes()->values()) {
            QVERIFY(qobject_cast<PwNode *>(o)->id() > 0);
            ids.insert(qobject_cast<PwNode *>(o)->id());
        }
        QCOMPARE(ids.size(), 4);
        AudioSnapshot s = f->state;
        s.devices[0].volume = 0.9f;
        s.streams[0].volume = 0.1f;
        QSignalSpy applied(AudioBackend::instance(), &AudioBackend::snapshotApplied);
        f->emitExternal(s);
        QTRY_COMPARE(applied.size(), 1);
        QCOMPARE(node("spk"), spk);
        QCOMPARE(streamNode(), s1);
        QCOMPARE(spk->id(), spkId);
        QCOMPARE(s1->id(), s1Id);
        QCOMPARE(float(spk->audio()->volume()), 0.9f);
        QCOMPARE(float(s1->audio()->volume()), 0.1f);
    }

    void defaultSinkAndSource()
    {
        install(fixture());
        QVERIFY(waitReady());
        QCOMPARE(AudioBackend::instance()->defaultSink(), node("spk"));
        QCOMPARE(AudioBackend::instance()->defaultSource(), node("mic"));
        QCOMPARE(runQml("return Pipewire.defaultAudioSink.name + '|' + Pipewire.defaultAudioSource.name").toString(),
                 QStringLiteral("spk|mic"));
    }

    void volumeWriteGoesToSystem()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        runQml("Pipewire.defaultAudioSink.audio.volume = 0.42");
        QCOMPARE(float(node("spk")->audio()->volume()), 0.42f);
        QCOMPARE(f->calls, (QStringList{QStringLiteral("volume spk 0.42")}));
    }

    void volumeClampedToOne()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        runQml("Pipewire.defaultAudioSink.audio.volume = 1.5");
        QCOMPARE(float(node("spk")->audio()->volume()), 1.0f);
        QCOMPARE(f->calls, (QStringList{QStringLiteral("volume spk 1.00")}));
    }

    void muteWriteGoesToSystem()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        runQml("const a = Pipewire.defaultAudioSink.audio; a.muted = !a.muted");
        QVERIFY(node("spk")->audio()->muted());
        QCOMPARE(f->calls, (QStringList{QStringLiteral("mute spk 1")}));
    }

    void staleSnapshotDoesNotRevertLocalVolume()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        PwNodeAudio *a = node("spk")->audio();
        runQml("Pipewire.defaultAudioSink.audio.volume = 0.6");
        AudioSnapshot stale = f->state;
        stale.devices[0].volume = 0.2f;
        QSignalSpy applied(AudioBackend::instance(), &AudioBackend::snapshotApplied);
        f->emitExternal(stale);
        QTRY_VERIFY_WITH_TIMEOUT(applied.size() >= 2, 100); // o do pedido e o atrasado
        QCOMPARE(float(a->volume()), 0.6f);
        QTest::qWait(400);
        AudioSnapshot later = f->state;
        later.devices[0].volume = 0.25f;
        f->emitExternal(later);
        QTRY_COMPARE(float(a->volume()), 0.25f);
    }

    void externalChangeUpdatesVolume()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        PwNodeAudio *a = node("spk")->audio();
        QSignalSpy changed(a, &PwNodeAudio::volumeChanged);
        AudioSnapshot s = f->state;
        s.devices[0].volume = 0.8f;
        f->emitExternal(s);
        QTRY_COMPARE(changed.size(), 1);
        QCOMPARE(float(a->volume()), 0.8f);
    }

    void preferredDefaultSwitches()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        QCOMPARE(runQml("Pipewire.preferredDefaultAudioSink = Pipewire.nodes.values.find(n => n.name === 'hp');"
                        " return Pipewire.preferredDefaultAudioSink.name").toString(),
                 QStringLiteral("hp"));
        QCOMPARE(f->calls, (QStringList{QStringLiteral("default hp")}));
        QTRY_COMPARE(AudioBackend::instance()->defaultSink(), node("hp"));
    }

    void preferredDefaultIgnoresStreamAndWrongSide()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        runQml("Pipewire.preferredDefaultAudioSink = Pipewire.nodes.values.find(n => n.isStream);"
               " Pipewire.preferredDefaultAudioSink = Pipewire.nodes.values.find(n => n.name === 'mic');"
               " Pipewire.preferredDefaultAudioSource = Pipewire.nodes.values.find(n => n.name === 'hp');"
               " Pipewire.preferredDefaultAudioSink = null");
        QVERIFY(f->calls.isEmpty());
    }

    void defaultSinkRemovedFollowsNewDefault()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        QPointer<PwNode> old = node("spk");
        AudioSnapshot s = f->state;
        s.devices.removeFirst(); // spk
        s.defaultSink = QStringLiteral("hp");
        f->emitExternal(s);
        QTRY_COMPARE(AudioBackend::instance()->defaultSink(), node("hp"));
        QVERIFY(!AudioBackend::instance()->nodes()->values().contains(old.data()));
        QCOMPARE(AudioBackend::instance()->nodes()->values().size(), 3);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTRY_VERIFY(old.isNull());
    }

    void noDevicesIsSafe()
    {
        FakeAudioSystem *f = install(AudioSnapshot{});
        QVERIFY(waitReady());
        QVERIFY(!AudioBackend::instance()->defaultSink());
        QCOMPARE(runQml("const sink = Pipewire.defaultAudioSink;"
                        " if (sink?.ready && sink?.audio) sink.audio.volume = 0.5;"
                        " return (sink?.audio?.volume ?? 0) + '|' + (sink === null)").toString(),
                 QStringLiteral("0|true"));
        QVERIFY(f->calls.isEmpty());
    }

    void hungAudioSystemDoesNotBlock()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        f->jobDelayMs = 3000;
        QSignalSpy applied(AudioBackend::instance(), &AudioBackend::snapshotApplied);
        QTest::ignoreMessage(QtWarningMsg, "[Pipewire] sistema de áudio sem resposta");
        QElapsedTimer t;
        t.start();
        runQml("Pipewire.defaultAudioSink.audio.volume = 0.42");
        QVERIFY(t.elapsed() < 100);
        QCOMPARE(float(node("spk")->audio()->volume()), 0.42f);
        QTest::qWait(500); // passou a janela sem instantâneo: não volta ao valor antigo
        QCOMPARE(float(node("spk")->audio()->volume()), 0.42f);
        QTRY_VERIFY_WITH_TIMEOUT(applied.size() >= 1, 5000);
        QCOMPARE(float(node("spk")->audio()->volume()), 0.42f);
    }

    void warmedStateAvailableAtCreate()
    {
        install(fixture());
        AudioBackend::warmUp();
        QTRY_VERIFY(AudioBackend::instance()->ready());
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\nimport Quickshell.Services.Pipewire\n"
                  "QtObject { property bool hadSink: false; property bool wasReady: false\n"
                  "  Component.onCompleted: { hadSink = Pipewire.defaultAudioSink !== null; wasReady = Pipewire.ready } }",
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QVERIFY(o->property("hadSink").toBool());
        QVERIFY(o->property("wasReady").toBool());
    }

    void qmlAudioServiceShape()
    {
        install(fixture());
        QVERIFY(waitReady());
        // Mesmo filtro do caelestia/services/Audio.qml (refreshNodes).
        QCOMPARE(runQml("const sinks = [], sources = [], streams = [];"
                        " for (const node of Pipewire.nodes.values) {"
                        "   if (!node.isStream) { if (node.isSink) sinks.push(node); else if (node.audio) sources.push(node); }"
                        "   else if (node.audio) streams.push(node);"
                        " }"
                        " return sinks.length + '|' + sources.length + '|' + streams.length + '|'"
                        "   + (streams[0].properties['application.name'] || streams[0].description)").toString(),
                 QStringLiteral("2|1|1|Spotify"));
    }

    void warmUpWaitsForSlowSnapshot()
    {
        auto f = std::make_unique<FakeAudioSystem>();
        f->state = fixture();
        f->jobDelayMs = 200;
        AudioBackend::setSystemForTest(std::move(f));
        AudioBackend::warmUp(); // sem QTRY: ao voltar já está pronto
        QVERIFY(AudioBackend::instance()->ready());
        QVERIFY(AudioBackend::instance()->defaultSink());
    }

    // Ordem real quando o warmUp estoura: o QML carrega sem nada e o instantâneo chega
    // depois. A chegada não pode parecer troca de dispositivo (toast no Audio.qml).
    void lateFirstSnapshotIsNotADeviceChange()
    {
        auto f = std::make_unique<FakeAudioSystem>();
        f->state = fixture();
        f->jobDelayMs = 800;
        AudioBackend::setSystemForTest(std::move(f));
        QTest::ignoreMessage(QtWarningMsg, "[Pipewire] áudio sem instantâneo em 500 ms; o QML começa sem dispositivos");
        AudioBackend::warmUp();
        QVERIFY(!AudioBackend::instance()->ready());
        QQmlEngine engine;
        QQmlComponent c(&engine);
        // Mesma lógica do onSinkChanged/Component.onCompleted do caelestia/services/Audio.qml.
        c.setData("import QtQml\nimport Quickshell.Services.Pipewire\n"
                  "QtObject { readonly property PwNode sink: Pipewire.defaultAudioSink\n"
                  "  property string previousSinkName: ''; property int toasts: 0\n"
                  "  onSinkChanged: { if (!sink?.ready) return; const n = sink.description || sink.name || 'Unknown device';\n"
                  "    if (previousSinkName && previousSinkName !== n) toasts++; previousSinkName = n }\n"
                  "  Component.onCompleted: previousSinkName = sink?.description || sink?.name || 'Unknown device' }",
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        QTRY_VERIFY_WITH_TIMEOUT(AudioBackend::instance()->ready(), 3000);
        QTRY_VERIFY(AudioBackend::instance()->defaultSink()->ready());
        QVERIFY(o->property("sink").value<PwNode *>() == AudioBackend::instance()->defaultSink());
        QCOMPARE(o->property("toasts").toInt(), 0);
    }

    // Core Audio fora do ar na partida: o instantâneo indisponível não conta como "primeiro
    // estado"; o real que vem depois entra calado (sem toast de troca de dispositivo).
    void unavailableFirstSnapshotIsNotInitialState()
    {
        AudioSnapshot s = fixture();
        s.available = false;
        FakeAudioSystem *f = install(s);
        // Volta durante o aquecimento: o warmUp espera por ele.
        QTimer::singleShot(100, this, [f] { f->setAvailable(true); });
        AudioBackend::warmUp();
        QVERIFY(AudioBackend::instance()->defaultSink());

        // Volta só depois do QML carregado.
        f = install(s);
        QTest::ignoreMessage(QtWarningMsg, "[Pipewire] áudio sem instantâneo em 500 ms; o QML começa sem dispositivos");
        AudioBackend::warmUp();
        QVERIFY(AudioBackend::instance()->ready());
        QVERIFY(!AudioBackend::instance()->defaultSink());
        QQmlEngine engine;
        QQmlComponent c(&engine);
        c.setData("import QtQml\nimport Quickshell.Services.Pipewire\n"
                  "QtObject { readonly property PwNode sink: Pipewire.defaultAudioSink\n"
                  "  property string previousSinkName: ''; property int toasts: 0\n"
                  "  onSinkChanged: { if (!sink?.ready) return; const n = sink.description || sink.name || 'Unknown device';\n"
                  "    if (previousSinkName && previousSinkName !== n) toasts++; previousSinkName = n }\n"
                  "  Component.onCompleted: previousSinkName = sink?.description || sink?.name || 'Unknown device' }",
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        QVERIFY2(o, qPrintable(c.errorString()));
        f->setAvailable(true);
        QTRY_VERIFY(AudioBackend::instance()->defaultSink());
        QTRY_VERIFY(AudioBackend::instance()->defaultSink()->ready());
        QCOMPARE(o->property("toasts").toInt(), 0);
    }

    void writeToRemovedNodeIgnored()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        QPointer<PwNode> old = node("hp");
        AudioSnapshot s = f->state;
        s.devices.removeAt(1); // hp
        // Grava logo depois do instantâneo, com o nó fora do modelo mas ainda vivo (à espera
        // do deleteLater), como um handler QML que ainda o segura.
        bool wasAlive = false;
        QMetaObject::Connection conn = connect(AudioBackend::instance(), &AudioBackend::snapshotApplied, this, [&] {
            wasAlive = !old.isNull();
            if (old) {
                old->audio()->setVolume(0.35); // != 0.3 do fixture: chega ao backend
                old->audio()->setMuted(true);
            }
        });
        // Pedido descartado = um aviso por tipo (o segundo, igual, fica quieto).
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("^\\[Pipewire\\] volume descartado: nó fora do modelo")));
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("^\\[Pipewire\\] mudo descartado: nó fora do modelo")));
        f->emitExternal(s);
        QTRY_VERIFY(old.isNull());
        disconnect(conn);
        QVERIFY(wasAlive);
        QVERIFY(f->calls.isEmpty());
    }

    void writeDroppedWarnsOnlyOnce()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        PwNode *orphan = new PwNode(AudioBackend::instance(), 999, true, false, QStringLiteral("nada"));
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("^\\[Pipewire\\] volume descartado: nó fora do modelo")));
        orphan->audio()->setVolume(0.3);
        orphan->audio()->setVolume(0.4); // mesmo motivo: sem segundo aviso (falharia o teste)
        QVERIFY(f->calls.isEmpty());
        delete orphan;
    }

    void traceLogsSnapshotAndWrites()
    {
        qputenv("TAMASHI2_AUDIO_TRACE", "1");
        FakeAudioSystem *f = install(fixture());
        QTest::ignoreMessage(QtInfoMsg, QRegularExpression(QStringLiteral(
                                            "^\\[Pipewire\\] trace: instantâneo disponível=1 .*sink=spk vol=0\\.50 .*pronto=1")));
        QVERIFY(waitReady());
        QTest::ignoreMessage(QtInfoMsg, QRegularExpression(QStringLiteral(
                                            "^\\[Pipewire\\] trace: QML gravou volume 0\\.42 em spk")));
        QTest::ignoreMessage(QtInfoMsg, QRegularExpression(QStringLiteral(
                                            "^\\[Pipewire\\] trace: pedido volume spk 0\\.42")));
        QTest::ignoreMessage(QtInfoMsg, QRegularExpression(QStringLiteral(
                                            "^\\[Pipewire\\] trace: instantâneo .*sink=spk vol=0\\.42")));
        runQml("Pipewire.defaultAudioSink.audio.volume = 0.42");
        QTRY_COMPARE(f->state.devices[0].volume, 0.42f);
        QSignalSpy applied(AudioBackend::instance(), &AudioBackend::snapshotApplied);
        QTRY_VERIFY(applied.size() >= 1);
        qunsetenv("TAMASHI2_AUDIO_TRACE");
    }

    void oneValuesChangedPerSnapshot()
    {
        FakeAudioSystem *f = install(fixture());
        QVERIFY(waitReady());
        PwNode *spk = node("spk");
        QSignalSpy values(AudioBackend::instance()->nodes(), &ObjectModel::valuesChanged);
        QSignalSpy applied(AudioBackend::instance(), &AudioBackend::snapshotApplied);
        AudioSnapshot s = f->state;
        s.devices.removeAt(1); // hp sai
        AudioStream st;
        st.key = QStringLiteral("s2");
        st.appName = QStringLiteral("Discord");
        s.streams << st; // s2 entra
        AudioStream st3 = st;
        st3.key = QStringLiteral("s3");
        s.streams << st3; // s3 entra
        f->emitExternal(s);
        QTRY_COMPARE(applied.size(), 1);
        QCOMPARE(values.size(), 1);
        QCOMPARE(AudioBackend::instance()->nodes()->values().size(), 5);
        QCOMPARE(node("spk"), spk);
        f->emitExternal(s); // nada mudou na lista
        QTRY_COMPARE(applied.size(), 2);
        QCOMPARE(values.size(), 1);
    }

private:
    static AudioSnapshot fixture()
    {
        auto dev = [](const char *id, const char *desc, bool sink, float vol) {
            AudioDevice d;
            d.id = QString::fromUtf8(id);
            d.description = QString::fromUtf8(desc);
            d.nickname = d.description;
            d.isSink = sink;
            d.volume = vol;
            return d;
        };
        AudioSnapshot s;
        s.devices << dev("spk", "Alto-falantes", true, 0.5f) << dev("hp", "Fones", true, 0.3f)
                  << dev("mic", "Microfone", false, 0.7f);
        AudioStream st;
        st.key = QStringLiteral("s1");
        st.pid = 42;
        st.appName = QStringLiteral("Spotify");
        st.exePath = QStringLiteral("C:/S/Spotify.exe");
        st.volume = 0.3f;
        s.streams << st;
        s.defaultSink = QStringLiteral("spk");
        s.defaultSource = QStringLiteral("mic");
        s.canSetDefault = true;
        return s;
    }

    static FakeAudioSystem *install(const AudioSnapshot &s)
    {
        auto f = std::make_unique<FakeAudioSystem>();
        f->state = s;
        FakeAudioSystem *p = f.get();
        AudioBackend::setSystemForTest(std::move(f));
        AudioBackend::instance();
        return p;
    }

    static bool waitReady()
    {
        return QTest::qWaitFor([] { return AudioBackend::instance()->ready(); }, 2000);
    }

    static PwNode *node(const char *name)
    {
        for (QObject *o : AudioBackend::instance()->nodes()->values()) {
            auto *n = qobject_cast<PwNode *>(o);
            if (n && !n->isStream() && n->name() == QLatin1String(name))
                return n;
        }
        return nullptr;
    }

    static PwNode *streamNode()
    {
        for (QObject *o : AudioBackend::instance()->nodes()->values()) {
            auto *n = qobject_cast<PwNode *>(o);
            if (n && n->isStream())
                return n;
        }
        return nullptr;
    }

    // Corpo de função JS com `import Quickshell.Services.Pipewire`; devolve o return.
    QVariant runQml(const QString &body)
    {
        if (!m_engine)
            m_engine = std::make_unique<QQmlEngine>();
        QQmlComponent c(m_engine.get());
        c.setData(QStringLiteral("import QtQml\nimport Quickshell.Services.Pipewire\n"
                                 "QtObject { function run() { %1 } }").arg(body).toUtf8(),
                  QUrl());
        std::unique_ptr<QObject> o(c.create());
        if (!o) {
            qWarning().noquote() << c.errorString();
            return {};
        }
        QVariant ret;
        QMetaObject::invokeMethod(o.get(), "run", Q_RETURN_ARG(QVariant, ret));
        return ret;
    }

    std::unique_ptr<QQmlEngine> m_engine;
};

QTEST_MAIN(TstAudio)
#include "tst_audio.moc"
