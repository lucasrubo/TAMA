// IMediaSystem real: C++/WinRT GlobalSystemMediaTransportControlsSessionManager (SMTC) numa
// thread própria com apartamento WinRT MTA. A thread principal só enfileira comandos
// (MediaCommandQueue) e acorda a thread; os eventos do SMTC (que chegam em threads do sistema)
// também só acordam a thread (SetEvent). Ao acordar, a thread espera mais 100 ms (junta
// rajadas), executa os comandos, lê todas as sessões e entrega o instantâneo ao listener por
// chamada enfileirada no laço do Qt. Toda espera do WinRT é wait_for(2 s) (estourou =
// Cancel, mantém o valor anterior, aviso uma vez); ninguém espera pela thread, salvo o
// destrutor (no máximo 2 s).
//
// Sem teste automático (só o falso roda nos testes): pausaria a música do usuário.
// Técnicas copiadas (não chamadas) de src/media/media.cpp do v1 (leitura da capa).
#include "mediasystem.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QMetaObject>
#include <QSet>
#include <QTimer>

#include <windows.h>
#include <shobjidl_core.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace {

namespace wf = winrt::Windows::Foundation;
namespace wmc = winrt::Windows::Media::Control;
namespace wss = winrt::Windows::Storage::Streams;
using Manager = wmc::GlobalSystemMediaTransportControlsSessionManager;
using Session = wmc::GlobalSystemMediaTransportControlsSession;
using Props = wmc::GlobalSystemMediaTransportControlsSessionMediaProperties;

constexpr std::chrono::seconds kWinRtWait{2};
constexpr qint64 kRetryConnectMs = 10000; // RequestAsync falhou: tenta de novo a cada 10 s
constexpr qint64 kResetReconnectMs = 1000; // gerenciador caiu: primeira tentativa logo
constexpr int kProbeEveryTimeouts = 5;     // a cada 5 esperas de 2 s, confere se o SMTC vive
constexpr quint64 kMaxArtBytes = 8ull * 1024 * 1024;

qint64 tick()
{
    return qint64(GetTickCount64());
}

QString toQ(const winrt::hstring &h)
{
    return QString::fromWCharArray(h.c_str(), qsizetype(h.size()));
}

double seconds(wf::TimeSpan t)
{
    return std::chrono::duration<double>(t).count();
}

// Espera limitada de uma operação assíncrona; não terminou a tempo = Cancel.
template <typename Op>
wf::AsyncStatus bounded(const Op &op)
{
    const wf::AsyncStatus st = op.wait_for(kWinRtWait);
    if (st == wf::AsyncStatus::Started) {
        try {
            op.Cancel();
        } catch (...) {
        }
    }
    return st;
}

// Estado dividido entre a thread principal e a do WinRT (a thread e os handlers seguram um
// shared_ptr: o sistema pode morrer antes deles).
struct Shared
{
    std::mutex mu;
    IMediaSystem::Listener listener;
    // Destino das entregas (vive na thread principal, dono: WinMediaSystem). Lido e posto em
    // nullptr sob `mu`: a thread só posta com o objeto vivo, e o destrutor o zera antes de
    // apagá-lo (nada toca um qApp morrendo).
    QObject *ctx = nullptr;
    MediaCommandQueue jobs;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> appGone{false}; // destrutor do sistema ou aboutToQuit
    std::atomic<qint64> busySince{0};  // GetTickCount64 do início do lote; 0 = ociosa
    // Só na thread principal: último instantâneo entregue (sem capa) e se o vigia já o
    // reenviou como indisponível.
    MediaSnapshot last;
    bool stalled = false;

    ~Shared()
    {
        CloseHandle(wake);
        CloseHandle(stop);
    }
};

struct Busy
{
    explicit Busy(Shared &s)
        : m_s(s)
    {
        m_s.busySince = tick();
    }
    ~Busy() { m_s.busySince = 0; }
    Shared &m_s;
};

