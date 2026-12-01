// IAudioSystem real: Core Audio (IMMDeviceEnumerator, IAudioEndpointVolume,
// IAudioSessionManager2, IPolicyConfig) numa thread COM MTA própria. A thread principal só
// enfileira pedidos (AudioJobQueue) e acorda a thread; os callbacks do Windows (que chegam
// em threads do sistema) também só acordam a thread (SetEvent). Ao acordar, a thread espera
// mais 30 ms (junta rajadas, ex.: arrastar o slider), executa os pedidos, lê o instantâneo
// inteiro e o entrega ao listener por chamada enfileirada no laço do Qt; ninguém espera por
// ela, salvo o destrutor (no máximo 2 s).
//
// Sem teste automático (só o falso roda nos testes): mexeria no volume do usuário.
// Técnicas copiadas (não chamadas) de controls.cpp do v1 (já removido).
#include "audiosystem.h"
#include "policyconfig.h"

#include <QCoreApplication>
#include <QHash>
#include <QMetaObject>
#include <QSet>
#include <QTimer>

#include <windows.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <propsys.h>
#include <shlwapi.h>

#include <atomic>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <thread>

namespace {

// Sem INITGUID/functiondiscoverykeys_devpkey.h: as duas chaves usadas.
const PROPERTYKEY kFriendlyName = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
const PROPERTYKEY kDeviceDesc = {{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};

template <typename T>
void release(T *&p)
{
    if (p) {
        p->Release();
        p = nullptr;
    }
}

QString takeCoString(LPWSTR s)
{
    if (!s)
        return QString();
    const QString out = QString::fromWCharArray(s);
    CoTaskMemFree(s);
    return out;
}

// Estado dividido entre a thread principal e a do COM (a thread e os callbacks seguram um
// shared_ptr: o sistema pode morrer antes deles).
struct Shared
{
    std::mutex mu;
    IAudioSystem::Listener listener;
    QSet<QString> sources; // ids de entrada do último instantâneo (agrupa setDefault)
    AudioJobQueue jobs;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<bool> appGone{false}; // destrutor do sistema ou aboutToQuit
    std::atomic<qint64> busySince{0};  // GetTickCount64 do início do lote; 0 = ociosa
    // Só na thread principal: último instantâneo entregue e se o vigia já o reenviou.
    AudioSnapshot last;
    bool stalled = false;

    ~Shared()
    {
        CloseHandle(wake);
        CloseHandle(stop);
    }
};

// Um objeto COM para os quatro callbacks: cada um só acorda a thread.
class Waker final : public IMMNotificationClient,
                    public IAudioEndpointVolumeCallback,
                    public IAudioSessionNotification,
                    public IAudioSessionEvents
{
public:
    explicit Waker(std::shared_ptr<Shared> s)
        : m_s(std::move(s))
    {
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_refs); }
    ULONG STDMETHODCALLTYPE Release() override
    {
        const ULONG refs = InterlockedDecrement(&m_refs);
        if (refs == 0)
            delete this;
        return refs;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void **out) override
    {
        if (!out)
            return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IMMNotificationClient))
            *out = static_cast<IMMNotificationClient *>(this);
        else if (riid == __uuidof(IAudioEndpointVolumeCallback))
            *out = static_cast<IAudioEndpointVolumeCallback *>(this);
        else if (riid == __uuidof(IAudioSessionNotification))
            *out = static_cast<IAudioSessionNotification *>(this);
        else if (riid == __uuidof(IAudioSessionEvents))
            *out = static_cast<IAudioSessionEvents *>(this);
        else {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    // IMMNotificationClient
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow, ERole, LPCWSTR) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override
    {
        // Só os nomes: alguns drivers mandam rajadas de outras propriedades.
        if (IsEqualGUID(key.fmtid, kFriendlyName.fmtid) && (key.pid == kFriendlyName.pid || key.pid == kDeviceDesc.pid))
            return wake();
        return S_OK;
    }
    // IAudioEndpointVolumeCallback
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) override { return wake(); }
    // IAudioSessionNotification
    HRESULT STDMETHODCALLTYPE OnSessionCreated(IAudioSessionControl *) override { return wake(); }
    // IAudioSessionEvents
    HRESULT STDMETHODCALLTYPE OnDisplayNameChanged(LPCWSTR, LPCGUID) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnIconPathChanged(LPCWSTR, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnSimpleVolumeChanged(float, BOOL, LPCGUID) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnChannelVolumeChanged(DWORD, float[], DWORD, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnGroupingParamChanged(LPCGUID, LPCGUID) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnStateChanged(AudioSessionState) override { return wake(); }
    HRESULT STDMETHODCALLTYPE OnSessionDisconnected(AudioSessionDisconnectReason) override { return wake(); }

private:
    HRESULT wake()
    {
        SetEvent(m_s->wake);
        return S_OK;
    }

    std::shared_ptr<Shared> m_s;
    ULONG m_refs = 1;
};

QString deviceString(IPropertyStore *props, const PROPERTYKEY &key)
{
    QString out;
    PROPVARIANT v;
    PropVariantInit(&v);
    if (SUCCEEDED(props->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal)
        out = QString::fromWCharArray(v.pwszVal);
    PropVariantClear(&v);
    return out;
}

QString processImage(DWORD pid)
{
    if (!pid)
        return QString();
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h)
        return QString();
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD size = DWORD(std::size(buf));
    QString out;
    if (QueryFullProcessImageNameW(h, 0, buf, &size))
        out = QString::fromWCharArray(buf, int(size));
    CloseHandle(h);
    return out;
}

QString fileDescription(const QString &exePath)
{
    if (exePath.isEmpty())
        return QString();
    const std::wstring path = exePath.toStdWString();
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (!size)
        return QString();
    QByteArray data(int(size), 0);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()))
        return QString();
    struct LangCp
    {
        WORD lang;
        WORD cp;
    } *trans = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void **>(&trans), &len)
        || len < sizeof(LangCp)) {
        return QString();
    }
    wchar_t sub[64];
    swprintf_s(sub, L"\\StringFileInfo\\%04x%04x\\FileDescription", trans[0].lang, trans[0].cp);
    wchar_t *desc = nullptr;
    if (!VerQueryValueW(data.data(), sub, reinterpret_cast<void **>(&desc), &len) || !desc || !len)
        return QString();
    return QString::fromWCharArray(desc).trimmed();
}

