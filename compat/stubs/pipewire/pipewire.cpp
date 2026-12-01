#include "pipewire.h"

#include "audiobackend.h"
#include "audiosystem.h"

#include <QQmlEngine>

#include <algorithm>

// ---- PwNodeAudio ------------------------------------------------------------

PwNodeAudio::PwNodeAudio(AudioBackend *backend, PwNode *node)
    : QObject(node)
    , m_backend(backend)
    , m_node(node)
{
    for (Hold *h : {&m_volHold, &m_muteHold}) {
        h->timer.setSingleShot(true);
        h->timer.setInterval(AudioBackend::kLocalHoldMs);
        connect(&h->timer, &QTimer::timeout, this, [this, h] { holdExpired(*h); });
    }
}

void PwNodeAudio::setLocalVolume(float v)
{
    if (v == m_volume)
        return;
    m_volume = v;
    emit volumeChanged();
    emit volumesChanged();
}

void PwNodeAudio::setLocalMuted(bool m)
{
    if (m == m_muted)
        return;
    m_muted = m;
    emit mutedChanged();
}

void PwNodeAudio::setVolume(qreal v)
{
    const float c = clampVolume(v);
    if (audioTraceEnabled())
        qInfo("[Pipewire] trace: QML gravou volume %.2f em %s (atual %.2f%s)", double(c),
              qPrintable(m_node->systemKey()), double(m_volume), c == m_volume ? ", igual: nada a pedir" : "");
    if (c == m_volume)
        return;
    setLocalVolume(c);
    m_volHold.pending = true;
    m_volHold.seenSnapshot = false;
    m_volHold.timer.start();
    m_backend->writeVolume(this, c);
}

void PwNodeAudio::setMuted(bool m)
{
    if (audioTraceEnabled())
        qInfo("[Pipewire] trace: QML gravou mudo %d em %s (atual %d)", int(m), qPrintable(m_node->systemKey()),
              int(m_muted));
    if (m == m_muted)
        return;
    setLocalMuted(m);
    m_muteHold.pending = true;
    m_muteHold.seenSnapshot = false;
    m_muteHold.timer.start();
    m_backend->writeMuted(this, m);
}

void PwNodeAudio::setVolumes(const QList<qreal> &v)
{
    if (v.isEmpty())
        return;
    setVolume(*std::max_element(v.begin(), v.end()));
}

void PwNodeAudio::holdExpired(Hold &h)
{
    // Ao fim da janela vale o último instantâneo, mas só se chegou algum depois do pedido
    // (driver lento: o valor local fica até a resposta, sem voltar ao antigo).
    if (!h.seenSnapshot)
        return;
    h.pending = false;
    if (&h == &m_volHold)
        setLocalVolume(m_sysVolume);
    else
        setLocalMuted(m_sysMuted);
}

void PwNodeAudio::applySystem(float volume, bool muted, int channels)
{
    m_sysVolume = volume;
    m_sysMuted = muted;
    const int ch = std::max(channels, 1);
    if (ch != m_channels) {
        m_channels = ch;
        emit channelsChanged();
        emit volumesChanged();
    }
    for (Hold *h : {&m_volHold, &m_muteHold}) {
        if (!h->pending)
            continue;
        h->seenSnapshot = true;
        if (!h->timer.isActive())
            h->pending = false; // a janela já tinha acabado: vale este
    }
    if (!m_volHold.pending)
        setLocalVolume(volume);
    if (!m_muteHold.pending)
        setLocalMuted(muted);
}

// ---- PwNode -----------------------------------------------------------------

PwNode::PwNode(AudioBackend *backend, int id, bool isSink, bool isStream, const QString &key)
    : QObject(backend)
    , m_id(id)
    , m_isSink(isSink)
    , m_isStream(isStream)
    , m_key(key)
    , m_audio(new PwNodeAudio(backend, this))
{
    QQmlEngine::setObjectOwnership(this, QQmlEngine::CppOwnership);
    QQmlEngine::setObjectOwnership(m_audio, QQmlEngine::CppOwnership);
}

void PwNode::setInfo(const QString &name, const QString &description, const QString &nickname,
                     const QVariantMap &properties)
{
    if (name == m_name && description == m_description && nickname == m_nickname && properties == m_properties)
        return;
    m_name = name;
    m_description = description;
    m_nickname = nickname;
    m_properties = properties;
    emit infoChanged();
}

// ---- Pipewire ---------------------------------------------------------------

Pipewire::Pipewire(AudioBackend *backend)
    : m_backend(backend)
    , m_links(new ObjectModel(this))
    , m_linkGroups(new ObjectModel(this))
    , m_lastSink(backend->defaultSink())
    , m_lastSource(backend->defaultSource())
{
    connect(backend, &AudioBackend::defaultsChanged, this, &Pipewire::defaultsChanged);
    connect(backend, &AudioBackend::readyChanged, this, &Pipewire::readyChanged);
}

Pipewire *Pipewire::create(QQmlEngine *, QJSEngine *)
{
    AudioBackend *b = AudioBackend::instance();
    b->markObserved();
    return new Pipewire(b);
}

ObjectModel *Pipewire::nodes() const
{
    return m_backend->nodes();
}

PwNode *Pipewire::defaultAudioSink() const
{
    return m_backend->defaultSink();
}

PwNode *Pipewire::defaultAudioSource() const
{
    return m_backend->defaultSource();
}

bool Pipewire::ready() const
{
    return m_backend->ready();
}

void Pipewire::defaultsChanged()
{
    if (m_lastSink != m_backend->defaultSink()) {
        m_lastSink = m_backend->defaultSink();
        emit defaultAudioSinkChanged();
    }
    if (m_lastSource != m_backend->defaultSource()) {
        m_lastSource = m_backend->defaultSource();
        emit defaultAudioSourceChanged();
    }
}

void Pipewire::setPreferredDefaultAudioSink(PwNode *node)
{
    if (!node || node->isStream() || !node->isSink())
        return;
    if (m_preferredSink != node) {
        m_preferredSink = node;
        emit preferredDefaultAudioSinkChanged();
    }
    m_backend->requestDefault(node);
}

void Pipewire::setPreferredDefaultAudioSource(PwNode *node)
{
    if (!node || node->isStream() || node->isSink())
        return;
    if (m_preferredSource != node) {
        m_preferredSource = node;
        emit preferredDefaultAudioSourceChanged();
    }
    m_backend->requestDefault(node);
}
