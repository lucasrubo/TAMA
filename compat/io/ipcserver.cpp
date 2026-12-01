#include "ipcserver.h"

#include "ipcregistry.h"
#include "v2/usersid.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocale>
#include <QLocalSocket>
#include <QPointer>
#include <QTimer>

#include <cstdio>

namespace v2::ipc {

IpcServer::IpcServer(const QString &pipeName, QObject *parent)
    : QObject(parent), m_pipeName(pipeName)
{
}

IpcServer::~IpcServer()
{
    if (m_server)
        m_server->close();
}

bool IpcServer::listen()
{
    if (m_server && m_server->isListening())
        return true;
    if (!m_server) {
        m_server = new QLocalServer(this);
        m_server->setSocketOptions(QLocalServer::UserAccessOption);
        connect(m_server, &QLocalServer::newConnection, this, &IpcServer::onNewConnection);
    }
    if (!m_server->listen(m_pipeName)) {
        qWarning().noquote() << "ipc: could not listen on" << m_pipeName << "-" << m_server->errorString();
        return false;
    }
    qInfo().noquote() << "ipc: listening on" << m_server->fullServerName();
    return true;
}

void IpcServer::onNewConnection()
{
    while (QLocalSocket *s = m_server->nextPendingConnection()) {
        // Lendo + em andamento contam no limite.
        if (m_buffers.size() + m_inFlight.size() >= m_maxConnections) {
            qWarning("ipc: too many open connections; dropping one");
            s->abort();
            s->deleteLater();
            continue;
        }
        m_buffers.insert(s, QByteArray());
        QPointer<QLocalSocket> guard(s);
        // Só a fase de leitura tem prazo: um pedido já em andamento nunca é cortado aqui.
        QTimer::singleShot(m_readTimeoutMs, s, [this, guard] {
            if (guard && m_buffers.contains(guard.data())) {
                m_buffers.remove(guard.data());
                guard->abort();
                guard->deleteLater();
            }
        });
        connect(s, &QLocalSocket::readyRead, this, [this, s] { onReadyRead(s); });
        connect(s, &QLocalSocket::disconnected, this, [this, s] {
            m_buffers.remove(s);
            m_inFlight.remove(s);
            s->deleteLater();
        });
        if (s->bytesAvailable() > 0)
            onReadyRead(s);
    }
}

void IpcServer::reply(QLocalSocket *s, bool ok, const QString &text)
{
    m_buffers.remove(s);
    m_inFlight.remove(s);
    if (s->state() != QLocalSocket::ConnectedState)
        return; // o cliente já foi: nada a responder
    QJsonObject o{{QStringLiteral("ok"), ok}, {QStringLiteral("text"), text}};
    s->write(QJsonDocument(o).toJson(QJsonDocument::Compact) + '\n');
    s->flush();
    s->disconnectFromServer();
}

void IpcServer::onReadyRead(QLocalSocket *s)
{
    if (!m_buffers.contains(s)) {
        s->readAll(); // em andamento ou já respondida: um pedido por conexão, o resto é ignorado
        return;
    }
    QByteArray &buf = m_buffers[s];
    buf += s->read(kMaxLine + 1 - buf.size());
    const qsizetype nl = buf.indexOf('\n');
    if (nl < 0) {
        if (buf.size() > kMaxLine)
            reply(s, false, QStringLiteral("request line longer than %1 bytes").arg(kMaxLine));
        return;
    }
    // A linha sai do buffer ANTES da chamada: a função QML pode bombear mensagens
    // (ShellExecute, diálogo) e, nesse loop aninhado, o timeout, a desconexão
    // (deleteLater) ou outro readyRead deste socket não podem reenviar nem reler o pedido.
    const QByteArray line = buf.left(nl);
    m_buffers.remove(s);
    m_inFlight.insert(s);
    QPointer<QLocalSocket> guard(s);
    // Chamada fora do readyRead, a partir do loop de eventos.
    QTimer::singleShot(0, this, [this, guard, line] {
        bool ok = false;
        QString text;
        handle(line, &ok, &text);
        if (guard)
            reply(guard.data(), ok, text); // socket morto: sem resposta (o disconnected já limpou)
    });
}

void IpcServer::handle(const QByteArray &line, bool *ok, QString *text)
{
    *ok = false;
    QJsonParseError err{};
    const QJsonDocument doc = QJsonDocument::fromJson(line, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) {
        *text = QStringLiteral("bad request: expected one JSON object per line");
        return;
    }
    const QJsonObject o = doc.object();
    if (o.value(QLatin1String("show")).toBool()) {
        *ok = true;
        *text = IpcRegistry::instance()->describe();
        return;
    }
    const QJsonValue target = o.value(QLatin1String("target"));
    const QJsonValue function = o.value(QLatin1String("function"));
    const QJsonValue args = o.value(QLatin1String("args"));
    if (!target.isString() || !function.isString() || !(args.isArray() || args.isUndefined())) {
        *text = QStringLiteral("bad request: need string \"target\", string \"function\" and array \"args\"");
        return;
    }
    QStringList list;
    for (const QJsonValue &a : args.toArray()) {
        if (a.isString())
            list << a.toString();
        else if (a.isDouble())
            list << QString::number(a.toDouble(), 'g', QLocale::FloatingPointShortest);
        else if (a.isBool())
            list << (a.toBool() ? QStringLiteral("true") : QStringLiteral("false"));
        else {
            *text = QStringLiteral("bad request: arguments must be strings, numbers or booleans");
            return;
        }
    }
    const IpcRegistry::Result r = IpcRegistry::instance()->call(target.toString(), function.toString(), list);
    *ok = r.ok;
    *text = r.text;
}

// --- cliente ----------------------------------------------------------------

namespace {

void writeStd(FILE *f, const QString &s)
{
    const QByteArray u = s.toUtf8();
    fwrite(u.constData(), 1, size_t(u.size()), f);
    fflush(f);
}

constexpr char kUsage[] =
    "usage: tamashi2 --ipc <target> <function> [args...]\n"
    "       tamashi2 --ipc call <target> <function> [args...]\n"
    "       tamashi2 --ipc show\n"
    "show lists void functions as ': var' (Qt reports both the same way).\n"
    "In an interactive console the output can appear after the prompt (tamashi2 is a GUI\n"
    "program); pipe it to wait for it, e.g. tamashi2 --ipc show | Out-Host\n";

// O servidor do pipe é deste mesmo usuário (SID do token do processo servidor).
bool serverIsSameUser(qintptr pipeHandle)
{
    const quint32 pid = usersid::pipeServerProcessId(pipeHandle);
    return pid != 0 && usersid::sameUser(usersid::processUserSid(pid), usersid::processUserSid());
}

} // namespace

QString stripControl(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) {
        const ushort u = c.unicode();
        if ((u < 0x20 && u != u'\n' && u != u'\t') || u == 0x7F)
            continue;
        out += c;
    }
    return out;
}

