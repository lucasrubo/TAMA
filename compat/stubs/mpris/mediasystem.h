#pragma once

// Mídia do Windows (SMTC) atrás de uma interface (como o IAudioSystem): o backend do Mpris
// só fala com IMediaSystem, então os testes usam o FakeMediaSystem (mediasystem_fake.h) e
// nunca leem nem controlam sessões de mídia reais.
//
// IMediaSystem::create():
//  - sem TAMASHI2_SYSTEM e fora de teste: a versão real (mediasystem_win.cpp: C++/WinRT
//    GlobalSystemMediaTransportControlsSessionManager numa thread própria, apartamento MTA);
//  - com TAMASHI2_SYSTEM (v2::sys::usingFakeSystem()): o falso, com o estado de
//    TAMASHI2_FAKE_MEDIA=<json> (mediaSnapshotFromJson);
//  - processo de teste (TAMASHI2_TESTING, posta pelo CMake em todo teste, ou depois de
//    markMediaTestProcess): o falso. Nenhum processo de teste constrói o real
//    (realMediaSystemsCreated() == 0).

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QSet>
#include <QString>
#include <QtGlobal>

#include <exception>
#include <functional>
#include <memory>
#include <mutex>

struct MediaSession
{
    QString key;      // sessionKey(aumid, ordinal)
    QString aumid;    // SourceAppUserModelId
    QString identity; // nome de exibição do app (identityFromAumid como último recurso)
    QString title, artist, album, albumArtist;
    int playbackState = 0; // MprisPlaybackState: 0 Stopped, 1 Playing, 2 Paused
    bool canPlay = false, canPause = false, canToggle = false, canNext = false, canPrevious = false,
         canStop = false, canSeek = false;
    int loopState = 0; // MprisLoopState: 0 None, 1 Track, 2 Playlist
    bool loopSupported = false;
    bool shuffle = false;
    bool shuffleSupported = false;
    double rate = 1;
    double positionSec = 0;
    double lengthSec = 0;   // EndTime - StartTime; 0 = sem duração (live)
    qint64 positionAtMs = 0; // epoch ms em que positionSec valia
    QString trackKey;        // mediaTrackKey(title, artist, album)
    // Capa neste instantâneo: Keep = mantém a que o consumidor tem; Set = capa nova em
    // artBytes/artMime (faixa nova, ou miniatura que chegou atrasada); Cleared = faixa nova
    // sem miniatura utilizável (sem capa, não a da faixa anterior).
    enum class ArtState { Keep, Set, Cleared };
    ArtState artState = ArtState::Keep;
    QByteArray artBytes; // só com artState Set
    QString artMime;
};

struct MediaSnapshot
{
    QList<MediaSession> sessions;
    QString currentKey; // sessão de GetCurrentSession(); vazio = nenhuma
    // Falso quando o SMTC não respondeu (RequestAsync falhou, gerenciador caiu, thread
    // presa): a lista pode estar vazia sem ser "nenhum player".
    bool available = true;
};

enum class MediaCommand { Play, Pause, Toggle, Stop, Next, Previous, SeekTo, SetLoop, SetShuffle, SetRate };

// Teto de sessões num instantâneo (e de sessões com handlers registrados).
constexpr int kMaxMediaSessions = 64;
// Teto de capas guardadas em mediaArtDir() (as mais novas ficam): em número e em bytes.
constexpr int kMaxMediaArtFiles = 64;
constexpr qint64 kMaxMediaArtBytes = 64ll * 1024 * 1024;

// "<aumid>#<n>", n = ordem (a partir de 0) entre as sessões do mesmo AUMID em GetSessions().
QString sessionKey(const QString &aumid, int ordinal);
// title \x1f artist \x1f album.
QString mediaTrackKey(const QString &title, const QString &artist, const QString &album);
// "Spotify.exe" → "Spotify"; "Pacote_hash!App" → "App"; outro → ele mesmo. O real tenta
// antes o nome de exibição de shell:AppsFolder\<aumid>.
QString identityFromAumid(const QString &aumid);
// Tocando: pos + (now - at)/1000 * rate, limitado a [0, length] se length > 0; senão pos.
double extrapolatedPosition(double pos, qint64 atMs, qint64 nowMs, double rate, bool playing, double length);
// GlobalSystemMediaTransportControlsSessionPlaybackStatus → MprisPlaybackState
// (Playing 4 → 1, Paused 5 → 2, resto → 0).
int playbackFromSmtc(int status);
// TAMASHI2_MEDIA_ART_DIR, ou v2::stateDir() + "/media-art".
QString mediaArtDir();
// Grava a capa em <dir>/<sha1 hex>.<png|jpg|bmp|webp pelo mime, padrão jpg> se ainda não
// existe (se existe, só renova a data), poda (pruneMediaArt com kMaxMediaArtFiles e
// kMaxMediaArtBytes, protegendo inUse e o próprio arquivo) e devolve o caminho. Bytes vazios
// (ou falha ao gravar) → vazio.
// Caminho em que storeMediaArt grava (ou gravou) esses bytes; vazio se bytes/dir vazios.
QString mediaArtPath(const QByteArray &bytes, const QString &mime, const QString &dir);
QString storeMediaArt(const QByteArray &bytes, const QString &mime, const QString &dir,
                      const QSet<QString> &inUse = {});