class Worker
{
public:
    explicit Worker(std::shared_ptr<Shared> s)
        : m_s(std::move(s))
    {
    }

    void run()
    {
        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        m_waker = new Waker(m_s);
        batch(false);
        for (;;) {
            HANDLE handles[] = {m_s->stop, m_s->wake};
            // Desconectado: a próxima tentativa sai pelo tempo de espera (500 ms dobrando).
            const DWORD timeout = m_enum ? 2000 : DWORD(m_retryMs);
            const DWORD r = WaitForMultipleObjects(2, handles, FALSE, timeout);
            if (r == WAIT_OBJECT_0)
                break;
            if (r == WAIT_OBJECT_0 + 1) {
                // Junta a rajada (slider, vários callbacks de uma troca de dispositivo).
                if (WaitForSingleObject(m_s->stop, 30) == WAIT_OBJECT_0)
                    break;
                ResetEvent(m_s->wake);
                batch(true);
            } else if (m_health.shouldRepoll(m_enum != nullptr)) {
                batch(false);
            }
        }
        disconnect();
        release(m_waker);
        if (SUCCEEDED(coHr))
            CoUninitialize();
    }

private:
    // Um lote: (re)conecta se preciso, executa os pedidos, lê e entrega o instantâneo. O
    // vigia da thread principal vê busySince enquanto ele roda (driver preso, exe lento).
    void batch(bool withJobs)
    {
        m_s->busySince = qint64(GetTickCount64());
        m_err = S_OK;
        if (!m_enum)
            connect(); // a espera só zera depois de um instantâneo Ok (publish)
        if (withJobs) {
            for (const AudioJobQueue::Job &job : m_s->jobs.takeAll())
                apply(job);
        }
        publish();
        m_s->busySince = 0;
    }