int runIpcClient(const QStringList &args, const QString &pipeName)
{
    ClientIo io;
    io.out = [](const QString &s) { writeStd(stdout, s); };
    io.err = [](const QString &s) { writeStd(stderr, s); };
    return runIpcClient(args, pipeName, io);
}

int runIpcClient(const QStringList &argsIn, const QString &pipeName, const ClientIo &io)
{
    auto out = [&](const QString &s) { if (io.out) io.out(s); };
    auto err = [&](const QString &s) { if (io.err) io.err(s); };

    QStringList args = argsIn;
    QJsonObject request;
    if (args.size() == 1 && args[0] == QLatin1String("show")) {
        request.insert(QStringLiteral("show"), true);
    } else {
        if (!args.isEmpty() && args[0] == QLatin1String("call"))
            args.removeFirst();
        if (args.size() < 2 || args[0].isEmpty() || args[1].isEmpty() || args[0] == QLatin1String("show")) {
            err(QString::fromLatin1(kUsage));
            return 2;
        }
        request.insert(QStringLiteral("target"), args[0]);
        request.insert(QStringLiteral("function"), args[1]);
        request.insert(QStringLiteral("args"), QJsonArray::fromStringList(args.mid(2)));
    }
    const QByteArray line = QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n';
    if (line.size() > kMaxLine) {
        err(QStringLiteral("request too long (max %1 bytes)\n").arg(kMaxLine));
        return 2;
    }

    QLocalSocket s;
    s.connectToServer(pipeName);
    if (!s.waitForConnected(2000)) {
        err(QStringLiteral("no running Tamashi2 instance (%1)\n").arg(s.errorString()));
        return 3;
    }
    // Antes de mandar qualquer coisa: o servidor tem de ser do mesmo usuário. No Windows o
    // socketDescriptor() do QLocalSocket é o HANDLE do pipe.
    const bool sameUser = io.verifyServer ? io.verifyServer(s.socketDescriptor()) : serverIsSameUser(s.socketDescriptor());
    if (!sameUser) {
        s.abort();
        err(QStringLiteral("the IPC server is not a Tamashi2 of this user (or could not be checked); not talking to it\n"));
        return 3;
    }
    s.write(line);
    s.waitForBytesWritten(2000);

    QByteArray resp;
    QElapsedTimer t;
    t.start();
    while (!resp.contains('\n') && resp.size() <= kMaxLine * 8 && t.elapsed() < 10000) {
        if (s.bytesAvailable() > 0 || s.waitForReadyRead(int(qMax<qint64>(1, 10000 - t.elapsed()))))
            resp += s.readAll();
        else if (s.state() != QLocalSocket::ConnectedState)
            break;
    }
    resp += s.readAll();
    const QJsonDocument doc = QJsonDocument::fromJson(resp.left(resp.indexOf('\n')));
    if (!doc.isObject() || !doc.object().value(QLatin1String("ok")).isBool()) {
        err(QStringLiteral("no valid answer from Tamashi2\n"));
        return 3;
    }
    // Sem caracteres de controle no terminal (sequências ANSI, BEL, \r) vindos do servidor.
    const QString text = stripControl(doc.object().value(QLatin1String("text")).toString());
    if (!doc.object().value(QLatin1String("ok")).toBool()) {
        err(text + u'\n');
        return 1;
    }
    if (!text.isEmpty())
        out(text.endsWith(u'\n') ? text : text + u'\n');
    return 0;
}

SelfTestHandler::SelfTestHandler(QObject *parent) : IpcHandler(parent)
{
    setTarget(QStringLiteral("selftest"));
    componentComplete();
}

} // namespace v2::ipc
