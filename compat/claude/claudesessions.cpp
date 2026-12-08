#include "claudesessions.h"
#include "ancestors.h"
#include "contextusage.h"
#include "holdpolicy.h"
#include "hookinstaller.h"
#include "claudeconfig.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QQmlEngine>
#include <QSet>

#include <windows.h>

#include <iterator>
#include <memory>
#include <utility>

namespace {

// shell do hook (o bash do Git tem até 3 níveis), o claude e quem o abriu
constexpr int kWatchAncestors = 6;
constexpr qint64 kContextEveryMs = 5000;
constexpr qsizetype kMaxLine = 8 * 1024 * 1024;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

const QString kPipe = QStringLiteral("tamashi2-claude");

QVariantMap claudeConfig()
{
    return ClaudeConfig::instance()->values();
}

// "alertPermission" | "alertQuestion" | "alertDone" a partir de alertType()
QString alertKey(const QString &type)
{
    if (type == QLatin1String("permission"))
        return QStringLiteral("alertPermission");
    if (type == QLatin1String("question"))
        return QStringLiteral("alertQuestion");
    return QStringLiteral("alertDone");
}

// App em tela cheia na frente (jogo, vídeo): a janela em primeiro plano cobre o monitor inteiro
// e não é deste processo (as barras e painéis do TAMA) nem a área de trabalho.
bool fullscreenForeground()
{
    HWND fg = GetForegroundWindow();
    if (!fg || fg == GetDesktopWindow() || fg == GetShellWindow())
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId())
        return false;
    wchar_t cls[64] = {};
    GetClassNameW(fg, cls, int(std::size(cls)));
    if (wcscmp(cls, L"WorkerW") == 0 || wcscmp(cls, L"Progman") == 0)
        return false;
    RECT r{};
    if (!GetWindowRect(fg, &r))
        return false;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi))
        return false;
    return r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top && r.right >= mi.rcMonitor.right
        && r.bottom >= mi.rcMonitor.bottom;
}

QString exePath(qint64 pid)
{
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, DWORD(pid));
    if (!h)
        return {};
    wchar_t buf[MAX_PATH * 2];
    DWORD n = DWORD(std::size(buf));
    QString out;
    if (QueryFullProcessImageNameW(h, 0, buf, &n))
        out = QString::fromWCharArray(buf, int(n));
    CloseHandle(h);
    return out;
}

QStringList exePaths(const QList<qint64> &pids)
{
    QStringList out;
    for (qint64 pid : pids)
        out.append(exePath(pid));
    return out;
}

// O cliente manda até 12 ancestrais; cadeia longa (CLI dentro do shell de outro) segue daqui.
QList<qint64> fullChain(const QList<qint64> &ancestors)
{
    QList<qint64> out = ancestors;
    if (ancestors.size() >= 12)
        for (qint64 pid : claude::processAncestors(ancestors.last(), 12))
            if (!out.contains(pid))
                out.append(pid);
    return out;
}

qint64 foregroundPid()
{
    DWORD pid = 0;
    if (HWND fg = GetForegroundWindow())
        GetWindowThreadProcessId(fg, &pid);
    return qint64(pid);
}

bool hiddenProject(const QVariantMap &cfg, const QString &project)
{
    for (const QVariant &v : cfg.value(QStringLiteral("hiddenProjects")).toList())
        if (v.toString().compare(project, Qt::CaseInsensitive) == 0)
            return true;
    return false;
}

QString statusName(claude::Status s)
{
    switch (s) {
    case claude::Status::Working: return QStringLiteral("working");
    case claude::Status::Waiting: return QStringLiteral("waiting");
    case claude::Status::Done: return QStringLiteral("done");
    default: return QStringLiteral("idle");
    }
}

void writeOutput(QLocalSocket *socket, const QJsonObject &output)
{
    if (!socket)
        return;
    const QJsonValue v = output.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(output);
    socket->write(QJsonDocument(QJsonObject{{QStringLiteral("output"), v}}).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
    socket->disconnectFromServer();
}

struct WindowSearch {
    QList<qint64> pids;
    QStringList paths;
    HWND found = nullptr;
};

BOOL CALLBACK findSessionWindow(HWND hwnd, LPARAM lp)
{
    auto *f = reinterpret_cast<WindowSearch *>(lp);
    if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
        return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (!claude::sessionFocused(qint64(pid), f->pids, f->paths))
        return TRUE;
    f->found = hwnd;
    return FALSE;
}

}