    bool connect()
    {
        if (!m_enum) {
            const HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void **>(&m_enum));
            if (FAILED(hr) || !m_enum) {
                m_enum = nullptr;
                warnOnce("enum", "IMMDeviceEnumerator indisponível; tentando de novo");
                m_retryMs = m_health.nextReconnectDelayMs();
                note(hr);
                return false;
            }
            if (FAILED(m_enum->RegisterEndpointNotificationCallback(m_waker)))
                warnOnce("notify", "RegisterEndpointNotificationCallback falhou; sem aviso de dispositivo");
            else
                m_notifyRegistered = true;
        }
        // Tentado a cada conexão (e a cada lote enquanto faltar), não só na primeira.
        if (!m_policy
            && FAILED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_ALL, __uuidof(IPolicyConfig),
                                       reinterpret_cast<void **>(&m_policy)))) {
            m_policy = nullptr;
            warnOnce("policy", "IPolicyConfig indisponível; trocar o dispositivo padrão desligado");
        }
        return true;
    }

    // Guarda a primeira falha do lote; erro de backend morto sempre vence.
    void note(HRESULT hr)
    {
        if (FAILED(hr) && (SUCCEEDED(m_err) || isDeadAudioBackendError(hr)))
            m_err = hr;
    }
    // Falha de um dispositivo/sessão só conta se o backend inteiro morreu.
    void noteDead(HRESULT hr)
    {
        if (isDeadAudioBackendError(hr))
            note(hr);
    }

    void disconnect()
    {
        dropSessions();
        for (auto it = m_endpoints.begin(); it != m_endpoints.end(); ++it) {
            it.value()->UnregisterControlChangeNotify(m_waker);
            it.value()->Release();
        }
        m_endpoints.clear();
        if (m_enum && m_notifyRegistered)
            m_enum->UnregisterEndpointNotificationCallback(m_waker);
        m_notifyRegistered = false;
        release(m_policy);
        release(m_enum);
    }

    void dropSessions()
    {
        for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
            it.value()->UnregisterAudioSessionNotification(m_waker);
            it.value()->Release();
        }
        m_sessions.clear();
        if (m_sessionMgr) {
            m_sessionMgr->UnregisterSessionNotification(m_waker);
            release(m_sessionMgr);
        }
        m_sessionSink.clear();
    }

    void apply(const AudioJobQueue::Job &job)
    {
        switch (job.kind) {
        case AudioJobQueue::Volume:
        case AudioJobQueue::Mute: {
            const bool vol = job.kind == AudioJobQueue::Volume;
            const char *what = vol ? "volume" : "mudo";
            IAudioEndpointVolume *ev = m_endpoints.value(job.target);
            if (!ev) {
                dropped(what, job.target, "sem IAudioEndpointVolume para o dispositivo", S_OK);
                break;
            }
            const HRESULT hr = vol ? ev->SetMasterVolumeLevelScalar(clampVolume(job.value.toDouble()), nullptr)
                                   : ev->SetMute(job.value.toBool() ? TRUE : FALSE, nullptr);
            applied(what, job, hr);
            noteDead(hr);
            break;
        }
        case AudioJobQueue::Default: {
            const std::wstring id = job.value.toString().toStdWString();
            if (m_policy && !id.empty()) {
                // Todos os papéis (como o v1): console, multimídia e comunicação; um que falha
                // não impede os outros.
                IPolicyConfig *policy = m_policy;
                HRESULT hr = HRESULT(setDefaultForAllRoles(
                    [policy, &id](int role) { return long(policy->SetDefaultEndpoint(id.c_str(), ERole(role))); }));
                const QByteArray warnKey = "setdefault:" + job.value.toString().toUtf8();
                if (FAILED(hr) && !m_warned.contains(warnKey)) { // uma vez por dispositivo
                    m_warned.insert(warnKey);
                    qWarning("[Pipewire] SetDefaultEndpoint falhou (0x%08lx) para %s", ulong(hr),
                             qPrintable(job.value.toString()));
                }
                noteDead(hr);
            }
            break;
        }
        case AudioJobQueue::StreamVolume:
        case AudioJobQueue::StreamMute: {
            const char *what = job.kind == AudioJobQueue::StreamVolume ? "volume do app" : "mudo do app";
            IAudioSessionControl *ctl = m_sessions.value(job.target);
            ISimpleAudioVolume *vol = nullptr;
            if (!ctl) {
                dropped(what, job.target, "sessão desconhecida", S_OK);
                break;
            }
            if (const HRESULT qhr = ctl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void **>(&vol));
                FAILED(qhr) || !vol) {
                dropped(what, job.target, "sem ISimpleAudioVolume", qhr);
                break;
            }
            const HRESULT hr = job.kind == AudioJobQueue::StreamVolume
                ? vol->SetMasterVolume(clampVolume(job.value.toDouble()), nullptr)
                : vol->SetMute(job.value.toBool() ? TRUE : FALSE, nullptr);
            applied(what, job, hr);
            noteDead(hr);
            vol->Release();
            break;
        }
        }
    }

    QString defaultId(EDataFlow flow)
    {
        IMMDevice *dev = nullptr;
        if (!m_enum)
            return QString();
        const HRESULT hr = m_enum->GetDefaultAudioEndpoint(flow, eConsole, &dev);
        if (FAILED(hr) || !dev) {
            if (hr != HRESULT_FROM_WIN32(ERROR_NOT_FOUND)) // E_NOTFOUND = nenhum padrão, não é falha
                note(hr);
            return QString();
        }
        LPWSTR id = nullptr;
        QString out;
        if (SUCCEEDED(dev->GetId(&id)))
            out = takeCoString(id);
        dev->Release();
        return out;
    }

    void readDevices(AudioSnapshot &snap)
    {
        IMMDeviceCollection *coll = nullptr;
        const HRESULT hr = m_enum ? m_enum->EnumAudioEndpoints(eAll, DEVICE_STATE_ACTIVE, &coll) : E_POINTER;
        if (FAILED(hr) || !coll) {
            note(FAILED(hr) ? hr : E_FAIL);
            // Sem lista: solta os callbacks dos endpoints (re-registrados quando voltar).
            for (auto it = m_endpoints.begin(); it != m_endpoints.end(); ++it) {
                it.value()->UnregisterControlChangeNotify(m_waker);
                it.value()->Release();
            }
            m_endpoints.clear();
            return;
        }
        UINT count = 0;
        coll->GetCount(&count);
        QSet<QString> seen;
        for (UINT i = 0; i < count; ++i) {
            IMMDevice *dev = nullptr;
            if (FAILED(coll->Item(i, &dev)) || !dev)
                continue;
            AudioDevice d;
            LPWSTR id = nullptr;
            if (SUCCEEDED(dev->GetId(&id)))
                d.id = takeCoString(id);
            IMMEndpoint *ep = nullptr;
            EDataFlow flow = eRender;
            if (SUCCEEDED(dev->QueryInterface(__uuidof(IMMEndpoint), reinterpret_cast<void **>(&ep)))) {
                ep->GetDataFlow(&flow);
                ep->Release();
            }
            d.isSink = flow == eRender;
            IPropertyStore *props = nullptr;
            if (SUCCEEDED(dev->OpenPropertyStore(STGM_READ, &props)) && props) {
                d.description = deviceString(props, kFriendlyName);
                d.nickname = deviceString(props, kDeviceDesc);
                props->Release();
            }
            IAudioEndpointVolume *ev = m_endpoints.value(d.id);
            if (!ev && !d.id.isEmpty()
                && SUCCEEDED(dev->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                           reinterpret_cast<void **>(&ev)))
                && ev) {
                ev->RegisterControlChangeNotify(m_waker);
                m_endpoints.insert(d.id, ev);
            }
            dev->Release();
            if (d.id.isEmpty())
                continue;
            if (ev) {
                float v = 0;
                BOOL m = FALSE;
                UINT ch = 0;
                const HRESULT vhr = ev->GetMasterVolumeLevelScalar(&v);
                noteDead(vhr); // endpoint em cache de um Audiosrv que reiniciou
                if (SUCCEEDED(vhr))
                    d.volume = clampVolume(v);
                if (SUCCEEDED(ev->GetMute(&m)))
                    d.muted = m != FALSE;
                if (SUCCEEDED(ev->GetChannelCount(&ch)) && ch > 0)
                    d.channels = int(ch);
            }
            seen.insert(d.id);
            snap.devices << d;
        }
        coll->Release();
        // Dispositivos que saíram: callback desregistrado.
        for (auto it = m_endpoints.begin(); it != m_endpoints.end();) {
            if (seen.contains(it.key())) {
                ++it;
                continue;
            }
            it.value()->UnregisterControlChangeNotify(m_waker);
            it.value()->Release();
            it = m_endpoints.erase(it);
        }
    }

    // Gerenciador de sessões do sink padrão; troca junto com o padrão.
    void attachSessions(const QString &sinkId)
    {
        if (sinkId == m_sessionSink && (m_sessionMgr || sinkId.isEmpty()))
            return;
        dropSessions();
        m_sessionSink = sinkId;
        if (sinkId.isEmpty() || !m_enum)
            return;
        IMMDevice *dev = nullptr;
        const std::wstring id = sinkId.toStdWString();
        if (FAILED(m_enum->GetDevice(id.c_str(), &dev)) || !dev)
            return;
        dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&m_sessionMgr));
        dev->Release();
        if (!m_sessionMgr)
            return;
        // Exigência da API: enumerar as sessões uma vez antes de registrar o aviso, senão
        // OnSessionCreated pode não chegar.
        IAudioSessionEnumerator *en = nullptr;
        if (SUCCEEDED(m_sessionMgr->GetSessionEnumerator(&en)) && en)
            en->Release();
        if (FAILED(m_sessionMgr->RegisterSessionNotification(m_waker)))
            warnOnce("sessions", "RegisterSessionNotification falhou; apps novos só no próximo evento");
    }

    void readStreams(AudioSnapshot &snap)
    {
        attachSessions(snap.defaultSink);
        QSet<QString> seen;
        IAudioSessionEnumerator *en = nullptr;
        const HRESULT hr = m_sessionMgr ? m_sessionMgr->GetSessionEnumerator(&en) : S_OK;
        noteDead(hr);
        if (SUCCEEDED(hr) && en) {
            int count = 0;
            en->GetCount(&count);
            // Teto: um app que abre centenas de sessões não infla o instantâneo nem os callbacks.
            for (int i = 0; i < count && snap.streams.size() < kMaxAudioStreams; ++i) {
                IAudioSessionControl *ctl = nullptr;
                if (FAILED(en->GetSession(i, &ctl)) || !ctl)
                    continue;
                readStream(ctl, snap, seen);
                ctl->Release();
            }
            en->Release();
        }
        for (auto it = m_sessions.begin(); it != m_sessions.end();) {
            if (seen.contains(it.key())) {
                ++it;
                continue;
            }
            it.value()->UnregisterAudioSessionNotification(m_waker);
            it.value()->Release();
            it = m_sessions.erase(it);
        }
    }

    void readStream(IAudioSessionControl *ctl, AudioSnapshot &snap, QSet<QString> &seen)
    {
        AudioSessionState state = AudioSessionStateExpired;
        if (FAILED(ctl->GetState(&state)) || state == AudioSessionStateExpired)
            return;
        IAudioSessionControl2 *ctl2 = nullptr;
        if (FAILED(ctl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void **>(&ctl2))) || !ctl2)
            return;
        AudioStream s;
        bool skip = ctl2->IsSystemSoundsSession() == S_OK;
        LPWSTR str = nullptr;
        if (!skip && SUCCEEDED(ctl2->GetSessionInstanceIdentifier(&str)))
            s.key = takeCoString(str);
        DWORD pid = 0;
        ctl2->GetProcessId(&pid);
        ctl2->Release();
        if (skip || s.key.isEmpty() || seen.contains(s.key))
            return;
        s.pid = quint32(pid);

        QString display;
        if (SUCCEEDED(ctl->GetDisplayName(&str)))
            display = takeCoString(str);
        if (display.startsWith(QLatin1Char('@'))) {
            wchar_t buf[512] = {};
            const std::wstring src = display.toStdWString();
            if (SUCCEEDED(SHLoadIndirectString(src.c_str(), buf, UINT(std::size(buf)), nullptr)))
                display = QString::fromWCharArray(buf);
        }
        s.exePath = processImage(pid);
        QString desc;
        if (!display.isEmpty() && !display.startsWith(QLatin1Char('@'))) {
            // O nome da sessão vence; nada de ler a versão do exe.
        } else if (auto it = m_descCache.constFind(s.exePath); it != m_descCache.constEnd()) {
            desc = it.value();
        } else if (!s.exePath.isEmpty()) {
            desc = fileDescription(s.exePath);
            if (m_descCache.size() >= 256) // teto: exes que vêm e vão não crescem sem fim
                m_descCache.clear();
            m_descCache.insert(s.exePath, desc);
        }
        s.appName = streamAppName(display, desc, s.exePath);
        if (s.appName.isEmpty())
            s.appName = QStringLiteral("pid %1").arg(s.pid);

        ISimpleAudioVolume *vol = nullptr;
        if (SUCCEEDED(ctl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void **>(&vol))) && vol) {
            float v = 0;
            BOOL m = FALSE;
            if (SUCCEEDED(vol->GetMasterVolume(&v)))
                s.volume = clampVolume(v);
            if (SUCCEEDED(vol->GetMute(&m)))
                s.muted = m != FALSE;
            vol->Release();
        }
        if (!m_sessions.contains(s.key)) {
            ctl->AddRef();
            ctl->RegisterAudioSessionNotification(m_waker);
            m_sessions.insert(s.key, ctl);
        }
        seen.insert(s.key);
        snap.streams << s;
    }

    void publish()
    {
        AudioSnapshot snap;
        if (m_enum) {
            readDevices(snap);
            snap.defaultSink = defaultId(eRender);
            snap.defaultSource = defaultId(eCapture);
            readStreams(snap);
            const AudioHealth::Action act = m_health.record(m_err);
            if (act == AudioHealth::Reset) {
                // Audiosrv reiniciou (ou falhas seguidas): tudo em cache está morto. Solta
                // enumerador, endpoints e sessões e reconecta com espera crescente.
                if (!m_warnedReset) { // um aviso por queda, não a cada tentativa
                    m_warnedReset = true;
                    qWarning("[Pipewire] Core Audio sem resposta (0x%08lx); reconectando", ulong(m_err));
                }
                disconnect();
                m_retryMs = m_health.nextReconnectDelayMs();
                snap = AudioSnapshot();
            }
            snap.available = act == AudioHealth::Ok;
            if (act == AudioHealth::Ok) {
                m_health.connected();
                m_warnedReset = false;
            }
        } else {
            // Desconectado: avisa uma vez, não a cada tentativa de reconexão.
            if (m_sentDown)
                return;
            snap.available = false;
        }
        m_sentDown = !m_enum;
        snap.canSetDefault = m_policy != nullptr;

        QSet<QString> sources;
        for (const AudioDevice &d : std::as_const(snap.devices))
            if (!d.isSink)
                sources.insert(d.id);
        {
            std::lock_guard l(m_s->mu);
            m_s->sources = sources;
        }
        // Sistema destruído ou app saindo: nada de tocar no QCoreApplication.
        if (m_s->appGone.load())
            return;
        QCoreApplication *app = QCoreApplication::instance();
        if (!app)
            return;
        std::shared_ptr<Shared> s = m_s;
        QMetaObject::invokeMethod(
            app,
            [s, snap = std::move(snap)] {
                IAudioSystem::Listener l;
                {
                    std::lock_guard g(s->mu);
                    l = s->listener;
                }
                s->last = snap; // só na thread principal (o vigia reenvia como indisponível)
                s->stalled = false;
                if (l && !s->appGone.load())
                    l(snap);
            },
            Qt::QueuedConnection);
    }

    // Pedido que não chegou ao Windows: um aviso por (tipo, motivo/HRESULT).
    void dropped(const char *what, const QString &target, const char *why, HRESULT hr)
    {
        const QByteArray key = "drop:" + QByteArray(what) + '|' + why + '|' + QByteArray::number(qulonglong(ulong(hr)), 16);
        if (audioTraceEnabled())
            qInfo("[Pipewire] trace: %s não aplicado em %s: %s (0x%08lx)", what, qPrintable(target), why, ulong(hr));
        if (m_warned.contains(key))
            return;
        m_warned.insert(key);
        qWarning("[Pipewire] %s descartado: %s (0x%08lx) para %s", what, why, ulong(hr), qPrintable(target));
    }

    void applied(const char *what, const AudioJobQueue::Job &job, HRESULT hr)
    {
        if (FAILED(hr)) {
            dropped(what, job.target, "chamada do Core Audio falhou", hr);
            return;
        }
        if (audioTraceEnabled())
            qInfo("[Pipewire] trace: aplicado %s %s = %s", what, qPrintable(job.target),
                  qPrintable(job.value.toString()));
    }

    void warnOnce(const char *key, const char *msg)
    {
        if (m_warned.contains(QByteArray(key)))
            return;
        m_warned.insert(QByteArray(key));
        qWarning("[Pipewire] %s", msg);
    }

    std::shared_ptr<Shared> m_s;
    Waker *m_waker = nullptr;
    IMMDeviceEnumerator *m_enum = nullptr;
    bool m_notifyRegistered = false;
    IPolicyConfig *m_policy = nullptr;
    QHash<QString, IAudioEndpointVolume *> m_endpoints; // callbacks registrados
    IAudioSessionManager2 *m_sessionMgr = nullptr;
    QString m_sessionSink;
    QHash<QString, IAudioSessionControl *> m_sessions; // IAudioSessionEvents registrados
    QHash<QString, QString> m_descCache;               // exe → FileDescription
    AudioHealth m_health;
    bool m_warnedReset = false;
    HRESULT m_err = S_OK; // primeira falha do lote (note/noteDead)
    int m_retryMs = 500;
    bool m_sentDown = false; // o instantâneo "desconectado" já foi entregue
    QSet<QByteArray> m_warned;
};

