#include "sessiontracker.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>

namespace claude {

namespace {

int priority(Kind k)
{
    switch (k) {
    case Kind::Permission: return 0;
    case Kind::Question: return 1;
    default: return 2; // Stop
    }
}

QString bgLabel(const QJsonObject &o)
{
    const QString d = o.value("description").toString();
    return d.isEmpty() ? o.value("command").toString() : d;
}

void closeBg(Session &s, const QString &id)
{
    for (int i = 0; i < s.background.size(); ++i)
        if (s.background.at(i).id == id) {
            s.background.removeAt(i);
            return;
        }
}

// A lista de tarefas que o Claude mantém: guarda o status de cada item. Só a sessão principal
// (subagentes têm lista própria).
void applyTasks(Session &s, const QString &tool, const QJsonObject &in)
{
    const QString done = QStringLiteral("completed"), doing = QStringLiteral("in_progress"),
                  todo = QStringLiteral("pending");
    auto replace = [&](const QJsonArray &items) {
        s.tasks.clear();
        s.taskIds.clear();
        for (const QJsonValue &v : items) {
            s.tasks.append(v.toObject().value("status").toString(todo));
            s.taskIds.append(QString::number(s.tasks.size()));
        }
    };
    if (tool == QLatin1String("TodoWrite")) {
        replace(in.value("todos").toArray());
    } else if (tool == QLatin1String("TaskCreate")) {
        s.tasks.append(todo);
        s.taskIds.append(QString::number(s.taskIds.size() + 1));
    } else if (tool == QLatin1String("TaskUpdate")) {
        const int i = s.taskIds.indexOf(in.value("taskId").toVariant().toString());
        const QString st = in.value("status").toString();
        if (i < 0 || st.isEmpty())
            return;
        if (st == QLatin1String("deleted")) {
            s.tasks.removeAt(i);
            s.taskIds.removeAt(i);
        } else {
            s.tasks[i] = st;
        }
    } else if (tool.endsWith(QLatin1String("__update_plan"))) {
        if (in.contains("items"))
            replace(in.value("items").toArray());
        if (in.value("advance").toBool()) {
            const int cur = s.tasks.indexOf(doing);
            if (cur >= 0)
                s.tasks[cur] = done;
            const int next = s.tasks.indexOf(todo);
            if (next >= 0)
                s.tasks[next] = doing;
        }
        for (const QJsonValue &v : in.value("done").toArray()) {
            const int i = v.toInt() - 1;
            if (i >= 0 && i < s.tasks.size())
                s.tasks[i] = done;
        }
        const int start = in.value("start").toInt() - 1;
        if (start >= 0 && start < s.tasks.size())
            s.tasks[start] = doing;
    } else if (tool.endsWith(QLatin1String("__wrap_up"))) {
        for (QString &t : s.tasks)
            t = done;
    }
}

}

SessionTracker::SessionTracker(std::function<qint64()> now) : m_now(std::move(now)) {}

Session &SessionTracker::touch(const HookEvent &e)
{
    const qint64 t = m_now();
    for (Session &s : m_sessions)
        if (s.id == e.sessionId) {
            s.lastEventAt = t;
            if (!e.cwd.isEmpty() && e.cwd != s.cwd) {
                s.cwd = e.cwd;
                s.project = projectName(e.cwd);
            }
            if (!e.transcriptPath.isEmpty())
                s.transcriptPath = e.transcriptPath;
            if (!e.ancestors.isEmpty())
                s.ancestors = e.ancestors;
            return s;
        }
    Session s;
    s.id = e.sessionId;
    s.cwd = e.cwd;
    s.project = projectName(e.cwd);
    s.transcriptPath = e.transcriptPath;
    s.ancestors = e.ancestors;
    s.turnStartedAt = s.lastEventAt = t;
    m_sessions.append(s);
    return m_sessions.last();
}

// só Permission e Question seguram a sessão em Waiting (Stop não)
bool SessionTracker::hasBlocking(const QString &sessionId) const
{
    for (const Pending &p : m_pending)
        if (p.sessionId == sessionId && p.kind != Kind::Stop)
            return true;
    return false;
}

bool SessionTracker::hasPending(const QString &sessionId) const
{
    for (const Pending &p : m_pending)
        if (p.sessionId == sessionId)
            return true;
    return false;
}

void SessionTracker::apply(const HookEvent &e)
{
    if (e.sessionId.isEmpty())
        return;
    if (e.kind == Kind::SessionEnd) {
        dropSession(e.sessionId);
        return;
    }
    // abrir/retomar um chat (ex.: chat antigo no Claude desktop) não é trabalho: a sessão só
    // entra na lista com o primeiro prompt
    if (e.kind == Kind::SessionStart
        && std::none_of(m_sessions.cbegin(), m_sessions.cend(),
                        [&](const Session &x) { return x.id == e.sessionId; }))
        return;
    const qint64 t = m_now();
    Session &s = touch(e);
    const bool inSubagent = !e.agentId.isEmpty();

    switch (e.kind) {
    case Kind::Prompt: {
        s.status = Status::Working;
        const QString p = e.prompt.trimmed();
        if (p.startsWith(QLatin1String("<task-notification>"))) {
            static const QRegularExpression re("<task-id>(.*?)</task-id>",
                                               QRegularExpression::DotMatchesEverythingOption);
            const auto m = re.match(p);
            if (m.hasMatch())
                closeBg(s, m.captured(1).trimmed());
        } else {
            s.lastPrompt = e.prompt;
            s.turnStartedAt = t;
            s.activity.clear();
            // lista toda concluída é do pedido anterior
            if (!s.tasks.isEmpty() && s.tasksDone() == s.tasks.size()) {
                s.tasks.clear();
                s.taskIds.clear();
            }
        }
        break;
    }
    case Kind::PreTool:
        if (!inSubagent) {
            s.status = hasBlocking(s.id) ? Status::Waiting : Status::Working;
            s.activity = activityText(e.toolName, e.toolInput);
            applyTasks(s, e.toolName, e.toolInput);
        }
        break;
    case Kind::PostTool:
        if (!inSubagent) {
            s.status = hasBlocking(s.id) ? Status::Waiting : Status::Working;
            const QString bid = e.toolResponse.value("backgroundTaskId").toString();
            if (!bid.isEmpty()) {
                closeBg(s, bid);
                s.background.append({bid, bgLabel(e.toolInput), t});
            }
        }
        break;
    case Kind::Notification:
        // Só pedido de permissão ou pergunta espera você; "login successful", "idle" e afins
        // não mudam o status (sem tipo, das versões antigas, vale como antes).
        if (e.notificationType.isEmpty() || e.notificationType == QLatin1String("permission_prompt")
            || e.notificationType == QLatin1String("elicitation_dialog")) {
            s.status = Status::Waiting;
            s.activity = e.message;
        }
        break;
    case Kind::Permission:
    case Kind::Question:
        s.status = Status::Waiting;
        break;
    case Kind::SubagentStart:
        if (!e.agentId.isEmpty()) {
            closeBg(s, e.agentId);
            s.background.append({e.agentId, QCoreApplication::translate("claude", "Agent: %1").arg(e.agentType), t});
        }
        break;
    case Kind::SubagentStop:
        closeBg(s, e.agentId);
        break;
    case Kind::Stop: {
        s.status = Status::Done;
        s.doneAt = t;
        // a lista do Stop é a verdade: sem background_tasks (vazia ou ausente) não sobra nada
        QList<BgTask> list;
        for (const QJsonValue &v : e.backgroundTasks) {
            const QJsonObject o = v.toObject();
            if (o.value("status").toString() != QLatin1String("running"))
                continue;
            BgTask b;
            b.id = o.value("id").toString();
            b.label = bgLabel(o);
            b.startedAt = t;
            for (const BgTask &old : std::as_const(s.background))
                if (old.id == b.id)
                    b.startedAt = old.startedAt;
            list.append(b);
        }
        s.background = list;
        if (list.isEmpty())
            s.activity.clear();
        else
            s.activity = list.size() == 1 ? QCoreApplication::translate("claude", "Waiting on 1 task")
                                          : QCoreApplication::translate("claude", "Waiting on %1 tasks").arg(list.size());
        break;
    }
    default:
        break;
    }
}

quint64 SessionTracker::enqueue(const HookEvent &e, int holdSec)
{
    Pending p;
    p.id = m_nextId++;
    p.sessionId = e.sessionId;
    p.kind = e.kind;
    p.event = e;
    p.holdSec = holdSec;
    p.queuedAt = m_now();
    m_pending.append(p);
    syncCurrent();
    for (Session &s : m_sessions)
        if (s.id == e.sessionId && e.kind != Kind::Stop) {
            s.status = Status::Waiting;
            if (!e.message.isEmpty())
                s.activity = e.message;
        }
    return p.id;
}

const Pending *SessionTracker::current() const
{
    // o card já na tela fica até ser resolvido; a prioridade só ordena os que ainda não apareceram
    for (const Pending &p : m_pending)
        if (p.shownAt != 0)
            return &p;
    const Pending *best = nullptr;
    for (const Pending &p : m_pending)
        if (!best || priority(p.kind) < priority(best->kind))
            best = &p; // lista em ordem de chegada: empate fica com o primeiro
    return best;
}

void SessionTracker::markShown(quint64 id)
{
    // só o atual: marcar outro o tornaria o atual (fixo) e trocaria o card na tela
    const Pending *cur = current();
    if (!cur || cur->id != id)
        return;
    for (Pending &p : m_pending)
        if (p.id == id && p.shownAt == 0)
            p.shownAt = std::max<qint64>(m_now(), 1);
}

QList<quint64> SessionTracker::expired() const
{
    QList<quint64> out;
    const qint64 t = m_now();
    const Pending *cur = current();
    for (const Pending &p : m_pending) {
        const qint64 cap = qint64(std::min(p.holdSec + 30, 120)) * 1000;
        const bool timedOut = p.shownAt != 0 && p.shownAt + qint64(p.holdSec) * 1000 <= t;
        const bool notShown = cur && cur->id == p.id && p.shownAt == 0 && p.id == m_currentId
            && t - std::max(p.queuedAt, m_currentSince) >= kShowGraceMs;
        if (timedOut || notShown || t - p.queuedAt >= cap)
            out.append(p.id);
    }
    return out;
}

bool SessionTracker::releaseNow(Kind kind) const
{
    return kind == Kind::Stop && current() != nullptr;
}

void SessionTracker::syncCurrent()
{
    const Pending *cur = current();
    const quint64 id = cur ? cur->id : 0;
    if (id != m_currentId) {
        m_currentId = id;
        m_currentSince = m_now();
    }
}

void SessionTracker::resolve(quint64 id)
{
    for (int i = 0; i < m_pending.size(); ++i) {
        if (m_pending.at(i).id != id)
            continue;
        const Pending p = m_pending.takeAt(i);
        syncCurrent();
        if (!hasBlocking(p.sessionId))
            for (Session &s : m_sessions)
                if (s.id == p.sessionId && s.status == Status::Waiting && p.kind != Kind::Stop)
                    s.status = Status::Working;
        return;
    }
}

void SessionTracker::dropSession(const QString &sessionId)
{
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
                                   [&](const Pending &p) { return p.sessionId == sessionId; }),
                    m_pending.end());
    syncCurrent();
    m_sessions.erase(std::remove_if(m_sessions.begin(), m_sessions.end(),
                                    [&](const Session &s) { return s.id == sessionId; }),
                     m_sessions.end());
}

QList<Session> SessionTracker::sessions() const
{
    QList<Session> out = m_sessions;
    std::stable_sort(out.begin(), out.end(),
                     [](const Session &a, const Session &b) { return a.lastEventAt > b.lastEventAt; });
    return out;
}

void SessionTracker::prune(qint64 idleMs, qint64 goneMs)
{
    const qint64 t = m_now();
    const QList<Session> copy = m_sessions;
    for (const Session &s : copy) {
        const qint64 age = t - s.lastEventAt;
        if (age >= goneMs)
            dropSession(s.id);
        else if (age >= idleMs && !hasPending(s.id))
            for (Session &m : m_sessions)
                if (m.id == s.id)
                    m.status = Status::Idle;
    }
}

}