ClaudeSessions *ClaudeSessions::s_instance = nullptr;

ClaudeSessions::ClaudeSessions(QObject *parent)
    : QObject(parent), m_tracker(&nowMs)
{
    s_instance = this;
    m_pool.setMaxThreadCount(1);

    m_server.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&m_server, &QLocalServer::newConnection, this, &ClaudeSessions::onConnection);
    // projetos escondidos mudam o que a barra mostra
    connect(ClaudeConfig::instance(), &ClaudeConfig::changed, this, &ClaudeSessions::publish);
    if (qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        qInfo() << "claude: processo de teste, pipe não abre";
    else if (QLocalServer::removeServer(kPipe), !m_server.listen(kPipe))
        qWarning() << "claude: pipe não abriu:" << m_server.errorString();

    // só roda com sessões ou avisos (ensureTimer no handleLine; o tick para quando esvazia)
    m_timer.setInterval(500);
    m_timer.callOnTimeout(this, &ClaudeSessions::tick);
    refreshInstallState();
}

ClaudeSessions::~ClaudeSessions()
{
    m_timer.stop();
    // Nenhum sinal volta pra cá daqui em diante: o disconnectFromServer do writeOutput emite
    // disconnected na hora, e o handler apagaria o waiter em uso (e fecharia os handles de novo).
    // Os sockets são filhos do servidor e morrem com ele, depois deste corpo.
    m_server.disconnect(this);
    for (void *h : std::as_const(m_life))
        CloseHandle(h);
    m_life.clear();
    for (QLocalSocket *socket : m_server.findChildren<QLocalSocket *>())
        socket->disconnect(this);
    const QHash<quint64, Waiter> waiters = std::exchange(m_waiters, {});
    for (const Waiter &w : waiters) {
        for (void *h : w.watch)
            CloseHandle(h);
        writeOutput(w.socket, {}); // sem decisão: o Claude mostra o diálogo dele
    }
    m_server.close();
    m_pool.waitForDone(2000);
    if (s_instance == this)
        s_instance = nullptr;
}

ClaudeSessions *ClaudeSessions::create(QQmlEngine *, QJSEngine *)
{
    // Num processo de teste (TAMASHI2_TESTING) o pipe não abre: não rouba as sessões do TAMA aberto.
    if (!s_instance)
        new ClaudeSessions(nullptr);
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

void ClaudeSessions::onConnection()
{
    while (QLocalSocket *socket = m_server.nextPendingConnection()) {
        auto buf = std::make_shared<QByteArray>();
        auto done = std::make_shared<bool>(false);
        connect(socket, &QLocalSocket::readyRead, this, [this, socket, buf, done] {
            if (*done)
                return;
            buf->append(socket->readAll());
            const qsizetype nl = buf->indexOf('\n');
            if (nl < 0) {
                if (buf->size() > kMaxLine)
                    socket->abort();
                return;
            }
            *done = true;
            handleLine(socket, buf->left(nl));
        });
        connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
            // cliente caiu antes da resposta: o aviso sai da barra
            for (auto it = m_waiters.begin(); it != m_waiters.end(); ++it)
                if (it->socket == socket) {
                    const quint64 id = it.key();
                    dropWaiter(id);
                    m_tracker.resolve(id);
                    publish();
                    break;
                }
            socket->deleteLater();
        });
        // uma linha só, e logo: quem não manda nada em 5 s é largado
        QTimer::singleShot(5000, socket, [socket, done] {
            if (!*done)
                socket->abort();
        });
    }
}

