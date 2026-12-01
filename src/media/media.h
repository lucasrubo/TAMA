#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// O que está tocando, pela API de controle de mídia do Windows (a mesma do
// painel de mídia do sistema). Sem Qt: a implementação usa C++/WinRT.
namespace media {

struct State {
    bool hasSession = false;
    std::wstring title;
    std::wstring artist;
    std::wstring app; // AppUserModelID do app que toca
    bool playing = false;
    bool canPrevious = false;
    bool canNext = false;
    bool canPlayPause = false;
    bool canSeek = false; // o app aceita mudar a posição (barra de progresso)
    std::int64_t positionMs = 0;
    std::int64_t durationMs = 0;
    std::int64_t positionAtMs = 0; // quando a posição foi medida (epoch, ms)
    std::uint64_t coverRevision = 0;
    std::vector<std::uint8_t> cover; // imagem (PNG/JPEG); vazia se não mudou
};

// Começa a acompanhar; onChange é chamado de threads do sistema.
void start(std::function<void(const State &)> onChange);
void stop();

enum Command { PlayPause, Next, Previous };
void send(Command command);
// Vai para positionMs da faixa (desde o começo dela).
void seek(std::int64_t positionMs);

} // namespace media
