#pragma once

#include "ipchandler.h"

#include <QHash>
#include <QSet>
#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>

class QLocalServer;
class QLocalSocket;

namespace v2::ipc {

// Protocolo (pipe local, só o usuário atual): uma conexão = um pedido. O cliente manda
// uma linha JSON terminada em \n e o servidor responde com uma linha e fecha.
//   chamada:  {"target":"drawers","function":"toggle","args":["launcher"]}
//   listagem: {"show":true}
//   resposta: {"ok":true,"text":"<retorno>"} | {"ok":false,"text":"<erro>"}
// args aceita strings, números e bools (viram texto); o resto é erro.
// Linha maior que kMaxLine sem \n: erro e conexão fechada. Conexão que não manda a
// linha em readTimeoutMs (5 s): fechada. Mais de maxConnections abertas ao mesmo tempo
// (lendo ou com pedido em andamento): as novas são fechadas na hora.
// Reentrância: a linha sai do buffer e o pedido fica "em andamento" antes da chamada, que
// roda num QTimer::singleShot(0) (nunca de dentro do readyRead). Se a função QML bombear
// mensagens e o cliente cair nesse meio-tempo, a função roda uma vez só e nada é escrito
// no socket morto (QPointer). Pedido em andamento não tem timeout.
inline constexpr int kMaxLine = 64 * 1024;
inline constexpr char kDefaultPipeName[] = "Tamashi2-ipc";

// Servidor na thread principal: as chamadas vão direto para o IpcRegistry (sem loop
// aninhado). Nome do pipe do app: v2::startup::ipcPipeName() (escopo dos testes).
class IpcServer : public QObject
{
    Q_OBJECT

public:
    explicit IpcServer(const QString &pipeName = QString::fromLatin1(kDefaultPipeName), QObject *parent = nullptr);
    ~IpcServer() override;

    bool listen();
    QString pipeName() const { return m_pipeName; }

    void setReadTimeoutMs(int ms) { m_readTimeoutMs = ms; }
    void setMaxConnections(int n) { m_maxConnections = n; }

private:
    void onNewConnection();
    void onReadyRead(QLocalSocket *s);
    void reply(QLocalSocket *s, bool ok, const QString &text);
    void handle(const QByteArray &line, bool *ok, QString *text);

    QString m_pipeName;
    QLocalServer *m_server = nullptr;
    QHash<QLocalSocket *, QByteArray> m_buffers; // lendo o pedido
    QSet<QLocalSocket *> m_inFlight;             // pedido lido, chamada pendente/rodando
    int m_readTimeoutMs = 5000;
    int m_maxConnections = 16;
};

// Saída do cliente (padrão: stdout/stderr em UTF-8).
struct ClientIo {
    std::function<void(const QString &)> out;
    std::function<void(const QString &)> err;
    // Confere o servidor pelo HANDLE do pipe (QLocalSocket::socketDescriptor()). Vazio =
    // o padrão: GetNamedPipeServerProcessId + SID do token do servidor igual ao deste
    // processo (v2/usersid.h); diferente ou impossível de saber = código 3.
    std::function<bool(qintptr)> verifyServer;
};

// Tira caracteres de controle (< 0x20 exceto quebra de linha e tab, e 0x7F) do texto que
// o cliente imprime. O protocolo JSON leva o texto intacto.
QString stripControl(const QString &text);

// `tamashi2.exe --ipc …`: args = o que vem depois de --ipc.
//   <alvo> <função> [args…]   chama (também `call <alvo> <função> [args…]`)
//   show                      lista alvos e funções
// Saída: 0 = ok (retorno no out, com \n se não vazio); 1 = erro do alvo/função (mensagem
// no err); 2 = uso errado; 3 = sem instância (conexão falhou em ~2 s), servidor de outro
// usuário (ou não deu para conferir) ou sem resposta válida em 10 s.
int runIpcClient(const QStringList &args, const QString &pipeName, const ClientIo &io);
int runIpcClient(const QStringList &args, const QString &pipeName = QString::fromLatin1(kDefaultPipeName));

// Alvo embutido `selftest` (ping(): "pong", echo(text)): só para o teste de ponta a ponta,
// que o liga com TAMASHI2_IPC_SELFTEST=1 sob o sistema falso (quem decide é o main).
class SelfTestHandler : public IpcHandler
{
    Q_OBJECT

public:
    explicit SelfTestHandler(QObject *parent = nullptr);
    Q_INVOKABLE QString ping() const { return QStringLiteral("pong"); }
    Q_INVOKABLE QString echo(const QString &text) const { return text; }
};

} // namespace v2::ipc
