#include "crash.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>

#include <windows.h>
// dbghelp.h depois de windows.h.
#include <dbghelp.h>

#ifndef TAMASHI_VERSION
#define TAMASHI_VERSION "?"
#endif

namespace v2::crash {

bool rotateLog(const QString &logPath, int keep)
{
    if (!QFile::exists(logPath))
        return true;
    const QFileInfo info(logPath);
    const QDir dir = info.dir();
    // tamashi2.log -> base "tamashi2", sufixo ".log".
    const QString base = info.completeBaseName();
    const QString suffix = info.suffix().isEmpty() ? QString() : u'.' + info.suffix();
    const auto prev = [&](int i) {
        return dir.filePath(base + (i == 1 ? QStringLiteral(".prev") : QStringLiteral(".prev%1").arg(i)) + suffix);
    };
    if (keep >= 1) {
        // Melhor esforço: um elo preso (aberto sem FILE_SHARE_DELETE) para a cadeia
        // dali pra cima, porque QFile::rename não sobrescreve.
        if (QFile::exists(prev(keep)) && !QFile::remove(prev(keep)))
            qWarning("rotateLog: não apagou %s", qPrintable(prev(keep)));
        for (int i = keep - 1; i >= 1; --i) {
            if (QFile::exists(prev(i)) && !QFile::exists(prev(i + 1)))
                QFile::rename(prev(i), prev(i + 1));
        }
        if (!QFile::exists(prev(1)) && QFile::rename(logPath, prev(1)))
            return true;
    }
    // Cadeia presa (ou keep < 1): guarda o log com carimbo de hora, nunca o destrói.
    const QString stamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"));
    for (int n = 1; n < 100; ++n) {
        const QString fallback = dir.filePath(base + u'.' + stamp
                                              + (n > 1 ? QStringLiteral("-%1").arg(n) : QString()) + suffix);
        if (QFile::exists(fallback))
            continue;
        if (QFile::rename(logPath, fallback))
            return true;
        break; // o próprio log está preso
    }
    return false;
}

namespace {

// O trabalho pesado (formatar, CreateFile, MiniDumpWriteDump) roda numa thread criada
// na instalação, com pilha própria: a thread que caiu pode estar sem pilha (stack
// overflow) ou segurando o heap/loader lock. Ela só preenche g_req, sinaliza e espera
// com prazo; se o dump travar, o processo termina mesmo assim.
//
// Limites conhecidos: MiniDumpWriteDump de dentro do próprio processo não é 100%
// confiável (a Microsoft recomenda um processo externo); o prazo cobre o pior caso.
// _snprintf_s não é estritamente async-signal-safe, mas roda na thread auxiliar e
// não aloca.
// Prazo curto: enquanto espera, a thread que caiu congela a UI e (fase 2) o hook de
// teclado de baixo nível, que segura todas as teclas do sistema.
constexpr DWORD kWorkerTimeoutMs = 5000;

struct Request
{
    const char *what;
    DWORD code;
    const void *address; // nullptr = sem endereço (abort/terminate/qFatal)
    DWORD threadId;
    EXCEPTION_POINTERS *ep;
    char message[1024]; // qFatal
};

// Caminhos que não cabem em MAX_PATH não são truncados (CreateFileW gravaria num nome
// errado): installCrashHandler avisa e desliga a gravação (g_pathsOk = false).
wchar_t g_txtPath[MAX_PATH];
wchar_t g_dmpPath[MAX_PATH];
bool g_pathsOk = false;
char g_detail[256];
Request g_req;
HANDLE g_requestEvent = nullptr;
HANDLE g_doneEvent = nullptr;
HANDLE g_worker = nullptr;
volatile LONG g_owner = 0; // thread que está gravando a queda
QtMessageHandler g_prevHandler = nullptr;

// Códigos próprios para quedas que não são exceções SEH (bit de cliente 0x20000000).
constexpr DWORD kAbortCode = 0xE0000001;
constexpr DWORD kTerminateCode = 0xE0000002;
constexpr DWORD kFatalCode = 0xE0000003;
constexpr DWORD kInvalidParameterCode = 0xC0000417; // STATUS_INVALID_CRUNTIME_PARAMETER

void appendLine(const char *text, int len)
{
    const HANDLE f = CreateFileW(g_txtPath, FILE_APPEND_DATA, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    WriteFile(f, text, DWORD(len), &written, nullptr);
    FlushFileBuffers(f);
    CloseHandle(f);
}

// Marcador primeiro (e no disco), depois o dump.
void writeReport(const Request &r)
{
    if (!g_pathsOk)
        return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char address[32];
    if (r.address)
        _snprintf_s(address, sizeof address, _TRUNCATE, "%p", r.address);
    else
        strcpy_s(address, "n/a");
    char buf[2048];
    int n = _snprintf_s(buf, sizeof buf, _TRUNCATE,
                        "exception: %08lx (%s)\r\n"
                        "address: %s\r\n"
                        "time: %04u-%02u-%02uT%02u:%02u:%02u.%03u\r\n"
                        "version: %s\r\n"
                        "pid: %lu\r\n"
                        "thread: %lu\r\n"
                        "%s%s%s"
                        "%s%s%s",
                        static_cast<unsigned long>(r.code), r.what, address,
                        t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                        TAMASHI_VERSION, GetCurrentProcessId(), static_cast<unsigned long>(r.threadId),
                        g_detail[0] ? "detail: " : "", g_detail, g_detail[0] ? "\r\n" : "",
                        r.message[0] ? "message: " : "", r.message, r.message[0] ? "\r\n" : "");
    if (n < 0)
        n = int(strlen(buf));
    const HANDLE txt = CreateFileW(g_txtPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (txt != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(txt, buf, DWORD(n), &written, nullptr);
        FlushFileBuffers(txt);
        CloseHandle(txt);
    }

    DWORD dumpError = 0;
    const HANDLE dmp = CreateFileW(g_dmpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dmp == INVALID_HANDLE_VALUE) {
        dumpError = GetLastError();
    } else {
        MINIDUMP_EXCEPTION_INFORMATION info{r.threadId, r.ep, FALSE};
        const BOOL ok = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dmp,
                                          static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory),
                                          r.ep ? &info : nullptr, nullptr, nullptr);
        if (!ok)
            dumpError = GetLastError() ? GetLastError() : DWORD(-1);
        CloseHandle(dmp);
        if (!ok)
            DeleteFileW(g_dmpPath); // dump parcial não serve
    }
    if (dumpError) {
        char line[64];
        const int len = _snprintf_s(line, sizeof line, _TRUNCATE, "dump: failed %lu\r\n",
                                    static_cast<unsigned long>(dumpError));
        if (len > 0)
            appendLine(line, len);
    }
}

DWORD WINAPI workerMain(void *)
{
    for (;;) {
        if (WaitForSingleObject(g_requestEvent, INFINITE) != WAIT_OBJECT_0)
            return 1;
        writeReport(g_req);
        SetEvent(g_doneEvent);
    }
}

// Entrada comum de todas as quedas. Retorna quando o relatório terminou (ou o prazo
// venceu); o chamador então encerra o processo.
void report(const char *what, DWORD code, const void *address, EXCEPTION_POINTERS *ep, const char *message)
{
    const LONG me = LONG(GetCurrentThreadId());
    const LONG owner = InterlockedCompareExchange(&g_owner, me, 0);
    if (owner == me) // o próprio handler caiu nesta thread: sem recursão
        TerminateProcess(GetCurrentProcess(), code ? code : 1);
    if (owner != 0) // outra thread já está gravando; ela (com prazo) encerra o processo
        Sleep(INFINITE);

    g_req.what = what;
    g_req.code = code;
    g_req.address = address;
    g_req.threadId = GetCurrentThreadId();
    g_req.ep = ep;
    g_req.message[0] = '\0';
    if (message)
        strncpy_s(g_req.message, message, _TRUNCATE);

    // Thread auxiliar morta (ex.: queda no DLL_PROCESS_DETACH depois que o ExitProcess
    // matou as outras threads): grava aqui mesmo em vez de esperar o prazo à toa.
    const bool workerAlive = g_worker && WaitForSingleObject(g_worker, 0) == WAIT_TIMEOUT;
    if (workerAlive && g_requestEvent && g_doneEvent) {
        SetEvent(g_requestEvent);
        WaitForSingleObject(g_doneEvent, kWorkerTimeoutMs);
    } else {
        writeReport(g_req); // sem thread auxiliar: melhor tentar aqui que nada
    }
}

// Quedas sem EXCEPTION_POINTERS: contexto da thread atual para o dump.
void reportHere(const char *what, DWORD code, const char *message)
{
    CONTEXT ctx{};
    RtlCaptureContext(&ctx);
    EXCEPTION_RECORD rec{};
    rec.ExceptionCode = code;
    rec.ExceptionAddress = reinterpret_cast<void *>(ctx.Rip);
    EXCEPTION_POINTERS ep{&rec, &ctx};
    report(what, code, nullptr, &ep, message);
}

LONG WINAPI unhandledFilter(EXCEPTION_POINTERS *ep)
{
    const EXCEPTION_RECORD *rec = ep ? ep->ExceptionRecord : nullptr;
    const DWORD code = rec ? rec->ExceptionCode : 1;
    report("unhandled", code, rec ? rec->ExceptionAddress : nullptr, ep, nullptr);
    // TerminateProcess, não EXCEPTION_EXECUTE_HANDLER: este levaria ao ExitProcess, que
    // pega o loader lock e roda DLL_PROCESS_DETACH e destrutores estáticos num processo
    // corrompido (e trava se a thread auxiliar ficou presa no dump com esse lock).
    // Sem WER; código de saída = código da exceção.
    TerminateProcess(GetCurrentProcess(), code);
    return EXCEPTION_EXECUTE_HANDLER; // não chega aqui
}

void abortHandler(int)
{
    reportHere("abort", kAbortCode, nullptr);
    TerminateProcess(GetCurrentProcess(), 3);
}

void terminateHandler()
{
    reportHere("terminate", kTerminateCode, nullptr);
    TerminateProcess(GetCurrentProcess(), 3);
}

void invalidParameterHandler(const wchar_t *, const wchar_t *, const wchar_t *, unsigned int, uintptr_t)
{
    reportHere("invalid parameter", kInvalidParameterCode, nullptr);
    TerminateProcess(GetCurrentProcess(), kInvalidParameterCode);
}

void fatalHook(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    // O log recebe a linha primeiro (e já faz flush).
    if (g_prevHandler)
        g_prevHandler(type, ctx, msg);
    if (type != QtFatalMsg)
        return;
    // qFatal não é assíncrono: converter a mensagem aqui é seguro.
    const QByteArray utf8 = msg.toUtf8();
    reportHere("qFatal", kFatalCode, utf8.constData());
    TerminateProcess(GetCurrentProcess(), kFatalCode);
}

} // namespace

void setDetail(const char *text)
{
    strncpy_s(g_detail, text ? text : "", _TRUNCATE);
}

void installCrashHandler(const QString &dir)
{
    const QString crashDir = QDir(dir).filePath(QStringLiteral("crash"));
    QDir().mkpath(crashDir);
    // Caminho >= MAX_PATH: truncar faria o CreateFileW gravar num nome errado. Avisa e
    // instala os handlers sem gravação (a queda ainda termina sem diálogo do WER).
    const auto copy = [](wchar_t *dst, const QString &path) {
        const QString native = QDir::toNativeSeparators(path);
        if (native.size() >= MAX_PATH)
            return false;
        native.toWCharArray(dst);
        dst[native.size()] = L'\0';
        return true;
    };
    g_pathsOk = copy(g_txtPath, crashDir + QStringLiteral("/last.txt"))
        && copy(g_dmpPath, crashDir + QStringLiteral("/last.dmp"));
    if (!g_pathsOk)
        qWarning("installCrashHandler: caminho longo demais (>= MAX_PATH), sem marcador de queda: %s",
                 qPrintable(crashDir));

    // dbghelp carregada agora, não durante a queda.
    LoadLibraryW(L"dbghelp.dll");

    if (!g_worker) {
        g_requestEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        g_doneEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (g_requestEvent && g_doneEvent)
            g_worker = CreateThread(nullptr, 512 * 1024, workerMain, nullptr, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
    }
    // Reserva de pilha para o filtro rodar depois de um stack overflow nesta thread
    // (a principal, onde roda a recursão do QML).
    ULONG guarantee = 64 * 1024;
    SetThreadStackGuarantee(&guarantee);

    SetUnhandledExceptionFilter(unhandledFilter);
    // abort() sem a caixa "abort() has been called" nem o relatório do WER.
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::signal(SIGABRT, abortHandler);
    // No MSVC o set_terminate vale só para a thread que o chamou: terminate() em outra
    // thread cai no abort e sai marcado como abort/e0000001.
    std::set_terminate(terminateHandler);
    _set_invalid_parameter_handler(invalidParameterHandler);
    QtMessageHandler prev = qInstallMessageHandler(fatalHook);
    if (prev != fatalHook)
        g_prevHandler = prev;
}

} // namespace v2::crash
