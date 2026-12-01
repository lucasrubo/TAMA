#pragma once

// ILaunchSystem falso: apps de uma lista, pedidos de abrir anotados em `calls` (e, com
// logToFakeSystem, no log do TAMASHI2_SYSTEM=log:<arquivo>). Nunca abre nada.
#include "io/launchsystem.h"

#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QObject>
#include <QThread>
#include <QTimer>

#include <atomic>

namespace v2::sys {
void appendFakeLog(const QString &line);
}

class FakeLaunchSystem : public ILaunchSystem
{
public:
    QList<AppInfo> apps;        // lido (copiado) a cada enumerateApps
    int enumerateDelayMs = 0;   // enumerateApps demora isso (simula o COM do Shell lento)
    QStringList calls;          // "open <file>|<args>|<dir>" / "session <ação>", na thread principal
    std::atomic<int> enumerateCount{0};
    bool logToFakeSystem = false;

    QList<AppInfo> enumerateApps() override
    {
        ++enumerateCount;
        QList<AppInfo> copy;
        {
            QMutexLocker l(&m_mu);
            copy = apps;
        }
        if (enumerateDelayMs > 0)
            QThread::msleep(ulong(enumerateDelayMs));
        return copy;
    }

    // Como o real: o pedido só sai na próxima volta do laço.
    void openLater(const QString &file, const QString &args = {}, const QString &dir = {}) override
    {
        const QString line = QStringLiteral("open %1|%2|%3").arg(file, args, dir);
        QTimer::singleShot(0, &m_ctx, [this, line] {
            calls << line;
            if (logToFakeSystem)
                v2::sys::appendFakeLog(line + QStringLiteral(" = 1"));
        });
    }

    // Nome → caminho que findExecutable devolve (o falso nunca olha o disco nem o PATH).
    QHash<QString, QString> executables;

    QString terminalExecutable() override
    {
        const QString env = qEnvironmentVariable("TAMASHI2_FAKE_TERMINAL");
        return env.isEmpty() ? QStringLiteral("C:\\fake\\wt.exe") : env;
    }

    QString findExecutable(const QString &name) override { return executables.value(name); }

    // Como o real, nunca na hora: "session <nome>" na próxima volta do laço. Como o real,
    // uma de cada vez: outro pedido com um pendente é ignorado (e conta em ignoredSessions).
    // holdSession = a ação "fica rodando" depois de sair da fila (o real dentro do
    // SetSuspendState) até finishSession().
    bool holdSession = false;
    int ignoredSessions = 0;

    void sessionLater(SessionAction a) override
    {
        if (m_sessionBusy) {
            ++ignoredSessions;
            return;
        }
        m_sessionBusy = true;
        const QString line = QStringLiteral("session ") + sessionActionName(a);
        QTimer::singleShot(0, &m_ctx, [this, line] {
            calls << line;
            if (!holdSession)
                m_sessionBusy = false;
            if (logToFakeSystem)
                v2::sys::appendFakeLog(line + QStringLiteral(" = 1"));
        });
    }

    void finishSession() { m_sessionBusy = false; }

    // Para quem troca `apps` com uma carga em andamento.
    void setApps(const QList<AppInfo> &list)
    {
        QMutexLocker l(&m_mu);
        apps = list;
    }

private:
    QMutex m_mu;
    QObject m_ctx; // pedidos pendentes morrem com o falso
    bool m_sessionBusy = false;
};
