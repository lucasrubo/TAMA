#pragma once

// Tipos QML do Quickshell.Services.Mpris (compat) sobre o MediaBackend: singleton `Mpris` e
// `MprisPlayer` (um por sessão de mídia do Windows). Os players são do MediaBackend (um por
// processo); o singleton de cada engine só o embrulha. Os enums MprisPlaybackState e
// MprisLoopState continuam em QML.

#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include "core/models.h"
#include "mediasystem.h"

class MediaBackend;
class QJSEngine;
class QQmlEngine;

class MprisPlayer : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("MprisPlayer vem do Mpris.players")
    Q_PROPERTY(bool canControl READ canControl CONSTANT)
    Q_PROPERTY(bool canPlay READ canPlay NOTIFY capsChanged)
    Q_PROPERTY(bool canPause READ canPause NOTIFY capsChanged)
    Q_PROPERTY(bool canTogglePlaying READ canTogglePlaying NOTIFY capsChanged)
    Q_PROPERTY(bool canSeek READ canSeek NOTIFY capsChanged)
    Q_PROPERTY(bool canGoNext READ canGoNext NOTIFY capsChanged)
    Q_PROPERTY(bool canGoPrevious READ canGoPrevious NOTIFY capsChanged)
    Q_PROPERTY(bool canQuit READ falseValue CONSTANT)
    Q_PROPERTY(bool canRaise READ falseValue CONSTANT)
    Q_PROPERTY(bool canSetFullscreen READ falseValue CONSTANT)
    Q_PROPERTY(QString identity READ identity NOTIFY identityChanged)
    Q_PROPERTY(QString desktopEntry READ desktopEntry NOTIFY desktopEntryChanged)
    Q_PROPERTY(QString dbusName READ dbusName CONSTANT)
    Q_PROPERTY(QString uniqueId READ uniqueId CONSTANT)
    Q_PROPERTY(qreal position READ position WRITE setPosition NOTIFY positionChanged)
    Q_PROPERTY(bool positionSupported READ positionSupported NOTIFY positionSupportedChanged)
    Q_PROPERTY(qreal length READ length NOTIFY lengthChanged)
    Q_PROPERTY(bool lengthSupported READ lengthSupported NOTIFY lengthChanged)
    Q_PROPERTY(qreal volume READ volume WRITE setVolume NOTIFY volumeChanged)
    Q_PROPERTY(bool volumeSupported READ falseValue CONSTANT)
    Q_PROPERTY(QVariantMap metadata READ metadata NOTIFY metadataChanged)
    Q_PROPERTY(QString trackTitle READ trackTitle NOTIFY trackTitleChanged)
    Q_PROPERTY(QString trackArtist READ trackArtist NOTIFY trackArtistChanged)
    Q_PROPERTY(QString trackAlbum READ trackAlbum NOTIFY trackAlbumChanged)
    Q_PROPERTY(QString trackAlbumArtist READ trackAlbumArtist NOTIFY trackAlbumArtistChanged)
    Q_PROPERTY(QString trackArtUrl READ trackArtUrl NOTIFY trackArtUrlChanged)
    Q_PROPERTY(int playbackState READ playbackState WRITE setPlaybackState NOTIFY playbackStateChanged)
    Q_PROPERTY(bool isPlaying READ isPlaying WRITE setPlaying NOTIFY isPlayingChanged)
    Q_PROPERTY(int loopState READ loopState WRITE setLoopState NOTIFY loopStateChanged)
    Q_PROPERTY(bool loopSupported READ loopSupported NOTIFY loopSupportedChanged)
    Q_PROPERTY(qreal rate READ rate WRITE setRate NOTIFY rateChanged)
    Q_PROPERTY(qreal minRate READ oneValue CONSTANT)
    Q_PROPERTY(qreal maxRate READ oneValue CONSTANT)
    Q_PROPERTY(bool shuffle READ shuffle WRITE setShuffle NOTIFY shuffleChanged)
    Q_PROPERTY(bool shuffleSupported READ shuffleSupported NOTIFY shuffleSupportedChanged)
    Q_PROPERTY(bool fullscreen READ fullscreen WRITE setFullscreen NOTIFY fullscreenChanged)
    Q_PROPERTY(QStringList supportedUriSchemes READ emptyList CONSTANT)
    Q_PROPERTY(QStringList supportedMimeTypes READ emptyList CONSTANT)