class WinAudioSystem : public IAudioSystem
{
public:
    WinAudioSystem()
        : m_s(std::make_shared<Shared>())
    {
        std::shared_ptr<Shared> s = m_s;
        if (QCoreApplication *app = QCoreApplication::instance())
            m_quitConn = QObject::connect(app, &QCoreApplication::aboutToQuit, [s] { s->appGone = true; });
        m_thread = std::thread([s] { Worker(s).run(); });
        // Vigia: lote preso há kStallMs (driver travado, chamada COM sem volta) = reenvia o
        // último instantâneo como indisponível, uma vez por travamento; o próximo
        // instantâneo da thread (quando ela voltar) o desfaz.
        m_watchdog.setInterval(1000);
        QObject::connect(&m_watchdog, &QTimer::timeout, [this] { checkStall(); });
        m_watchdog.start();
    }

    ~WinAudioSystem() override
    {
        m_watchdog.stop();
        m_s->appGone = true;
        QObject::disconnect(m_quitConn);
        {
            std::lock_guard l(m_s->mu);
            m_s->listener = nullptr;
        }
        m_s->jobs.takeAll();
        SetEvent(m_s->stop);
        // Espera limitada: uma chamada COM presa num driver travado não segura a saída. Sem
        // resposta, a thread segue sozinha com o estado compartilhado (vazado de propósito).
        if (WaitForSingleObject(m_thread.native_handle(), 2000) == WAIT_OBJECT_0) {
            m_thread.join();
        } else {
            qWarning("[Pipewire] thread do Core Audio não parou em 2 s; abandonada");
            m_thread.detach();
        }
    }

