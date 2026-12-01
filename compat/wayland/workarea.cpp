#include "workarea.h"

#include "shell/taskbar.h" // taskbar::explorerTray
#include "v2/system.h"

#include <QDebug>
#include <QFileInfo>

#include <algorithm>
#include <atomic>
#include <memory>
#include <windows.h>

namespace v2 {

QRect computeWorkArea(const QRect &monitor, const QMargins &reserved)
{
    const int w = std::max(0, monitor.width());
    const int h = std::max(0, monitor.height());
    // Cada borda entre 0 e o que sobrou: nunca sai do monitor.
    const int l = std::clamp(reserved.left(), 0, w);
    const int r = std::clamp(reserved.right(), 0, w - l);
    const int t = std::clamp(reserved.top(), 0, h);
    const int b = std::clamp(reserved.bottom(), 0, h - t);
    return QRect(monitor.x() + l, monitor.y() + t, w - l - r, h - t - b);
}

QMargins workAreaInsets(const QRect &monitor, const QRect &work)
{
    return QMargins(work.x() - monitor.x(), work.y() - monitor.y(),
                    (monitor.x() + monitor.width()) - (work.x() + work.width()),
                    (monitor.y() + monitor.height()) - (work.y() + work.height()));
}

namespace {

QRect toQRect(const RECT &r)
{
    return QRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

BOOL CALLBACK collectMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data)
{
    auto *out = reinterpret_cast<QList<MonitorWorkArea> *>(data);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info))
        out->append({QString::fromWCharArray(info.szDevice), toQRect(info.rcMonitor), toQRect(info.rcWork)});
    return TRUE;
}

// Nome do exe do processo; vazio se não deu para abrir.
QString processImageName(DWORD pid)
{
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    wchar_t path[MAX_PATH] = {};
    DWORD size = MAX_PATH;
    QString name;
    if (QueryFullProcessImageNameW(process, 0, path, &size))
        name = QFileInfo(QString::fromWCharArray(path, int(size))).fileName();
    CloseHandle(process);
    return name;
}

constexpr int kTrayPingMs = 500;
constexpr int kWriteTimeoutMs = 1000;

// Escritas de área ainda rodando (uma presa no broadcast da barra travada).
std::atomic<int> g_writesInFlight{0};
WorkAreaWriter g_writer; // testes; vazio = SPI_SETWORKAREA

struct WriteCall {
    std::atomic<bool> ok{false};
    std::atomic<DWORD> error{0};
};

class Win32WorkAreaSystem : public IWorkAreaSystem
{
public:
    QList<MonitorWorkArea> monitors() override
    {
        QList<MonitorWorkArea> out;
        EnumDisplayMonitors(nullptr, nullptr, &collectMonitor, reinterpret_cast<LPARAM>(&out));
        return out;
    }

    bool setWorkArea(const QRect &monitor, const QRect &work) override
    {
        // SPI_SETWORKAREA vale para o monitor que contém o retângulo (tela virtual,
        // px físicos). SPIF_SENDCHANGE avisa as janelas (WM_SETTINGCHANGE) e as
        // maximizadas se reacomodam; sem SPIF_UPDATEINIFILE: não vai para o perfil.
        // Nunca manda retângulo vazio, inválido ou fora do monitor ao Windows.
        if (!work.isValid() || work.isEmpty() || !monitor.contains(work)) {
            warnOnce(QStringLiteral("área inválida ou fora do monitor"), work, monitor);
            return false;
        }
        // O broadcast do SPIF_SENDCHANGE (SendMessage a toda janela de topo) trava
        // numa barra do Explorer travada: roda numa thread de trabalho com espera
        // limitada (taskbar::runBounded). Estourou: falha (o hub tenta de novo com
        // backoff) e, enquanto ela não volta, as seguintes nem saem.
        if (g_writesInFlight.load() > 0) {
            warnOnce(QStringLiteral("escrita anterior ainda presa (barra travada?); pulando"), work, monitor);
            return false;
        }
        auto call = std::make_shared<WriteCall>();
        const WorkAreaWriter writer = g_writer;
        ++g_writesInFlight;
        const taskbar::BoundedRun run = taskbar::runBounded(
            [call, writer, work] {
                if (writer) {
                    call->ok = writer(work);
                } else {
                    RECT rc{work.x(), work.y(), work.x() + work.width(), work.y() + work.height()};
                    call->ok = SystemParametersInfoW(SPI_SETWORKAREA, 0, &rc, SPIF_SENDCHANGE) != FALSE;
                    if (!call->ok)
                        call->error = GetLastError();
                }
                --g_writesInFlight;
            },
            kWriteTimeoutMs);
        if (run == taskbar::BoundedRun::NotStarted) {
            --g_writesInFlight;
            warnOnce(QStringLiteral("sem thread para o SPI_SETWORKAREA"), work, monitor);
            return false;
        }
        if (run == taskbar::BoundedRun::TimedOut) {
            warnOnce(QStringLiteral("SPI_SETWORKAREA não voltou em %1 ms (barra travada?)").arg(kWriteTimeoutMs), work,
                     monitor);
            return false;
        }
        if (!call->ok) {
            warnOnce(QStringLiteral("SPI_SETWORKAREA falhou (%1)").arg(call->error.load()), work, monitor);
            return false;
        }
        return true;
    }

