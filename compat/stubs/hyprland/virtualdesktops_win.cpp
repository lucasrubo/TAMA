// IVirtualDesktopSystem real: a API COM interna do Explorer (vdcom.h), numa thread STA
// própria. A thread principal só enfileira trabalho e recebe a lista por chamada
// enfileirada no laço do Qt; nunca espera pela thread (o HyprBackend dá 1 s e, sem
// resposta, cai para 1 workspace).
//
// Antes de usar: build por RtlGetVersion → VdApi; QueryService do IID da versão; GetCount
// igual ao número de VirtualDesktopIDs do registro; e o IObjectArray das áreas devolve
// IVirtualDesktop. Qualquer falha = indisponível (lista vazia), com nova tentativa a cada
// poucos segundos (Explorer reiniciando).
//
// Sem teste automático (só o falso roda nos testes): mexeria nas áreas do usuário.
#include "virtualdesktops.h"
#include "vdcom.h"

#include <QCoreApplication>
#include <QMetaObject>
#include <QSet>

#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

namespace {

using namespace vdcom;

const wchar_t kVdKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";

int windowsBuild()
{
    using RtlGetVersionFn = LONG(WINAPI *)(PRTL_OSVERSIONINFOW);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto fn = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    RTL_OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof(v);
    if (!fn || fn(&v) != 0)
        return 0;
    return int(v.dwBuildNumber);
}

QString guidString(const GUID &g)
{
    wchar_t buf[64] = {};
    StringFromGUID2(g, buf, 64);
    return QString::fromWCharArray(buf);
}

// VirtualDesktopIDs = 16 bytes por área. Sem o valor (só uma área desde sempre) = 1.
int registryDesktopCount()
{
    DWORD size = 0;
    const LSTATUS st = RegGetValueW(HKEY_CURRENT_USER, kVdKey, L"VirtualDesktopIDs", RRF_RT_REG_BINARY, nullptr,
                                    nullptr, &size);
    if (st == ERROR_FILE_NOT_FOUND)
        return 1;
    if (st != ERROR_SUCCESS)
        return -1;
    return int(size / 16);
}

QString registryDesktopName(const QString &id)
{
    const std::wstring key = std::wstring(kVdKey) + L"\\Desktops\\" + id.toStdWString();
    wchar_t buf[256] = {};
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"Name", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return QString();
    return QString::fromWCharArray(buf);
}

template <typename T>
void release(T *&p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

struct Job
{
    enum Type { Refresh, Switch, Create, Move } type = Refresh;
    QString id;
    int count = 0;
    quintptr hwnd = 0;
};

// Estado dividido entre a thread principal e a do COM (a thread segura um shared_ptr: o
// sistema pode morrer antes dela acabar).
struct Shared
{
    std::mutex mu;
    IVirtualDesktopSystem::Listener listener;
    std::deque<Job> jobs;
    HANDLE jobEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> available{false};
    std::atomic<bool> canCreate{false};
    std::atomic<bool> appGone{false}; // destrutor do sistema ou aboutToQuit

    ~Shared()
    {
        CloseHandle(jobEvent);
        CloseHandle(stopEvent);
    }
};

class Worker
{
public:
    explicit Worker(std::shared_ptr<Shared> s)
        : m_s(std::move(s))
    {
    }

    void run()
    {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        m_build = windowsBuild();
        m_api = vdApiForBuild(m_build);
        if (m_api == VdApi::None)
            qInfo("[Hyprland] áreas de trabalho virtuais: build sem API conhecida; 1 workspace");

        HKEY key = nullptr;
        HANDLE regEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kVdKey, 0, KEY_NOTIFY | KEY_READ, &key) != ERROR_SUCCESS)
            key = nullptr;
        auto arm = [&] {
            if (key)
                RegNotifyChangeKeyValue(key, TRUE, REG_NOTIFY_CHANGE_NAME | REG_NOTIFY_CHANGE_LAST_SET, regEvent, TRUE);
        };
        arm();

        int idleTicks = 0;
        for (;;) {
            HANDLE handles[] = {m_s->stopEvent, m_s->jobEvent, regEvent};
            const DWORD r = MsgWaitForMultipleObjectsEx(3, handles, 2000, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (r == WAIT_OBJECT_0)
                break;
            if (r == WAIT_OBJECT_0 + 1) {
                drainJobs();
            } else if (r == WAIT_OBJECT_0 + 2) {
                arm();
                pushIfChanged();
            } else if (r == WAIT_OBJECT_0 + 3) {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&msg);
                    DispatchMessageW(&msg);
                }
            } else if (r == WAIT_TIMEOUT) {
                // Rede de segurança: a troca de área nem sempre passa pelo registro. Sem
                // conexão, tenta de novo a cada ~6 s (Explorer reiniciando).
                if (m_mgr || (m_api != VdApi::None && ++idleTicks >= 3)) {
                    idleTicks = 0;
                    pushIfChanged();
                }
            }
            if (WaitForSingleObject(m_s->stopEvent, 0) == WAIT_OBJECT_0)
                break;
        }