void ClaudeSessions::handleLine(QLocalSocket *socket, const QByteArray &line)
{
    const QJsonObject msg = QJsonDocument::fromJson(line).object();
    QJsonObject payload = msg.value(QStringLiteral("payload")).toObject();
    payload.insert(QStringLiteral("ancestors"), msg.value(QStringLiteral("ancestors")));
    const bool wait = msg.value(QStringLiteral("wait")).toBool();
    // recibo na hora: o cliente só espera a resposta longa se o TAMA não está travado
    if (wait) {
        socket->write("+");
        socket->flush();
    }
    const claude::HookEvent e =
        claude::parseHook(QJsonDocument(payload).toJson(QJsonDocument::Compact), msg.value(QStringLiteral("event")).toString());

    if (e.sessionId.isEmpty()) {
        if (wait)
            writeOutput(socket, {});
        else
            socket->disconnectFromServer();
        return;
    }

    ensureTimer();
    const bool desktop = desktopFor(e);
    m_tracker.apply(e);
    if (e.kind == claude::Kind::SessionEnd)
        releaseSession(e.sessionId);
    else
        watchLife(e);

    if (!wait || !claude::waitsForAnswer(e.kind)) {
        if (wait)
            writeOutput(socket, {});
        else
            socket->disconnectFromServer();
        publish();
        return;
    }

    const QVariantMap cfg = claudeConfig();
    const QString type = claude::alertType(e.kind);
    claude::HoldInput in;
    in.kind = e.kind;
    in.mode = cfg.value(alertKey(type), QStringLiteral("open")).toString();
    in.holdSec = claude::holdSeconds(e.kind, claude::clampHold(cfg.value(QStringLiteral("holdAsk"), 20).toInt()),
                                     claude::clampHold(cfg.value(QStringLiteral("holdDone"), 30).toInt()));
    in.quiet = cfg.value(QStringLiteral("quiet"), true).toBool();
    in.fullscreenApp = fullscreenForeground();
    in.hiddenProject = hiddenProject(cfg, claude::projectName(e.cwd));
    const QList<qint64> chain = fullChain(e.ancestors);
    const QStringList paths = exePaths(chain);
    in.sessionFocused = claude::sessionFocused(foregroundPid(), chain, paths);
    in.desktop = desktop;
    in.interactiveDesktop = cfg.value(QStringLiteral("interactiveDesktop"), false).toBool();
    in.stopHookActive = e.stopHookActive;

    if (in.mode != QLatin1String("off") && !in.hiddenProject) {
        const bool loud = claude::isLoud(in);
        // som de aviso do sistema (Config > Claude), fora daqui: o MessageBeep pode demorar
        if (loud && cfg.value(QStringLiteral("sound")).toBool())
            QTimer::singleShot(0, this, [] { MessageBeep(MB_ICONASTERISK); });
        emit attention(e.sessionId, type, loud);
    }

    if (!claude::shouldHold(in) || m_tracker.releaseNow(e.kind)) {
        writeOutput(socket, {});
        publish();
        return;
    }

    const quint64 id = m_tracker.enqueue(e, in.holdSec);
    Waiter w;
    w.socket = socket;
    w.sessionId = e.sessionId;
    w.event = e;
    w.chain = chain;
    w.paths = paths;
    for (int i = 0; i < e.ancestors.size() && i < kWatchAncestors; ++i) {
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(e.ancestors.at(i)));
        if (!h)
            break;
        // já saiu (stub do fork do MSYS): dali pra cima a cadeia é velha
        if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {
            CloseHandle(h);
            break;
        }
        w.watch.append(h);
    }
    m_waiters.insert(id, w);
    publish();
}

// O processo do Claude da sessão: o primeiro ancestral do hook que não é o shell que o rodou.
// Fechou o terminal (ou o chat) sem SessionEnd: tick() vê o processo encerrado e tira a sessão.
void ClaudeSessions::watchLife(const claude::HookEvent &e)
{
    if (m_life.contains(e.sessionId) || e.ancestors.isEmpty())
        return;
    static const QStringList shells{QStringLiteral("bash.exe"), QStringLiteral("sh.exe"), QStringLiteral("cmd.exe"),
                                    QStringLiteral("powershell.exe"), QStringLiteral("pwsh.exe"),
                                    QStringLiteral("conhost.exe")};
    for (int i = 0; i < e.ancestors.size() && i < kWatchAncestors; ++i) {
        const qint64 pid = e.ancestors.at(i);
        if (shells.contains(QFileInfo(exePath(pid)).fileName(), Qt::CaseInsensitive))
            continue;
        HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
        if (!h)
            return;
        if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {
            CloseHandle(h);
            continue;
        }
        m_life.insert(e.sessionId, h);
        return;
    }
}

