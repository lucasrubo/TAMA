#pragma once

#include "datastream.h"

#include <QObject>
#include <QPointer>
#include <QQmlParserStatus>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

// No MSVC `stdout`/`stderr` são macros do CRT; o moc as expandiria nos nomes
// das propriedades. Só o moc vê este #undef.
#ifdef Q_MOC_RUN
#undef stdout
#undef stderr
#endif

// Process do Quickshell. Os comandos são Linux, então nada vira processo de
// verdade: o CommandRouter traduz o que tem rota e o resto termina com 127.
// Tudo é assíncrono (enfileirado): started() -> stdout -> running=false -> exited().
class Process : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QStringList command READ command WRITE setCommand NOTIFY commandChanged)
    Q_PROPERTY(bool running READ running WRITE setRunning NOTIFY runningChanged)
    Q_PROPERTY(QVariantMap environment READ environment WRITE setEnvironment NOTIFY environmentChanged)
    Q_PROPERTY(bool clearEnvironment READ clearEnvironment WRITE setClearEnvironment NOTIFY clearEnvironmentChanged)
    Q_PROPERTY(QString workingDirectory READ workingDirectory WRITE setWorkingDirectory NOTIFY workingDirectoryChanged)
    Q_PROPERTY(DataStreamParser *stdout READ stdoutParser WRITE setStdoutParser NOTIFY stdoutChanged)
    Q_PROPERTY(DataStreamParser *stderr READ stderrParser WRITE setStderrParser NOTIFY stderrChanged)
    Q_PROPERTY(bool stdinEnabled READ stdinEnabled WRITE setStdinEnabled NOTIFY stdinEnabledChanged)
    Q_PROPERTY(QVariant processId READ processId NOTIFY runningChanged)

public:
    explicit Process(QObject *parent = nullptr);

    QStringList command() const { return m_command; }
    void setCommand(const QStringList &command);
    bool running() const { return m_running; }
    void setRunning(bool running);
    QVariantMap environment() const { return m_environment; }
    void setEnvironment(const QVariantMap &environment);
    bool clearEnvironment() const { return m_clearEnvironment; }
    void setClearEnvironment(bool clear);
    QString workingDirectory() const { return m_workingDirectory; }
    void setWorkingDirectory(const QString &dir);
    DataStreamParser *stdoutParser() const { return m_stdout; }
    void setStdoutParser(DataStreamParser *parser);
    DataStreamParser *stderrParser() const { return m_stderr; }
    void setStderrParser(DataStreamParser *parser);
    bool stdinEnabled() const { return m_stdinEnabled; }
    void setStdinEnabled(bool enabled);
    QVariant processId() const { return {}; }

    // exec(["cmd", ...]) ou exec({command, environment, workingDirectory, clearEnvironment}).
    Q_INVOKABLE void exec(const QVariant &context);
    Q_INVOKABLE void startDetached();
    Q_INVOKABLE void signal(int signal);
    Q_INVOKABLE void write(const QString &data);

    void classBegin() override { m_complete = false; }
    void componentComplete() override;

signals:
    void commandChanged();
    void runningChanged();
    void environmentChanged();
    void clearEnvironmentChanged();
    void workingDirectoryChanged();
    void stdoutChanged();
    void stderrChanged();
    void stdinEnabledChanged();
    void started();
    void exited(int exitCode, int exitStatus);

private:
    void schedule();
    void run(quint64 generation);

    QStringList m_command;
    QVariantMap m_environment;
    QString m_workingDirectory;
    QPointer<DataStreamParser> m_stdout;
    QPointer<DataStreamParser> m_stderr;
    quint64 m_generation = 0;
    bool m_running = false;
    bool m_clearEnvironment = false;
    bool m_stdinEnabled = false;
    bool m_complete = true; // fora do QML já nasce pronto; classBegin() desliga
};
