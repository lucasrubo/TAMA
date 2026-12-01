// Windows: substitui caelestia/plugin/src/Caelestia/Services/sensorslib.cpp
// (lm-sensors não existe no Windows). Sem sensores: as temperaturas vêm vazias.
// Fase 3: temperaturas via src/system/hardware.
#include "sensorslib.hpp"

namespace caelestia::shell::services::sensorslib {

void ensureInit() {}

std::optional<double> cpuPackageTemp() {
    return std::nullopt;
}

std::optional<double> gpuPciAverageTemp() {
    return std::nullopt;
}

} // namespace caelestia::shell::services::sensorslib