    void setListener(Listener listener) override
    {
        std::lock_guard l(m_s->mu);
        m_s->listener = std::move(listener);
    }

    void requestRefresh() override { SetEvent(m_s->wake); }
    void setVolume(const QString &deviceId, float v) override { push(AudioJobQueue::Volume, deviceId, double(v)); }
    void setMuted(const QString &deviceId, bool m) override { push(AudioJobQueue::Mute, deviceId, m); }
    void setDefault(const QString &deviceId) override
    {
        bool source = false;
        {
            std::lock_guard l(m_s->mu);
            source = m_s->sources.contains(deviceId);
        }
        push(AudioJobQueue::Default, source ? QStringLiteral("source") : QStringLiteral("sink"), deviceId);
    }
    void setStreamVolume(const QString &key, float v) override { push(AudioJobQueue::StreamVolume, key, double(v)); }
    void setStreamMuted(const QString &key, bool m) override { push(AudioJobQueue::StreamMute, key, m); }

private:
    static constexpr qint64 kStallMs = 3000;

    void checkStall()
    {
        if (m_s->stalled || m_s->appGone.load()
            || !audioStalled(m_s->busySince.load(), qint64(GetTickCount64()), kStallMs)) {
            return;
        }
        m_s->stalled = true;
        if (!m_warnedStall) {
            m_warnedStall = true;
            qWarning("[Pipewire] thread do Core Audio presa há mais de %lld ms; áudio marcado indisponível",
                     kStallMs);
        }
        IAudioSystem::Listener l;
        {
            std::lock_guard g(m_s->mu);
            l = m_s->listener;
        }
        AudioSnapshot snap = m_s->last;
        snap.available = false;
        if (l)
            l(snap);
    }

    void push(AudioJobQueue::Kind kind, const QString &target, QVariant value)
    {
        m_s->jobs.push(kind, target, std::move(value));
        SetEvent(m_s->wake);
    }

    std::shared_ptr<Shared> m_s;
    QMetaObject::Connection m_quitConn;
    std::thread m_thread;
    QTimer m_watchdog;
    bool m_warnedStall = false;
};

} // namespace

std::unique_ptr<IAudioSystem> createWinAudioSystem()
{
    return std::make_unique<WinAudioSystem>();
}
