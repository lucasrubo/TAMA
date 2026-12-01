#pragma once

// Tipos QML do Quickshell.Services.Pipewire (compat) sobre o AudioBackend: singleton
// `Pipewire`, `PwNode` e `PwNodeAudio`. Os nós são do AudioBackend (um por processo); o
// singleton de cada engine só o embrulha. links/linkGroups ficam sempre vazios.

#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "core/models.h"

class AudioBackend;
class PwNode;
class QJSEngine;
class QQmlEngine;

class PwNodeAudio : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("PwNodeAudio vem de um PwNode")
    Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    Q_PROPERTY(QList<int> channels READ channels NOTIFY channelsChanged)
    Q_PROPERTY(QList<qreal> volumes READ volumes WRITE setVolumes NOTIFY volumesChanged)

public:
    PwNodeAudio(AudioBackend *backend, PwNode *node);

    qreal volume() const { return m_volume; }
    bool muted() const { return m_muted; }
    QList<int> channels() const { return QList<int>(m_channels, 0); }
    QList<qreal> volumes() const { return QList<qreal>(m_channels, m_volume); }

    // Pelo QML: valor local na hora + pedido ao sistema (volume passa por clampVolume).
    void setVolume(qreal v);
    void setMuted(bool m);
    void setVolumes(const QList<qreal> &v);

    PwNode *node() const { return m_node; }

    // Valores do último instantâneo (respeitam a janela do valor local).
    void applySystem(float volume, bool muted, int channels);

signals:
    void volumeChanged();
    void mutedChanged();
    void channelsChanged();
    void volumesChanged();

private:
    // Um campo gravado pelo QML: fica com o valor local até a janela acabar e chegar um
    // instantâneo depois do pedido.
    struct Hold
    {
        QTimer timer;
        bool pending = false;
        bool seenSnapshot = false;
    };
    void setLocalVolume(float v);
    void setLocalMuted(bool m);
    void holdExpired(Hold &h);

    AudioBackend *m_backend;
    PwNode *m_node;
    float m_volume = 0;
    bool m_muted = false;
    int m_channels = 2;
    float m_sysVolume = 0;
    bool m_sysMuted = false;
    Hold m_volHold;
    Hold m_muteHold;
};

class PwNode : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("PwNode vem do Pipewire.nodes")
    Q_PROPERTY(int id READ id CONSTANT)
    Q_PROPERTY(QString name READ name NOTIFY infoChanged)
    Q_PROPERTY(QString description READ description NOTIFY infoChanged)
    Q_PROPERTY(QString nickname READ nickname NOTIFY infoChanged)
    Q_PROPERTY(bool isSink READ isSink CONSTANT)
    Q_PROPERTY(bool isStream READ isStream CONSTANT)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    Q_PROPERTY(int type READ type CONSTANT)
    Q_PROPERTY(QVariantMap properties READ properties NOTIFY infoChanged)
    Q_PROPERTY(PwNodeAudio *audio READ audio CONSTANT)

public:
    PwNode(AudioBackend *backend, int id, bool isSink, bool isStream, const QString &key);

    int id() const { return m_id; }
    QString name() const { return m_name; }
    QString description() const { return m_description; }
    QString nickname() const { return m_nickname; }
    bool isSink() const { return m_isSink; }
    bool isStream() const { return m_isStream; }
    // Falso só por uma volta do laço quando o primeiro instantâneo chega depois do QML.
    bool ready() const { return m_ready; }
    void setReady(bool r)
    {
        if (r == m_ready)
            return;
        m_ready = r;
        emit readyChanged();
    }
    int type() const { return 0; }
    QVariantMap properties() const { return m_properties; }
    PwNodeAudio *audio() const { return m_audio; }

    // AudioDevice.id (dispositivo) ou AudioStream.key (app).
    QString systemKey() const { return m_key; }
    void setInfo(const QString &name, const QString &description, const QString &nickname,
                 const QVariantMap &properties);

signals:
    void infoChanged();
    void readyChanged();

private:
    int m_id;
    bool m_isSink;
    bool m_isStream;
    bool m_ready = true;
    QString m_key;
    QString m_name;
    QString m_description;
    QString m_nickname;
    QVariantMap m_properties;
    PwNodeAudio *m_audio;
};

class Pipewire : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(ObjectModel *nodes READ nodes CONSTANT)
    Q_PROPERTY(ObjectModel *links READ links CONSTANT)
    Q_PROPERTY(ObjectModel *linkGroups READ linkGroups CONSTANT)
    Q_PROPERTY(PwNode *defaultAudioSink READ defaultAudioSink NOTIFY defaultAudioSinkChanged)
    Q_PROPERTY(PwNode *defaultAudioSource READ defaultAudioSource NOTIFY defaultAudioSourceChanged)
    Q_PROPERTY(PwNode *preferredDefaultAudioSink READ preferredDefaultAudioSink
                   WRITE setPreferredDefaultAudioSink NOTIFY preferredDefaultAudioSinkChanged)
    Q_PROPERTY(PwNode *preferredDefaultAudioSource READ preferredDefaultAudioSource
                   WRITE setPreferredDefaultAudioSource NOTIFY preferredDefaultAudioSourceChanged)
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)

public:
    // Sem construtor padrão de propósito: o QML usa create(), que embrulha a instância do
    // processo (AudioBackend::instance()).
    explicit Pipewire(AudioBackend *backend);
    static Pipewire *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    ObjectModel *nodes() const;
    ObjectModel *links() const { return m_links; }
    ObjectModel *linkGroups() const { return m_linkGroups; }
    PwNode *defaultAudioSink() const;
    PwNode *defaultAudioSource() const;
    PwNode *preferredDefaultAudioSink() const { return m_preferredSink; }
    PwNode *preferredDefaultAudioSource() const { return m_preferredSource; }
    // Nó de dispositivo do lado certo → vira o padrão; nulo/stream/lado errado → ignora.
    void setPreferredDefaultAudioSink(PwNode *node);
    void setPreferredDefaultAudioSource(PwNode *node);
    bool ready() const;

signals:
    void defaultAudioSinkChanged();
    void defaultAudioSourceChanged();
    void preferredDefaultAudioSinkChanged();
    void preferredDefaultAudioSourceChanged();
    void readyChanged();

private:
    void defaultsChanged();

    AudioBackend *m_backend;
    ObjectModel *m_links;
    ObjectModel *m_linkGroups;
    QPointer<PwNode> m_preferredSink;
    QPointer<PwNode> m_preferredSource;
    QPointer<PwNode> m_lastSink;
    QPointer<PwNode> m_lastSource;
};