class Worker
{
public:
    explicit Worker(std::shared_ptr<Shared> s)
        : m_s(std::move(s))
    {
    }

    ~Worker() { disconnect(); }

    void run()
    {
        HANDLE handles[2] = {m_s->stop, m_s->wake};
        connect();
        for (;;) {
            DWORD timeout = 2000;
            if (!m_mgr) {
                timeout = DWORD(std::clamp<qint64>(m_nextConnect - tick(), 0, kRetryConnectMs));
            } else if (const qint64 due = m_art.nextDueMs()) {
                timeout = DWORD(std::clamp<qint64>(due - tick(), 0, 2000)); // releitura da capa
            }
            const DWORD r = WaitForMultipleObjects(2, handles, FALSE, timeout);
            if (r == WAIT_OBJECT_0)
                return;
            if (r == WAIT_TIMEOUT) {
                const qint64 due = m_art.nextDueMs();
                if (!m_mgr) {
                    if (tick() >= m_nextConnect)
                        connect();
                } else if (m_health.failures() > 0 || (due && due <= tick())) {
                    batch(); // falha não fatal pendente: relê sem esperar evento
                } else if (++m_timeouts >= kProbeEveryTimeouts) {
                    m_timeouts = 0;
                    probe();
                }
                continue;
            }
            if (r != WAIT_OBJECT_0 + 1) // erro da espera: não gira em falso
                Sleep(100);
            // Junta rajadas (eventos de timeline, cliques seguidos); a parada interrompe.
            if (WaitForSingleObject(m_s->stop, 100) == WAIT_OBJECT_0)
                return;
            if (!m_mgr) {
                m_s->jobs.takeAll(); // sem SMTC não há sessões: comandos caem
                continue;
            }
            batch();
        }
    }

private:
    void connect()
    {
        HRESULT err = S_OK;
        {
            Busy busy(*m_s);
            try {
                auto op = Manager::RequestAsync();
                const wf::AsyncStatus st = bounded(op);
                if (st == wf::AsyncStatus::Completed) {
                    m_mgr = op.GetResults();
                } else {
                    err = st == wf::AsyncStatus::Error ? HRESULT(op.ErrorCode()) : HRESULT_FROM_WIN32(ERROR_TIMEOUT);
                }
                if (m_mgr) {
                    std::shared_ptr<Shared> s = m_s;
                    m_sessionsTok = m_mgr.SessionsChanged([s](auto &&, auto &&) { SetEvent(s->wake); });
                    m_currentTok = m_mgr.CurrentSessionChanged([s](auto &&, auto &&) { SetEvent(s->wake); });
                } else if (err >= 0) {
                    err = E_FAIL;
                }
            } catch (const winrt::hresult_error &e) {
                err = e.code();
            } catch (...) {
                err = E_FAIL;
            }
        }
        if (err < 0) {
            disconnect();
            m_nextConnect = tick() + kRetryConnectMs;
            if (!m_warnedConnect) {
                m_warnedConnect = true;
                qWarning("[Mpris] SMTC (RequestAsync) não respondeu (0x%08lx); tentando de novo a cada %lld s",
                         ulong(err), kRetryConnectMs / 1000);
            }
            publishDown();
            return;
        }
        m_timeouts = 0;
        batch();
    }

    void disconnect()
    {
        for (Bound &b : m_bound)
            unbind(b);
        m_bound.clear();
        m_byKey.clear();
        m_cache.clear(); // na volta a capa é lida de novo
        m_art.clear();
        if (m_mgr) {
            try {
                m_mgr.SessionsChanged(m_sessionsTok);
                m_mgr.CurrentSessionChanged(m_currentTok);
            } catch (...) {
            }
        }
        m_mgr = nullptr;
    }

