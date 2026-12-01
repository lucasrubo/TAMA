// Windows: substitui caelestia/plugin/src/Caelestia/Services/beattracker.cpp (aubio
// não existe no Windows). Mesma API QML (bpm, beat); sem processador de áudio, bpm
// fica no valor inicial do upstream (120, o mesmo de quando nenhuma batida foi
// detectada; 0 pararia o GIF do dashboard, que usa bpm como velocidade) e beat()
// nunca é emitido.
// Fase 3: detectar batidas sobre o loopback WASAPI (como o audiolevel do v1, já removido).
#include "beattracker.hpp"

namespace caelestia::shell::services {

BeatProcessor::BeatProcessor(QObject* parent)
    : AudioProcessor(parent)
    , m_tempo(nullptr)
    , m_in(nullptr)
    , m_out(nullptr) {}

BeatProcessor::~BeatProcessor() = default;

void BeatProcessor::process() {}

BeatTracker::BeatTracker(QObject* parent)
    : AudioProvider(parent)
    , m_bpm(120) {
    // Sem m_processor: AudioProvider::start/stop viram no-op.
}

smpl_t BeatTracker::bpm() const {
    return m_bpm;
}

void BeatTracker::updateBpm(smpl_t bpm) {
    if (!qFuzzyCompare(bpm + 1.0f, m_bpm + 1.0f)) {
        m_bpm = bpm;
        emit bpmChanged();
    }
}

} // namespace caelestia::shell::services
