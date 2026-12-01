// IPC por linha de comando (compat/io/ipcregistry.*, ipcserver.*): os IpcHandler do QML
// viram alvos de `tamashi2.exe --ipc <alvo> <função> [args…]`.
// Só handlers QML inline (nada das funções reais do Caelestia roda aqui); o teste de
// ponta a ponta sobe o tamashi2.exe com o sistema falso, --no-ui --ipc-server e o alvo
// embutido `selftest` (TAMASHI2_IPC_SELFTEST=1, só vale com o sistema falso).
#include "io/ipchandler.h"
#include "io/ipcregistry.h"
#include "io/ipcserver.h"
#include "v2/startup.h"
#include "v2/usersid.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QtQml/qqmlextensionplugin.h>
#include <QtTest>

#include <memory>

Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
Q_IMPORT_QML_PLUGIN(Quickshell_IoPlugin)

using v2::ipc::IpcRegistry;

namespace {

const char kDrawers[] = "import QtQml\nimport Quickshell.Io\n"
                        "IpcHandler { target: \"drawers\"; enabled: true\n"
                        "  property var calls: []\n"
                        "  function toggle(drawer: string): void { calls.push(drawer) }\n"
                        "  function count(n: int): int { return n + 1 }\n"
                        "}\n";

// Pipe único por teste (nunca o do v2 do usuário).
QString uniquePipe()
{
    static int seq = 0;
    return QStringLiteral("Tamashi2-ipc-tst-%1-%2").arg(QCoreApplication::applicationPid()).arg(++seq);
}

struct ClientRun {
    int code = -1;
    QString out, err;
};

// runIpcClient é síncrono: roda numa thread enquanto a principal (servidor) gira o loop.
ClientRun runClient(const QStringList &args, const QString &pipe,
                    std::function<bool(qintptr)> verifyServer = {})
{
    auto r = std::make_shared<ClientRun>();
    std::unique_ptr<QThread> t(QThread::create([r, args, pipe, verifyServer] {
        v2::ipc::ClientIo io;
        io.verifyServer = verifyServer;
        io.out = [r](const QString &s) { r->out += s; };
        io.err = [r](const QString &s) { r->err += s; };
        r->code = v2::ipc::runIpcClient(args, pipe, io);
    }));
    t->start();
    QElapsedTimer timer;
    timer.start();
    while (!t->isFinished() && timer.elapsed() < 20000)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    if (!t->wait(5000))
        qFatal("cliente não terminou");
    return *r;
}

} // namespace

// Handler só do teste: a função bombeia mensagens (como um ShellExecute ou diálogo) por
// `pumpMs`, rodando `during` antes, e processa os deleteLater pendentes no meio.
class PumpHandler : public IpcHandler
{
    Q_OBJECT

public:
    int calls = 0;
    int pumpMs = 600;
    std::function<void()> during;

    PumpHandler()
    {
        setTarget(QStringLiteral("pump"));
        componentComplete();
    }

    Q_INVOKABLE QString pump()
    {
        ++calls;
        if (during)
            during();
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < pumpMs) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }
        return QStringLiteral("pumped");
    }
};

class tst_ipc : public QObject
{
    Q_OBJECT

    std::unique_ptr<QObject> create(QQmlEngine &engine, const QString &qml)
    {
        QQmlComponent c(&engine);
        c.setData(qml.toUtf8(), QUrl(QStringLiteral("file:///tst_ipc/inline.qml")));
        std::unique_ptr<QObject> obj(c.create());
        if (!obj)
            qWarning().noquote() << c.errorString();
        return obj;
    }

