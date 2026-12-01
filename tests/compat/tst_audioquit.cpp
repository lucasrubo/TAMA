// AudioBackend::warmUp e um quit pedido durante a espera (processo próprio: o
// QCoreApplication::exit marca a thread para sair e emite aboutToQuit, o que estragaria os
// testes seguintes do tst_audio). Só o FakeAudioSystem.
#include "audiobackend.h"
#include "audiosystem.h"
#include "audiosystem_fake.h"

#include <QElapsedTimer>
#include <QtTest>

#include <memory>

class TstAudioQuit : public QObject
{
    Q_OBJECT

private slots:
    void cleanupTestCase() { QCOMPARE(realAudioSystemsCreated(), 0); }

    void quitDuringWarmUpIsNotLost()
    {
        auto f = std::make_unique<FakeAudioSystem>();
        f->jobDelayMs = 3000; // nunca chega durante a espera
        AudioBackend::setSystemForTest(std::move(f));
        QTimer::singleShot(50, [] { QCoreApplication::exit(7); });
        QElapsedTimer t;
        t.start();
        AudioBackend::warmUp();
        QVERIFY2(t.elapsed() < 400, "warmUp não parou no quit");
        // O exec() principal começa depois: o pedido reenviado o encerra com o mesmo código.
        QTimer::singleShot(2000, [] { QCoreApplication::exit(99); }); // rede de segurança
        QCOMPARE(QCoreApplication::exec(), 7);
    }
};

QTEST_MAIN(TstAudioQuit)
#include "tst_audioquit.moc"