        disconnect();
        if (key)
            RegCloseKey(key);
        CloseHandle(regEvent);
        if (SUCCEEDED(coHr))
            CoUninitialize();
    }

private:
    bool connect()
    {
        if (m_mgr)
            return true;
        if (m_api == VdApi::None)
            return false;
        if (FAILED(CoCreateInstance(CLSID_ImmersiveShell, nullptr, CLSCTX_LOCAL_SERVER, IID_IServiceProvider,
                                    reinterpret_cast<void **>(&m_sp)))) {
            return false;
        }
        const IID candidates22[] = {IID_IVirtualDesktopManagerInternal_53F5, IID_IVirtualDesktopManagerInternal_A317};
        const IID candidates24[] = {IID_IVirtualDesktopManagerInternal_53F5};
        const IID *list = m_api == VdApi::Win11_24H2 ? candidates24 : candidates22;
        const int n = m_api == VdApi::Win11_24H2 ? 1 : 2;
        VdIid got = VdIid::Other;
        for (int i = 0; i < n && !m_mgr; ++i) {
            IUnknown *p = nullptr;
            if (SUCCEEDED(m_sp->QueryService(CLSID_VirtualDesktopManagerInternal, list[i], reinterpret_cast<void **>(&p)))
                && p) {
                m_mgr = reinterpret_cast<IVirtualDesktopManagerInternalCommon *>(p);
                got = IsEqualIID(list[i], IID_IVirtualDesktopManagerInternal_53F5) ? VdIid::Iid53F5 : VdIid::IidA317;
            }
        }
        // Slots depois do 9 (CreateDesktop) e o MoveViewToDesktop só com o layout conferido
        // para este build + IID; senão só leitura + SwitchDesktop.
        m_layout = vdLayoutFor(m_build, got);
        if (!m_mgr) {
            warnOnce("qs", "QueryService do IVirtualDesktopManagerInternal falhou (IID desconhecido neste build)");
            disconnect();
            return false;
        }
        // Validação: a contagem bate com o registro e as áreas vêm como IVirtualDesktop.
        int count = -1;
        const int regCount = registryDesktopCount();
        QList<DesktopInfo> desktops;
        QString current;
        if (FAILED(m_mgr->GetCount(&count)) || count != regCount || !readList(desktops, current)
            || desktops.size() != count) {
            warnOnce("validate", "API interna de áreas de trabalho não passou na validação; 1 workspace");
            disconnect();
            return false;
        }
        // Depois da validação: o que foi aceito e a decisão de layout (uma vez por conexão
        // aceita; o aviso de só leitura vem daqui, não antes de validar).
        const char *layoutName = m_layout == VdLayout::Layout24H2   ? "24H2"
                                 : m_layout == VdLayout::Layout22H2 ? "22H2"
                                                                    : "ReadOnly";
        qInfo("[Hyprland] áreas de trabalho virtuais: build %d, IID %s, layout %s, GetCount %d / registro %d",
              m_build, got == VdIid::Iid53F5 ? "53F5" : "A317", layoutName, count,
              regCount);
        if (m_layout == VdLayout::ReadOnly)
            warnOnce("readonly", "layout decidido: ReadOnly (build+IID sem layout conferido): áreas só leitura + "
                                 "troca (sem criar nem mover)");
        if (FAILED(m_sp->QueryService(IID_IApplicationViewCollection, IID_IApplicationViewCollection,
                                      reinterpret_cast<void **>(&m_views))))
            m_views = nullptr; // sem mover janelas de outros processos; o resto funciona
        m_s->canCreate = m_layout != VdLayout::ReadOnly;
        m_s->available = true;
        return true;
    }

    void disconnect()
    {
        release(m_views);
        release(m_mgr);
        release(m_sp);
        m_s->available = false;
        m_s->canCreate = false;
    }

    // Um aviso por chave (cada problema diferente aparece uma vez).
    void warnOnce(const char *key, const char *what)
    {
        if (m_warned.contains(QByteArray(key)))
            return;
        m_warned.insert(QByteArray(key));
        qWarning("[Hyprland] %s", what);
    }

    // Lista na ordem do Windows e a atual. Falha (Explorer caiu) = desconecta.
    bool readList(QList<DesktopInfo> &out, QString &current)
    {
        out.clear();
        current.clear();
        IObjectArray *arr = nullptr;
        if (FAILED(m_mgr->GetDesktops(&arr)) || !arr)
            return false;
        UINT n = 0;
        bool ok = SUCCEEDED(arr->GetCount(&n));
        for (UINT i = 0; ok && i < n; ++i) {
            IVirtualDesktop *d = nullptr;
            GUID g{};
            ok = SUCCEEDED(arr->GetAt(i, IID_IVirtualDesktop, reinterpret_cast<void **>(&d))) && d
                && SUCCEEDED(d->GetId(&g));
            release(d);
            if (ok) {
                const QString id = guidString(g);
                out << DesktopInfo{id, registryDesktopName(id)};
            }
        }
        arr->Release();
        IVirtualDesktop *cur = nullptr;
        GUID g{};
        if (ok && SUCCEEDED(m_mgr->GetCurrentDesktop(&cur)) && cur && SUCCEEDED(cur->GetId(&g)))
            current = guidString(g);
        else
            ok = false;
        release(cur);
        return ok;
    }

    // A área pelo id (referência a liberar por quem chama), ou nullptr.
    IVirtualDesktop *findDesktop(const QString &id)
    {
        IObjectArray *arr = nullptr;
        if (FAILED(m_mgr->GetDesktops(&arr)) || !arr)
            return nullptr;
        IVirtualDesktop *found = nullptr;
        UINT n = 0;
        arr->GetCount(&n);
        for (UINT i = 0; i < n && !found; ++i) {
            IVirtualDesktop *d = nullptr;
            GUID g{};
            if (SUCCEEDED(arr->GetAt(i, IID_IVirtualDesktop, reinterpret_cast<void **>(&d))) && d
                && SUCCEEDED(d->GetId(&g)) && guidString(g).compare(id, Qt::CaseInsensitive) == 0) {
                found = d;
                d = nullptr;
            }
            release(d);
        }
        arr->Release();
        return found;
    }

    HRESULT createOne()
    {
        IVirtualDesktop *d = nullptr;
        HRESULT hr = E_FAIL;
        if (m_layout == VdLayout::Layout24H2)
            hr = static_cast<IVirtualDesktopManagerInternal_24H2 *>(m_mgr)->CreateDesktop(&d);
        else if (m_layout == VdLayout::Layout22H2)
            hr = static_cast<IVirtualDesktopManagerInternal_22H2 *>(m_mgr)->CreateDesktop(&d);
        release(d);
        return hr;
    }

    void runJob(const Job &job)
    {
        switch (job.type) {
        case Job::Refresh:
            break;
        case Job::Switch:
            if (IVirtualDesktop *d = findDesktop(job.id)) {
                const HRESULT hr = m_mgr->SwitchDesktop(d);
                if (FAILED(hr))
                    qWarning("[vd] SwitchDesktop %s recusado: hr 0x%08lx", qPrintable(job.id), static_cast<unsigned long>(hr));
                d->Release();
            }
            break;
        case Job::Create: {
            if (m_layout == VdLayout::ReadOnly) {
                warnOnce("create", "criar área recusado: layout não conferido neste build");
                break;
            }
            // Alvo total: cria só enquanto faltar (pedido repetido nunca cria a mais).
            const int target = qMin(job.count, kMaxVirtualDesktops);
            for (int guard = 0; guard < kMaxVirtualDesktops; ++guard) {
                int before = -1, after = -1;
                if (FAILED(m_mgr->GetCount(&before)) || before >= target)
                    break;
                if (FAILED(createOne()) || FAILED(m_mgr->GetCount(&after)) || after != before + 1) {
                    warnOnce("createfail", "CreateDesktop não criou área; parando");
                    break;
                }
            }
            break;
        }
        case Job::Move: {
            const HWND hwnd = reinterpret_cast<HWND>(job.hwnd);
            if (m_layout == VdLayout::ReadOnly || !m_views || !IsWindow(hwnd))
                break;
            IApplicationView *view = nullptr;
            if (SUCCEEDED(m_views->GetViewForHwnd(hwnd, &view)) && view) {
                if (IVirtualDesktop *d = findDesktop(job.id)) {
                    m_mgr->MoveViewToDesktop(view, d);
                    d->Release();
                }
            }
            release(view);
            break;
        }
        }
    }

    void drainJobs()
    {
        for (;;) {
            Job job;
            {
                std::lock_guard l(m_s->mu);
                if (m_s->jobs.empty())
                    return;
                job = m_s->jobs.front();
                m_s->jobs.pop_front();
            }
            if (WaitForSingleObject(m_s->stopEvent, 0) == WAIT_OBJECT_0)
                return;
            if (connect())
                runJob(job);
            push(true); // todo trabalho termina com uma resposta
        }
    }

    void pushIfChanged() { push(false); }

    void push(bool always)
    {
        QList<DesktopInfo> desktops;
        QString current;
        if (connect() && !readList(desktops, current)) {
            disconnect(); // Explorer caiu: tenta reconectar no próximo trabalho/tique
            desktops.clear();
            current.clear();
        }
        if (!always && desktops == m_lastDesktops && current == m_lastCurrent && m_pushedOnce)
            return;
        m_pushedOnce = true;
        m_lastDesktops = desktops;
        m_lastCurrent = current;
        // Sistema destruído ou app saindo: nada de tocar no QCoreApplication.
        if (m_s->appGone.load())
            return;
        QCoreApplication *app = QCoreApplication::instance();
        if (!app)
            return;
        std::shared_ptr<Shared> s = m_s;
        QMetaObject::invokeMethod(
            app,
            [s, desktops, current] {
                IVirtualDesktopSystem::Listener l;
                {
                    std::lock_guard g(s->mu);
                    l = s->listener;
                }
                if (l)
                    l(desktops, current);
            },
            Qt::QueuedConnection);
    }

    std::shared_ptr<Shared> m_s;
    VdApi m_api = VdApi::None;
    int m_build = 0;
    VdLayout m_layout = VdLayout::ReadOnly;
    IServiceProvider *m_sp = nullptr;
    IVirtualDesktopManagerInternalCommon *m_mgr = nullptr;
    IApplicationViewCollection *m_views = nullptr;
    QSet<QByteArray> m_warned;
    bool m_pushedOnce = false;
    QList<DesktopInfo> m_lastDesktops;
    QString m_lastCurrent;
};