bool ClaudeSessions::desktopFor(const claude::HookEvent &e)
{
    auto it = m_desktop.find(e.sessionId);
    if (it != m_desktop.end())
        return *it;
    if (e.ancestors.isEmpty())
        return false;
    const bool d = claude::isDesktopChain(exePaths(fullChain(e.ancestors)));
    m_desktop.insert(e.sessionId, d);
    return d;
}

void ClaudeSessions::dropWaiter(quint64 id)
{
    auto it = m_waiters.find(id);
    if (it == m_waiters.end())
        return;
    for (void *h : std::as_const(it->watch))
        CloseHandle(h);
    m_waiters.erase(it);
}

void ClaudeSessions::reply(quint64 id, const QJsonObject &output)
{
    auto it = m_waiters.find(id);
    if (it == m_waiters.end())
        return;
    QPointer<QLocalSocket> socket = it->socket;
    dropWaiter(id); // antes de escrever: o disconnected não resolve de novo
    m_tracker.resolve(id);
    writeOutput(socket, output);
    publish();
}

void ClaudeSessions::releaseSession(const QString &sessionId)
{
    QList<quint64> ids;
    for (auto it = m_waiters.cbegin(); it != m_waiters.cend(); ++it)
        if (it->sessionId == sessionId)
            ids.append(it.key());
    for (quint64 id : std::as_const(ids))
        reply(id, {});
}

void ClaudeSessions::shown(quint64 id)
{
    m_tracker.markShown(id);
    publish();
}

void ClaudeSessions::answerPermission(quint64 id, const QString &choice)
{
    auto it = m_waiters.find(id);
    if (it == m_waiters.end() || it->event.kind != claude::Kind::Permission)
        return;
    reply(id, claude::permissionReply(choice, it->event));
}

void ClaudeSessions::answerQuestion(quint64 id, const QStringList &answers)
{
    auto it = m_waiters.find(id);
    if (it == m_waiters.end() || it->event.kind != claude::Kind::Question)
        return;
    reply(id, claude::questionReply(answers, it->event));
}

void ClaudeSessions::sendMessage(quint64 id, const QString &text)
{
    auto it = m_waiters.find(id);
    if (it == m_waiters.end() || it->event.kind != claude::Kind::Stop)
        return;
    reply(id, claude::stopReply(text.trimmed()));
}

void ClaudeSessions::release(quint64 id)
{
    reply(id, {});
}

QString ClaudeSessions::openChat(const QString &sessionId)
{
    QList<qint64> ancestors;
    for (const claude::Session &s : m_tracker.sessions())
        if (s.id == sessionId)
            ancestors = s.ancestors;
    releaseSession(sessionId);
    if (ancestors.isEmpty())
        return {};
    // Quem foca é o QML, pelo Hypr.dispatch("focuswindow address:...") do TAMA (traz a janela
    // pra frente e troca de workspace se precisar).
    const QList<qint64> chain = fullChain(ancestors);
    WindowSearch f{chain, exePaths(chain)};
    EnumWindows(findSessionWindow, reinterpret_cast<LPARAM>(&f));
    if (!f.found)
        return {};
    return QStringLiteral("0x") + QString::number(quintptr(f.found), 16);
}

QString ClaudeSessions::hookExe() const
{
    return QCoreApplication::applicationDirPath() + QStringLiteral("/tamashi2-hook.exe");
}

QString ClaudeSessions::settingsPath() const
{
    return QDir::homePath() + QStringLiteral("/.claude/settings.json");
}

namespace {
const char kUnreadable[] = QT_TRANSLATE_NOOP("ClaudeSessions", "Não deu para ler o ~/.claude/settings.json (JSON inválido ou arquivo bloqueado). "
                           "Nada foi alterado.");
const char kUnwritable[] = QT_TRANSLATE_NOOP("ClaudeSessions", "Não deu para gravar o ~/.claude/settings.json.");
}

