// Header falso do aubio para compilar caelestia/plugin no Windows.
// Só declara os tipos que aparecem em Services/beattracker.hpp; o .cpp que usa a
// API de verdade é trocado por compat/linuxshims/services/beattracker.cpp.
#pragma once

typedef float smpl_t;
typedef struct _aubio_tempo_t aubio_tempo_t;
typedef struct _fvec_t fvec_t;