    // Confere de leve se o gerenciador vive (o Explorer/servidor do SMTC pode cair sem aviso).
    void probe()
    {
        HRESULT err = S_OK;
        uint32_t count = 0;
        {
            Busy busy(*m_s);
            try {
                count = m_mgr.GetSessions().Size();
            } catch (const winrt::hresult_error &e) {
                err = e.code();
            } catch (...) {
                err = E_FAIL;
            }
        }
        if (err < 0)
            return afterBatch(err, nullptr);
        if (int(count) != m_lastCount)
            batch();
    }

    void batch()
    {
        MediaSnapshot snap;
        HRESULT err = S_OK;
        {
            Busy busy(*m_s);
            // Comandos e leitura no mesmo lote protegido: servidor morto num comando (que
            // runCommands relança) vira Reset/reconexão em afterBatch, não o fim da thread.
            err = HRESULT(runMediaBatch({[this] { runCommands(); }, [this, &snap] { read(snap); }},
                                        [](std::exception_ptr ep) -> long {
                                            try {
                                                std::rethrow_exception(ep);
                                            } catch (const winrt::hresult_error &e) {
                                                return long(e.code());
                                            } catch (...) {
                                                return long(E_FAIL);
                                            }
                                        }));
        }
        afterBatch(err, &snap);
    }

    void afterBatch(HRESULT err, MediaSnapshot *snap)
    {
        switch (m_health.record(err)) {
        case MediaHealth::Ok:
            m_sentDown = false;
            m_warnedReset = false;
            m_warnedConnect = false;
            if (snap)
                publish(std::move(*snap));
            break;
        case MediaHealth::Retry:
            warnOnce("retry", "leitura do SMTC falhou; tentando de novo");
            break;
        case MediaHealth::Reset:
            if (!m_warnedReset) {
                m_warnedReset = true;
                qWarning("[Mpris] SMTC sem resposta (0x%08lx); reconectando", ulong(err));
            }
            disconnect();
            m_nextConnect = tick() + kResetReconnectMs;
            publishDown();
            break;
        }
    }

    void read(MediaSnapshot &snap)
    {
        const auto sessions = m_mgr.GetSessions();
        const Session current = m_mgr.GetCurrentSession();
        const uint32_t n = sessions.Size();
        m_lastCount = int(n);
        QHash<QString, int> ordinals;
        std::vector<std::pair<QString, Session>> byKey;
        QHash<QString, MediaSession> cache;
        for (uint32_t i = 0; i < n && snap.sessions.size() < kMaxMediaSessions; ++i) {
            const Session sess = sessions.GetAt(i);
            if (!sess)
                continue;
            MediaSession m;
            try {
                const QString aumid = toQ(sess.SourceAppUserModelId());
                m.key = sessionKey(aumid, ordinals[aumid]++);
                m.aumid = aumid;
                readSession(sess, m);
            } catch (const winrt::hresult_error &e) {
                if (isDeadMediaBackendError(long(e.code())))
                    throw;
                continue; // sessão fechou no meio da leitura: o próximo evento corrige
            }
            if (current && sess == current)
                snap.currentKey = m.key;
            MediaSession noArt = m;
            noArt.artState = MediaSession::ArtState::Keep;
            noArt.artBytes.clear();
            cache.insert(m.key, std::move(noArt));
            byKey.emplace_back(m.key, sess);
            snap.sessions << std::move(m);
        }
        QSet<QString> keys;
        for (const auto &p : byKey)
            keys.insert(p.first);
        m_art.retain(keys);
        rebind(byKey);
        m_byKey = std::move(byKey);
        m_cache = std::move(cache);
    }