class WinVirtualDesktopSystem : public IVirtualDesktopSystem
{
public:
    WinVirtualDesktopSystem()
        : m_s(std::make_shared<Shared>())
    {
        std::shared_ptr<Shared> s = m_s;
        if (QCoreApplication *app = QCoreApplication::instance())
            m_quitConn = QObject::connect(app, &QCoreApplication::aboutToQuit, [s] { s->appGone = true; });
        m_thread = std::thread([s] { Worker(s).run(); });
    }

    ~WinVirtualDesktopSystem() override
    {
        m_s->appGone = true;
        QObject::disconnect(m_quitConn);
        {
            std::lock_guard l(m_s->mu);
            m_s->listener = nullptr;
            m_s->jobs.clear();
        }
        SetEvent(m_s->stopEvent);
        // Espera limitada: uma chamada COM presa num Explorer travado não segura a saída.
        if (WaitForSingleObject(m_thread.native_handle(), 2000) == WAIT_OBJECT_0)
            m_thread.join();
        else
            m_thread.detach();
    }

    bool available() override { return m_s->available.load(); }
    bool canCreate() override { return m_s->canCreate.load(); }

    void setListener(Listener listener) override
    {
        std::lock_guard l(m_s->mu);
        m_s->listener = std::move(listener);
    }

    void requestRefresh() override { enqueue(Job{Job::Refresh}); }
    void switchTo(const QString &id) override { enqueue(Job{Job::Switch, id}); }
    void createDesktops(int total) override { enqueue(Job{Job::Create, QString(), total}); }
    void moveWindow(quintptr hwnd, const QString &id) override { enqueue(Job{Job::Move, id, 0, hwnd}); }

private:
    void enqueue(Job job)
    {
        {
            std::lock_guard l(m_s->mu);
            m_s->jobs.push_back(std::move(job));
        }
        SetEvent(m_s->jobEvent);
    }

    std::shared_ptr<Shared> m_s;
    QMetaObject::Connection m_quitConn;
    std::thread m_thread;
};

} // namespace

std::unique_ptr<IVirtualDesktopSystem> createWinVirtualDesktopSystem()
{
    return std::make_unique<WinVirtualDesktopSystem>();
}
