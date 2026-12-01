#include "process.h"

#include "commandrouter.h"

#include <QJSValue>
#include <QTimer>

namespace {

QVariant plain(const QVariant &v)
{
    if (v.metaType() == QMetaType::fromType<QJSValue>())
        return v.value<QJSValue>().toVariant();
    return v;
}

} // namespace

Process::Process(QObject *parent)
    : QObject(parent)
{
}

void Process::setCommand(const QStringList &command)
{
    if (m_command == command)
        return;
    m_command = command;
    emit commandChanged();
}

void Process::setRunning(bool running)
{
    if (m_running == running)
        return;
    m_running = running;
    ++m_generation; // desligar antes do despacho cancela a execução pendente
    emit runningChanged();
    if (m_running)
        schedule();
}

void Process::setEnvironment(const QVariantMap &environment)
{
    if (m_environment == environment)
        return;
    m_environment = environment;
    emit environmentChanged();
}

void Process::setClearEnvironment(bool clear)
{
    if (m_clearEnvironment == clear)
        return;
    m_clearEnvironment = clear;
    emit clearEnvironmentChanged();
}

void Process::setWorkingDirectory(const QString &dir)
{
    if (m_workingDirectory == dir)
        return;
    m_workingDirectory = dir;
    emit workingDirectoryChanged();
}

void Process::setStdoutParser(DataStreamParser *parser)
{
    if (m_stdout == parser)
        return;
    m_stdout = parser;
    emit stdoutChanged();
}

void Process::setStderrParser(DataStreamParser *parser)
{
    if (m_stderr == parser)
        return;
    m_stderr = parser;
    emit stderrChanged();
}

void Process::setStdinEnabled(bool enabled)
{
    if (m_stdinEnabled == enabled)
        return;
    m_stdinEnabled = enabled;
    emit stdinEnabledChanged();
}

void Process::exec(const QVariant &context)
{
    const QVariant ctx = plain(context);
    if (ctx.metaType() == QMetaType::fromType<QVariantMap>()) {
        const QVariantMap map = ctx.toMap();
        if (map.contains(QStringLiteral("command")))
            setCommand(plain(map.value(QStringLiteral("command"))).toStringList());
        if (map.contains(QStringLiteral("environment")))
            setEnvironment(plain(map.value(QStringLiteral("environment"))).toMap());
        if (map.contains(QStringLiteral("workingDirectory")))
            setWorkingDirectory(map.value(QStringLiteral("workingDirectory")).toString());
        if (map.contains(QStringLiteral("clearEnvironment")))
            setClearEnvironment(map.value(QStringLiteral("clearEnvironment")).toBool());
    } else {
        setCommand(ctx.toStringList());
    }
    setRunning(false);
    setRunning(true);
}

void Process::startDetached()
{
    const QStringList args = m_command;
    QTimer::singleShot(0, this, [args] { CommandRouter::route(args); });
}

void Process::signal(int)
{
    // Sem processo real: qualquer sinal só cancela a execução pendente.
    setRunning(false);
}

void Process::write(const QString &)
{
}

void Process::componentComplete()
{
    m_complete = true;
    if (m_running)
        schedule();
}

void Process::schedule()
{
    if (!m_complete)
        return;
    const quint64 generation = m_generation;
    QTimer::singleShot(0, this, [this, generation] { run(generation); });
}

void Process::run(quint64 generation)
{
    if (generation != m_generation || !m_running)
        return;

    const RouteResult result = CommandRouter::route(m_command);
    QPointer<Process> self(this);
    if (result.handled) {
        emit started();
        if (!self || generation != m_generation)
            return;
        if (QPointer<DataStreamParser> out = m_stdout.data()) {
            out->reset();
            if (!result.stdoutText.isEmpty())
                out->feed(result.stdoutText.toUtf8());
            if (out)
                out->finish();
        }
        if (QPointer<DataStreamParser> err = m_stderr.data()) {
            err->reset();
            err->finish();
        }
        if (!self || generation != m_generation)
            return;
    }
    m_running = false;
    ++m_generation;
    emit runningChanged();
    if (self)
        emit exited(result.exitCode, 0 /* QProcess::NormalExit */);
}
