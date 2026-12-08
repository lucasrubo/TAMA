// Estado puro das sessões do Claude Code: sessões, tarefas em background e a fila de
// avisos que esperam resposta (só QtCore, relógio injetado). Testes: tests/claude/claude_test.cpp.
#pragma once

#include "hookevent.h"

#include <QList>
#include <QStringList>
#include <QString>

#include <functional>

namespace claude {

enum class Status { Working, Waiting, Done, Idle };

struct BgTask {
    QString id, label;
    qint64 startedAt = 0;
};

struct Session {
    QString id, agent = QStringLiteral("claude"), project, cwd, transcriptPath, activity, lastPrompt;
    Status status = Status::Working;
    qint64 turnStartedAt = 0, lastEventAt = 0, doneAt = 0;
    QList<qint64> ancestors;
    QList<BgTask> background;
    // A lista de tarefas da sessão (TodoWrite, TaskCreate/TaskUpdate ou a do app desktop),
    // status de cada uma: pending | in_progress | completed. Vira o % de progresso da barra.
    QStringList taskIds, tasks;
    int tasksDone() const { return int(tasks.count(QStringLiteral("completed"))); }
};

struct Pending {
    quint64 id = 0;
    QString sessionId;
    Kind kind = Kind::Unknown;
    HookEvent event;
    qint64 queuedAt = 0;
    qint64 shownAt = 0; // 0 = ainda na fila
    int holdSec = 0;
};

class SessionTracker {
public:
    explicit SessionTracker(std::function<qint64()> now);

    void apply(const HookEvent &e);                   // atualiza sessões/background
    quint64 enqueue(const HookEvent &e, int holdSec); // aviso que espera; devolve id
    const Pending *current() const;                   // o já mostrado; senão o de maior prioridade
    void markShown(quint64 id);                       // começa o timer deste (só o atual)
    // shownAt + holdSec*1000 <= now; o atual que a ilha não mostrou em kShowGraceMs desde que virou
    // o atual; e qualquer um com min(holdSec + 30, 120) s na fila (corta antes dos 150 s do cliente)
    QList<quint64> expired() const;
    // "pronto" que chega com outro aviso na ilha sai na hora (não fica atrás de outro card)
    bool releaseNow(Kind kind) const;
    static constexpr qint64 kShowGraceMs = 3000;
    void resolve(quint64 id);                         // respondido, expirou ou cliente caiu
    void dropSession(const QString &sessionId);       // SessionEnd / processo morto
    QList<Session> sessions() const;                  // mais recente primeiro
    void prune(qint64 idleMs = 10 * 60 * 1000, qint64 goneMs = 60 * 60 * 1000);

private:
    Session &touch(const HookEvent &e);
    bool hasPending(const QString &sessionId) const;
    bool hasBlocking(const QString &sessionId) const;
    void syncCurrent(); // anota quando o atual mudou


    std::function<qint64()> m_now;
    QList<Session> m_sessions;
    QList<Pending> m_pending;
    quint64 m_nextId = 1;
    quint64 m_currentId = 0;
    qint64 m_currentSince = 0;
};

}