void ClaudeSessions::install()
{
    bool ok = false;
    const QJsonObject settings = claude::readSettings(settingsPath(), &ok);
    if (!ok) {
        qWarning() << "claude: settings.json ilegível, hooks não instalados";
        setInstallError(tr(kUnreadable));
    } else if (!claude::writeSettings(settingsPath(), claude::installHooks(settings, hookExe()))) {
        qWarning() << "claude: não gravou o settings.json";
        setInstallError(tr(kUnwritable));
    } else {
        setInstallError({});
    }
    refreshInstallState();
}

void ClaudeSessions::uninstall()
{
    switch (claude::removeHooksFile(settingsPath())) {
    case claude::RemoveResult::Unreadable:
        qWarning() << "claude: settings.json ilegível, hooks não removidos";
        setInstallError(QString::fromUtf8(kUnreadable));
        break;
    case claude::RemoveResult::WriteFailed:
        qWarning() << "claude: não gravou o settings.json";
        setInstallError(QString::fromUtf8(kUnwritable));
        break;
    default:
        setInstallError({});
        break;
    }
    refreshInstallState();
}

void ClaudeSessions::setInstallError(const QString &error)
{
    if (error == m_installError)
        return;
    m_installError = error;
    emit installErrorChanged();
}

void ClaudeSessions::ensureTimer()
{
    if (!m_timer.isActive())
        m_timer.start();
}

void ClaudeSessions::refreshInstallState()
{
    InstallState state = Missing;
    switch (claude::installState(claude::readSettings(settingsPath()), hookExe())) {
    case claude::InstallState::Installed: state = Installed; break;
    case claude::InstallState::Outdated: state = Outdated; break;
    default: break;
    }
    if (state != m_installState) {
        m_installState = state;
        emit installStateChanged();
    }
}

void ClaudeSessions::tick()
{
    for (quint64 id : m_tracker.expired())
        reply(id, {});

    // a pessoa foi pra janela da sessão com o aviso na barra: solta (o Claude mostra o dele)
    if (!m_waiters.isEmpty()) {
        const qint64 fg = foregroundPid();
        QList<quint64> focused;
        for (auto it = m_waiters.cbegin(); it != m_waiters.cend(); ++it)
            if (claude::sessionFocused(fg, it->chain, it->paths))
                focused.append(it.key());
        for (quint64 id : std::as_const(focused))
            reply(id, {});
    }

    // processo da sessão morreu com um aviso pendente: solta e tira a sessão
    QStringList dead;
    for (auto it = m_waiters.cbegin(); it != m_waiters.cend(); ++it)
        for (void *h : it->watch)
            if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {
                dead.append(it->sessionId);
                break;
            }
    // sem aviso pendente também: o processo do Claude da sessão saiu (terminal fechado)
    for (auto it = m_life.cbegin(); it != m_life.cend(); ++it)
        if (WaitForSingleObject(it.value(), 0) == WAIT_OBJECT_0 && !dead.contains(it.key()))
            dead.append(it.key());
    for (const QString &sid : std::as_const(dead)) {
        releaseSession(sid);
        m_tracker.dropSession(sid);
    }

    m_tracker.prune();
    // sessão que sumiu (prune/SessionEnd) leva os avisos junto
    QSet<QString> alive;
    for (const claude::Session &s : m_tracker.sessions())
        alive.insert(s.id);
    QStringList orphan;
    for (auto it = m_waiters.cbegin(); it != m_waiters.cend(); ++it)
        if (!alive.contains(it->sessionId))
            orphan.append(it->sessionId);
    for (const QString &sid : std::as_const(orphan))
        releaseSession(sid);

    refreshContext();
    publish();
    if (m_waiters.isEmpty() && m_tracker.sessions().isEmpty())
        m_timer.stop();
}

namespace {
// transcript de um subagente: <pasta do transcript>/<sessão>/subagents/agent-<id>.jsonl
QString agentTranscript(const claude::Session &s, const QString &agentId)
{
    return QFileInfo(s.transcriptPath).absolutePath() + QLatin1Char('/') + s.id
         + QStringLiteral("/subagents/agent-") + agentId + QStringLiteral(".jsonl");
}

QString agentKey(const QString &sessionId, const QString &agentId)
{
    return sessionId + QLatin1Char('/') + agentId;
}
}