    void readSession(const Session &sess, MediaSession &m)
    {
        m.identity = identityFor(m.aumid);

        const auto info = sess.GetPlaybackInfo();
        m.playbackState = playbackFromSmtc(int(info.PlaybackStatus()));
        const auto c = info.Controls();
        m.canPlay = c.IsPlayEnabled();
        m.canPause = c.IsPauseEnabled();
        m.canToggle = c.IsPlayPauseToggleEnabled();
        m.canNext = c.IsNextEnabled();
        m.canPrevious = c.IsPreviousEnabled();
        m.canStop = c.IsStopEnabled();
        m.canSeek = c.IsPlaybackPositionEnabled();
        m.loopSupported = c.IsRepeatEnabled();
        m.shuffleSupported = c.IsShuffleEnabled();
        if (const auto r = info.AutoRepeatMode())
            m.loopState = std::clamp(int(r.Value()), 0, 2); // None 0, Track 1, List 2
        if (const auto s = info.IsShuffleActive())
            m.shuffle = s.Value();
        if (const auto rate = info.PlaybackRate()) {
            const double v = rate.Value();
            if (v > 0 && std::isfinite(v))
                m.rate = v;
        }

        const auto tl = sess.GetTimelineProperties();
        m.lengthSec = std::max(0.0, seconds(tl.EndTime() - tl.StartTime()));
        m.positionSec = std::max(0.0, seconds(tl.Position() - tl.StartTime()));
        m.positionAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                             winrt::clock::to_sys(tl.LastUpdatedTime()).time_since_epoch())
                             .count();
        if (m.positionAtMs <= 0) // sem data (alguns players): vale agora
            m.positionAtMs = QDateTime::currentMSecsSinceEpoch();

