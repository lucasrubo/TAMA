// tamashi2-hook.exe: ponte entre os hooks do Claude Code e o TAMA.
// Lê o JSON do hook no stdin e manda numa linha pro pipe "tamashi2-claude".
// Nunca atrapalha o Claude: TAMA fora do ar ou qualquer falha = exit 0 sem saída.
#include "ancestors.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <windows.h>

int main(int argc, char *argv[])
{
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);

    QByteArray input;
    char buf[65536];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), stdin)) > 0)
        input.append(buf, qsizetype(got));

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(input, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
        return 0;
    const QJsonObject payload = doc.object();
    const QString event = payload.value(QStringLiteral("hook_event_name")).toString();
    const QString tool = payload.value(QStringLiteral("tool_name")).toString();
    const bool wait = event == QLatin1String("PermissionRequest") || event == QLatin1String("Stop")
        || (event == QLatin1String("PreToolUse") && tool == QLatin1String("AskUserQuestion"));

    QCoreApplication app(argc, argv);

    QLocalSocket socket;
    socket.connectToServer(QStringLiteral("tamashi2-claude"));
    if (!socket.waitForConnected(150))
        return 0;

    QJsonArray ancestors;
    for (qint64 pid : claude::processAncestors(qint64(GetCurrentProcessId())))
        ancestors.append(pid);
    const QJsonObject msg{
        {QStringLiteral("event"), event},
        {QStringLiteral("payload"), payload},
        {QStringLiteral("ancestors"), ancestors},
        {QStringLiteral("wait"), wait},
    };
    socket.write(QJsonDocument(msg).toJson(QJsonDocument::Compact) + '\n');
    socket.flush();
    // flush() já pode ter escrito tudo; só espera se sobrou algo.
    if (socket.bytesToWrite() > 0 && !socket.waitForBytesWritten(150))
        return 0;
    if (!wait)
        return 0;

    // O Tamashi manda um recibo ("+") assim que lê a linha. Sem recibo em 300 ms ele está
    // travado: sai sem saída e o Claude segue com o diálogo dele.
    QByteArray reply;
    QElapsedTimer acked;
    acked.start();
    while (reply.isEmpty()) {
        const qint64 left = 300 - acked.elapsed();
        if (left <= 0 || !socket.waitForReadyRead(int(left)))
            return 0;
        reply += socket.readAll();
    }
    if (reply.startsWith('+'))
        reply.remove(0, 1);

    // Espera a resposta de uma linha; fechou ou estourou = sem saída.
    while (!reply.contains('\n')) {
        if (!socket.waitForReadyRead(150000))
            return 0;
        reply += socket.readAll();
    }
    const QJsonDocument r = QJsonDocument::fromJson(reply.left(reply.indexOf('\n')));
    const QJsonValue output = r.object().value(QStringLiteral("output"));
    if (!output.isObject())
        return 0;
    const QByteArray out = QJsonDocument(output.toObject()).toJson(QJsonDocument::Compact);
    fwrite(out.constData(), 1, size_t(out.size()), stdout);
    fflush(stdout);
    return 0;
}
