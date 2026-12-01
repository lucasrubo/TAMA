// Windows: substitui caelestia/plugin/src/Caelestia/Services/cpu.cpp (que lê /proc).
// Uso por GetSystemTimes, nome pelo registro; temperatura pelo sensorslib (vazio no Windows).
#include "cpu.hpp"

#include <qregularexpression.h>
#include <qsettings.h>

#include <algorithm>
#include <cmath>

#include <windows.h>

#include "sensorslib.hpp"

namespace caelestia::shell::services {

using Qt::StringLiterals::operator""_s;

namespace {

quint64 fileTime(const FILETIME& ft) {
    return (static_cast<quint64>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

} // namespace

Cpu::Cpu(QObject* parent)
    : TickingService(parent) {
    readNameOnce();
}

QString Cpu::name() const {
    return m_name;
}

qreal Cpu::percentage() const {
    return m_percentage;
}

qreal Cpu::temperature() const {
    return m_temperature;
}

void Cpu::tick() {
    if (!m_nameLoaded) {
        readNameOnce();
    }
    refreshPercentage();
    refreshTemperature();
}

void Cpu::readNameOnce() {
    const QSettings reg(u"HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"_s,
        QSettings::NativeFormat);
    const QString raw = reg.value(u"ProcessorNameString"_s).toString();
    if (raw.isEmpty()) {
        return;
    }
    m_nameLoaded = true;
    const QString cleaned = cleanName(raw);
    if (cleaned == m_name) {
        return;
    }
    m_name = cleaned;
    emit nameChanged();
}

void Cpu::refreshPercentage() {
    FILETIME idleFt;
    FILETIME kernelFt;
    FILETIME userFt;
    if (!GetSystemTimes(&idleFt, &kernelFt, &userFt)) {
        return;
    }
    // O tempo de kernel já inclui o ocioso.
    const quint64 idle = fileTime(idleFt);
    const quint64 total = fileTime(kernelFt) + fileTime(userFt);

    const quint64 totalDiff = total > m_lastTotal ? total - m_lastTotal : 0;
    const quint64 idleDiff = idle > m_lastIdle ? idle - m_lastIdle : 0;
    const bool first = m_lastTotal == 0;
    m_lastTotal = total;
    m_lastIdle = idle;
    if (first || totalDiff == 0) {
        return;
    }
    const qreal newPerc = std::clamp(1.0 - static_cast<qreal>(idleDiff) / static_cast<qreal>(totalDiff), 0.0, 1.0);
    if (std::abs(newPerc - m_percentage) > 0.0001) {
        m_percentage = newPerc;
        emit percentageChanged();
    }
}

void Cpu::refreshTemperature() {
    const auto t = sensorslib::cpuPackageTemp();
    const qreal newTemp = t.value_or(0.0);
    if (std::abs(newTemp - m_temperature) > 0.05) {
        m_temperature = newTemp;
        emit temperatureChanged();
    }
}

QString Cpu::cleanName(QString s) {
    static const QRegularExpression k_noise(
        u"\\(R\\)|\\(TM\\)|CPU|\\d+(?:th|nd|rd|st) Gen |Core |Processor"_s, QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression k_spaces(u"\\s+"_s);

    s.replace(k_noise, {});
    s.replace(k_spaces, u" "_s);
    return s.trimmed();
}

} // namespace caelestia::shell::services
