// Windows: substitui caelestia/plugin/src/Caelestia/Services/cavaprovider.cpp (libcava
// não existe no Windows). Mesma API QML (bars, values); values tem `bars` zeros e
// nunca muda sozinho.
// Fase 3: espectro sobre o loopback WASAPI (como o audiolevel do v1, já removido).
#include "cavaprovider.hpp"

#include <qloggingcategory.h>

namespace {

Q_LOGGING_CATEGORY(lcCava, "caelestia.services.cava", QtInfoMsg)

} // namespace

namespace caelestia::shell::services {

CavaProcessor::CavaProcessor(QObject* parent)
    : AudioProcessor(parent)
    , m_plan(nullptr)
    , m_in(nullptr)
    , m_out(nullptr)
    , m_bars(0) {}

CavaProcessor::~CavaProcessor() = default;

void CavaProcessor::process() {}

void CavaProcessor::setBars(int bars) {
    m_bars = bars < 0 ? 0 : bars;
}

CavaProvider::CavaProvider(QObject* parent)
    : AudioProvider(parent)
    , m_bars(0)
    , m_values(m_bars, 0.0) {
    // Sem m_processor: AudioProvider::start/stop viram no-op.
}

int CavaProvider::bars() const {
    return m_bars;
}

void CavaProvider::setBars(int bars) {
    if (bars < 0) {
        qCWarning(lcCava) << "setBars: bars must be greater than 0. Setting to 0.";
        bars = 0;
    }

    if (m_bars == bars) {
        return;
    }

    m_values.resize(bars, 0.0);
    m_bars = bars;
    emit barsChanged();
    emit valuesChanged();
}

QVector<double> CavaProvider::values() const {
    return m_values;
}

void CavaProvider::updateValues(const QVector<double>& values) {
    if (values != m_values) {
        m_values = values;
        emit valuesChanged();
    }
}

} // namespace caelestia::shell::services