        const auto prev = m_cache.constFind(m.key);
        const bool hadPrev = prev != m_cache.constEnd();
        // artState fica Keep (o consumidor mantém a capa) salvo quando o rastreador pede leitura.
        auto op = sess.TryGetMediaPropertiesAsync();
        if (bounded(op) != wf::AsyncStatus::Completed) {
            // Estourou ou falhou: mantém o que esta sessão tinha.
            warnOnce("props", "TryGetMediaPropertiesAsync não respondeu em 2 s; mantendo os dados anteriores");
            m_art.skipDue(m.key, tick());
            if (hadPrev) {
                m.title = prev->title;
                m.artist = prev->artist;
                m.album = prev->album;
                m.albumArtist = prev->albumArtist;
                m.trackKey = prev->trackKey;
            }
            return;
        }
        const Props props = op.GetResults();
        if (!props) {
            m_art.skipDue(m.key, tick());
            return;
        }
        m.title = toQ(props.Title());
        m.artist = toQ(props.Artist());
        m.album = toQ(props.AlbumTitle());
        m.albumArtist = toQ(props.AlbumArtist());
        m.trackKey = mediaTrackKey(m.title, m.artist, m.album);
        // Faixa nova: lê já; sem miniatura = Cleared e releituras em ~1,5/4/9 s.
        const qint64 now = tick();
        if (m_art.shouldRead(m.key, m.trackKey, now)) {
            const bool found = readArt(props, m);
            m.artState = m_art.result(m.key, m.trackKey, found, now);
            if (m.artState != MediaSession::ArtState::Set) {
                m.artBytes.clear();
                m.artMime.clear();
            }
        }
    }

    // Capa (Thumbnail().OpenReadAsync() + DataReader, como em src/media/media.cpp), até 8 MB.
    // Falso = sem miniatura utilizável (nula, estourou, grande demais, falhou).
    bool readArt(const Props &props, MediaSession &m)
    {
        try {
            const auto ref = props.Thumbnail();
            if (!ref)
                return false;
            auto open = ref.OpenReadAsync();
            if (bounded(open) != wf::AsyncStatus::Completed) {
                warnOnce("art", "leitura da capa não respondeu em 2 s");
                return false;
            }
            const auto stream = open.GetResults();
            if (!stream)
                return false;
            const quint64 size = stream.Size();
            if (size == 0 || size > kMaxArtBytes)
                return false;
            wss::DataReader reader(stream);
            auto load = reader.LoadAsync(uint32_t(size));
            if (bounded(load) != wf::AsyncStatus::Completed) {
                warnOnce("art", "leitura da capa não respondeu em 2 s");
                return false;
            }
            const uint32_t got = load.GetResults();
            QByteArray bytes(qsizetype(got), Qt::Uninitialized);
            auto *p = reinterpret_cast<uint8_t *>(bytes.data());
            reader.ReadBytes(winrt::array_view<uint8_t>(p, p + got));
            if (bytes.isEmpty())
                return false;
            m.artMime = toQ(stream.ContentType());
            m.artBytes = std::move(bytes);
            return true;
        } catch (const winrt::hresult_error &e) {
            if (isDeadMediaBackendError(long(e.code())))
                throw;
        }
        return false;
    }

    QString identityFor(const QString &aumid)
    {
        const auto it = m_identity.constFind(aumid);
        if (it != m_identity.constEnd())
            return *it;
        QString name;
        if (!aumid.isEmpty()) {
            const std::wstring path = L"shell:AppsFolder\\" + aumid.toStdWString();
            IShellItem *item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) && item) {
                LPWSTR s = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &s)) && s) {
                    name = QString::fromWCharArray(s).trimmed();
                    CoTaskMemFree(s);
                }
                item->Release();
            }
        }
        if (name.isEmpty() || name == aumid)
            name = identityFromAumid(aumid);
        if (m_identity.size() >= 256)
            m_identity.clear();
        m_identity.insert(aumid, name);
        return name;
    }

    struct Bound
    {
        Session session{nullptr};
        winrt::event_token props{}, playback{}, timeline{};
    };

    void bind(const Session &sess)
    {
        Bound b;
        b.session = sess;
        std::shared_ptr<Shared> s = m_s;
        try {
            b.props = sess.MediaPropertiesChanged([s](auto &&, auto &&) { SetEvent(s->wake); });
            b.playback = sess.PlaybackInfoChanged([s](auto &&, auto &&) { SetEvent(s->wake); });
            b.timeline = sess.TimelinePropertiesChanged([s](auto &&, auto &&) { SetEvent(s->wake); });
        } catch (...) {
            unbind(b);
            return;
        }
        m_bound.push_back(std::move(b));
    }

    static void unbind(Bound &b)
    {
        if (!b.session)
            return;
        try {
            if (b.props.value)
                b.session.MediaPropertiesChanged(b.props);
            if (b.playback.value)
                b.session.PlaybackInfoChanged(b.playback);
            if (b.timeline.value)
                b.session.TimelinePropertiesChanged(b.timeline);
        } catch (...) {
        }
        b.session = nullptr;
    }

    // Handlers só nas sessões presentes (teto kMaxMediaSessions); as que sumiram soltam.
    void rebind(const std::vector<std::pair<QString, Session>> &present)
    {
        for (auto it = m_bound.begin(); it != m_bound.end();) {
            const bool still = std::any_of(present.begin(), present.end(),
                                           [&](const auto &p) { return p.second == it->session; });
            if (still) {
                ++it;
            } else {
                unbind(*it);
                it = m_bound.erase(it);
            }
        }
        for (const auto &p : present) {
            if (int(m_bound.size()) >= kMaxMediaSessions)
                break;
            const bool bound = std::any_of(m_bound.begin(), m_bound.end(),
                                           [&](const Bound &b) { return b.session == p.second; });
            if (!bound)
                bind(p.second);
        }
    }

    Session findSession(const QString &key) const
    {
        for (const auto &p : m_byKey)
            if (p.first == key)
                return p.second;
        return nullptr;
    }

    void runCommands()
    {
        const QList<MediaCommandQueue::Job> jobs = m_s->jobs.takeAll();
        for (const MediaCommandQueue::Job &j : jobs) {
            const Session sess = findSession(j.key);
            if (!sess)
                continue; // player fechado: ignorado
            try {
                wf::IAsyncOperation<bool> op{nullptr};
                switch (j.command) {
                case MediaCommand::Play: op = sess.TryPlayAsync(); break;
                case MediaCommand::Pause: op = sess.TryPauseAsync(); break;
                case MediaCommand::Toggle: op = sess.TryTogglePlayPauseAsync(); break;
                case MediaCommand::Stop: op = sess.TryStopAsync(); break;
                case MediaCommand::Next: op = sess.TrySkipNextAsync(); break;
                case MediaCommand::Previous: op = sess.TrySkipPreviousAsync(); break;
                case MediaCommand::SeekTo: {
                    // Ticks de 100 ns na escala da timeline (a partir do StartTime).
                    const auto start = sess.GetTimelineProperties().StartTime();
                    const double v = std::isfinite(j.value) ? std::max(0.0, j.value) : 0.0;
                    op = sess.TryChangePlaybackPositionAsync(start.count() + std::llround(v * 1e7));
                    break;
                }
                case MediaCommand::SetLoop:
                    op = sess.TryChangeAutoRepeatModeAsync(
                        winrt::Windows::Media::MediaPlaybackAutoRepeatMode(std::clamp(int(j.value), 0, 2)));
                    break;
                case MediaCommand::SetShuffle: op = sess.TryChangeShuffleActiveAsync(j.value != 0); break;
                case MediaCommand::SetRate:
                    if (j.value > 0 && std::isfinite(j.value))
                        op = sess.TryChangePlaybackRateAsync(j.value);
                    break;
                }
                if (op && bounded(op) != wf::AsyncStatus::Completed)
                    warnOnce("command", "comando do SMTC não respondeu em 2 s");
            } catch (const winrt::hresult_error &e) {
                if (isDeadMediaBackendError(long(e.code())))
                    throw;
                warnOnce("command-failed", "comando do SMTC falhou");
            }
        }
    }

    // Desconectado: um instantâneo indisponível (sem sessões), não um a cada tentativa.
    void publishDown()
    {
        if (m_sentDown)
            return;
        m_sentDown = true;
        MediaSnapshot snap;
        snap.available = false;
        publish(std::move(snap));
    }

    void publish(MediaSnapshot snap)
    {
        // Sistema destruído ou app saindo: nada de postar.
        if (m_s->appGone.load())
            return;
        std::shared_ptr<Shared> s = m_s;
        std::lock_guard guard(m_s->mu);
        if (!m_s->ctx)
            return;
        QMetaObject::invokeMethod(
            m_s->ctx,
            [s, snap = std::move(snap)] {
                IMediaSystem::Listener l;
                {
                    std::lock_guard g(s->mu);
                    l = s->listener;
                }
                // Só na thread principal; sem capa (o vigia reenvia sem trocar de faixa).
                s->last = snap;
                for (MediaSession &m : s->last.sessions) {
                    m.artState = MediaSession::ArtState::Keep;
                    m.artBytes.clear();
                }
                s->stalled = false;
                if (l && !s->appGone.load())
                    l(snap);
            },
            Qt::QueuedConnection);
    }

    void warnOnce(const char *key, const char *msg)
    {
        if (m_warned.contains(QByteArray(key)))
            return;
        m_warned.insert(QByteArray(key));
        qWarning("[Mpris] %s", msg);
    }

    std::shared_ptr<Shared> m_s;
    Manager m_mgr{nullptr};
    winrt::event_token m_sessionsTok{}, m_currentTok{};
    std::vector<Bound> m_bound;                         // sessões com handlers
    std::vector<std::pair<QString, Session>> m_byKey;   // do último instantâneo (comandos)
    QHash<QString, MediaSession> m_cache;               // último lido por chave, sem capa
    QHash<QString, QString> m_identity;                 // aumid → nome de exibição
    MediaArtTracker m_art;                              // quando ler a miniatura (relógio tick())
    MediaHealth m_health;
    qint64 m_nextConnect = 0;
    int m_timeouts = 0;
    int m_lastCount = -1;
    bool m_sentDown = false;
    bool m_warnedReset = false;
    bool m_warnedConnect = false;
    QSet<QByteArray> m_warned;
};

