#include "audiobackend.h"

#include "core/models.h"
#include "pipewire.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QMutex>
#include <QSet>

AudioBackend *AudioBackend::s_instance = nullptr;

namespace {
QMutex g_testMu;
std::unique_ptr<IAudioSystem> g_testSystem; // usado pela próxima instância construída

QString deviceKey(const QString &id)
{
    return QStringLiteral("d:") + id;
}
QString streamKey(const QString &key)
{
    return QStringLiteral("s:") + key;
}
} // namespace

AudioBackend::AudioBackend(std::unique_ptr<IAudioSystem> sys)
    : QObject(QCoreApplication::instance())
    , m_nodes(new ObjectModel(this))
{
    m_hung.setSingleShot(true);
    m_hung.setInterval(kHungMs);
    connect(&m_hung, &QTimer::timeout, this, [this] {
        if (m_warnedHung)
            return;
        m_warnedHung = true;
        qWarning("[Pipewire] sistema de áudio sem resposta");
    });
    attach(std::move(sys));
}

AudioBackend::~AudioBackend()
{
    if (m_sys)
        m_sys->setListener({});
    if (s_instance == this)
        s_instance = nullptr;
}

AudioBackend *AudioBackend::instance()
{
    if (!s_instance) {
        std::unique_ptr<IAudioSystem> sys;
        {
            QMutexLocker l(&g_testMu);
            sys = std::move(g_testSystem);
        }
        if (!sys)
            sys = IAudioSystem::create();
        s_instance = new AudioBackend(std::move(sys));
    }
    return s_instance;
}

void AudioBackend::warmUp()
{
    // O sistema real entrega o instantâneo por fila na thread principal, e o engine.load
    // roda sem laço: espera aqui (com teto) para o QML já nascer com o estado certo.
    // Espera o primeiro instantâneo COM dados (um indisponível não conta: o QML nasceria sem
    // dispositivos e o real, chegando depois, pareceria troca de dispositivo).
    AudioBackend *b = instance();
    if (b->m_hadData)
        return;
    QElapsedTimer t;
    t.start();
    QEventLoop loop;
    bool ours = false; // o laço saiu por nós (dados/teto), não por um QCoreApplication::exit
    connect(b, &AudioBackend::snapshotApplied, &loop, [&] {
        if (b->m_hadData) {
            ours = true;
            loop.exit(0);
        }
    });
    QTimer::singleShot(kWarmUpMs, &loop, [&] {
        ours = true;
        loop.exit(0);
    });
    int code = loop.exec(QEventLoop::ExcludeUserInputEvents);
    if (code < 0) // exit() pedido antes da espera: o exec() volta -1 sem rodar
        code = 0;
    if (!ours) {
        // quit()/exit() chegou durante a espera: ele encerrou este laço, mas o exec() principal
        // ainda não roda e zeraria o pedido. Reenvia para quando ele rodar e volta já.
        qInfo("[Pipewire] saída pedida durante o aquecimento do áudio; reenviando");
        QTimer::singleShot(0, QCoreApplication::instance(), [code] { QCoreApplication::exit(code); });
        return;
    }
    if (b->m_hadData)
        qInfo("[Pipewire] áudio pronto em %lld ms", qlonglong(t.elapsed()));
    else
        qWarning("[Pipewire] áudio sem instantâneo em %d ms; o QML começa sem dispositivos", kWarmUpMs);
}

void AudioBackend::setSystemForTest(std::unique_ptr<IAudioSystem> sys)
{
    markAudioTestProcess();
    if (!s_instance) {
        QMutexLocker l(&g_testMu);
        g_testSystem = std::move(sys);
        return;
    }
    s_instance->attach(std::move(sys));
}