// Apaga as capas mais velhas não referenciadas até caber em maxFiles arquivos e maxBytes
// bytes. Arquivos em `keep` (capas de players vivos) nunca são apagados e contam no total.
void pruneMediaArt(const QString &dir, const QSet<QString> &keep, int maxFiles, qint64 maxBytes);

// Quando ler a miniatura (puro; o real o usa na thread do WinRT). Faixa nova = ler já; sem
// miniatura utilizável = Cleared e novas leituras ~1,5 s, 4 s e 9 s depois da troca (alguns
// players publicam a capa depois do título); para quando achou ou a faixa mudou.
class MediaArtTracker
{
public:
    // Ler a miniatura agora? (faixa nova ou releitura vencida; uma releitura sai da fila)
    bool shouldRead(const QString &key, const QString &trackKey, qint64 nowMs);
    // Resultado da leitura pedida por shouldRead → artState a enviar.
    MediaSession::ArtState result(const QString &key, const QString &trackKey, bool found, qint64 nowMs);
    // A leitura não deu (propriedades estouraram): descarta a releitura vencida desta chave,
    // sem mudar a faixa (o laço não fica relendo sem parar).
    void skipDue(const QString &key, qint64 nowMs);
    // Esquece as chaves que não estão em `keys` (sessões fechadas).
    void retain(const QSet<QString> &keys);
    void clear() { m_entries.clear(); }
    // Próxima releitura (epoch/tick ms do relógio usado); 0 = nenhuma.
    qint64 nextDueMs() const;

private:
    struct Entry
    {
        QString trackKey;
        QList<qint64> due;
        bool fresh = false; // leitura da troca de faixa ainda sem resultado
    };
    QHash<QString, Entry> m_entries;
};

// Comandos pendentes para a thread do WinRT. SeekTo, SetLoop, SetShuffle e SetRate com a
// mesma chave substituem o anterior mantendo a posição (arrastar a barra = um seek por
// lote); os outros (Next, Toggle, ...) entram sempre. Segura para várias threads.
class MediaCommandQueue
{
public:
    struct Job
    {
        QString key;
        MediaCommand command = MediaCommand::Toggle;
        double value = 0;
    };

    void push(const QString &key, MediaCommand command, double value);
    QList<Job> takeAll();

private:
    std::mutex m_mu;
    QList<Job> m_jobs;
};

// Saúde da conexão com o SMTC (pura; o real a usa na thread do WinRT). HRESULT como long.
// Erro de servidor morto (RPC_E_DISCONNECTED, HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE),
// RPC_E_SERVER_DIED, RPC_E_SERVER_DIED_DNE): soltar o gerenciador e reconectar.
bool isDeadMediaBackendError(long hr);

class MediaHealth
{
public:
    enum Action { Ok, Retry, Reset };
    static constexpr int kMaxFailures = 3;
    // Sucesso zera; erro morto ou kMaxFailures falhas seguidas = Reset; outra = Retry.
    Action record(long hr);
    int failures() const { return m_failures; }

private:
    int m_failures = 0;
};

// Um lote da thread do WinRT: roda os passos em ordem (comandos, depois leitura); o primeiro
// que lança para o lote e o erro (errorCode traduz a exceção; o real usa o HRESULT do
// winrt::hresult_error) volta como HRESULT para o MediaHealth. Nenhuma exceção escapa: um
// servidor morto no meio de um comando vira Reset/reconexão, não o fim da thread.
long runMediaBatch(const QList<std::function<void()>> &steps,
                   const std::function<long(std::exception_ptr)> &errorCode);

// Vigia da thread principal: lote começado em busySinceMs (0 = ociosa) há limitMs ou mais.
bool mediaStalled(qint64 busySinceMs, qint64 nowMs, qint64 limitMs);

class IMediaSystem
{
public:
    using Listener = std::function<void(MediaSnapshot)>;

    virtual ~IMediaSystem() = default;

    // Chamado na thread principal com um instantâneo completo a cada mudança.
    virtual void setListener(Listener listener) = 0;
    // Só enfileiram e voltam. Comando para chave que não existe mais é ignorado.
    virtual void requestRefresh() = 0;
    virtual void command(const QString &key, MediaCommand c, double value = 0) = 0;

    static std::unique_ptr<IMediaSystem> create();
};

std::unique_ptr<IMediaSystem> createWinMediaSystem();

// shared_ptr cujo objeto sempre morre na thread principal (mesmo padrão do IAudioSystem).
std::shared_ptr<IMediaSystem> shareOnMainThread(std::unique_ptr<IMediaSystem> sys);

// JSON de TAMASHI2_FAKE_MEDIA → instantâneo: {currentKey, available (padrão true),
// sessions:[{chaves do MediaSession sem artBytes, artFile opcional lido do disco}]}.
// Sessão sem key é descartada; identity vazia = identityFromAumid; trackKey calculado.
MediaSnapshot mediaSnapshotFromJson(const QByteArray &json);

// Daqui em diante create() sempre devolve o falso.
void markMediaTestProcess();

// Quantas vezes este processo construiu o IMediaSystem real (os testes conferem 0).
int realMediaSystemsCreated();
