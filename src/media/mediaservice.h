#pragma once

#include <QImage>
#include <QMutex>
#include <QObject>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

// Lado Qt de media.h: o que está tocando, para a aba Mídia e a Tama.
class MediaService : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Media)
    QML_SINGLETON
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(QString title READ title NOTIFY changed)
    Q_PROPERTY(QString artist READ artist NOTIFY changed)
    Q_PROPERTY(QString app READ app NOTIFY changed)
    Q_PROPERTY(bool playing READ playing NOTIFY changed)
    Q_PROPERTY(bool canNext READ canNext NOTIFY changed)
    Q_PROPERTY(bool canPrevious READ canPrevious NOTIFY changed)
    Q_PROPERTY(bool canSeek READ canSeek NOTIFY changed)
    Q_PROPERTY(qreal durationMs READ durationMs NOTIFY changed)
    Q_PROPERTY(qreal positionMs READ positionMs NOTIFY changed)
    // Quando positionMs foi medida (epoch, ms): o QML interpola o andamento.
    Q_PROPERTY(qreal positionAtMs READ positionAtMs NOTIFY changed)
    Q_PROPERTY(QString cover READ cover NOTIFY changed)

public:
    // Criado no main (acompanha a mídia mesmo com a aba fechada, para a
    // Tama dançar) e entregue ao QML por create().
    explicit MediaService(QObject *parent);
    ~MediaService() override;

    static MediaService *instance() { return s_instance; }
    static MediaService *create(QQmlEngine *, QJSEngine *);

    bool available() const { return m_available; }
    QString title() const { return m_title; }
    QString artist() const { return m_artist; }
    QString app() const { return m_app; }
    bool playing() const { return m_playing; }
    bool canNext() const { return m_canNext; }
    bool canPrevious() const { return m_canPrevious; }
    bool canSeek() const { return m_canSeek; }
    qreal durationMs() const { return m_durationMs; }
    qreal positionMs() const { return m_positionMs; }
    qreal positionAtMs() const { return m_positionAtMs; }
    QString cover() const;

    Q_INVOKABLE void playPause();
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    // Clique ou arraste na barra de progresso.
    Q_INVOKABLE void seek(qreal positionMs);

    QImage coverImage() const;

signals:
    void changed();

private:
    static MediaService *s_instance;
    bool m_available = false;
    QString m_title;
    QString m_artist;
    QString m_app;
    bool m_playing = false;
    bool m_canNext = false;
    bool m_canPrevious = false;
    bool m_canSeek = false;
    qint64 m_seekAtMs = 0;
    qreal m_durationMs = 0;
    qreal m_positionMs = 0;
    qreal m_positionAtMs = 0;
    quint64 m_coverRevision = 0;
    mutable QMutex m_coverLock;
    QImage m_cover;
};
