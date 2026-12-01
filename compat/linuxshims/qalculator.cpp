// Windows: substitui caelestia/plugin/src/Caelestia/qalculator.cpp (libqalculate não
// existe no Windows). Mesma API QML (core/qalculator.hpp); avalia só aritmética
// simples com QJSEngine: dígitos, + - * / % ^, parênteses e decimais (^ vira **).
// Qualquer outra coisa devolve o mesmo formato de erro que o upstream usa quando o
// Qalculate falha ("error: <mensagem>" / "<mensagem>").
// Fase 4: calculadora completa (unidades, conversões, funções).
#include "core/qalculator.hpp"

#include <qjsengine.h>
#include <qregularexpression.h>
#include <qtconcurrentrun.h>

#include <cmath>

#include "util/i18n.hpp"

namespace caelestia::shell {

using Qt::StringLiterals::operator""_s;
using util::i18n::mark;

QMutex Qalculator::s_calculatorMutex;

Qalculator::Qalculator(QObject* parent)
    : QObject(parent) {}

QString Qalculator::eval(const QString& expr, bool printExpr) {
    if (expr.isEmpty()) {
        return {};
    }

    const auto [formatted, raw] = evaluate(expr);
    return printExpr ? formatted : raw;
}

void Qalculator::evalAsync(const QString& expr) {
    const auto gen = ++m_generation;

    if (expr.isEmpty()) {
        clearResult();
        setBusy(false);
        return;
    }

    setBusy(true);

    QtConcurrent::run([expr] {
        return evaluate(expr);
    }).then(this, [this, gen](const QPair<QString, QString>& result) {
        applyResult(gen, result);
    });
}

QString Qalculator::result() const {
    return m_result;
}

QString Qalculator::rawResult() const {
    return m_rawResult;
}

bool Qalculator::busy() const {
    return m_busy;
}

QPair<QString, QString> Qalculator::evaluate(const QString& expr) {
    const auto fail = [](const QString& message) -> QPair<QString, QString> {
        // TRANSLATORS: %1 = a message from Qalculate, we don't translate it
        return { mark(u"error: %1"_s, { message }), message };
    };

    const QString trimmed = expr.trimmed();
    static const QRegularExpression k_arithmetic(u"^[0-9.\\s+\\-*/%^()]+$"_s);
    if (trimmed.isEmpty() || !k_arithmetic.match(trimmed).hasMatch() || trimmed.contains(u"**"_s)) {
        return fail(u"only basic arithmetic is supported on Windows"_s);
    }

    QString js = trimmed;
    js.replace(u'^', u"**"_s);

    double value = 0;
    QString formattedValue;
    {
        // Um QJSEngine por avaliação: evaluate() roda em threads do QtConcurrent.
        const QMutexLocker locker(&s_calculatorMutex);
        QJSEngine engine;
        const QJSValue result = engine.evaluate(js);
        if (result.isError() || !result.isNumber()) {
            return fail(u"invalid expression"_s);
        }
        value = result.toNumber();
        // Mesmo formato do Number#toString do JS ("2", "1.25", "1e+21").
        formattedValue = result.toString();
    }

    if (!std::isfinite(value)) {
        return fail(u"result is not a finite number"_s);
    }

    return { u"%1 = %2"_s.arg(trimmed, formattedValue), formattedValue };
}

void Qalculator::applyResult(quint64 gen, const QPair<QString, QString>& result) {
    if (gen != m_generation)
        return;

    const auto& [formatted, raw] = result;

    if (m_result != formatted) {
        m_result = formatted;
        emit resultChanged();
    }
    if (m_rawResult != raw) {
        m_rawResult = raw;
        emit rawResultChanged();
    }

    setBusy(false);
}

void Qalculator::clearResult() {
    if (!m_result.isEmpty()) {
        m_result.clear();
        emit resultChanged();
    }
    if (!m_rawResult.isEmpty()) {
        m_rawResult.clear();
        emit rawResultChanged();
    }
}

void Qalculator::setBusy(bool busy) {
    if (m_busy == busy)
        return;

    m_busy = busy;
    emit busyChanged();
}

} // namespace caelestia::shell
