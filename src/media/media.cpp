#include "media.h"

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace wmc = winrt::Windows::Media::Control;
namespace wss = winrt::Windows::Storage::Streams;

namespace {

std::mutex g_lock;
std::function<void(const media::State &)> g_onChange;
wmc::GlobalSystemMediaTransportControlsSessionManager g_manager{nullptr};
wmc::GlobalSystemMediaTransportControlsSession g_session{nullptr};
winrt::event_token g_sessionChanged{}, g_propsChanged{}, g_playbackChanged{}, g_timelineChanged{};

// A capa só é relida quando a faixa muda. Eventos chegam em várias threads
// ao mesmo tempo, então a decisão e a leitura são serializadas.
std::mutex g_coverLock;
std::wstring g_coverKey;
std::uint64_t g_coverRevision = 0;
std::vector<std::uint8_t> g_coverBytes;

std::thread g_thread;
std::mutex g_waitLock;
std::condition_variable g_wake;
bool g_stop = false;
// Releituras da capa depois de trocar de faixa (protegidas por g_waitLock):
// navegadores (Chromium) avisam a faixa nova antes de baixar a arte, e no
// primeiro aviso a miniatura ainda é o ícone do app ou a capa anterior;
// nem sempre chega outro aviso quando a certa fica pronta.
std::vector<std::chrono::steady_clock::time_point> g_rechecks;

std::int64_t toMs(winrt::Windows::Foundation::TimeSpan span)
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(span).count();
}

std::vector<std::uint8_t> readCover(const wss::IRandomAccessStreamReference &ref)
{
    std::vector<std::uint8_t> bytes;
    if (!ref)
        return bytes;
    const auto stream = ref.OpenReadAsync().get();
    const auto size = static_cast<std::uint32_t>(std::min<std::uint64_t>(stream.Size(), 4 * 1024 * 1024));
    wss::DataReader reader(stream);
    reader.LoadAsync(size).get();
    bytes.resize(size);
    reader.ReadBytes(bytes);
    return bytes;
}

void publish(bool readProperties)
{
    wmc::GlobalSystemMediaTransportControlsSession session{nullptr};
    std::function<void(const media::State &)> onChange;
    {
        std::lock_guard lock(g_lock);
        session = g_session;
        onChange = g_onChange;
    }
    if (!onChange)
        return;

    media::State s;
    try {
        if (session) {
            s.hasSession = true;
            s.app = session.SourceAppUserModelId();

            const auto info = session.GetPlaybackInfo();
            s.playing = info.PlaybackStatus() == wmc::GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
            const auto controls = info.Controls();
            s.canNext = controls.IsNextEnabled();
            s.canPrevious = controls.IsPreviousEnabled();
            s.canPlayPause = controls.IsPlayPauseToggleEnabled();
            s.canSeek = controls.IsPlaybackPositionEnabled();

            const auto timeline = session.GetTimelineProperties();
            s.durationMs = toMs(timeline.EndTime() - timeline.StartTime());
            s.positionMs = toMs(timeline.Position() - timeline.StartTime());
            s.positionAtMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                                 winrt::clock::to_sys(timeline.LastUpdatedTime()).time_since_epoch()).count();

            const auto props = session.TryGetMediaPropertiesAsync().get();
            s.title = props.Title();
            s.artist = props.Artist();
            const std::wstring key = s.app + L"|" + s.title + L"|" + s.artist;
            bool newTrack = false;
            {
                std::lock_guard coverLock(g_coverLock);
                newTrack = key != g_coverKey;
                if (readProperties || newTrack) {
                    auto bytes = readCover(props.Thumbnail());
                    // Só conta como capa nova se a imagem mudou de fato.
                    if (newTrack || bytes != g_coverBytes) {
                        g_coverBytes = bytes;
                        s.cover = std::move(bytes);
                        ++g_coverRevision;
                    }
                    g_coverKey = key;
                }
                s.coverRevision = g_coverRevision;
            }
            if (newTrack) {
                const auto now = std::chrono::steady_clock::now();
                {
                    std::lock_guard wait(g_waitLock);
                    g_rechecks = { now + std::chrono::milliseconds(1500), now + std::chrono::seconds(4),
                                   now + std::chrono::seconds(9) };
                }
                g_wake.notify_all();
            }
        }
    } catch (...) {
        // Sessão sumiu no meio da leitura: o próximo evento corrige.
    }
    onChange(s);
}