    // Um aviso por retângulo distinto (o hub ainda tenta de novo com backoff).
    void warnOnce(const QString &what, const QRect &work, const QRect &monitor)
    {
        if (m_lastWarned == work)
            return;
        m_lastWarned = work;
        qWarning().noquote() << "workarea:" << what << work << monitor;
    }

    bool explorerShellRunning() override
    {
        // taskbar::explorerTray já pula a Shell_TrayWnd deste processo; mas o host
        // de bandeja do v1 (tamashi.exe, outro processo) também tem uma. Shell de
        // verdade = Shell_TrayWnd de um explorer.exe, que RESPONDE: uma barra
        // travada não atende AppBar (o SHAppBarMessage nela bloquearia), então
        // para o hub ela é "sem Explorer".
        if (!taskbar::explorerTray())
            return false;
        HWND h = nullptr;
        while ((h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr))) {
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (!pid || pid == GetCurrentProcessId())
                continue;
            const QString exe = processImageName(pid);
            // Sem conseguir abrir o processo: na dúvida é o Explorer (o backend
            // AppBar é o comportamento de sempre; o WorkArea brigaria com ele).
            if ((exe.isEmpty() || exe.compare(QLatin1String("explorer.exe"), Qt::CaseInsensitive) == 0)
                && taskbar::windowResponds(h, kTrayPingMs))
                return true;
        }
        return false;
    }

private:
    QRect m_lastWarned;
};

} // namespace

void setWorkAreaWriterForTest(WorkAreaWriter writer)
{
    g_writer = std::move(writer);
}

int workAreaWritesInFlight()
{
    return g_writesInFlight.load();
}

std::unique_ptr<IWorkAreaSystem> createWin32WorkAreaSystem()
{
    return std::make_unique<Win32WorkAreaSystem>();
}

namespace {

// Repassa ao ISystem (o falso, nos testes e conferências com TAMASHI2_SYSTEM).
class ForwardingWorkAreaSystem : public IWorkAreaSystem
{
public:
    explicit ForwardingWorkAreaSystem(std::unique_ptr<ISystem> sys) : m_sys(std::move(sys)) {}
    QList<MonitorWorkArea> monitors() override { return m_sys->monitors(); }
    bool setWorkArea(const QRect &monitor, const QRect &work) override { return m_sys->setWorkArea(monitor, work); }
    // "Existe e responde" (TAMASHI2_FAKE_TRAY_HUNG = barra travada).
    bool explorerShellRunning() override { return m_sys->shellTrayResponsive(); }

private:
    std::unique_ptr<ISystem> m_sys;
};

} // namespace

std::unique_ptr<IWorkAreaSystem> createProcessWorkAreaSystem()
{
    if (sys::usingFakeSystem())
        return std::make_unique<ForwardingWorkAreaSystem>(ISystem::create());
    return createWin32WorkAreaSystem();
}

} // namespace v2