    // Envia `data` cru e devolve o que o servidor respondeu até fechar (ou o timeout).
    static QByteArray rawExchange(const QString &pipe, const QByteArray &data, bool *closed, int timeoutMs = 3000)
    {
        QLocalSocket s;
        s.connectToServer(pipe);
        QByteArray got;
        *closed = false;
        QObject::connect(&s, &QLocalSocket::readyRead, [&] { got += s.readAll(); });
        QObject::connect(&s, &QLocalSocket::disconnected, [&] { *closed = true; });
        if (!data.isEmpty())
            s.write(data);
        QElapsedTimer t;
        t.start();
        while (!*closed && t.elapsed() < timeoutMs)
            QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        got += s.readAll();
        return got;
    }

private slots:
    void registryListsTargets()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        QVERIFY(IpcRegistry::instance()->targets().contains(QStringLiteral("drawers")));
    }

    void registryListsFunctions()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        const auto fns = IpcRegistry::instance()->functions(QStringLiteral("drawers"));
        QCOMPARE(fns.size(), 2);
        bool toggle = false, count = false;
        for (const auto &f : fns) {
            if (f.name == QLatin1String("toggle")) {
                toggle = true;
                QCOMPARE(f.paramTypes, QStringList{QStringLiteral("QString")});
                QCOMPARE(f.paramNames, QStringList{QStringLiteral("drawer")});
                // Qt 6.11 informa `: void` de uma function QML como QVariant (igual a `: var`).
                QCOMPARE(f.returnType, QStringLiteral("QVariant"));
            } else if (f.name == QLatin1String("count")) {
                count = true;
                QCOMPARE(f.paramTypes, QStringList{QStringLiteral("int")});
                QCOMPARE(f.returnType, QStringLiteral("int"));
            }
        }
        QVERIFY(toggle && count);
    }

    void callDispatchesWithTypes()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        auto r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("count"), {QStringLiteral("41")});
        QVERIFY2(r.ok, qPrintable(r.text));
        QCOMPARE(r.text, QStringLiteral("42"));
        r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("toggle"), {QStringLiteral("launcher")});
        QVERIFY2(r.ok, qPrintable(r.text));
        QCOMPARE(r.text, QString());
        QCOMPARE(obj->property("calls").toStringList(), QStringList{QStringLiteral("launcher")});
    }

    void callUnknownTarget()
    {
        const auto r = IpcRegistry::instance()->call(QStringLiteral("nadaAqui"), QStringLiteral("x"), {});
        QVERIFY(!r.ok);
        QVERIFY2(r.text.contains(QLatin1String("nadaAqui")), qPrintable(r.text));
    }

    void callUnknownFunction()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        auto r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("nope"), {});
        QVERIFY(!r.ok);
        QVERIFY2(r.text.contains(QLatin1String("nope")), qPrintable(r.text));
        // Métodos do QObject/IpcHandler nunca são alcançáveis.
        for (const char *m : {"deleteLater", "destroyed", "targetChanged", "objectNameChanged"}) {
            r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QString::fromLatin1(m), {});
            QVERIFY2(!r.ok, m);
        }
        QVERIFY(obj);
    }

    void callBadArgument()
    {
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "IpcHandler { target: \"drawers\"; property int hits: 0\n"
                                                 "  function count(n: int): int { hits++; return n + 1 }\n"
                                                 "}\n"));
        QVERIFY(obj);
        for (const char *bad : {"abc", "", "4.5", "99999999999999"}) {
            const auto r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("count"),
                                                         {QString::fromLatin1(bad)});
            QVERIFY2(!r.ok, bad);
        }
        QCOMPARE(obj->property("hits").toInt(), 0);
    }

    void callWrongArity()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        auto r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("count"), {});
        QVERIFY(!r.ok);
        r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("count"),
                                          {QStringLiteral("1"), QStringLiteral("2")});
        QVERIFY(!r.ok);
        QVERIFY(obj->property("calls").toStringList().isEmpty());
    }

    void disabledHandlerIsHidden()
    {
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "IpcHandler { target: \"hidden\"; enabled: false\n"
                                                 "  function ping(): string { return \"pong\" }\n"
                                                 "}\n"));
        QVERIFY(obj);
        QVERIFY(!IpcRegistry::instance()->targets().contains(QStringLiteral("hidden")));
        QVERIFY(!IpcRegistry::instance()->call(QStringLiteral("hidden"), QStringLiteral("ping"), {}).ok);
        obj->setProperty("enabled", true);
        QVERIFY(IpcRegistry::instance()->targets().contains(QStringLiteral("hidden")));
        const auto r = IpcRegistry::instance()->call(QStringLiteral("hidden"), QStringLiteral("ping"), {});
        QVERIFY(r.ok);
        QCOMPARE(r.text, QStringLiteral("pong"));
    }

    void removedHandlerGone()
    {
        {
            QQmlEngine engine;
            auto obj = create(engine, QString::fromUtf8(kDrawers));
            QVERIFY(obj);
            QVERIFY(IpcRegistry::instance()->targets().contains(QStringLiteral("drawers")));
        }
        QVERIFY(!IpcRegistry::instance()->targets().contains(QStringLiteral("drawers")));
        const auto r = IpcRegistry::instance()->call(QStringLiteral("drawers"), QStringLiteral("count"), {QStringLiteral("1")});
        QVERIFY(!r.ok);
    }

    void duplicateTargetFirstWins()
    {
        QQmlEngine engine;
        auto first = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                   "IpcHandler { target: \"dup\"\n"
                                                   "  function who(): string { return \"first\" } }\n"));
        QVERIFY(first);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("dup")));
        auto second = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                    "IpcHandler { target: \"dup\"\n"
                                                    "  function who(): string { return \"second\" } }\n"));
        QVERIFY(second);
        QCOMPARE(IpcRegistry::instance()->targets().count(QStringLiteral("dup")), 1);
        QCOMPARE(IpcRegistry::instance()->call(QStringLiteral("dup"), QStringLiteral("who"), {}).text,
                 QStringLiteral("first"));
        // O primeiro desligado: o segundo assume (sem novo aviso).
        first->setProperty("enabled", false);
        QCOMPARE(IpcRegistry::instance()->call(QStringLiteral("dup"), QStringLiteral("who"), {}).text,
                 QStringLiteral("second"));
        first->setProperty("enabled", true); // ordem de registro: o primeiro volta a valer
        QCOMPARE(IpcRegistry::instance()->call(QStringLiteral("dup"), QStringLiteral("who"), {}).text,
                 QStringLiteral("first"));
        first.reset();
        QCOMPARE(IpcRegistry::instance()->call(QStringLiteral("dup"), QStringLiteral("who"), {}).text,
                 QStringLiteral("second"));
    }

    void targetChangeReRegisters()
    {
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "IpcHandler { target: \"before\"\n"
                                                 "  function ping(): string { return \"pong\" } }\n"));
        QVERIFY(obj);
        QVERIFY(IpcRegistry::instance()->targets().contains(QStringLiteral("before")));
        obj->setProperty("target", QStringLiteral("after"));
        QVERIFY(!IpcRegistry::instance()->targets().contains(QStringLiteral("before")));
        QVERIFY(IpcRegistry::instance()->targets().contains(QStringLiteral("after")));
        QCOMPARE(IpcRegistry::instance()->call(QStringLiteral("after"), QStringLiteral("ping"), {}).text,
                 QStringLiteral("pong"));
        obj->setProperty("target", QString());
        QVERIFY(!IpcRegistry::instance()->targets().contains(QStringLiteral("after")));
        QVERIFY(!IpcRegistry::instance()->targets().contains(QString()));
    }

    // Cada tipo de parâmetro/retorno usado pelos IpcHandler do caelestia/ converte (ou
    // falha com erro claro). A lista sai do próprio caelestia/: um tipo novo lá que não
    // esteja em `supported` derruba o teste.
    void parameterTypesCovered()
    {
        const QStringList supportedParams{QStringLiteral("string"), QStringLiteral("int"), QStringLiteral("bool"),
                                          QStringLiteral("real"), QStringLiteral("var")};
        const QStringList supportedReturns = supportedParams + QStringList{QStringLiteral("void")};
        QDirIterator it(QStringLiteral(TAMASHI_SOURCE_DIR "/caelestia"), {QStringLiteral("*.qml")}, QDir::Files,
                        QDirIterator::Subdirectories);
        const QRegularExpression fnRe(
            QStringLiteral("function\\s+(\\w+)\\s*\\(([^)]*)\\)\\s*(?::\\s*([\\w.<>]+))?"));
        int handlers = 0, functions = 0;
        QStringList seen;
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            QVERIFY(f.open(QIODevice::ReadOnly));
            const QString src = QString::fromUtf8(f.readAll());
            qsizetype pos = 0;
            const QRegularExpression startRe(QStringLiteral("\\bIpcHandler\\s*\\{"));
            while (true) {
                const auto m = startRe.match(src, pos);
                if (!m.hasMatch())
                    break;
                // Bloco do IpcHandler por contagem de chaves.
                qsizetype i = m.capturedEnd() - 1, depth = 0;
                for (; i < src.size(); ++i) {
                    if (src[i] == u'{')
                        ++depth;
                    else if (src[i] == u'}' && --depth == 0)
                        break;
                }
                const QString block = src.mid(m.capturedStart(), i - m.capturedStart());
                pos = i;
                ++handlers;
                auto fi = fnRe.globalMatch(block);
                while (fi.hasNext()) {
                    const auto fm = fi.next();
                    ++functions;
                    const QString ret = fm.captured(3).isEmpty() ? QStringLiteral("var") : fm.captured(3);
                    QVERIFY2(supportedReturns.contains(ret),
                             qPrintable(QStringLiteral("%1: %2 devolve %3").arg(path, fm.captured(1), ret)));
                    seen << ret;
                    for (const QString &p : fm.captured(2).split(u',', Qt::SkipEmptyParts)) {
                        const QString type = p.contains(u':') ? p.section(u':', 1).trimmed() : QStringLiteral("var");
                        QVERIFY2(supportedParams.contains(type),
                                 qPrintable(QStringLiteral("%1: %2 recebe %3").arg(path, fm.captured(1), type)));
                        seen << type;
                    }
                }
            }
        }
        QVERIFY2(handlers >= 13, qPrintable(QString::number(handlers)));
        QVERIFY2(functions >= 40, qPrintable(QString::number(functions)));
        qInfo().noquote() << "tipos usados no caelestia:" << QStringList(seen).join(u' ');

        // Todos os tipos suportados, de verdade, num handler inline.
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral(
            "import QtQml\nimport Quickshell.Io\n"
            "IpcHandler { target: \"types\"\n"
            "  function s(a: string): string { return \"<\" + a + \">\" }\n"
            "  function i(a: int): int { return a * 2 }\n"
            "  function b(a: bool): bool { return !a }\n"
            "  function r(a: real): real { return a / 2 }\n"
            "  function v(a: var): var { return \"v:\" + a }\n"
            "  function u(a): string { return \"u:\" + a }\n"
            "  function nothing(): void {}\n"
            "  function link(a: url): string { return \"\" + a }\n"
            "  function many(a: list<string>): string { return \"\" }\n"
            "}\n"));
        QVERIFY(obj);
        auto *reg = IpcRegistry::instance();
        auto check = [&](const char *fn, const QString &arg, bool ok, const QString &text) {
            const auto r = reg->call(QStringLiteral("types"), QString::fromLatin1(fn), {arg});
            QVERIFY2(r.ok == ok, qPrintable(QStringLiteral("%1(%2): %3").arg(QLatin1String(fn), arg, r.text)));
            if (ok)
                QCOMPARE(r.text, text);
            else
                QVERIFY2(!r.text.isEmpty(), fn);
        };
        check("s", QStringLiteral("a b"), true, QStringLiteral("<a b>"));
        check("i", QStringLiteral("-21"), true, QStringLiteral("-42"));
        check("b", QStringLiteral("true"), true, QStringLiteral("false"));
        check("b", QStringLiteral("false"), true, QStringLiteral("true"));
        check("b", QStringLiteral("yes"), false, {});
        check("r", QStringLiteral("0.5"), true, QStringLiteral("0.25"));
        check("r", QStringLiteral("x"), false, {});
        check("r", QStringLiteral("nan"), false, {});
        check("r", QStringLiteral("inf"), false, {});
        check("r", QStringLiteral("-inf"), false, {});
        check("v", QStringLiteral("x"), true, QStringLiteral("v:x"));
        check("u", QStringLiteral("x"), true, QStringLiteral("u:x"));
        QVERIFY(reg->call(QStringLiteral("types"), QStringLiteral("nothing"), {}).ok);
        // Tipos fora da lista: erro claro, sem chamar nem cair.
        const auto link = reg->call(QStringLiteral("types"), QStringLiteral("link"), {QStringLiteral("x")});
        QVERIFY(!link.ok);
        QVERIFY2(link.text.contains(QLatin1String("unsupported")), qPrintable(link.text));
        const auto many = reg->call(QStringLiteral("types"), QStringLiteral("many"), {QStringLiteral("x")});
        QVERIFY(!many.ok);
        QVERIFY2(many.text.contains(QLatin1String("unsupported")), qPrintable(many.text));
    }

    void clientServerRoundTrip()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        QVERIFY(server.listen());
        auto r = runClient({QStringLiteral("drawers"), QStringLiteral("count"), QStringLiteral("41")}, pipe);
        QCOMPARE(r.code, 0);
        QCOMPARE(r.out.trimmed(), QStringLiteral("42"));
        // `call` à frente (como `qs ipc call`) também vale.
        r = runClient({QStringLiteral("call"), QStringLiteral("drawers"), QStringLiteral("toggle"), QStringLiteral("a b")}, pipe);
        QCOMPARE(r.code, 0);
        QCOMPARE(obj->property("calls").toStringList(), QStringList{QStringLiteral("a b")});
        // Erro da função/alvo: 1, mensagem no stderr.
        r = runClient({QStringLiteral("drawers"), QStringLiteral("count"), QStringLiteral("abc")}, pipe);
        QCOMPARE(r.code, 1);
        QVERIFY(!r.err.isEmpty());
        r = runClient({QStringLiteral("semAlvo"), QStringLiteral("f")}, pipe);
        QCOMPARE(r.code, 1);
        QVERIFY(r.err.contains(QLatin1String("semAlvo")));
        // show: alvos e funções com tipos.
        r = runClient({QStringLiteral("show")}, pipe);
        QCOMPARE(r.code, 0);
        QVERIFY2(r.out.contains(QLatin1String("target drawers")), qPrintable(r.out));
        QVERIFY2(r.out.contains(QLatin1String("function toggle(drawer: string): var")), qPrintable(r.out));
        QVERIFY2(r.out.contains(QLatin1String("function count(n: int): int")), qPrintable(r.out));
    }

    void clientWithoutServer()
    {
        const auto r = runClient({QStringLiteral("drawers"), QStringLiteral("count"), QStringLiteral("1")}, uniquePipe());
        QCOMPARE(r.code, 3);
        QVERIFY(!r.err.isEmpty());
    }

    void usageErrorsExitCode2()
    {
        const QString pipe = uniquePipe(); // sem servidor: o uso é checado antes de conectar
        QCOMPARE(runClient({}, pipe).code, 2);
        QCOMPARE(runClient({QStringLiteral("drawers")}, pipe).code, 2);
        QCOMPARE(runClient({QStringLiteral("call")}, pipe).code, 2);
        QCOMPARE(runClient({QStringLiteral("call"), QStringLiteral("drawers")}, pipe).code, 2);
        QCOMPARE(runClient({QStringLiteral("show"), QStringLiteral("x")}, pipe).code, 2);
        QCOMPARE(runClient({QStringLiteral(""), QStringLiteral("f")}, pipe).code, 2);
        QVERIFY(!runClient({}, pipe).err.isEmpty());
    }

    void garbageRequestsDoNotCrashServer()
    {
        QQmlEngine engine;
        auto obj = create(engine, QString::fromUtf8(kDrawers));
        QVERIFY(obj);
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        server.setReadTimeoutMs(300);
        server.setMaxConnections(4);
        QVERIFY(server.listen());

        auto okOf = [](const QByteArray &resp) {
            const QJsonDocument d = QJsonDocument::fromJson(resp.trimmed());
            return d.isObject() && d.object().value(QLatin1String("ok")).toBool();
        };
        auto isError = [](const QByteArray &resp) {
            const QJsonDocument d = QJsonDocument::fromJson(resp.trimmed());
            return d.isObject() && d.object().value(QLatin1String("ok")) == QJsonValue(false)
                && !d.object().value(QLatin1String("text")).toString().isEmpty();
        };
        bool closed = false;
        QVERIFY(isError(rawExchange(pipe, "garbage\n", &closed)));
        QVERIFY(closed);
        QVERIFY(isError(rawExchange(pipe, "[1,2,3]\n", &closed)));
        QVERIFY(isError(rawExchange(pipe, "{\"target\":1,\"function\":[],\"args\":\"x\"}" "\n", &closed)));
        QVERIFY(isError(rawExchange(pipe, "{\"target\":\"drawers\",\"function\":\"count\",\"args\":[{}]}" "\n", &closed)));
        QVERIFY(isError(rawExchange(pipe, "{\"target\":\"drawers\"}" "\n", &closed)));
        QVERIFY(isError(rawExchange(pipe, QByteArray("\xff\xfe\x00\x01\n", 5), &closed)));
        // Número JSON como argumento: aceito como texto.
        QVERIFY(okOf(rawExchange(pipe, "{\"target\":\"drawers\",\"function\":\"count\",\"args\":[41]}" "\n", &closed)));
        // Linha grande demais: erro e conexão fechada, sem esperar o \n.
        QVERIFY(isError(rawExchange(pipe, QByteArray(70 * 1024, 'a'), &closed)));
        QVERIFY(closed);
        // Linha parcial e desconexão do cliente.
        {
            QLocalSocket s;
            s.connectToServer(pipe);
            QVERIFY(s.waitForConnected(2000));
            s.write("{\"target\":\"dra");
            s.flush();
            QTest::qWait(50);
            s.abort();
        }
        QTest::qWait(100);
        // Conexão muda: fechada pelo servidor depois do timeout.
        QElapsedTimer t;
        t.start();
        const QByteArray silent = rawExchange(pipe, QByteArray(), &closed, 3000);
        QVERIFY(closed);
        QVERIFY2(t.elapsed() < 2500, qPrintable(QString::number(t.elapsed())));
        Q_UNUSED(silent);
        // Muitas conexões paradas: as que passam do limite são fechadas na hora.
        std::vector<std::unique_ptr<QLocalSocket>> idle;
        for (int i = 0; i < 4; ++i) {
            idle.push_back(std::make_unique<QLocalSocket>());
            idle.back()->connectToServer(pipe);
            QVERIFY(idle.back()->waitForConnected(2000));
        }
        QTest::qWait(50);
        t.restart();
        rawExchange(pipe, QByteArray(), &closed, 3000);
        QVERIFY(closed);
        idle.clear();
        // O servidor segue de pé.
        QTest::qWait(400);
        const auto r = runClient({QStringLiteral("drawers"), QStringLiteral("count"), QStringLiteral("1")}, pipe);
        QCOMPARE(r.code, 0);
        QCOMPARE(r.out.trimmed(), QStringLiteral("2"));
    }

    // Ponta a ponta com o exe: --no-ui --ipc-server, sistema falso e alvo selftest.
    // A função bombeia mensagens enquanto o cliente cai e o timeout de leitura vence: sem
    // queda, a função roda uma vez só (mesmo com a linha repetida) e nada vai para o socket morto.
    void reentrantCallClientGone()
    {
        PumpHandler h;
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        server.setReadTimeoutMs(100);
        QVERIFY(server.listen());
        auto client = std::make_unique<QLocalSocket>();
        client->connectToServer(pipe);
        QVERIFY(client->waitForConnected(2000));
        h.during = [&] { client->abort(); };
        const QByteArray req = "{\"target\":\"pump\",\"function\":\"pump\",\"args\":[]}\n";
        client->write(req + req);
        client->flush();
        QTRY_COMPARE_WITH_TIMEOUT(h.calls, 1, 3000);
        QTest::qWait(900); // a função termina (600 ms) e o que sobrou roda
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QCOMPARE(h.calls, 1);
        client.reset();
        // O servidor segue atendendo.
        h.during = nullptr;
        h.pumpMs = 0;
        const auto r = runClient({QStringLiteral("pump"), QStringLiteral("pump")}, pipe);
        QCOMPARE(r.code, 0);
        QCOMPARE(r.out.trimmed(), QStringLiteral("pumped"));
        QCOMPARE(h.calls, 2);
    }

    // Pedido em andamento não tem timeout: a função demora mais que ele e a resposta chega.
    void reentrantCallSlowFunctionStillAnswers()
    {
        PumpHandler h;
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        server.setReadTimeoutMs(100);
        QVERIFY(server.listen());
        const QByteArray req = "{\"target\":\"pump\",\"function\":\"pump\",\"args\":[]}\n";
        bool closed = false;
        const QByteArray resp = rawExchange(pipe, req + req, &closed, 5000);
        QVERIFY(closed);
        QCOMPARE(QJsonDocument::fromJson(resp.trimmed()).object().value(QLatin1String("text")).toString(),
                 QStringLiteral("pumped"));
        QCOMPARE(h.calls, 1);
    }

    // Exceção JS escapando da função: ok:false com o texto do erro (código 1 no cliente).
    void thrownErrorIsReported()
    {
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "IpcHandler { target: \"thrower\"\n"
                                                 "  function boom(): void { throw new Error(\"kaboom\") }\n"
                                                 "  function npe(): string { var o = null; return o.x }\n"
                                                 "  function fine(): string { return \"ok\" }\n"
                                                 "}\n"));
        QVERIFY(obj);
        auto *reg = IpcRegistry::instance();
        auto r = reg->call(QStringLiteral("thrower"), QStringLiteral("boom"), {});
        QVERIFY(!r.ok);
        QVERIFY2(r.text.contains(QLatin1String("kaboom")), qPrintable(r.text));
        r = reg->call(QStringLiteral("thrower"), QStringLiteral("npe"), {});
        QVERIFY(!r.ok);
        QVERIFY2(r.text.contains(QLatin1String("TypeError")), qPrintable(r.text));
        r = reg->call(QStringLiteral("thrower"), QStringLiteral("fine"), {});
        QVERIFY(r.ok);
        QCOMPARE(r.text, QStringLiteral("ok"));
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        QVERIFY(server.listen());
        const auto c = runClient({QStringLiteral("thrower"), QStringLiteral("boom")}, pipe);
        QCOMPARE(c.code, 1);
        QVERIFY(c.err.contains(QLatin1String("kaboom")));
    }

    // Nome do pipe: sessão + hash do SID em produção; escopo só com o sistema falso.
    void pipeNameRule()
    {
        using v2::startup::ipcPipeNameFor;
        const QString sid = QStringLiteral("S-1-5-21-111-222-333-1001");
        const QString prod = ipcPipeNameFor(false, QString(), 1, sid);
        QVERIFY2(QRegularExpression(QStringLiteral("^Tamashi2-ipc-1-[0-9a-f]{8}$")).match(prod).hasMatch(),
                 qPrintable(prod));
        QCOMPARE(ipcPipeNameFor(false, QString(), 1, sid), prod); // estável
        QVERIFY(ipcPipeNameFor(false, QString(), 2, sid) != prod);
        QVERIFY(ipcPipeNameFor(false, QString(), 1, QStringLiteral("S-1-5-21-111-222-333-1002")) != prod);
        QCOMPARE(ipcPipeNameFor(false, QStringLiteral("T"), 1, sid), prod); // escopo sem sistema falso: ignorado
        QCOMPARE(ipcPipeNameFor(true, QString(), 1, sid), prod);
        QCOMPARE(ipcPipeNameFor(true, QStringLiteral("T"), 1, sid), QStringLiteral("Tamashi2-ipc-T"));
        QVERIFY(ipcPipeNameFor(false, QString(), 1, QString()).startsWith(QLatin1String("Tamashi2-ipc-1-")));
    }

    // Conferência do usuário do servidor: SIDs injetados e o cliente recusando o servidor.
    void serverUserCheck()
    {
        using v2::usersid::sameUser;
        QVERIFY(sameUser(QStringLiteral("S-1-5-21-1-2-3-1001"), QStringLiteral("s-1-5-21-1-2-3-1001")));
        QVERIFY(!sameUser(QStringLiteral("S-1-5-21-1-2-3-1001"), QStringLiteral("S-1-5-21-1-2-3-1002")));
        QVERIFY(!sameUser(QString(), QString()));
        QVERIFY(!sameUser(QStringLiteral("S-1-5-18"), QString()));
        const QString own = v2::usersid::processUserSid();
        QVERIFY2(own.startsWith(QLatin1String("S-1-")), qPrintable(own));
        QCOMPARE(v2::usersid::processUserSid(quint32(QCoreApplication::applicationPid())), own);
        QCOMPARE(v2::usersid::pipeServerProcessId(0), 0u);

        PumpHandler h;
        h.pumpMs = 0;
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        QVERIFY(server.listen());
        // Servidor "de outro usuário": 3, e nada é chamado.
        auto r = runClient({QStringLiteral("pump"), QStringLiteral("pump")}, pipe, [](qintptr) { return false; });
        QCOMPARE(r.code, 3);
        QVERIFY(!r.err.isEmpty());
        QCOMPARE(h.calls, 0);
        // O verificador recebe o HANDLE do pipe, e o servidor é este processo.
        quint32 seenPid = 0;
        r = runClient({QStringLiteral("pump"), QStringLiteral("pump")}, pipe, [&seenPid](qintptr handle) {
            seenPid = v2::usersid::pipeServerProcessId(handle);
            return true;
        });
        QCOMPARE(r.code, 0);
        QCOMPARE(seenPid, quint32(QCoreApplication::applicationPid()));
        // Padrão (verificação real): mesmo usuário, passa.
        r = runClient({QStringLiteral("pump"), QStringLiteral("pump")}, pipe);
        QCOMPARE(r.code, 0);
    }

    // O texto impresso pelo cliente sai sem caracteres de controle.
    void clientStripsControlChars()
    {
        QCOMPARE(v2::ipc::stripControl(QStringLiteral("a\u001b[31mb\u0007c\td\r\nz\u007f")),
                 QStringLiteral("a[31mbc\td\nz"));
        QQmlEngine engine;
        auto obj = create(engine, QStringLiteral("import QtQml\nimport Quickshell.Io\n"
                                                 "IpcHandler { target: \"ctl\"\n"
                                                 "  function get(): string { return \"x\\u001b[2Jy\\u0007\" }\n"
                                                 "}\n"));
        QVERIFY(obj);
        const QString pipe = uniquePipe();
        v2::ipc::IpcServer server(pipe);
        QVERIFY(server.listen());
        const auto r = runClient({QStringLiteral("ctl"), QStringLiteral("get")}, pipe);
        QCOMPARE(r.code, 0);
        QCOMPARE(r.out, QStringLiteral("x[2Jy\n"));
    }

    void exeEndToEnd()
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY2(QFileInfo::exists(exe), qPrintable(exe));
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
        for (const QString &k : e.keys())
            if (k.startsWith(QLatin1String("TAMASHI2_")))
                e.remove(k);
        const QString tag = QStringLiteral("TestIpc-%1").arg(QCoreApplication::applicationPid());
        e.insert(QStringLiteral("TAMASHI2_SYSTEM"), QStringLiteral("log:") + tmp.filePath(QStringLiteral("sys.log")));
        e.insert(QStringLiteral("TAMASHI2_STATE_DIR"), tmp.filePath(QStringLiteral("state")));
        e.insert(QStringLiteral("TAMASHI2_SETTINGS_SCOPE"), tag);
        e.insert(QStringLiteral("TAMASHI2_HEARTBEAT_NAME"), QStringLiteral("Local\\Tamashi2HeartbeatIpc-") + tag);
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_RETRY_MS"), QStringLiteral("0,50,50"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SECOND_LOOK_MS"), QStringLiteral("50"));
        e.insert(QStringLiteral("TAMASHI2_IPC_SELFTEST"), QStringLiteral("1"));
        e.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));

        auto cli = [&](const QStringList &args, QString *out = nullptr, QString *err = nullptr) {
            QProcess p;
            p.setProcessEnvironment(e);
            p.start(exe, QStringList{QStringLiteral("--ipc")} + args);
            if (!p.waitForStarted(10000) || !p.waitForFinished(20000)) {
                p.kill();
                p.waitForFinished();
                return -1;
            }
            if (out)
                *out = QString::fromUtf8(p.readAllStandardOutput());
            if (err)
                *err = QString::fromUtf8(p.readAllStandardError());
            return p.exitCode();
        };

        // Sem instância: 3. Uso errado: 2.
        QString out, err;
        QCOMPARE(cli({QStringLiteral("selftest"), QStringLiteral("ping")}, &out, &err), 3);
        QVERIFY(!err.isEmpty());
        QCOMPARE(cli({}, &out, &err), 2);

        QProcess shell;
        shell.setProcessEnvironment(e);
        shell.start(exe, {QStringLiteral("--no-ui"), QStringLiteral("--ipc-server"), QStringLiteral("--quit-after"),
                          QStringLiteral("10000")});
        QVERIFY(shell.waitForStarted(10000));
        int code = 3;
        QElapsedTimer t;
        t.start();
        while (code == 3 && t.elapsed() < 10000) {
            code = cli({QStringLiteral("show")}, &out, &err);
            if (code == 3)
                QThread::msleep(200);
        }
        QCOMPARE(code, 0);
        QVERIFY2(out.contains(QLatin1String("target selftest")), qPrintable(out));
        QVERIFY2(out.contains(QLatin1String("function ping(): string")), qPrintable(out));
        QVERIFY2(out.contains(QLatin1String("function echo(text: string): string")), qPrintable(out));
        QCOMPARE(cli({QStringLiteral("selftest"), QStringLiteral("ping")}, &out, &err), 0);
        QCOMPARE(out.trimmed(), QStringLiteral("pong"));
        QCOMPARE(cli({QStringLiteral("selftest"), QStringLiteral("echo"), QStringLiteral("olá mundo")}, &out, &err), 0);
        QCOMPARE(out.trimmed(), QStringLiteral("olá mundo"));
        QCOMPARE(cli({QStringLiteral("selftest"), QStringLiteral("nope")}, &out, &err), 1);
        QVERIFY(err.contains(QLatin1String("nope")));
        QCOMPARE(cli({QStringLiteral("selftest")}, &out, &err), 2);

        QVERIFY(shell.waitForFinished(30000));
        QCOMPARE(shell.exitCode(), 0);
        // O watchdog que o exe lançou solta a pasta de estado ao terminar.
        const QString wlog = tmp.filePath(QStringLiteral("state/watchdog.log"));
        t.restart();
        while (t.elapsed() < 20000) {
            QFile f(wlog);
            if (f.open(QIODevice::ReadOnly) && f.readAll().contains("watchdog done"))
                break;
            QThread::msleep(100);
        }
    }

    // Elevado (sistema falso com TAMASHI2_FAKE_ELEVATED=1): o servidor do --ipc não sobe.
    void exeElevatedHasNoServer()
    {
        const QString exe = qEnvironmentVariable("TAMASHI2_EXE");
        QVERIFY2(QFileInfo::exists(exe), qPrintable(exe));
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        QProcessEnvironment e = QProcessEnvironment::systemEnvironment();
        for (const QString &k : e.keys())
            if (k.startsWith(QLatin1String("TAMASHI2_")))
                e.remove(k);
        const QString tag = QStringLiteral("TestIpcElev-%1").arg(QCoreApplication::applicationPid());
        e.insert(QStringLiteral("TAMASHI2_SYSTEM"), QStringLiteral("log:") + tmp.filePath(QStringLiteral("sys.log")));
        e.insert(QStringLiteral("TAMASHI2_STATE_DIR"), tmp.filePath(QStringLiteral("state")));
        e.insert(QStringLiteral("TAMASHI2_SETTINGS_SCOPE"), tag);
        e.insert(QStringLiteral("TAMASHI2_HEARTBEAT_NAME"), QStringLiteral("Local\\Tamashi2HeartbeatIpc-") + tag);
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_RETRY_MS"), QStringLiteral("0,50,50"));
        e.insert(QStringLiteral("TAMASHI2_WATCHDOG_SECOND_LOOK_MS"), QStringLiteral("50"));
        e.insert(QStringLiteral("TAMASHI2_IPC_SELFTEST"), QStringLiteral("1"));
        e.insert(QStringLiteral("TAMASHI2_FAKE_ELEVATED"), QStringLiteral("1"));
        e.insert(QStringLiteral("QT_QPA_PLATFORM"), QStringLiteral("offscreen"));

        QProcess shell;
        shell.setProcessEnvironment(e);
        shell.start(exe, {QStringLiteral("--no-ui"), QStringLiteral("--ipc-server"), QStringLiteral("--quit-after"),
                          QStringLiteral("3000")});
        QVERIFY(shell.waitForStarted(10000));
        QElapsedTimer t;
        t.start();
        while (t.elapsed() < 2500) {
            QProcess p;
            p.setProcessEnvironment(e);
            p.start(exe, {QStringLiteral("--ipc"), QStringLiteral("show")});
            QVERIFY(p.waitForStarted(10000));
            QVERIFY(p.waitForFinished(20000));
            QCOMPARE(p.exitCode(), 3);
            QThread::msleep(200);
        }
        QVERIFY(shell.waitForFinished(30000));
        QCOMPARE(shell.exitCode(), 0);
        QFile log(tmp.filePath(QStringLiteral("state/tamashi2.log")));
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(log.readAll().contains("processo elevado"));
        const QString wlog = tmp.filePath(QStringLiteral("state/watchdog.log"));
        t.restart();
        while (t.elapsed() < 20000) {
            QFile f(wlog);
            if (f.open(QIODevice::ReadOnly) && f.readAll().contains("watchdog done"))
                break;
            QThread::msleep(100);
        }
    }
};

QTEST_MAIN(tst_ipc)
#include "tst_ipc.moc"