void bindSession()
{
    std::lock_guard lock(g_lock);
    if (g_session) {
        g_session.MediaPropertiesChanged(g_propsChanged);
        g_session.PlaybackInfoChanged(g_playbackChanged);
        g_session.TimelinePropertiesChanged(g_timelineChanged);
    }
    g_session = g_manager ? g_manager.GetCurrentSession() : nullptr;
    if (g_session) {
        g_propsChanged = g_session.MediaPropertiesChanged([](auto &&, auto &&) { publish(true); });
        g_playbackChanged = g_session.PlaybackInfoChanged([](auto &&, auto &&) { publish(false); });
        g_timelineChanged = g_session.TimelinePropertiesChanged([](auto &&, auto &&) { publish(false); });
    }
}

} // namespace

namespace media {

void start(std::function<void(const State &)> onChange)
{
    {
        std::lock_guard lock(g_lock);
        g_onChange = std::move(onChange);
    }
    g_stop = false;
    // Uma thread que mantém o apartamento do WinRT vivo; os eventos chegam
    // em threads do sistema.
    g_thread = std::thread([] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            g_manager = wmc::GlobalSystemMediaTransportControlsSessionManager::RequestAsync().get();
            g_sessionChanged = g_manager.CurrentSessionChanged([](auto &&, auto &&) {
                bindSession();
                publish(true);
            });
            bindSession();
            publish(true);
        } catch (...) {
        }

        // Espera o fim, relendo a capa nas horas marcadas.
        std::unique_lock wait(g_waitLock);
        while (!g_stop) {
            if (g_rechecks.empty()) {
                g_wake.wait(wait);
                continue;
            }
            const auto next = *std::min_element(g_rechecks.begin(), g_rechecks.end());
            if (std::chrono::steady_clock::now() < next) {
                g_wake.wait_until(wait, next);
                continue;
            }
            g_rechecks.erase(std::remove_if(g_rechecks.begin(), g_rechecks.end(),
                                            [next](auto t) { return t <= next; }),
                             g_rechecks.end());
            wait.unlock();
            publish(true);
            wait.lock();
        }

        std::lock_guard lock(g_lock);
        g_onChange = nullptr;
        if (g_session) {
            g_session.MediaPropertiesChanged(g_propsChanged);
            g_session.PlaybackInfoChanged(g_playbackChanged);
            g_session.TimelinePropertiesChanged(g_timelineChanged);
            g_session = nullptr;
        }
        if (g_manager) {
            g_manager.CurrentSessionChanged(g_sessionChanged);
            g_manager = nullptr;
        }
    });
}

void stop()
{
    {
        std::lock_guard wait(g_waitLock);
        g_stop = true;
    }
    g_wake.notify_all();
    if (g_thread.joinable())
        g_thread.join();
}

void send(Command command)
{
    wmc::GlobalSystemMediaTransportControlsSession session{nullptr};
    {
        std::lock_guard lock(g_lock);
        session = g_session;
    }
    if (!session)
        return;
    std::thread([session, command] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            switch (command) {
            case PlayPause: session.TryTogglePlayPauseAsync().get(); break;
            case Next: session.TrySkipNextAsync().get(); break;
            case Previous: session.TrySkipPreviousAsync().get(); break;
            }
        } catch (...) {
        }
        winrt::uninit_apartment();
    }).detach();
}

void seek(std::int64_t positionMs)
{
    wmc::GlobalSystemMediaTransportControlsSession session{nullptr};
    {
        std::lock_guard lock(g_lock);
        session = g_session;
    }
    if (!session)
        return;
    std::thread([session, positionMs] {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        try {
            // A posição pedida é absoluta (em 100 ns), contando do StartTime.
            const auto start = session.GetTimelineProperties().StartTime();
            const auto target = start + std::chrono::milliseconds(positionMs);
            session.TryChangePlaybackPositionAsync(target.count()).get();
        } catch (...) {
        }
        winrt::uninit_apartment();
    }).detach();
}

} // namespace media