void AudioBackend::attach(std::unique_ptr<IAudioSystem> sys)
{
    if (m_sys)
        m_sys->setListener({});
    m_sys.reset();
    m_observed = false; // sistema novo (testes): o próximo QML marca de novo
    m_hadData = false;
    m_warnedDrop.clear();
    m_hung.stop();
    m_warnedHung = false;

    // Estado anterior (troca de sistema nos testes): sem nós, sem padrão, não pronto.
    const bool hadDefaults = m_defaultSink || m_defaultSource;
    m_defaultSink = nullptr;
    m_defaultSource = nullptr;
    const QList<QObject *> old = m_nodes->values();
    m_nodes->clear();
    m_byKey.clear();
    for (QObject *o : old)
        o->deleteLater();
    if (hadDefaults)
        emit defaultsChanged();
    if (m_ready) {
        m_ready = false;
        emit readyChanged();
    }

    m_sys = shareOnMainThread(std::move(sys));
    QPointer<AudioBackend> self(this);
    m_sys->setListener([self](AudioSnapshot s) {
        if (self)
            self->applySnapshot(s);
    });
    m_sys->requestRefresh();
}

void AudioBackend::applySnapshot(const AudioSnapshot &s)
{
    m_hung.stop();
    m_warnedHung = false;

    // Core Audio fora do ar: a lista pode estar vazia sem ser "nenhum dispositivo"; fica o
    // que já se sabia.
    if (s.available) {
        QList<PwNode *> order;
        QList<PwNode *> fresh;
        QSet<QString> seen;

        for (const AudioDevice &d : s.devices) {
            const QString k = deviceKey(d.id);
            if (d.id.isEmpty() || seen.contains(k))
                continue;
            seen.insert(k);
            PwNode *n = m_byKey.value(k);
            if (!n) {
                n = new PwNode(this, m_nextId++, d.isSink, false, d.id);
                fresh << n;
            }
            QVariantMap props{
                {QStringLiteral("media.class"), d.isSink ? QStringLiteral("Audio/Sink") : QStringLiteral("Audio/Source")},
                {QStringLiteral("node.name"), d.id},
                {QStringLiteral("node.description"), d.description},
                {QStringLiteral("node.nick"), d.nickname},
            };
            n->setInfo(d.id, d.description, d.nickname, props);
            n->audio()->applySystem(d.volume, d.muted, d.channels);
            order << n;
        }
        for (const AudioStream &st : s.streams) {
            const QString k = streamKey(st.key);
            if (st.key.isEmpty() || seen.contains(k))
                continue;
            seen.insert(k);
            PwNode *n = m_byKey.value(k);
            if (!n) {
                n = new PwNode(this, m_nextId++, false, true, st.key);
                fresh << n;
            }
            const QString binary = QFileInfo(st.exePath).fileName();
            const QString appName = st.appName.isEmpty() ? QStringLiteral("pid %1").arg(st.pid) : st.appName;
            const QString name = binary.isEmpty() ? appName : binary;
            QVariantMap props{
                {QStringLiteral("media.class"), QStringLiteral("Stream/Output/Audio")},
                {QStringLiteral("node.name"), name},
                {QStringLiteral("node.description"), appName},
                {QStringLiteral("application.name"), appName},
                {QStringLiteral("application.process.id"), st.pid},
                {QStringLiteral("application.process.binary"), binary},
            };
            n->setInfo(name, appName, appName, props);
            n->audio()->applySystem(st.volume, st.muted, 2);
            order << n;
        }

        // Primeiro instantâneo chegando com o QML já carregado (warmUp estourou): os nós
        // nascem com ready falso até a próxima volta do laço, para o Audio.qml não tratar a
        // chegada como troca de dispositivo (onSinkChanged sai cedo com !sink.ready: sem o
        // toast "Audio output changed").
        if (!m_hadData && m_observed) {
            for (PwNode *n : std::as_const(fresh))
                n->setReady(false);
            QList<QPointer<PwNode>> born(fresh.begin(), fresh.end());
            QTimer::singleShot(0, this, [born] {
                for (const QPointer<PwNode> &n : born)
                    if (n)
                        n->setReady(true);
            });
        }

        // Novos entram já preenchidos; o modelo troca de uma vez (um valuesChanged por
        // instantâneo). Os que sumiram saem depois de trocar o padrão e morrem adiados (o
        // QML pode estar segurando).
        for (PwNode *n : std::as_const(fresh))
            m_byKey.insert(n->isStream() ? streamKey(n->systemKey()) : deviceKey(n->systemKey()), n);
        QList<PwNode *> gone;
        for (auto it = m_byKey.begin(); it != m_byKey.end();) {
            if (seen.contains(it.key())) {
                ++it;
                continue;
            }
            gone << it.value();
            it = m_byKey.erase(it);
        }

        PwNode *sink = m_byKey.value(deviceKey(s.defaultSink));
        PwNode *source = m_byKey.value(deviceKey(s.defaultSource));
        if (sink && (!sink->isSink() || !seen.contains(deviceKey(s.defaultSink))))
            sink = nullptr;
        if (source && (source->isSink() || !seen.contains(deviceKey(s.defaultSource))))
            source = nullptr;
        if (sink != m_defaultSink || source != m_defaultSource) {
            m_defaultSink = sink;
            m_defaultSource = source;
            emit defaultsChanged();
        }

        m_nodes->setObjects(QList<QObject *>(order.begin(), order.end()));
        for (PwNode *n : std::as_const(gone))
            n->deleteLater();
        m_hadData = true;
    }

    if (!m_ready) {
        m_ready = true;
        emit readyChanged();
    }
    if (audioTraceEnabled()) {
        const PwNode *sink = m_defaultSink;
        qInfo("[Pipewire] trace: instantâneo disponível=%d dispositivos=%d apps=%d sink=%s vol=%.2f mudo=%d pronto=%d",
              int(s.available), int(s.devices.size()), int(s.streams.size()),
              sink ? qPrintable(sink->systemKey()) : "nenhum", sink ? double(sink->audio()->volume()) : 0.0,
              sink ? int(sink->audio()->muted()) : 0, sink ? int(sink->ready()) : 0);
    }
    emit snapshotApplied();
}