void ClaudeSessions::refreshContext()
{
    const qint64 t = nowMs();
    // sessões e os agentes delas: tarefa com transcript em subagents/ é agente
    QList<std::pair<QString, QString>> files; // chave → transcript
    for (const claude::Session &s : m_tracker.sessions()) {
        if (s.transcriptPath.isEmpty())
            continue;
        files.append({s.id, s.transcriptPath});
        for (const claude::BgTask &b : s.background) {
            const QString path = agentTranscript(s, b.id);
            if (m_context.contains(agentKey(s.id, b.id)) || QFileInfo::exists(path))
                files.append({agentKey(s.id, b.id), path});
        }
    }
    for (const auto &[key, path] : std::as_const(files)) {
        Context &c = m_context[key];
        c.agent = key.contains(QLatin1Char('/'));
        if (c.busy || t - c.readAt < kContextEveryMs)
            continue;
        c.readAt = t;
        const QFileInfo info(path);
        const qint64 size = info.size(), modified = info.lastModified().toMSecsSinceEpoch();
        if (size == c.size && modified == c.modified)
            continue;
        c.size = size;
        c.modified = modified;
        c.busy = true;
        const bool agent = c.agent;
        m_pool.start([this, key, path, agent] {
            const claude::ContextUsage cu = claude::readContextUsage(path);
            const double ratio = cu.ratio();
            QString title = cu.title;
            if (agent) { // o nome do agente fica no .meta.json ao lado
                QFile meta(path.chopped(6) + QStringLiteral(".meta.json"));
                if (meta.open(QIODevice::ReadOnly))
                    title = QJsonDocument::fromJson(meta.readAll()).object().value("description").toString().trimmed();
            }
            QMetaObject::invokeMethod(this, [this, key, ratio, title] {
                auto it = m_context.find(key);
                if (it == m_context.end())
                    return;
                it->ratio = ratio;
                if (!title.isEmpty()) // sem título no fim lido: fica o que já tinha
                    it->title = title;
                it->busy = false;
                publish();
            }, Qt::QueuedConnection);
        });
    }
}

