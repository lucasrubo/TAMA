#pragma once

// Áudio do Windows atrás de uma interface (como o IWindowSystem): o backend do Pipewire só
// fala com IAudioSystem, então os testes usam o FakeAudioSystem (audiosystem_fake.h) e
// nunca leem nem mudam volume, mudo, dispositivo padrão ou sessões reais.
//
// IAudioSystem::create():
//  - sem TAMASHI2_SYSTEM e fora de teste: a versão real (audiosystem_win.cpp: Core Audio
//    numa thread COM MTA própria);
//  - com TAMASHI2_SYSTEM (v2::sys::usingFakeSystem()): o falso, com o estado de
//    TAMASHI2_FAKE_AUDIO=<json> (audioSnapshotFromJson) e canSetDefault verdadeiro;
//  - processo de teste (TAMASHI2_TESTING, posta pelo CMake em todo teste, ou depois de
//    markAudioTestProcess): o falso. Nenhum processo de teste constrói o real
//    (realAudioSystemsCreated() == 0).

#include <QList>
#include <QString>
#include <QVariant>
#include <QtGlobal>

#include <functional>
#include <memory>
#include <mutex>

struct AudioDevice
{
    QString id;          // IMMDevice::GetId
    QString description; // PKEY_Device_FriendlyName
    QString nickname;    // PKEY_Device_DeviceDesc
    bool isSink = false;
    float volume = 0;
    bool muted = false;
    int channels = 2;
};

struct AudioStream
{
    QString key; // IAudioSessionControl2::GetSessionInstanceIdentifier
    quint32 pid = 0;
    QString appName;
    QString exePath;
    float volume = 0;
    bool muted = false;
};

struct AudioSnapshot
{
    QList<AudioDevice> devices; // só DEVICE_STATE_ACTIVE
    QString defaultSink;        // GetDefaultAudioEndpoint(eRender, eConsole); vazio = nenhum
    QString defaultSource;      // GetDefaultAudioEndpoint(eCapture, eConsole)
    QList<AudioStream> streams; // sessões do sink padrão (Active/Inactive, sem sons do sistema)
    bool canSetDefault = false;
    // Falso quando o Core Audio não respondeu (enumeração/chamada falhou, serviço de áudio
    // reiniciando, thread presa): a lista pode estar vazia sem ser "nenhum dispositivo".
    bool available = true;
};

// Teto de apps tocando som num instantâneo (e de sessões com callback registrado).
constexpr int kMaxAudioStreams = 64;

// 0..1; NaN → 0.
float clampVolume(double v);

// TAMASHI2_AUDIO_TRACE=1: qInfo "[Pipewire] trace: ..." a cada instantâneo aplicado e a cada
// pedido (QML → backend → thread do COM). Lido a cada chamada (barato; os testes ligam/desligam).
bool audioTraceEnabled();

// Troca o padrão nos três papéis (ERole: 0 eConsole, 1 eMultimedia, 2 eCommunications), todos
// tentados mesmo se um falha; devolve o primeiro HRESULT de falha (0 = todos ok).
long setDefaultForAllRoles(const std::function<long(int role)> &setRole);

// Nome de um app tocando som: o nome da sessão se não vazio e não começa com '@' (recurso
// indireto não resolvido); senão a FileDescription do exe; senão o nome do arquivo sem
// ".exe". Vazio se nada disso existe (quem chama usa "pid <n>").
QString streamAppName(const QString &displayName, const QString &fileDescription, const QString &exePath);

// Pedidos pendentes para a thread do COM: um pedido novo com o mesmo (Kind, target)
// substitui o anterior mantendo a posição (arrastar o slider = uma chamada COM por lote).
// Default usa target = "sink"/"source". Segura para várias threads.
class AudioJobQueue
{
public:
    enum Kind { Volume, Mute, Default, StreamVolume, StreamMute };
    struct Job
    {
        Kind kind = Volume;
        QString target;
        QVariant value;
    };

    void push(Kind kind, const QString &target, QVariant value);
    QList<Job> takeAll();

private:
    std::mutex m_mu;
    QList<Job> m_jobs;
};

// Saúde da conexão com o Core Audio (pura; o real a usa na thread do COM). HRESULT como
// long para não puxar o windows.h.
// Erro de backend morto (AUDCLNT_E_DEVICE_INVALIDATED, RPC_E_DISCONNECTED,
// HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE)): reconectar já.
bool isDeadAudioBackendError(long hr);

class AudioHealth
{
public:
    enum Action { Ok, Retry, Reset };
    static constexpr int kMaxFailures = 3;

    // Sucesso zera a contagem; erro de backend morto ou kMaxFailures falhas seguidas = Reset
    // (soltar tudo e reconectar com espera); outra falha = Retry (marca indisponível).
    Action record(long hr);
    // Conexão falhou de novo: espera antes da próxima tentativa (500 ms dobrando, teto 8 s).
    int nextReconnectDelayMs();
    // Chamar só depois de um instantâneo Ok (não ao criar o enumerador: o Audiosrv pode
    // aceitar o CoCreate e falhar em seguida), senão a espera volta a 500 ms a cada Reset.
    void connected() { m_attempt = 0; }
    int failures() const { return m_failures; }
    // No tempo de espera do laço, ler de novo sem esperar evento: desconectado ou com
    // falha não fatal pendente (assim 3 falhas viram Reset sozinhas).
    bool shouldRepoll(bool isConnected) const { return !isConnected || m_failures > 0; }

private:
    int m_failures = 0;
    int m_attempt = 0;
};

// Vigia do lado da thread principal: a thread do COM marca quando começou um lote
// (busySinceMs, 0 = ociosa). Preso há limitMs ou mais = indisponível.
bool audioStalled(qint64 busySinceMs, qint64 nowMs, qint64 limitMs);

class IAudioSystem
{
public:
    using Listener = std::function<void(AudioSnapshot)>;

    virtual ~IAudioSystem() = default;

    // O listener é chamado na thread principal, com um instantâneo completo ao fim de cada
    // lote de trabalho e a cada mudança de fora (tecla de volume, fone plugado).
    virtual void setListener(Listener listener) = 0;
    // Todos só enfileiram e voltam.
    virtual void requestRefresh() = 0;
    virtual void setVolume(const QString &deviceId, float v) = 0;
    virtual void setMuted(const QString &deviceId, bool m) = 0;
    virtual void setDefault(const QString &deviceId) = 0;
    virtual void setStreamVolume(const QString &key, float v) = 0;
    virtual void setStreamMuted(const QString &key, bool m) = 0;

    static std::unique_ptr<IAudioSystem> create();
};

std::unique_ptr<IAudioSystem> createWinAudioSystem();

// shared_ptr cujo objeto sempre morre na thread principal (cópia do padrão de
// compat/stubs/hyprland/windowsystem.cpp).
std::shared_ptr<IAudioSystem> shareOnMainThread(std::unique_ptr<IAudioSystem> sys);

// JSON de TAMASHI2_FAKE_AUDIO → instantâneo: {devices:[{id,description,nickname,isSink,
// volume,muted,channels}], defaultSink, defaultSource, streams:[{key,pid,appName,exePath,
// volume,muted}], available (padrão true)}.
AudioSnapshot audioSnapshotFromJson(const QByteArray &json);

// Daqui em diante create() sempre devolve o falso.
void markAudioTestProcess();

// Quantas vezes este processo construiu o IAudioSystem real (os testes conferem 0).
int realAudioSystemsCreated();