void AudioBackend::requestSent()
{
    if (!m_hung.isActive())
        m_hung.start();
}

bool AudioBackend::isLive(const PwNode *n) const
{
    if (!n)
        return false;
    const QString k = n->isStream() ? streamKey(n->systemKey()) : deviceKey(n->systemKey());
    return m_byKey.value(k) == n;
}

bool AudioBackend::canWrite(const char *what, const PwNode *n)
{
    const char *why = !m_sys ? "sem sistema de áudio" : !isLive(n) ? "nó fora do modelo" : nullptr;
    if (!why)
        return true;
    const QByteArray key = QByteArray(what) + '|' + why;
    if (!m_warnedDrop.contains(key)) { // um aviso por tipo e motivo (por sistema)
        m_warnedDrop.insert(key);
        qWarning("[Pipewire] %s descartado: %s (%s)", what, why, n ? qPrintable(n->systemKey()) : "nulo");
    }
    return false;
}

void AudioBackend::writeVolume(PwNodeAudio *audio, float v)
{
    PwNode *n = audio->node();
    if (!canWrite("volume", n))
        return;
    if (audioTraceEnabled())
        qInfo("[Pipewire] trace: pedido volume %s %.2f", qPrintable(n->systemKey()), double(v));
    if (n->isStream())
        m_sys->setStreamVolume(n->systemKey(), v);
    else
        m_sys->setVolume(n->systemKey(), v);
    requestSent();
}

void AudioBackend::writeMuted(PwNodeAudio *audio, bool m)
{
    PwNode *n = audio->node();
    if (!canWrite("mudo", n))
        return;
    if (audioTraceEnabled())
        qInfo("[Pipewire] trace: pedido mudo %s %d", qPrintable(n->systemKey()), int(m));
    if (n->isStream())
        m_sys->setStreamMuted(n->systemKey(), m);
    else
        m_sys->setMuted(n->systemKey(), m);
    requestSent();
}

void AudioBackend::requestDefault(PwNode *node)
{
    if (!m_sys || !node || node->isStream() || !isLive(node))
        return;
    m_sys->setDefault(node->systemKey());
    requestSent();
}