public:
    MprisPlayer(MediaBackend *backend, const QString &key);

    bool canControl() const { return true; }
    bool canPlay() const { return m_s.canPlay; }
    bool canPause() const { return m_s.canPause; }
    bool canTogglePlaying() const { return m_s.canToggle || m_s.canPlay || m_s.canPause; }
    bool canSeek() const { return m_s.canSeek; }
    bool canGoNext() const { return m_s.canNext; }
    bool canGoPrevious() const { return m_s.canPrevious; }
    bool falseValue() const { return false; }
    qreal oneValue() const { return 1; }
    QStringList emptyList() const { return {}; }
    QString identity() const { return m_s.identity; }
    QString desktopEntry() const { return m_s.aumid; }
    QString dbusName() const { return QString(); }
    QString uniqueId() const { return m_key; }
    qreal position() const;
    void setPosition(qreal v);
    bool positionSupported() const { return m_s.canSeek || m_s.lengthSec > 0; }
    qreal length() const { return m_s.lengthSec; }
    bool lengthSupported() const { return m_s.lengthSec > 0; }
    qreal volume() const { return 0; }
    void setVolume(qreal) {}
    QVariantMap metadata() const;
    QString trackTitle() const { return m_s.title; }
    QString trackArtist() const { return m_s.artist; }
    QString trackAlbum() const { return m_s.album; }
    QString trackAlbumArtist() const { return m_s.albumArtist; }
    QString trackArtUrl() const { return m_artUrl; }
    int playbackState() const { return m_s.playbackState; }
    void setPlaybackState(int s);
    bool isPlaying() const { return m_s.playbackState == 1; }
    void setPlaying(bool p);
    int loopState() const { return m_s.loopState; }
    void setLoopState(int s);
    bool loopSupported() const { return m_s.loopSupported; }
    qreal rate() const { return m_s.rate; }
    void setRate(qreal r);
    bool shuffle() const { return m_s.shuffle; }
    void setShuffle(bool s);
    bool shuffleSupported() const { return m_s.shuffleSupported; }
    bool fullscreen() const { return false; }
    void setFullscreen(bool) {}

    Q_INVOKABLE void play();
    Q_INVOKABLE void pause();
    Q_INVOKABLE void togglePlaying();
    Q_INVOKABLE void stop();
    Q_INVOKABLE void next();
    Q_INVOKABLE void previous();
    Q_INVOKABLE void seek(qreal offset);
    Q_INVOKABLE void raise();
    Q_INVOKABLE void quit();
    Q_INVOKABLE void openUri(const QString &uri);

    // Pelo MediaBackend.
    QString key() const { return m_key; }
    QString trackKey() const { return m_s.trackKey; }
    QString artPath() const { return m_artPath; }
    // Aplica a sessão (trackKey já preenchido), emitindo só o que mudou (sem trackChanged).
    void apply(const MediaSession &s);
    // Capa local (caminho em mediaArtDir(); vazio = sem capa).
    void setArt(const QString &path);

signals:
    void capsChanged();
    void identityChanged();
    void desktopEntryChanged();
    void positionChanged();
    void positionSupportedChanged();
    void lengthChanged();
    void volumeChanged();
    void metadataChanged();
    void trackTitleChanged();
    void trackArtistChanged();
    void trackAlbumChanged();
    void trackAlbumArtistChanged();
    void trackArtUrlChanged();
    void playbackStateChanged();
    void isPlayingChanged();
    void loopStateChanged();
    void loopSupportedChanged();
    void rateChanged();
    void shuffleChanged();
    void shuffleSupportedChanged();
    void fullscreenChanged();
    void trackChanged();
    void postTrackChanged();

private:
    bool seekable() const { return m_s.canSeek && m_s.lengthSec > 0; }
    void seekTo(double sec);

    MediaBackend *m_backend;
    QString m_key;
    MediaSession m_s; // sem artBytes
    QString m_artPath;
    QString m_artUrl;
};

class Mpris : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(ObjectModel *players READ players CONSTANT)

public:
    // Sem construtor padrão de propósito: o QML usa create(), que embrulha a instância do
    // processo (MediaBackend::instance()).
    explicit Mpris(MediaBackend *backend);
    static Mpris *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    ObjectModel *players() const;

private:
    MediaBackend *m_backend;
};