class WinMediaSystem : public IMediaSystem
{
public:
    WinMediaSystem()
        : m_s(std::make_shared<Shared>())
        , m_ctx(new QObject)
    {
        m_s->ctx = m_ctx;
        std::shared_ptr<Shared> s = m_s;
        if (QCoreApplication *app = QCoreApplication::instance())
            m_quitConn = QObject::connect(app, &QCoreApplication::aboutToQuit, [s] { s->appGone = true; });
        m_thread = std::thread([s] {
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
            } catch (...) {
            }
            {
                Worker w(s);
                try {
                    w.run();
                } catch (...) {
                    qWarning("[Mpris] thread do SMTC terminou com erro inesperado");
                }
            }
            winrt::uninit_apartment();
        });
        // Vigia: lote preso há kStallMs (RequestAsync/servidor do SMTC travado) = reenvia o
        // último instantâneo como indisponível, uma vez por travamento; o próximo instantâneo
        // da thread o desfaz.
        m_watchdog.setInterval(1000);
        QObject::connect(&m_watchdog, &QTimer::timeout, [this] { checkStall(); });
        m_watchdog.start();
    }

    ~WinMediaSystem() override
    {
        m_watchdog.stop();
        m_s->appGone = true;
        QObject::disconnect(m_quitConn);
        {
            std::lock_guard l(m_s->mu);
            m_s->listener = nullptr;
            m_s->ctx = nullptr; // a thread não posta mais (publish segura o mesmo mutex)
        }
        delete m_ctx; // entregas já postadas morrem com ele
        m_s->jobs.takeAll();
        SetEvent(m_s->stop);
        // Espera curta na thread principal: um wait_for de 2 s em curso não segura a saída.
        // Sem resposta, a thread segue sozinha com o estado compartilhado (vazado de propósito).
        if (WaitForSingleObject(m_thread.native_handle(), 500) == WAIT_OBJECT_0) {
            m_thread.join();
        } else {
            qWarning("[Mpris] thread do SMTC não parou em 500 ms; abandonada");
            m_thread.detach();
        }
    }

    void setListener(Listener listener) override
    {
        std::lock_guard l(m_s->mu);
        m_s->listener = std::move(listener);
    }

    void requestRefresh() override { SetEvent(m_s->wake); }

    void command(const QString &key, MediaCommand c, double value) override
    {
        m_s->jobs.push(key, c, value);
        SetEvent(m_s->wake);
    }

private:
    // Um lote normal pode levar alguns wait_for de 2 s (propriedades, capa, comando).
    static constexpr qint64 kStallMs = 5000;

    void checkStall()
    {
        if (m_s->stalled || m_s->appGone.load() || !mediaStalled(m_s->busySince.load(), tick(), kStallMs))
            return;
        m_s->stalled = true;
        if (!m_warnedStall) {
            m_warnedStall = true;
            qWarning("[Mpris] thread do SMTC presa há mais de %lld ms; mídia marcada indisponível", kStallMs);
        }
        IMediaSystem::Listener l;
        {
            std::lock_guard g(m_s->mu);
            l = m_s->listener;
        }
        MediaSnapshot snap = m_s->last;
        snap.available = false;
        if (l)
            l(snap);
    }

    std::shared_ptr<Shared> m_s;
    QObject *m_ctx; // destino das entregas da thread (ver Shared::ctx)
    QMetaObject::Connection m_quitConn;
    std::thread m_thread;
    QTimer m_watchdog;
    bool m_warnedStall = false;
};

} // namespace

std::unique_ptr<IMediaSystem> createWinMediaSystem()
{
    return std::make_unique<WinMediaSystem>();
}
