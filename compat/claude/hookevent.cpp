#include "hookevent.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QRegularExpression>

namespace claude {

static Kind kindFor(const QString &name, const QString &tool)
{
    if (name == "PreToolUse")
        return tool == "AskUserQuestion" ? Kind::Question : Kind::PreTool;
    if (name == "SessionStart") return Kind::SessionStart;
    if (name == "UserPromptSubmit") return Kind::Prompt;
    if (name == "PostToolUse") return Kind::PostTool;
    if (name == "PermissionRequest") return Kind::Permission;
    if (name == "Notification") return Kind::Notification;
    if (name == "Stop") return Kind::Stop;
    if (name == "SubagentStart") return Kind::SubagentStart;
    if (name == "SubagentStop") return Kind::SubagentStop;
    if (name == "SessionEnd") return Kind::SessionEnd;
    return Kind::Unknown;
}

HookEvent parseHook(const QByteArray &json, const QString &eventName)
{
    HookEvent e;
    e.raw = QJsonDocument::fromJson(json).object();
    const QJsonObject &o = e.raw;
    e.sessionId = o.value("session_id").toString();
    e.cwd = o.value("cwd").toString();
    e.transcriptPath = o.value("transcript_path").toString();
    e.toolName = o.value("tool_name").toString();
    e.toolUseId = o.value("tool_use_id").toString();
    e.prompt = o.value("prompt").toString();
    e.message = o.value("message").toString();
    e.notificationType = o.value("notification_type").toString();
    e.toolInput = o.value("tool_input").toObject();
    e.toolResponse = o.value("tool_response").toObject();
    e.permissionSuggestions = o.value("permission_suggestions").toArray();
    e.backgroundTasks = o.value("background_tasks").toArray();
    e.stopHookActive = o.value("stop_hook_active").toBool();
    e.lastAssistantMessage = o.value("last_assistant_message").toString();
    e.agentId = o.value("agent_id").toString();
    e.agentType = o.value("agent_type").toString();
    for (const QJsonValue &v : o.value("ancestors").toArray())
        e.ancestors.append(qint64(v.toDouble()));
    const QString name = eventName.isEmpty() ? o.value("hook_event_name").toString() : eventName;
    e.kind = kindFor(name, e.toolName);
    return e;
}

static QString tr(const char *text)
{
    return QCoreApplication::translate("claude", text);
}

static QString baseName(const QString &path)
{
    return path.mid(path.lastIndexOf(QRegularExpression("[/\\\\]")) + 1);
}

QString activityText(const QString &toolName, const QJsonObject &in)
{
    if (toolName.isEmpty())
        return tr("Thinking");
    if (toolName == "Edit" || toolName == "Write" || toolName == "MultiEdit" || toolName == "NotebookEdit")
        return tr("Editing %1").arg(baseName(in.value("file_path").toString(in.value("notebook_path").toString())));
    if (toolName == "Read")
        return tr("Reading %1").arg(baseName(in.value("file_path").toString()));
    if (toolName == "Grep" || toolName == "Glob")
        return tr("Searching");
    if (toolName == "WebFetch" || toolName == "WebSearch")
        return tr("Browsing the web");
    if (toolName == "Agent" || toolName == "Task")
        return tr("Agent: %1").arg(in.value("description").toString());
    if (toolName == "Bash") {
        const QString cmd = in.value("command").toString();
        static const QRegularExpression build(R"(\b(build|cmake|make|ninja|msbuild|tsc|cargo build|go build)\b)");
        static const QRegularExpression test(R"(\b(test|tests|jest|vitest|pytest|ctest)\b)");
        if (build.match(cmd).hasMatch()) return tr("Building");
        if (test.match(cmd).hasMatch()) return tr("Testing");
        const QString desc = in.value("description").toString();
        if (!desc.isEmpty()) return desc;
        return tr("Running %1").arg(cmd.split(QRegularExpression("\\s+"), Qt::SkipEmptyParts).mid(0, 2).join(' '));
    }
    return tr("Usando %1").arg(toolName);
}

QString projectName(const QString &cwd)
{
    QString p = cwd;
    while (p.endsWith('/') || p.endsWith('\\'))
        p.chop(1);
    return baseName(p);
}

bool waitsForAnswer(Kind kind)
{
    return kind == Kind::Permission || kind == Kind::Question || kind == Kind::Stop;
}

QJsonObject permissionReply(const QString &choice, const HookEvent &e)
{
    QJsonObject decision;
    if (choice == "deny") {
        decision = {{"behavior", "deny"}, {"message", tr("Denied in TAMA")}};
    } else if (choice != "allow" && choice != "always") {
        return {}; // escolha desconhecida: sem decisão (nunca libera por engano)
    } else {
        decision = {{"behavior", "allow"}};
        if (choice == "always") {
            QJsonArray updates;
            for (const QJsonValue &s : e.permissionSuggestions)
                if (s.toObject().value("type").toString() == "addRules")
                    updates.append(s);
            if (updates.isEmpty()) {
                // sem addRules nas sugestões (ex.: comando composto): a ilha monta a regra
                QString content = e.toolInput.value("command").toString();
                if (content.isEmpty())
                    content = e.toolInput.value("file_path").toString();
                // sem conteúdo (WebFetch, MCP...) a regra liberaria a ferramenta inteira: só allow
                if (!content.isEmpty()) {
                    const QJsonObject rule{{"toolName", e.toolName}, {"ruleContent", content}};
                    updates.append(QJsonObject{{"type", "addRules"}, {"rules", QJsonArray{rule}},
                                               {"behavior", "allow"}, {"destination", "localSettings"}});
                }
            }
            if (!updates.isEmpty())
                decision.insert("updatedPermissions", updates);
        }
    }
    return {{"hookSpecificOutput", QJsonObject{{"hookEventName", "PermissionRequest"}, {"decision", decision}}}};
}

QJsonObject questionReply(const QStringList &answers, const HookEvent &e, bool useDenyFallback)
{
    const QJsonArray questions = e.toolInput.value("questions").toArray();
    QJsonObject map;
    QStringList lines;
    for (int i = 0; i < questions.size(); ++i) {
        const QString q = questions.at(i).toObject().value("question").toString();
        const QString a = i < answers.size() ? answers.at(i) : QString();
        map.insert(q, a);
        lines << q + " = " + a;
    }
    if (useDenyFallback)
        return {{"hookSpecificOutput", QJsonObject{{"hookEventName", "PreToolUse"},
                {"permissionDecision", "deny"},
                {"permissionDecisionReason", "The user answered in TAMA: " + lines.join("; ")}}}};
    QJsonObject input = e.toolInput;
    input.insert("answers", map);
    return {{"hookSpecificOutput", QJsonObject{{"hookEventName", "PreToolUse"},
            {"permissionDecision", "allow"}, {"updatedInput", input}}}};
}

QJsonObject stopReply(const QString &text)
{
    if (text.isEmpty())
        return {};
    return {{"decision", "block"}, {"reason", text}};
}

}