void ClaudeSessions::publish()
{
    const QVariantMap cfg = claudeConfig();
    const QList<claude::Session> list = m_tracker.sessions();

    QVariantList sessions;
    QVariantMap live;
    int active = 0;
    QSet<QString> ids;
    QStringList justDone;
    QHash<QString, claude::Status> statuses;
    for (const claude::Session &s : list) {
        ids.insert(s.id);
        statuses.insert(s.id, s.status);
        QVariantList bg;
        for (const claude::BgTask &b : s.background) {
            const QString key = agentKey(s.id, b.id);
            ids.insert(key);
            const Context c = m_context.value(key);
            bg.append(QVariantMap{{QStringLiteral("id"), b.id},
                                  {QStringLiteral("label"), c.title.isEmpty() ? b.label : c.title},
                                  {QStringLiteral("startedAt"), b.startedAt},
                                  {QStringLiteral("agent"), c.agent},
                                  {QStringLiteral("contextRatio"), c.ratio}});
        }
        const bool hidden = hiddenProject(cfg, s.project);
        const QVariantMap m{
            {QStringLiteral("id"), s.id},
            {QStringLiteral("project"), s.project},
            {QStringLiteral("title"), m_context.value(s.id).title},
            {QStringLiteral("activity"), s.activity},
            {QStringLiteral("status"), statusName(s.status)},
            {QStringLiteral("turnStartedAt"), s.turnStartedAt},
            {QStringLiteral("doneAt"), s.doneAt},
            {QStringLiteral("contextRatio"), m_context.value(s.id).ratio},
            {QStringLiteral("tasksDone"), s.tasksDone()},
            {QStringLiteral("tasksTotal"), int(s.tasks.size())},
            {QStringLiteral("background"), bg},
            {QStringLiteral("hidden"), hidden},
            {QStringLiteral("isDesktop"), m_desktop.value(s.id, false)},
        };
        sessions.append(m);
        if (s.status == claude::Status::Done && m_lastStatus.value(s.id, claude::Status::Idle) != claude::Status::Done
            && !hidden)
            justDone.append(s.id);
        if (hidden || (s.status != claude::Status::Working && s.status != claude::Status::Waiting))
            continue;
        if (active++ == 0)
            live = QVariantMap{{QStringLiteral("id"), s.id},
                               {QStringLiteral("project"), s.project},
                               {QStringLiteral("title"), m_context.value(s.id).title},
                               {QStringLiteral("activity"), s.activity},
                               {QStringLiteral("status"), m.value(QStringLiteral("status"))},
                               {QStringLiteral("turnStartedAt"), s.turnStartedAt}};
    }
    if (!live.isEmpty())
        live.insert(QStringLiteral("more"), active - 1);

    // o que saiu do rastreador não fica no cache
    for (auto it = m_desktop.begin(); it != m_desktop.end();)
        it = ids.contains(it.key()) ? std::next(it) : m_desktop.erase(it);
    for (auto it = m_life.begin(); it != m_life.end();) {
        if (ids.contains(it.key())) {
            ++it;
            continue;
        }
        CloseHandle(it.value());
        it = m_life.erase(it);
    }
    for (auto it = m_context.begin(); it != m_context.end();)
        it = ids.contains(it.key()) || it->busy ? std::next(it) : m_context.erase(it);

    QVariantMap pending;
    if (const claude::Pending *p = m_tracker.current()) {
        const claude::HookEvent &e = p->event;
        QString prompt, project = claude::projectName(e.cwd);
        for (const claude::Session &s : list)
            if (s.id == p->sessionId) {
                prompt = s.lastPrompt;
                project = s.project;
            }
        const QString title = m_context.value(p->sessionId).title;
        QVariantList questions;
        for (const QJsonValue &qv : e.toolInput.value(QStringLiteral("questions")).toArray()) {
            const QJsonObject q = qv.toObject();
            QVariantList options;
            for (const QJsonValue &ov : q.value(QStringLiteral("options")).toArray()) {
                const QJsonObject o = ov.toObject();
                options.append(QVariantMap{{QStringLiteral("label"), o.value(QStringLiteral("label")).toString()},
                                           {QStringLiteral("description"), o.value(QStringLiteral("description")).toString()}});
            }
            questions.append(QVariantMap{{QStringLiteral("question"), q.value(QStringLiteral("question")).toString()},
                                         {QStringLiteral("header"), q.value(QStringLiteral("header")).toString()},
                                         {QStringLiteral("options"), options},
                                         {QStringLiteral("multiSelect"), q.value(QStringLiteral("multiSelect")).toBool()}});
        }
        pending = QVariantMap{
            {QStringLiteral("id"), p->id},
            {QStringLiteral("sessionId"), p->sessionId},
            {QStringLiteral("kind"), claude::alertType(p->kind)},
            {QStringLiteral("project"), project},
            {QStringLiteral("title"), title},
            {QStringLiteral("context"), QVariantMap{{QStringLiteral("prompt"), prompt},
                                                     {QStringLiteral("reason"), e.toolInput.value(QStringLiteral("description")).toString()}}},
            {QStringLiteral("tool"), e.toolName},
            {QStringLiteral("command"), e.toolInput.value(QStringLiteral("command")).toString()},
            {QStringLiteral("file"), e.toolInput.value(QStringLiteral("file_path")).toString()},
            {QStringLiteral("questions"), questions},
            {QStringLiteral("summary"), p->kind == claude::Kind::Stop ? e.lastAssistantMessage : QString()},
            {QStringLiteral("holdSec"), p->holdSec},
            {QStringLiteral("shownAt"), p->shownAt},
            {QStringLiteral("queued"), qMax(0, int(m_waiters.size()) - 1)},
        };
    }

    if (sessions != m_sessionsList) {
        m_sessionsList = sessions;
        emit sessionsChanged();
    }
    if (live != m_live) {
        m_live = live;
        emit liveChanged();
    }
    if (pending != m_pending) {
        m_pending = pending;
        emit pendingChanged();
    }
    m_lastStatus = statuses;
    for (const QString &id : std::as_const(justDone))
        emit finished(id);
}
