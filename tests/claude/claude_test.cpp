// Testes do núcleo dos hooks do Claude (só QtCore).
#include "claude/contextusage.h"
#include "claude/hookevent.h"
#include "claude/holdpolicy.h"
#include "claude/oauthrefresh.h"
#include "claude/hookinstaller.h"
#include "claude/sessiontracker.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QTemporaryDir>

#include <cmath>
#include <cstdio>

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { ++failures; std::fprintf(stderr, "FALHOU %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (0)

// navegação por chaves (o operator[] encadeado do QJsonValue não compila aqui)
static QJsonValue g(QJsonValue v, std::initializer_list<const char *> path)
{
    for (const char *k : path)
        v = v.toObject().value(QLatin1String(k));
    return v;
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    CHECK(claude::activityText("Edit", {{"file_path", "E:/x/qml/Island.qml"}}) == "Editing Island.qml");
    CHECK(claude::activityText("Write", {{"file_path", "a/b.cpp"}}) == "Editing b.cpp");
    CHECK(claude::activityText("Read", {{"file_path", "a/b.cpp"}}) == "Reading b.cpp");
    CHECK(claude::activityText("Grep", {}) == "Searching");
    CHECK(claude::activityText("Glob", {}) == "Searching");
    CHECK(claude::activityText("Bash", {{"command", "cmake --build build"}}) == "Building");
    CHECK(claude::activityText("Bash", {{"command", "bun run build"}}) == "Building");
    CHECK(claude::activityText("Bash", {{"command", "bun test"}}) == "Testing");
    CHECK(claude::activityText("Bash", {{"command", "ls"}, {"description", "Lista arquivos"}}) == "Lista arquivos");
    CHECK(claude::activityText("Bash", {{"command", "git status"}}) == "Running git status");
    CHECK(claude::activityText("Agent", {{"description", "Revisar spec"}}) == "Agent: Revisar spec");
    CHECK(claude::activityText("WebFetch", {}) == "Browsing the web");
    CHECK(claude::activityText("", {}) == "Thinking");
    CHECK(claude::projectName("E:\\Projetos26\\tamashi") == "tamashi");
    CHECK(claude::projectName("E:/p/app/") == "app");

    // permissão
    auto p = claude::parseHook(R"({"session_id":"s1","cwd":"E:/p/app","tool_name":"Bash",
        "tool_input":{"command":"bun run build"},"permission_suggestions":[{"type":"addRules"}]})", "PermissionRequest");
    CHECK(p.kind == claude::Kind::Permission && p.sessionId == "s1");
    auto allow = claude::permissionReply("always", p).value("hookSpecificOutput").toObject().value("decision").toObject();
    CHECK(allow.value("behavior") == "allow" && allow.value("updatedPermissions").toArray().size() == 1);
    CHECK(g(claude::permissionReply("deny", p), {"hookSpecificOutput", "decision", "behavior"}) == "deny");
    CHECK(g(claude::permissionReply("deny", p), {"hookSpecificOutput", "decision", "message"}) == "Denied in TAMA");
    auto plain = claude::permissionReply("allow", p).value("hookSpecificOutput").toObject().value("decision").toObject();
    CHECK(plain.value("behavior") == "allow" && !plain.contains("updatedPermissions"));

    // sem addRules nas sugestões: a ilha monta a regra
    auto p2 = claude::parseHook(R"({"session_id":"s1","tool_name":"Bash","tool_input":{"command":"echo a && echo b"},
        "permission_suggestions":[{"type":"addDirectories","directories":["C:\\x"],"destination":"session"},
        {"type":"setMode","mode":"acceptEdits","destination":"session"}]})", "PermissionRequest");
    auto up = g(claude::permissionReply("always", p2), {"hookSpecificOutput", "decision", "updatedPermissions"}).toArray();
    CHECK(up.size() == 1);
    const QJsonObject r0 = up.at(0).toObject();
    CHECK(r0.value("type") == "addRules" && r0.value("behavior") == "allow" && r0.value("destination") == "localSettings");
    CHECK(r0.value("rules").toArray().at(0).toObject().value("toolName") == "Bash");
    CHECK(r0.value("rules").toArray().at(0).toObject().value("ruleContent") == "echo a && echo b");
    auto p3 = claude::parseHook(R"({"tool_name":"Edit","tool_input":{"file_path":"E:/a.txt"}})", "PermissionRequest");
    auto up3 = g(claude::permissionReply("always", p3), {"hookSpecificOutput", "decision", "updatedPermissions"}).toArray();
    CHECK(up3.at(0).toObject().value("rules").toArray().at(0).toObject().value("ruleContent") == "E:/a.txt");

    // escolha desconhecida não libera; "always" sem conteúdo vira allow simples
    CHECK(claude::permissionReply("", p).isEmpty() && claude::permissionReply("alow", p).isEmpty());
    auto p4 = claude::parseHook(R"({"tool_name":"WebFetch","tool_input":{"url":"https://x"}})", "PermissionRequest");
    auto d4 = g(claude::permissionReply("always", p4), {"hookSpecificOutput", "decision"}).toObject();
    CHECK(d4.value("behavior") == "allow" && !d4.contains("updatedPermissions"));

    // pergunta com duas questões
    auto q = claude::parseHook(R"({"session_id":"s1","tool_name":"AskUserQuestion","tool_input":{"questions":[
        {"question":"Cor?","options":[{"label":"Laranja"}]},{"question":"Tamanho?","options":[{"label":"P"}]}]}})", "PreToolUse");
    CHECK(q.kind == claude::Kind::Question);
    auto qa = g(claude::questionReply({"Laranja", "P"}, q), {"hookSpecificOutput"}).toObject();
    CHECK(qa.value("permissionDecision") == "allow" && qa.value("hookEventName") == "PreToolUse");
    const QJsonObject ui = qa.value("updatedInput").toObject();
    CHECK(ui.value("questions").toArray().size() == 2);
    CHECK(ui.value("answers").toObject().size() == 2);
    CHECK(ui.value("answers").toObject().value("Cor?") == "Laranja" && ui.value("answers").toObject().value("Tamanho?") == "P");
    auto qd = g(claude::questionReply({"Laranja", "P"}, q, true), {"hookSpecificOutput"}).toObject();
    CHECK(qd.value("permissionDecision") == "deny");
    CHECK(qd.value("permissionDecisionReason").toString().contains("Cor? = Laranja")
          && qd.value("permissionDecisionReason").toString().contains("Tamanho? = P"));

    // campos extras
    auto s = claude::parseHook(R"({"session_id":"s2","stop_hook_active":true,"last_assistant_message":"feito",
        "background_tasks":[{"id":"b1"}],"agent_id":"a1","agent_type":"Explore","tool_response":{"backgroundTaskId":"b1"},
        "ancestors":[10,20]})", "Stop");
    CHECK(s.kind == claude::Kind::Stop && s.stopHookActive && s.lastAssistantMessage == "feito");
    CHECK(s.backgroundTasks.size() == 1 && s.agentId == "a1" && s.agentType == "Explore");
    CHECK(s.toolResponse.value("backgroundTaskId") == "b1" && s.ancestors.size() == 2 && s.ancestors.at(1) == 20);
    CHECK(claude::parseHook("{}", "UserPromptSubmit").kind == claude::Kind::Prompt);
    CHECK(claude::parseHook("{}", "Bogus").kind == claude::Kind::Unknown);

    // stop
    const QJsonObject block{{"decision", "block"}, {"reason", "faz o commit"}};
    CHECK(claude::stopReply("faz o commit") == block);
    CHECK(claude::stopReply("").isEmpty());
    CHECK(claude::waitsForAnswer(claude::Kind::Stop) && !claude::waitsForAnswer(claude::Kind::PreTool));

    // contexto % pelo transcript
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const QString tr = dir.filePath("s1.jsonl");
    {
        QFile f(tr);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("{\"type\":\"user\",\"message\":{\"content\":\"oi\"}}\n");
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":1000,\"output_tokens\":5}}}\n");
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":5000,\"output_tokens\":5}}}\n");
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":42000,\"output_tokens\":5}}}\n");
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tok"); // linha cortada
    }
    const claude::ContextUsage cu = claude::readContextUsage(tr);
    CHECK(cu.used == 42000 && cu.window == 200000 && cu.model == "claude-opus-5-5");
    CHECK(std::fabs(cu.ratio() - 0.21) < 1e-9);

    // cache conta: input + cache lido + cache escrito; [1m] = janela de 1M
    const QString tr2 = dir.filePath("s2.jsonl");
    {
        QFile f(tr2);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text));
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5[1m]\",\"usage\":{\"input_tokens\":3,\"cache_read_input_tokens\":100,\"cache_creation_input_tokens\":200,\"output_tokens\":9}}}\n");
    }
    const claude::ContextUsage cu2 = claude::readContextUsage(tr2);
    CHECK(cu2.used == 303 && cu2.window == 1000000);
    CHECK(claude::contextWindow("claude-opus-5-5[1m]") == 1000000);
    CHECK(claude::contextWindow("claude-sonnet-5-1m") == 1000000);
    CHECK(claude::contextWindow("claude-opus-5-5") == 200000);
    CHECK(claude::readContextUsage(dir.filePath("nao-existe.jsonl")).used == 0);
    // id sem [1m] mas com mais de 200k usados: é a janela de 1M (nada de 216%)
    {
        const QString tr3 = dir.filePath("s3.jsonl");
        QFile f(tr3);
        f.open(QIODevice::WriteOnly);
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":2,\"cache_read_input_tokens\":431998,\"cache_creation_input_tokens\":0}}}\n");
        f.close();
        const claude::ContextUsage cu3 = claude::readContextUsage(tr3);
        CHECK(cu3.window == 1000000 && cu3.ratio() < 0.44);
    }

    // 5 MB: o último uso no fim do arquivo é achado pela leitura do fim
    const QString big = dir.filePath("big.jsonl");
    {
        QFile f(big);
        CHECK(f.open(QIODevice::WriteOnly | QIODevice::Text));
        const QByteArray filler = "{\"type\":\"user\",\"message\":{\"content\":\"" + QByteArray(1000, 'x') + "\"}}\n";
        for (int i = 0; i < 5200; ++i)
            f.write(filler);
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":77777,\"output_tokens\":1}}}\n");
    }
    CHECK(QFileInfo(big).size() > 5 * 1024 * 1024);
    CHECK(claude::readContextUsage(big).used == 77777);

    // título: o custom-title mais recente (app ou /rename); sem ele, vazio
    CHECK(cu.title.isEmpty());
    {
        const QString tr4 = dir.filePath("s4.jsonl");
        QFile f(tr4);
        f.open(QIODevice::WriteOnly);
        f.write("{\"type\":\"custom-title\",\"customTitle\":\"Velho\",\"sessionId\":\"x\"}\n");
        f.write("{\"type\":\"assistant\",\"message\":{\"model\":\"claude-opus-5-5\",\"usage\":{\"input_tokens\":10}}}\n");
        f.write("{\"type\":\"custom-title\",\"customTitle\":\" Ilha nova \",\"sessionId\":\"x\"}\n");
        f.write("{\"type\":\"user\",\"message\":{\"content\":\"fala do \\\"custom-title\\\"\"}}\n");
        f.close();
        const claude::ContextUsage cu4 = claude::readContextUsage(tr4);
        CHECK(cu4.title == "Ilha nova" && cu4.used == 10);
    }

    // rastreador de sessões e fila de avisos
    {
        using namespace claude;
        qint64 t = 0;
        auto ev = [](Kind k, const QString &sid) {
            HookEvent e;
            e.kind = k;
            e.sessionId = sid;
            e.cwd = "E:/p/" + sid;
            return e;
        };
        {
            // notificação: só permissão/pergunta espera você ("login successful" não)
            SessionTracker tr([&] { return t; });
            HookEvent p = ev(Kind::Prompt, "N");
            p.prompt = "oi";
            tr.apply(p);
            HookEvent n = ev(Kind::Notification, "N");
            n.notificationType = "auth_success";
            n.message = "Claude Code login successful";
            tr.apply(n);
            CHECK(tr.sessions().first().status == Status::Working && tr.sessions().first().activity.isEmpty());
            n.notificationType = "permission_prompt";
            n.message = "Claude needs your permission";
            tr.apply(n);
            CHECK(tr.sessions().first().status == Status::Waiting);
        }
        {
            // lista de tarefas: TodoWrite, TaskCreate/TaskUpdate e a do app desktop
            SessionTracker tr([&] { return t; });
            HookEvent p = ev(Kind::Prompt, "T");
            p.prompt = "faz";
            tr.apply(p);
            auto tool = [&](const QString &name, const QJsonObject &in) {
                HookEvent e = ev(Kind::PreTool, "T");
                e.toolName = name;
                e.toolInput = in;
                tr.apply(e);
                const Session s = tr.sessions().first();
                return qMakePair(s.tasksDone(), int(s.tasks.size()));
            };
            const QJsonArray todos{QJsonObject{{"status", "completed"}}, QJsonObject{{"status", "in_progress"}},
                                   QJsonObject{{"status", "pending"}}, QJsonObject{{"status", "pending"}}};
            CHECK(tool("TodoWrite", {{"todos", todos}}) == qMakePair(1, 4));
            CHECK(tool("mcp__ccd_turn__update_plan", {{"items", todos}}) == qMakePair(1, 4));
            CHECK(tool("mcp__ccd_turn__update_plan", {{"advance", true}}) == qMakePair(2, 4));
            CHECK(tool("mcp__ccd_turn__update_plan", {{"done", QJsonArray{3}}, {"start", 4}}) == qMakePair(3, 4));
            CHECK(tool("mcp__ccd_turn__wrap_up", {{"recap", "ok"}}) == qMakePair(4, 4));
            tr.apply(p); // pedido novo: a lista toda concluída sai
            CHECK(tr.sessions().first().tasks.isEmpty());
            CHECK(tool("TaskCreate", {{"subject", "a"}}) == qMakePair(0, 1));
            CHECK(tool("TaskCreate", {{"subject", "b"}}) == qMakePair(0, 2));
            CHECK(tool("TaskUpdate", {{"taskId", "1"}, {"status", "completed"}}) == qMakePair(1, 2));
            CHECK(tool("TaskUpdate", {{"taskId", "2"}, {"status", "deleted"}}) == qMakePair(1, 1));
        }
        {
            // abrir um chat antigo (SessionStart sem prompt) não entra na lista
            SessionTracker tr([&] { return t; });
            t = 50;
            tr.apply(ev(Kind::SessionStart, "R"));
            CHECK(tr.sessions().isEmpty());
            HookEvent p = ev(Kind::Prompt, "R");
            p.prompt = "oi";
            tr.apply(p);
            CHECK(tr.sessions().first().status == Status::Working);
            tr.apply(ev(Kind::Stop, "R"));
            tr.apply(ev(Kind::SessionStart, "R")); // retomar uma conhecida mantém o estado
            CHECK(tr.sessions().first().status == Status::Done);
        }
        {
            SessionTracker tr([&] { return t; });
            t = 100;
            HookEvent p = ev(Kind::Prompt, "A");
            p.prompt = "faz isso";
            tr.apply(p);
            CHECK(tr.sessions().size() == 1);
            CHECK(tr.sessions().first().status == Status::Working && tr.sessions().first().turnStartedAt == 100);
            CHECK(tr.sessions().first().lastPrompt == "faz isso" && tr.sessions().first().project == "A");
            HookEvent pt = ev(Kind::PreTool, "A");
            pt.toolName = "Edit";
            pt.toolInput = {{"file_path", "x/X.cpp"}};
            tr.apply(pt);
            CHECK(tr.sessions().first().activity == "Editing X.cpp");
            // hook dentro de subagente não mexe na atividade da sessão principal
            t = 150;
            HookEvent sub = ev(Kind::PreTool, "A");
            sub.agentId = "ag";
            sub.toolName = "Read";
            sub.toolInput = {{"file_path", "x/Y.cpp"}};
            tr.apply(sub);
            CHECK(tr.sessions().first().activity == "Editing X.cpp" && tr.sessions().first().lastEventAt == 150);
            t = 200;
            tr.apply(ev(Kind::Stop, "A"));
            CHECK(tr.sessions().first().status == Status::Done && tr.sessions().first().doneAt == 200);
            HookEvent anc = ev(Kind::PreTool, "A");
            anc.ancestors = {1, 2};
            tr.apply(anc);
            tr.apply(ev(Kind::PostTool, "A")); // vazio não apaga
            CHECK(tr.sessions().first().ancestors == QList<qint64>({1, 2}));
        }
        {
            // fila: A (t=0) e B (t=1000)
            SessionTracker tr([&] { return t; });
            t = 0;
            const quint64 a = tr.enqueue(ev(Kind::Permission, "A"), 20);
            t = 1000;
            const quint64 b = tr.enqueue(ev(Kind::Permission, "B"), 20);
            CHECK(tr.current() && tr.current()->id == a);
            tr.markShown(a);
            t = 25000;
            CHECK(tr.expired() == QList<quint64>({a}));
            tr.resolve(a);
            CHECK(tr.current() && tr.current()->id == b);
            CHECK(tr.expired().isEmpty()); // b virou o atual agora: tem a folga pra aparecer
        }
        {
            // a ilha não mostrou o atual em 3 s: solta
            SessionTracker tr([&] { return t; });
            t = 0;
            const quint64 a = tr.enqueue(ev(Kind::Permission, "A"), 20);
            CHECK(tr.current()->queuedAt == 0);
            t = 2999;
            CHECK(tr.expired().isEmpty());
            t = 3000;
            CHECK(tr.expired() == QList<quint64>({a}));
            tr.markShown(a); // mostrado: volta a valer o hold
            CHECK(tr.expired().isEmpty());
        }
        {
            // a folga conta de quando virou o atual, não de quando entrou na fila
            SessionTracker tr([&] { return t; });
            t = 0;
            const quint64 a = tr.enqueue(ev(Kind::Permission, "A"), 20);
            const quint64 b = tr.enqueue(ev(Kind::Permission, "B"), 20);
            tr.markShown(a);
            CHECK(tr.expired().isEmpty()); // b não é o atual
            t = 2500;
            tr.resolve(a);
            t = 5499;
            CHECK(tr.expired().isEmpty());
            t = 5500;
            CHECK(tr.expired() == QList<quint64>({b}));
        }
        {
            // teto: min(hold + 30, 120) s na fila, mesmo atrás de outro
            SessionTracker tr([&] { return t; });
            t = 0;
            const quint64 a = tr.enqueue(ev(Kind::Permission, "A"), 120);
            const quint64 b = tr.enqueue(ev(Kind::Permission, "B"), 20);
            const quint64 c = tr.enqueue(ev(Kind::Question, "C"), 120);
            tr.markShown(a);
            t = 49999;
            CHECK(tr.expired().isEmpty());
            t = 50000;
            CHECK(tr.expired() == QList<quint64>({b}));
            tr.resolve(b);
            t = 119999;
            CHECK(tr.expired().isEmpty());
            t = 120000;
            CHECK(tr.expired() == QList<quint64>({a, c})); // a pelo hold, c pelo teto de 120 s
        }
        {
            // "pronto" com outro aviso na ilha sai na hora
            SessionTracker tr([&] { return t; });
            t = 0;
            CHECK(!tr.releaseNow(Kind::Stop));
            tr.enqueue(ev(Kind::Permission, "A"), 20);
            CHECK(tr.releaseNow(Kind::Stop));
            CHECK(!tr.releaseNow(Kind::Permission) && !tr.releaseNow(Kind::Question));
        }
        {
            // card na tela é fixo: Pergunta mostrada, chega Permissão -> segue a Pergunta
            SessionTracker tr([&] { return t; });
            t = 0;
            const quint64 q = tr.enqueue(ev(Kind::Question, "A"), 20);
            tr.markShown(q);
            t = 1000;
            const quint64 perm = tr.enqueue(ev(Kind::Permission, "B"), 20);
            CHECK(tr.current() && tr.current()->id == q);
            tr.markShown(perm); // não é o atual: ignorado
            CHECK(tr.current()->id == q);
            CHECK(tr.current()->shownAt == 1);
            t = 5000;
            CHECK(tr.expired().isEmpty()); // a Permissão espera sem a folga de 3 s correr
            tr.resolve(q);
            CHECK(tr.current() && tr.current()->id == perm && tr.current()->shownAt == 0);
            t = 7999;
            CHECK(tr.expired().isEmpty());
            t = 8000;
            CHECK(tr.expired() == QList<quint64>({perm}));
        }
        {
            // sem nada mostrado, a prioridade manda (Permissão passa a Pergunta da fila)
            SessionTracker tr([&] { return t; });
            t = 0;
            tr.enqueue(ev(Kind::Question, "A"), 20);
            const quint64 perm = tr.enqueue(ev(Kind::Permission, "B"), 20);
            CHECK(tr.current()->id == perm);
        }
        {
            SessionTracker tr([&] { return t; });
            t = 0;
            tr.enqueue(ev(Kind::Stop, "B"), 5);
            const quint64 perm = tr.enqueue(ev(Kind::Permission, "A"), 20);
            CHECK(tr.current()->id == perm);
            const quint64 q = tr.enqueue(ev(Kind::Question, "C"), 20);
            tr.resolve(perm);
            CHECK(tr.current()->id == q);
        }
        {
            SessionTracker tr([&] { return t; });
            t = 0;
            tr.apply(ev(Kind::Prompt, "A"));
            tr.enqueue(ev(Kind::Permission, "A"), 20);
            CHECK(tr.sessions().first().status == Status::Waiting);
            tr.dropSession("A");
            CHECK(tr.current() == nullptr && tr.sessions().isEmpty());
        }
        {
            // Waiting -> Working ao resolver; Stop continua Done
            SessionTracker tr([&] { return t; });
            t = 0;
            tr.apply(ev(Kind::Prompt, "A"));
            const quint64 id = tr.enqueue(ev(Kind::Permission, "A"), 20);
            tr.resolve(id);
            CHECK(tr.sessions().first().status == Status::Working);
            tr.apply(ev(Kind::Stop, "A"));
            const quint64 s = tr.enqueue(ev(Kind::Stop, "A"), 5);
            tr.resolve(s);
            CHECK(tr.sessions().first().status == Status::Done);
            HookEvent n = ev(Kind::Notification, "A");
            n.message = "preciso de você";
            tr.apply(n);
            CHECK(tr.sessions().first().status == Status::Waiting && tr.sessions().first().activity == "preciso de você");
        }
        {
            // Stop pendente não segura Waiting
            SessionTracker tr([&] { return t; });
            t = 0;
            tr.apply(ev(Kind::Prompt, "A"));
            tr.apply(ev(Kind::Stop, "A"));
            tr.enqueue(ev(Kind::Stop, "A"), 5);
            tr.apply(ev(Kind::Prompt, "A"));
            HookEvent pt = ev(Kind::PreTool, "A");
            pt.toolName = "Edit";
            tr.apply(pt);
            CHECK(tr.sessions().first().status == Status::Working);
            tr.apply(ev(Kind::Prompt, "B"));
            const quint64 perm = tr.enqueue(ev(Kind::Permission, "B"), 20);
            tr.enqueue(ev(Kind::Stop, "B"), 5);
            tr.resolve(perm);
            for (const Session &s : tr.sessions())
                if (s.id == "B")
                    CHECK(s.status == Status::Working);
        }
        {
            // background: bash em background, task-notification, subagente, Stop com backgroundTasks
            SessionTracker tr([&] { return t; });
            t = 10;
            tr.apply(ev(Kind::Prompt, "A"));
            HookEvent po = ev(Kind::PostTool, "A");
            po.toolName = "Bash";
            po.toolInput = {{"command", "npm run dev"}, {"run_in_background", true}};
            po.toolResponse = {{"backgroundTaskId", "bx1"}};
            tr.apply(po);
            CHECK(tr.sessions().first().background.size() == 1 && tr.sessions().first().background.first().label == "npm run dev");
            t = 50;
            HookEvent n = ev(Kind::Prompt, "A");
            n.prompt = "  <task-notification>\n<task-id>bx1</task-id>\n</task-notification>";
            tr.apply(n);
            CHECK(tr.sessions().first().background.isEmpty());
            CHECK(tr.sessions().first().lastPrompt.isEmpty() && tr.sessions().first().turnStartedAt == 10);
            CHECK(tr.sessions().first().status == Status::Working);
            HookEvent ss = ev(Kind::SubagentStart, "A");
            ss.agentId = "ag1";
            ss.agentType = "Explore";
            tr.apply(ss);
            CHECK(tr.sessions().first().background.size() == 1 && tr.sessions().first().background.first().label == "Agent: Explore");
            HookEvent se = ev(Kind::SubagentStop, "A");
            se.agentId = "ag1";
            tr.apply(se);
            CHECK(tr.sessions().first().background.isEmpty());
            HookEvent st = ev(Kind::Stop, "A");
            st.backgroundTasks = QJsonArray{QJsonObject{{"id", "b1"}, {"type", "shell"}, {"status", "running"}, {"description", "servidor"}},
                                            QJsonObject{{"id", "b2"}, {"status", "completed"}, {"command", "x"}}};
            tr.apply(st);
            CHECK(tr.sessions().first().background.size() == 1 && tr.sessions().first().background.first().label == "servidor");
            CHECK(tr.sessions().first().activity == "Waiting on 1 task" && tr.sessions().first().status == Status::Done);
            HookEvent st2 = ev(Kind::Stop, "A");
            st2.backgroundTasks = QJsonArray{QJsonObject{{"id", "b2"}, {"status", "completed"}}};
            tr.apply(st2);
            CHECK(tr.sessions().first().activity.isEmpty() && tr.sessions().first().background.isEmpty());
            st2.backgroundTasks = QJsonArray{QJsonObject{{"id", "b3"}, {"status", "running"}, {"command", "a"}},
                                             QJsonObject{{"id", "b4"}, {"status", "running"}, {"command", "b"}}};
            tr.apply(st2);
            CHECK(tr.sessions().first().activity == "Waiting on 2 tasks");
            // Stop sem background_tasks: limpa (sem linhas velhas no "Agora")
            tr.apply(ev(Kind::Stop, "A"));
            CHECK(tr.sessions().first().background.isEmpty() && tr.sessions().first().activity.isEmpty());
            st2.backgroundTasks = QJsonArray{QJsonObject{{"id", "b5"}, {"status", "running"}, {"command", "a"}}};
            tr.apply(st2);
            CHECK(tr.sessions().first().background.size() == 1);
            st2.backgroundTasks = QJsonArray{};
            tr.apply(st2);
            CHECK(tr.sessions().first().background.isEmpty());
        }
        {
            SessionTracker tr([&] { return t; });
            t = 0;
            tr.apply(ev(Kind::Prompt, "A"));
            t = 11 * 60 * 1000;
            tr.prune();
            CHECK(tr.sessions().size() == 1 && tr.sessions().first().status == Status::Idle);
            t = 61 * 60 * 1000;
            tr.prune();
            CHECK(tr.sessions().isEmpty());
        }
    }

    {
        // instalar/remover hooks
        using namespace claude;
        const QString exe = "C:/Program Files/TAMA/tamashi2-hook.exe";
        const QJsonObject s0;
        const QJsonObject inst = installHooks(s0, exe);
        CHECK(inst.value("hooks").toObject().size() == 10);
        CHECK(installState(inst, exe) == InstallState::Installed);
        CHECK(installState(s0, exe) == InstallState::Missing);
        CHECK(removeHooks(inst) == s0);
        const auto firstGroup = [](const QJsonObject &s, const char *ev) { return g(s, {"hooks", ev}).toArray().first().toObject(); };
        const auto firstHook = [&](const QJsonObject &s, const char *ev) { return firstGroup(s, ev).value("hooks").toArray().first().toObject(); };
        CHECK(firstHook(inst, "PreToolUse").value("timeout").toInt() == 150);
        CHECK(firstHook(inst, "PermissionRequest").value("timeout").toInt() == 150);
        CHECK(firstHook(inst, "Stop").value("timeout").toInt() == 150);
        CHECK(firstHook(inst, "PostToolUse").value("timeout").toInt() == 5);
        CHECK(firstGroup(inst, "Stop").value("matcher").isUndefined());
        CHECK(firstGroup(inst, "PostToolUse").value("matcher").toString() == "*");
        CHECK(firstHook(inst, "SessionEnd").value("command").toString() == "\"" + exe + "\"");

        const QJsonObject foreign{{"statusLine", QJsonObject{{"type", "command"}, {"command", "node s.js"}}},
                                  {"hooks", QJsonObject{{"PreToolUse", QJsonArray{QJsonObject{{"matcher", "Bash"},
                                      {"hooks", QJsonArray{QJsonObject{{"type", "command"}, {"command", "node x.js"}}}}}}}}}};
        const QJsonObject withT = installHooks(foreign, exe);
        CHECK(withT.value("statusLine") == foreign.value("statusLine"));
        CHECK(g(withT, {"hooks", "PreToolUse"}).toArray().size() == 2);
        CHECK(firstGroup(withT, "PreToolUse") == firstGroup(foreign, "PreToolUse"));
        CHECK(removeHooks(withT) == foreign);
        CHECK(installHooks(withT, exe) == withT); // idempotente

        const QString exe2 = "D:/outro/tamashi2-hook.exe";
        CHECK(installState(withT, exe2) == InstallState::Outdated);
        const QJsonObject re = installHooks(withT, exe2);
        CHECK(installState(re, exe2) == InstallState::Installed);
        CHECK(g(re, {"hooks", "PreToolUse"}).toArray().size() == 2 && g(re, {"hooks", "Stop"}).toArray().size() == 1);

        // entradas do Tamashi v1 (tamashi-hook.exe): o TAMA marca como desatualizada e troca
        const QString v1 = "C:/Users/x/AppData/Local/Programs/Tamashi/tamashi-hook.exe";
        const QJsonObject old = installHooks(foreign, v1);
        CHECK(installState(old, exe) == InstallState::Outdated);
        const QJsonObject migrated = installHooks(old, exe);
        CHECK(installState(migrated, exe) == InstallState::Installed);
        CHECK(migrated == withT); // nenhuma entrada do v1 sobra
        CHECK(removeHooks(old) == foreign);

        QTemporaryDir dir;
        const QString p = dir.filePath("sub/settings.json");
        bool ok = false;
        CHECK(readSettings(p, &ok).isEmpty() && ok);
        CHECK(writeSettings(p, foreign)); // cria a pasta; sem arquivo anterior, sem backup
        CHECK(!QFileInfo::exists(p + ".tama-bak"));
        QFile fr(p);
        CHECK(fr.open(QIODevice::ReadOnly));
        const QByteArray first = fr.readAll();
        fr.close();
        CHECK(!first.startsWith("\xEF\xBB\xBF") && first.contains("\n  "));
        CHECK(writeSettings(p, withT));
        QFile bak(p + ".tama-bak");
        CHECK(bak.open(QIODevice::ReadOnly) && bak.readAll() == first);
        CHECK(readSettings(p, &ok) == withT && ok);

        QFile e(dir.filePath("vazio.json"));
        e.open(QIODevice::WriteOnly);
        e.close();
        CHECK(readSettings(e.fileName(), &ok).isEmpty() && ok);
        QFile b(dir.filePath("bom.json"));
        b.open(QIODevice::WriteOnly);
        b.write("\xEF\xBB\xBF{\"a\":1}");
        b.close();
        CHECK(readSettings(b.fileName(), &ok).value("a").toInt() == 1 && ok);
        QFile bad(dir.filePath("ruim.json"));
        bad.open(QIODevice::WriteOnly);
        bad.write("{ nao e json");
        bad.close();
        CHECK(readSettings(bad.fileName(), &ok).isEmpty() && !ok);
        // existe e não abre (aqui: uma pasta) -> não é "vazio"
        CHECK(QDir().mkpath(dir.filePath("pasta.json")));
        CHECK(readSettings(dir.filePath("pasta.json"), &ok).isEmpty() && !ok);

        // --claude-hooks off / Remover: só as entradas do Tamashi; nada a tirar não grava
        const QString rp = dir.filePath("rm/settings.json");
        CHECK(removeHooksFile(rp) == RemoveResult::Unchanged && !QFileInfo::exists(rp));
        CHECK(writeSettings(rp, withT));
        QFile::remove(rp + ".tama-bak");
        CHECK(removeHooksFile(rp) == RemoveResult::Removed);
        CHECK(readSettings(rp, &ok) == foreign && ok);
        CHECK(QFileInfo::exists(rp + ".tama-bak"));
        QFile::remove(rp + ".tama-bak");
        CHECK(removeHooksFile(rp) == RemoveResult::Unchanged && !QFileInfo::exists(rp + ".tama-bak"));
        CHECK(removeHooksFile(bad.fileName()) == RemoveResult::Unreadable);
        QFile badAfter(bad.fileName());
        CHECK(badAfter.open(QIODevice::ReadOnly) && badAfter.readAll() == "{ nao e json");
        CHECK(removeHooksFile(dir.filePath("pasta.json")) == RemoveResult::Unreadable);
    }

    // quando a ilha segura
    {
        using namespace claude;
        CHECK(alertType(Kind::Permission) == "permission" && alertType(Kind::Question) == "question");
        CHECK(alertType(Kind::Stop) == "done" && alertType(Kind::PreTool).isEmpty());
        CHECK(holdSeconds(Kind::Permission, 20, 30) == 20 && holdSeconds(Kind::Question, 20, 30) == 20);
        CHECK(holdSeconds(Kind::Stop, 20, 30) == 30 && holdSeconds(Kind::PreTool, 20, 30) == 0);

        HoldInput base;
        base.kind = Kind::Permission;
        base.holdSec = 20;
        CHECK(shouldHold(base));
        HoldInput h = base;
        h.kind = Kind::PreTool;
        CHECK(!shouldHold(h)); // não espera resposta
        h = base; h.holdSec = 0;
        CHECK(!shouldHold(h)); // hold desligado
        h = base; h.mode = "pulse";
        CHECK(!shouldHold(h));
        h = base; h.mode = "off";
        CHECK(!shouldHold(h));
        h = base; h.hiddenProject = true;
        CHECK(!shouldHold(h));
        h = base; h.sessionFocused = true;
        CHECK(!shouldHold(h));
        h = base; h.fullscreenApp = true;
        CHECK(!shouldHold(h)); // Silêncio + tela cheia de outro app
        h.quiet = false;
        CHECK(shouldHold(h));  // sem Silêncio a ilha aparece por cima
        h = base; h.desktop = true;
        CHECK(!shouldHold(h)); // plano B: Desktop solta
        h.interactiveDesktop = true;
        CHECK(shouldHold(h));
        h = base; h.kind = Kind::Stop; h.holdSec = 30;
        CHECK(shouldHold(h));
        h.stopHookActive = true;
        CHECK(!shouldHold(h)); // evita laço
        h = base; h.kind = Kind::Question;
        CHECK(shouldHold(h));

        CHECK(isLoud(base));
        h = base; h.sessionFocused = true;
        CHECK(!isLoud(h));
        h = base; h.fullscreenApp = true;
        CHECK(!isLoud(h));
        h.quiet = false;
        CHECK(isLoud(h));
        h = base; h.desktop = true; // Desktop solta mas ainda avisa
        CHECK(!shouldHold(h) && isLoud(h));

        CHECK(clampHold(0) == 0 && clampHold(10) == 10 && clampHold(20) == 20 && clampHold(30) == 30);
        CHECK(clampHold(60) == 60 && clampHold(120) == 120);
        CHECK(clampHold(-5) == 0 && clampHold(4) == 0 && clampHold(6) == 10 && clampHold(15) == 10);
        CHECK(clampHold(25) == 20 && clampHold(45) == 30 && clampHold(50) == 60 && clampHold(90) == 60);
        CHECK(clampHold(100) == 120 && clampHold(500) == 120);

        const QString desk = "C:\\Program Files\\WindowsApps\\Claude_3.1623.0.0_x64__pzs8sxrjxfjjc\\app\\claude.exe";
        const QString bundled = "C:\\Users\\u\\AppData\\Local\\Claude-Data\\claude_x\\claude-code\\2.1\\a\\claude.exe";
        CHECK(isDesktopChain({"C:\\Windows\\System32\\cmd.exe", bundled, desk, "C:\\Windows\\sihost.exe"}));
        CHECK(isDesktopChain({"C:/x/bash.exe", "C:/Users/u/AppData/Local/AnthropicClaude/app-1.0/Claude.exe"}));
        CHECK(isDesktopChain({"C:\\x\\cmd.exe", "C:\\Users\\u\\.local\\bin\\claude.exe", "C:\\y\\CLAUDE.EXE"}));
        CHECK(!isDesktopChain({"C:\\x\\cmd.exe", "C:\\Users\\u\\.local\\bin\\claude.exe", "C:\\w\\pwsh.exe",
                               "C:\\w\\WindowsTerminal.exe"}));
        CHECK(!isDesktopChain({"C:\\nodejs\\node.exe", "C:\\w\\pwsh.exe", "C:\\Windows\\explorer.exe"}));
        CHECK(!isDesktopChain({}));

        CHECK(isShellHost("C:\\Windows\\explorer.exe") && isShellHost("C:/Windows/System32/SIHOST.EXE"));
        CHECK(!isShellHost("C:\\w\\WindowsTerminal.exe"));
        const QList<qint64> anc{10, 20, 30, 40};
        const QStringList paths{"C:\\g\\bash.exe", "C:\\n\\node.exe", "C:\\w\\WindowsTerminal.exe",
                                "C:\\Windows\\explorer.exe"};
        CHECK(sessionFocused(30, anc, paths));  // o terminal da sessão
        CHECK(!sessionFocused(40, anc, paths)); // explorer (área de trabalho) não conta
        CHECK(!sessionFocused(99, anc, paths));
        CHECK(!sessionFocused(0, anc, paths));
        CHECK(sessionFocused(20, anc, {}));     // sem caminhos: pelo pid
    }

    // renovar o login do Claude Code
    {
        using namespace claude;
        const QJsonObject oauth{{"accessToken", "velho"}, {"refreshToken", "r1"}, {"expiresAt", 1000.0},
                                {"refreshTokenExpiresAt", 9000.0}, {"scopes", QJsonArray{"user:inference", "user:profile"}},
                                {"subscriptionType", "pro"}};
        CHECK(canRefresh(oauth, 5000));
        CHECK(!canRefresh(oauth, 9500));                                  // refresh vencido
        CHECK(!canRefresh(QJsonObject{{"accessToken", "x"}}, 0));         // sem refresh
        CHECK(canRefresh(QJsonObject{{"refreshToken", "r"}}, 5000));      // sem data: tenta
        const QJsonObject body = refreshBody(oauth);
        CHECK(body.value("grant_type") == "refresh_token" && body.value("refresh_token") == "r1");
        CHECK(body.value("client_id") == QString::fromLatin1(kClientId));
        CHECK(body.value("scope") == "user:inference user:profile");

        QJsonObject root{{"mcpOAuth", QJsonObject{{"supabase", QJsonObject{{"t", "m"}}}}}, {"claudeAiOauth", oauth}};
        CHECK(!applyRefresh(root, QJsonObject{{"expires_in", 3600}}, 0));  // sem access_token: nada
        CHECK(root.value("claudeAiOauth").toObject().value("accessToken") == "velho");
        CHECK(applyRefresh(root, QJsonObject{{"access_token", "novo"}, {"refresh_token", "r2"}, {"expires_in", 28800},
                                             {"refresh_token_expires_in", 100}, {"scope", "user:inference"}}, 10000));
        const QJsonObject n = root.value("claudeAiOauth").toObject();
        CHECK(n.value("accessToken") == "novo" && n.value("refreshToken") == "r2");
        CHECK(qint64(n.value("expiresAt").toDouble()) == 10000 + 28800000LL);
        CHECK(qint64(n.value("refreshTokenExpiresAt").toDouble()) == 10000 + 100000LL);
        CHECK(n.value("scopes").toArray().size() == 1);
        CHECK(n.value("subscriptionType") == "pro");                       // o resto fica
        CHECK(root.value("mcpOAuth").toObject().contains("supabase"));     // outros logins ficam
        // sem refresh_token novo: mantém o de antes
        CHECK(applyRefresh(root, QJsonObject{{"access_token", "a3"}, {"expires_in", 60}}, 0));
        CHECK(root.value("claudeAiOauth").toObject().value("refreshToken") == "r2");

        QTemporaryDir dir;
        const QString path = dir.path() + "/.credentials.json";
        bool ok = true;
        CHECK(readCredentials(path, &ok).isEmpty() && !ok);               // não existe
        CHECK(writeCredentials(path, root));
        CHECK(readCredentials(path, &ok) == root && ok);
        QFile bad(dir.path() + "/ruim.json");
        bad.open(QIODevice::WriteOnly);
        bad.write("{quebrado");
        bad.close();
        readCredentials(bad.fileName(), &ok);
        CHECK(!ok);
    }

    std::printf("%d falhas\n", failures);
    return failures ? 1 : 0;
}
