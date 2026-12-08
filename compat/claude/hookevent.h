// Núcleo dos eventos de hook do Claude Code (só QtCore): parse do JSON, texto de
// atividade da ilha e montagem das respostas. Testes: tests/claude/claude_test.cpp.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace claude {

enum class Kind { SessionStart, Prompt, PreTool, PostTool, Permission, Question, Notification,
                  Stop, SubagentStart, SubagentStop, SessionEnd, Unknown };

struct HookEvent {
    Kind kind = Kind::Unknown;
    QString sessionId, cwd, transcriptPath, toolName, toolUseId, prompt, message, notificationType;
    QJsonObject toolInput, toolResponse, raw;
    QJsonArray permissionSuggestions, backgroundTasks;
    bool stopHookActive = false;
    QString lastAssistantMessage, agentId, agentType;
    QList<qint64> ancestors; // o cliente do hook acrescenta sob a chave "ancestors"
};

// eventName = hook_event_name (vazio: lê do próprio JSON)
HookEvent parseHook(const QByteArray &json, const QString &eventName);
QString activityText(const QString &toolName, const QJsonObject &toolInput);
QString projectName(const QString &cwd); // nome da pasta
bool waitsForAnswer(Kind kind);          // Permission, Question, Stop

QJsonObject permissionReply(const QString &choice /* "allow"|"always"|"deny" */, const HookEvent &e);
// Formato documentado (allow + updatedInput.answers); useDenyFallback: deny com as respostas no motivo.
QJsonObject questionReply(const QStringList &answers /* uma por pergunta */, const HookEvent &e,
                          bool useDenyFallback = false);
QJsonObject stopReply(const QString &text); // vazio → {} (não bloqueia)

}
