// Header falso do PipeWire para compilar caelestia/plugin no Windows.
// Só declara os tipos que aparecem em Services/audiocollector.hpp; o .cpp que usa a
// API de verdade é trocado por compat/linuxshims/services/audiocollector.cpp.
#pragma once

#include <cstdint>

struct pw_main_loop;
struct pw_stream;
struct spa_source;

enum pw_stream_state {
    PW_STREAM_STATE_ERROR = -1,
    PW_STREAM_STATE_UNCONNECTED = 0,
    PW_STREAM_STATE_CONNECTING = 1,
    PW_STREAM_STATE_PAUSED = 2,
    PW_STREAM_STATE_STREAMING = 3,
};
