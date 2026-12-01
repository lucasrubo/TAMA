// Header falso do libcava para compilar caelestia/plugin no Windows.
// Só declara o tipo que aparece em Services/cavaprovider.hpp; o .cpp que usa a
// API de verdade é trocado por compat/linuxshims/services/cavaprovider.cpp.
#pragma once

struct cava_plan;
