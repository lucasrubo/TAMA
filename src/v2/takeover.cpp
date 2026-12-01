#include "v2/takeover.h"

#include "v2/hiddenwindows.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QThread>

#include <algorithm>
#include <atomic>

#include <windows.h>

namespace v2 {

namespace {

constexpr int kDefaultLockMs = 15000;
constexpr int kDefaultCloseGraceMs = 15000;
constexpr int kLogoffLockMs = 2000; // releaseForLogoff: curto, a sessão está acabando
constexpr int kDefaultShellExitWaitMs = 10000;
constexpr int kShellExitPollMs = 100;
constexpr int kDefaultWinlogonWaitMs = 15000; // depois de encerrar o original
constexpr int kWinlogonPollMs = 100;
constexpr int kDefaultStartingWaitMs = 20000; // um explorer.exe subindo sem barra ainda
constexpr int kTrayHungMinMs = 3000;          // sondagens falhando por isso = travada
// Task 4: shell religado pelo Windows durante o takeover.
constexpr int kRespawnResponsiveWaitMs = 10000; // a barra nova tem de responder antes do 0x5B4
constexpr int kRespawnMaxCloses = 5;            // no máximo isso ...
constexpr int kRespawnWindowMs = 10 * 60 * 1000; // ... nessa janela; passou, desiste
constexpr int kRespawnLockMs = 2000;            // mutex de restore ocupado: próximo ciclo
constexpr int kRespawnMaxTotal = 6;             // teto por execução (ciclo regular de ~2 min)

int envMs(const char *name, int def)
{
    return sys::testEnvInt(name, def); // só com o sistema falso
}

std::atomic<int> g_winlogonWaitOverride{-1}; // Takeover::setWinlogonWaitMs

int winlogonWaitMs()
{
    const int o = g_winlogonWaitOverride.load();
    return envMs("TAMASHI2_WINLOGON_WAIT_MS", o >= 0 ? o : kDefaultWinlogonWaitMs);
}

qint64 monotonicMs()
{
    static QElapsedTimer clock = [] {
        QElapsedTimer t;
        t.start();
        return t;
    }();
    return clock.elapsed();
}

// Mutex nomeado Local\Tamashi2Restore: um restore por vez entre processos (watchdog,
// --restore, próximo início, engage) e entre threads. Abandonado (dono caiu) conta como pego.
class RestoreLock
{
public:
    // waitMs < 0 = TAMASHI2_RESTORE_LOCK_MS ou 15 s.
    explicit RestoreLock(int waitMs = -1)
    {
        const std::wstring name = restoreMutexName().toStdWString();
        m_h = CreateMutexW(nullptr, FALSE, name.c_str());
        if (!m_h)
            return;
        const int ms = waitMs >= 0 ? waitMs : envMs("TAMASHI2_RESTORE_LOCK_MS", kDefaultLockMs);
        const DWORD r = WaitForSingleObject(m_h, DWORD(ms));
        m_owned = (r == WAIT_OBJECT_0 || r == WAIT_ABANDONED);
    }
    ~RestoreLock() { unlock(); }
    void unlock()
    {
        if (m_owned)
            ReleaseMutex(m_h);
        m_owned = false;
        if (m_h)
            CloseHandle(m_h);
        m_h = nullptr;
    }
    bool owned() const { return m_owned; }

private:
    HANDLE m_h = nullptr;
    bool m_owned = false;
};

QString rectStr(const QRect &r)
{
    return QStringLiteral("%1,%2,%3,%4").arg(r.x()).arg(r.y()).arg(r.width()).arg(r.height());
}

// Startup = restore do início do app (ou passo 1 do engage). Um v2 elevado nesse caminho
// nunca sobe o Explorer (nasceria elevado): devolve false e o estado fica para um restore
// não elevado (watchdog, --restore, próximo início comum).
bool launchShell(ISystem *sys, Takeover::RestoreMode mode = Takeover::RestoreMode::Explicit)
{
    if (sys->isElevated()) {
        if (mode == Takeover::RestoreMode::Startup) {
            qWarning("takeover: processo elevado no restore do início; o Explorer NÃO é lançado daqui "
                     "(nasceria elevado); fica para um restore comum");
            return false;
        }
        qWarning("takeover: subindo o Explorer de um processo elevado (ele nascerá elevado)");
    }
    const bool ok = sys->launchExplorerShell();
    if (!ok)
        qWarning("takeover: o Explorer não voltou");
    return ok;
}

QString pidList(const QList<quint32> &pids)
{
    QStringList out;
    for (quint32 p : pids)
        out << QString::number(p);
    return out.isEmpty() ? QStringLiteral("-") : out.join(QLatin1Char(','));
}

// Espera até waitMs uma barra que responda (pollMs entre as olhadas). Devolve se apareceu.
bool waitForResponsiveTray(ISystem *sys, int waitMs, qint64 *elapsed = nullptr)
{
    QElapsedTimer t;
    t.start();
    for (;;) {
        if (sys->shellTrayResponsive()) {
            if (elapsed)
                *elapsed = t.elapsed();
            return true;
        }
        if (t.elapsed() >= waitMs)
            return false;
        QThread::msleep(qMin(kWinlogonPollMs, qMax(1, waitMs)));
    }
}

// Sem estado (ou estado ilegível): o mínimo seguro é um shell que responda. Uma barra que
// existe mas não responde é de um explorer.exe que não sabemos se é nosso: nunca é
// encerrada e nada é lançado por cima dela (o segundo shell da rodada real travava).
// Um shell subindo agora (explorerStartingNow: respawn do Winlogon, ou um lançado que
// ainda não mostrou a barra) é esperado até 20 s; se ele segue jovem e sem barra, nada
// é lançado por cima (false: o estado fica para nova tentativa). Lança no máximo uma vez.
bool ensureShellNoState(ISystem *sys, Takeover::RestoreMode mode)
{
    if (sys->shellTrayResponsive())
        return true;
    if (sys->explorerShellRunning()) {
        qCritical().noquote() << "takeover: há uma barra do Windows que NÃO responde (explorer.exe"
                              << pidList(sys->shellProcessIds())
                              << "); não é o shell que o v2 fechou, então não é encerrada nem é lançado outro"
                                 " Explorer por cima. Reinicie o Explorer pelo Gerenciador de Tarefas.";
        return false;
    }
    // Retrato ANTES de esperar (pid + hora de criação): depois da espera vale a identidade,
    // não a idade. Um processo visto subindo que envelheceu além dos 45 s durante a espera
    // e segue vivo sem barra continua bloqueando o lançamento.
    const QList<ISystem::StartingExplorer> starting = sys->startingExplorers();
    if (!starting.isEmpty()) {
        QList<quint32> pids;
        for (const ISystem::StartingExplorer &e : starting)
            pids << e.pid;
        const int waitMs = envMs("TAMASHI2_STARTING_WAIT_MS", kDefaultStartingWaitMs);
        qInfo().noquote() << "takeover: explorer.exe" << pidList(pids)
                          << "subindo sem barra ainda; esperando até" << waitMs << "ms em vez de lançar outro";
        qint64 took = 0;
        if (waitForResponsiveTray(sys, waitMs, &took)) {
            qInfo("takeover: o shell que estava subindo mostrou a barra em %lld ms; nada lançado", took);
            return true;
        }
        QList<quint32> still;
        for (const ISystem::StartingExplorer &e : starting)
            if (sys->explorerAliveWithoutTray(e.pid, e.created))
                still << e.pid;
        if (!still.isEmpty() || sys->explorerShellRunning() || sys->explorerStartingNow()) {
            qCritical().noquote() << "takeover: explorer.exe" << pidList(still.isEmpty() ? pids : still)
                                  << "seguem sem uma barra que responda depois de" << waitMs
                                  << "ms; o Explorer NÃO é lançado por cima. O estado fica para nova tentativa.";
            return false;
        }
    }
    return launchShell(sys, mode);
}

// Um pid de s.shellPids hoje. Original = explorer.exe vivo (mesmo usuário/sessão) nascido
// ANTES de startedUtc. Nascido depois = pid reaproveitado (nunca é encerrado, não conta).
// Hora ilegível = talvez o original: não passa no guarda (não encerra) e, na dúvida, conta
// como original vivo (nada é lançado por cima).
enum class Original { No, Yes, Maybe };

Original classifyShellPid(ISystem *sys, const TakeoverState &s, quint32 pid)
{
    if (!sys->processIsExplorer(pid))
        return Original::No; // saiu (ou o pid é de outro exe/usuário/sessão)
    const QDateTime created = sys->processCreatedUtc(pid);
    if (!created.isValid()) {
        qWarning("takeover: explorer.exe %u (pid do estado) com hora ilegível; não é encerrado e conta "
                 "como o original vivo", pid);
        return Original::Maybe;
    }
    if (!s.startedUtc.isValid() || !(created < s.startedUtc)) {
        qInfo("takeover: o pid %u é um explorer.exe nascido depois do takeover (pid reaproveitado); "
              "não é o original, não é encerrado", pid);
        return Original::No;
    }
    return Original::Yes;
}

// Task 4: um shell religado de s.respawnShells hoje. Yes = explorer.exe vivo (mesmo
// usuário/sessão) com EXATAMENTE a hora de criação gravada. Outra hora = pid reaproveitado
// (nunca encerrado). Hora ilegível = talvez (não encerra; conta como vivo).
Original classifyRespawnShell(ISystem *sys, const TakeoverState::RespawnShell &r)
{
    if (!sys->processIsExplorer(r.pid))
        return Original::No;
    const QDateTime created = sys->processCreatedUtc(r.pid);
    if (!created.isValid()) {
        qWarning("takeover: explorer.exe %u (shell religado do estado) com hora ilegível; não é encerrado e "
                 "conta como vivo", r.pid);
        return Original::Maybe;
    }
    if (created != r.createdUtc) {
        qInfo("takeover: o pid %u não é mais o shell religado gravado (outra hora de criação); não é encerrado",
              r.pid);
        return Original::No;
    }
    return Original::Yes;
}

// Um explorer.exe que o restore pode encerrar: original (nascido antes de startedUtc) ou
// religado gravado (mesma hora de criação). `guard` vai para terminateShellProcess: só
// encerra se nasceu antes disso (conferido no mesmo handle). Para o religado, gravado +
// 1 ms = "nasceu no máximo na hora gravada": um pid reaproveitado nasce depois.
struct ShellCandidate
{
    quint32 pid = 0;
    Original kind = Original::No;
    QDateTime guard;
};

QList<ShellCandidate> shellCandidates(ISystem *sys, const TakeoverState &s)
{
    QList<ShellCandidate> out;
    QList<quint32> seen;
    for (quint32 pid : s.shellPids) {
        if (seen.contains(pid))
            continue;
        seen << pid;
        const Original k = classifyShellPid(sys, s, pid);
        if (k != Original::No)
            out.push_back({pid, k, s.startedUtc});
    }
    for (const TakeoverState::RespawnShell &r : s.respawnShells) {
        if (seen.contains(r.pid))
            continue;
        seen << r.pid;
        const Original k = classifyRespawnShell(sys, r);
        if (k != Original::No)
            out.push_back({r.pid, k, r.createdUtc.addMSecs(1)});
    }
    return out;
}

// Passos (3)-(6) do restore com o estado `s` (o passo (2), barra respondendo, já olhou):
// (3) encerra cada original de s.shellPids que ainda vive (sem barra ou com a barra
// travada); (4) espera até 15 s o Winlogon subir um shell que responda; (5) só se nenhum
// apareceu e nenhum original vive, lança o Explorer uma vez; (6) original vivo que não
// pôde ser encerrado: NUNCA lança (dois shells travam), devolve false e o estado fica.
// Devolve se ficou um shell que responde.
bool recoverShell(ISystem *sys, const TakeoverState &s, Takeover::RestoreMode mode)
{
    if (sys->shellTrayResponsive())
        return true;
    QList<quint32> stuck; // originais (ou talvez) vivos que continuam vivos
    int ended = 0;
    for (const ShellCandidate &c : shellCandidates(sys, s)) {
        const quint32 pid = c.pid;
        if (c.kind == Original::Maybe) {
            stuck << pid;
            continue;
        }
        const bool ownsTray = sys->shellProcessIds().contains(pid);
        if (ownsTray && !sys->shellTrayHung(kTrayHungMinMs)) {
            // Uma sondagem que falhou não é travamento: a barra respondeu na janela de
            // sondagem (ou o Windows não a acha pendurada). Não encerra um shell vivo.
            if (sys->shellTrayResponsive()) {
                qInfo("takeover: a barra do original (explorer.exe %u) voltou a responder; nada a fazer", pid);
                return true;
            }
            if (sys->shellProcessIds().contains(pid)) {
                qWarning("takeover: a barra do original (explorer.exe %u) não responde, mas não está travada de "
                         "verdade; não é encerrada agora", pid);
                stuck << pid;
                continue;
            }
            // A barra sumiu nesse meio-tempo: segue como "vivo sem barra".
        }
        qWarning("takeover: o shell original (explorer.exe %u) segue vivo %s; encerrando (o Winlogon sobe "
                 "o shell de novo)", pid, ownsTray ? "com a barra travada" : "sem barra");
        // true = TerminateProcess aceito, mesmo com a saída passando da espera: conta como encerrado.
        if (sys->terminateShellProcess(pid, c.guard) || !sys->processIsExplorer(pid))
            ++ended;
        else
            stuck << pid;
    }

    // Esperar o Winlogon: depois de encerrar um original, ou quando o estado tem pids e
    // nenhum deles vive (o original saiu sozinho há pouco; o Winlogon pode estar no meio
    // do respawn e um lançamento agora daria dois shells).
    if (ended > 0 || ((!s.shellPids.isEmpty() || !s.respawnShells.isEmpty()) && stuck.isEmpty())) {
        const int waitMs = winlogonWaitMs();
        qInfo("takeover: esperando até %d ms o Winlogon subir o shell (%s)", waitMs,
              ended > 0 ? "original encerrado" : "nenhum pid do shell original vive");
        qint64 took = 0;
        if (waitForResponsiveTray(sys, waitMs, &took)) {
            qInfo("takeover: o Winlogon subiu o shell em %lld ms; nada lançado", took);
            return true;
        }
        qWarning("takeover: nenhum shell respondeu em %d ms", waitMs);
    }

    if (!stuck.isEmpty()) {
        qCritical().noquote() << "takeover: o shell original (explorer.exe" << pidList(stuck)
                              << ") segue vivo e não pôde ser encerrado; o Explorer NÃO é lançado"
                                 " (um segundo shell com o original vivo trava). O estado fica para nova tentativa.";
        return false;
    }
    return ensureShellNoState(sys, mode);
}

// O shell de pé pode ser o ORIGINAL ainda saindo do 0x5B4 (o v2 morreu entre o post e o
// fim da saída, ~0,5-3 s). Original = nasceu antes de `startedUtc` (ou hora ilegível): vigia
// até `waitMs` a barra dele sumir. Devolve se o shell continua de pé (saudável).
// Task 4: um shell religado que o v2 gravou e mandou fechar (ainda dono da barra, mesma
// hora de criação) também pode estar saindo do 0x5B4: é vigiado como o original.
bool shellStaysUp(ISystem *sys, const TakeoverState &s, int waitMs)
{
    const QDateTime &startedUtc = s.startedUtc;
    const std::optional<QDateTime> created = sys->shellCreatedUtc();
    bool closingRespawn = false;
    if (!s.respawnShells.isEmpty()) {
        const QList<quint32> owners = sys->shellProcessIds();
        for (const TakeoverState::RespawnShell &r : s.respawnShells)
            if (owners.contains(r.pid) && sys->processCreatedUtc(r.pid) == r.createdUtc)
                closingRespawn = true;
    }
    if (!closingRespawn && created && startedUtc.isValid() && *created >= startedUtc) {
        qInfo("takeover: o shell de pé nasceu depois do takeover (novo); sem espera");
        return true;
    }
    if (waitMs <= 0)
        return true;
    if (closingRespawn)
        qInfo("takeover: o shell de pé é um religado que o v2 mandou fechar; vigiando até %d ms se ele sai", waitMs);
    else
        qInfo("takeover: o shell de pé é o original (%s); vigiando até %d ms se ele ainda sai",
              created ? "nasceu antes do takeover" : "hora ilegível", waitMs);
    QElapsedTimer t;
    t.start();
    for (;;) {
        if (!sys->shellTrayResponsive()) {
            qWarning("takeover: o shell original saiu durante o restore (%lld ms); garantindo o shell", t.elapsed());
            return false;
        }
        if (t.elapsed() >= waitMs)
            break;
        QThread::msleep(qMin(kShellExitPollMs, waitMs));
    }
    qInfo("takeover: o shell original segue de pé depois de %d ms; considerado saudável", waitMs);
    return true;
}

// Desfaz o que `s` diz. Ordem: área de trabalho e SeparateProcess ANTES de religar o
// Explorer (ele lê SeparateProcess ao subir; e SPI_SETWORKAREA num Explorer vivo
// brigaria com ele). Apaga o estado só se o Explorer ficou como deveria e se o
// arquivo ainda for este mesmo takeover. Devolve se o Explorer ficou como deveria.
// Área de trabalho (só com o shell fora) e SeparateProcess de `s`; nada de Explorer.
void restoreSettings(ISystem *sys, const TakeoverState &s, bool shellUp)
{
    if (!shellUp && !s.workAreas.isEmpty()) {
        const QList<MonitorWorkArea> now = sys->monitors();
        for (const MonitorWorkArea &want : s.workAreas) {
            // Só o mesmo monitor com a mesma geometria: monitor que saiu ou mudou de
            // resolução já teve a área recalculada pelo Windows.
            for (const MonitorWorkArea &cur : now) {
                if (cur.device == want.device && cur.monitor == want.monitor) {
                    if (cur.work != want.work && !sys->setWorkArea(want.monitor, want.work))
                        qWarning().noquote() << "takeover: não restaurou a área de" << want.device << rectStr(want.work);
                    break;
                }
            }
        }
    }

    if (sys->readSeparateProcess() != s.separateProcessOriginal)
        sys->writeSeparateProcess(s.separateProcessOriginal);
}

// shellExitWaitMs < 0 = TAMASHI2_SHELL_EXIT_WAIT_MS ou 10 s; 0 = sem espera (quem chama
// acabou de vigiar o shell, ex.: a carência do engage).
// Ordem (cada passo só se preciso): (1) SeparateProcess e área de trabalho (a área só sem
// barra nenhuma, nem travada); (2) barra respondendo = nada a fazer com o shell; (3)-(6)
// recoverShell (encerrar o original que ficou, esperar o Winlogon, lançar só sem original vivo).
bool undo(ISystem *sys, const TakeoverState &s, const QString &dir, Takeover::RestoreMode mode,
          int shellExitWaitMs = -1)
{
    bool healthy = sys->shellTrayResponsive();
    if (s.explorerWasRunning && healthy) {
        const int wait = shellExitWaitMs >= 0 ? shellExitWaitMs
                                              : envMs("TAMASHI2_SHELL_EXIT_WAIT_MS", kDefaultShellExitWaitMs);
        healthy = shellStaysUp(sys, s, wait);
    }
    restoreSettings(sys, s, healthy || sys->explorerShellRunning());

    bool ok = true;
    if (s.explorerWasRunning && !healthy) {
        ok = recoverShell(sys, s, mode);
        if (!ok)
            qWarning("takeover: o estado fica para o próximo restore");
    }
    if (ok)
        clearTakeoverStateIf(s.pid, s.startedUtc, dir);
    return ok;
}

// Com o mutex já pego.
Takeover::RestoreResult restoreLocked(ISystem *sys, const QString &dir, Takeover::RestoreMode mode)
{
    using R = Takeover::RestoreResult;
    // Relido dentro do mutex: outro processo pode ter acabado de restaurar.
    const LoadResult r = loadTakeoverState(dir);
    switch (r.status) {
    case LoadStatus::Ok: {
        const qint64 self = QCoreApplication::applicationPid();
        if (mode == Takeover::RestoreMode::Startup && r.state.pid != self && r.state.pid > 0
            && r.state.pid <= qint64(0xFFFFFFFF) && sys->processAlive(quint32(r.state.pid))) {
            qInfo("takeover: o estado é do tamashi2 vivo %lld; não mexe", r.state.pid);
            return R::SkippedLiveOwner;
        }
        qInfo("takeover: restaurando o que o pid %lld deixou", r.state.pid);
        return undo(sys, r.state, dir, mode) ? R::Restored : R::Incomplete;
    }
    case LoadStatus::Corrupt:
    case LoadStatus::UnknownVersion: {
        // Ilegível: o mínimo seguro é o shell de pé.
        qWarning("takeover: estado %s; garantindo o Explorer",
            r.status == LoadStatus::Corrupt ? "corrompido" : "de versão desconhecida");
        // (Sem shellPids legíveis: nada é encerrado, como na fase 2.)
        if (!ensureShellNoState(sys, mode))
            return R::Incomplete;
        if (loadTakeoverState(dir).status == r.status) // ainda o mesmo arquivo ilegível
            clearTakeoverState(dir);
        return R::Restored;
    }
    case LoadStatus::Missing:
        if (sys->shellTrayResponsive())
            return R::NothingToDo;
        // Startup: um tamashi2 vivo pode estar no meio de um takeover. Explicit (--restore
        // de emergência): um tamashi2 travado ou sem takeover não pode impedir o Explorer.
        if (mode == Takeover::RestoreMode::Startup && sys->otherTamashi2Running())
            return R::NothingToDo;
        qWarning("takeover: sem estado e sem um shell que responda; garantindo o Explorer");
        return ensureShellNoState(sys, mode) ? R::Restored : R::Incomplete;
    }
    return R::NothingToDo;
}

} // namespace

QString restoreMutexName()
{
    return sys::scopedName(QStringLiteral("Local\\Tamashi2Restore"));
}

Takeover::Takeover(ISystem *sys, const QString &stateDir, qint64 pid, int closeGraceMs)
    : m_sys(sys)
    , m_dir(stateDir)
    , m_pid(pid ? pid : QCoreApplication::applicationPid())
    , m_closeGraceMs(closeGraceMs >= 0 ? closeGraceMs : envMs("TAMASHI2_CLOSE_GRACE_MS", kDefaultCloseGraceMs))
{
}

void Takeover::setWinlogonWaitMs(int ms)
{
    g_winlogonWaitOverride.store(ms);
}

const QStringList &Takeover::backgroundApps()
{
    static const QStringList apps{
        QStringLiteral("Widgets.exe"),
        QStringLiteral("WidgetService.exe"),
        QStringLiteral("Copilot.exe"),
        QStringLiteral("SearchHost.exe"),
        QStringLiteral("SearchApp.exe"),
        QStringLiteral("GameBar.exe"),
        QStringLiteral("GameBarFTServer.exe"),
        QStringLiteral("GameBarPresenceWriter.exe"),
        QStringLiteral("PhoneExperienceHost.exe"),
        QStringLiteral("YourPhone.exe"),
    };
    return apps;
}

Takeover::EngageResult Takeover::engage()
{
    if (m_engaged)
        return EngageResult::AlreadyEngaged;
    joinRespawnThread(); // o vigia de um takeover anterior deste objeto (já desligado) acaba
    // Elevado nada é tocado, nem o restore antigo: o Explorer relançado nasceria elevado.
    if (m_sys->isElevated()) {
        qWarning("takeover: processo elevado, --takeover recusado");
        return EngageResult::SkippedElevated;
    }

    // Restore antigo + gravação do estado novo sob o mutex: um restorer concorrente
    // nunca apaga o estado que este engage acabou de gravar.
    RestoreLock lock;
    if (!lock.owned()) {
        qWarning("takeover: outro restore segura o mutex; --takeover adiado");
        return EngageResult::Busy;
    }

    // 1) O que um takeover anterior deixou (só se deixou algo: sem estado, um shell
    // fora do ar é escolha do usuário e o takeover não o sobe só para fechá-lo).
    if (loadTakeoverState(m_dir).status != LoadStatus::Missing
        && restoreLocked(m_sys, m_dir, RestoreMode::Startup) == RestoreResult::SkippedLiveOwner) {
        qWarning("takeover: outro tamashi2 vivo está com o takeover; --takeover recusado");
        return EngageResult::Busy;
    }

    // 2) Estado novo ANTES de qualquer mudança.
    TakeoverState s;
    s.pid = m_pid;
    s.startedUtc = QDateTime::currentDateTimeUtc();
    // Shell de pé = uma barra que responde (uma travada não é um shell a desligar).
    const bool shellUp = m_sys->shellTrayResponsive();
    s.explorerWasRunning = shellUp;
    // Os pids do shell ANTES do 0x5B4 (o processo pode ficar vivo sem a barra; o restore
    // só encerra estes).
    if (shellUp)
        s.shellPids = m_sys->shellProcessIds();
    bool sepReadable = true;
    s.separateProcessOriginal = m_sys->readSeparateProcess(&sepReadable);
    if (!sepReadable) {
        // Sobrescrever e depois apagar perderia o valor do usuário: não liga.
        qWarning("takeover: SeparateProcess ilegível (erro ou tipo não DWORD); --takeover recusado, nada foi tocado");
        return EngageResult::RegistryUnreadable;
    }
    s.workAreas = m_sys->monitors();
    for (const QString &exe : backgroundApps())
        if (m_sys->processRunning(exe))
            s.killedProcesses << exe;

    // O restore anterior não terminou (Explorer não voltou): os originais de verdade
    // são os de lá, não o que se lê agora.
    const LoadResult old = loadTakeoverState(m_dir);
    if (old.status == LoadStatus::Ok) {
        s.explorerWasRunning = s.explorerWasRunning || old.state.explorerWasRunning;
        s.separateProcessOriginal = old.state.separateProcessOriginal;
        if (!old.state.workAreas.isEmpty())
            s.workAreas = old.state.workAreas;
        // Um original que o restore anterior não encerrou continua sendo um original
        // (nasceu antes do startedUtc antigo, logo antes deste). Os que não vivem mais (ou
        // cujo pid foi reaproveitado) são descartados: não se mescla pid morto.
        for (quint32 p : old.state.shellPids)
            if (!s.shellPids.contains(p) && classifyShellPid(m_sys, old.state, p) != Original::No)
                s.shellPids << p;
        // O mesmo para os religados que o restore anterior não encerrou (mesma hora de criação).
        for (const TakeoverState::RespawnShell &r : old.state.respawnShells)
            if (!s.shellPids.contains(r.pid) && !s.respawnShells.contains(r)
                && classifyRespawnShell(m_sys, r) != Original::No)
                s.respawnShells << r;
    } else if (old.status != LoadStatus::Missing) {
        s.explorerWasRunning = true; // ilegível: na dúvida o Explorer volta
    }

    // Nenhum shell para desligar (ex.: a tarefa do logon disparou antes do Explorer do
    // userinit): ligar assim instalaria o hook e a área de trabalho com um Explorer que
    // ainda vai subir. Nada é tocado nem gravado.
    if (!s.explorerWasRunning) {
        qWarning("takeover: nenhum shell do Explorer de pé; nada a desligar (NoShellToTakeOver)");
        return EngageResult::NoShellToTakeOver;
    }

    if (!saveTakeoverState(s, m_dir)) {
        qWarning().noquote() << "takeover: não gravou" << takeoverStatePath(m_dir) << "- nada foi desligado";
        return EngageResult::StateWriteFailed;
    }
    {
        std::lock_guard<std::mutex> g(m_mu);
        m_state = s;
        m_respawnCloses.clear();
        m_respawnTotal = 0;
    }
    m_respawnStop = false;
    m_respawnOff = false;
    m_engaged = true;
    lock.unlock(); // o resto não precisa do mutex (o estado já está gravado)

    // 3) Janelas de pasta em processo próprio (sobrevivem sem o shell).
    m_sys->writeSeparateProcess(1u);
    // 4) Apps de fundo.
    m_sys->killProcesses(backgroundApps());
    // 5) O shell.
    if (shellUp && !m_sys->closeExplorerShell()) {
        // Pode estar numa saída lenta (extensão travada): uma checagem só não basta.
        // Vigia a carência; se a barra cair nela, o release garante o shell (encerrando
        // o original que ficou vivo sem barra; nunca um segundo explorer.exe por cima dele).
        qWarning("takeover: a barra não sumiu com 0x5B4; vigiando %d ms antes de desfazer", m_closeGraceMs);
        const int poll = qBound(1, m_closeGraceMs, 100);
        QElapsedTimer t;
        t.start();
        for (;;) {
            if (!m_sys->shellTrayResponsive()) {
                qWarning("takeover: a barra caiu tarde; desfazendo");
                break;
            }
            if (t.elapsed() >= m_closeGraceMs)
                break;
            QThread::msleep(poll);
        }
        releaseImpl(0); // a carência acabou de vigiar o shell: sem nova espera no undo
        return EngageResult::ShellCloseFailed;
    }
    qInfo("takeover: ligado (Explorer %s)", shellUp ? "fechado" : "já estava fora");
    return EngageResult::Engaged;
}

void Takeover::suppressTick()
{
    if (m_engaged)
        m_sys->killProcesses(backgroundApps());
}

void Takeover::release()
{
    releaseImpl(-1);
}

void Takeover::releaseImpl(int shellExitWaitMs)
{
    // Antes de tudo: o vigia do shell religado para e a thread dele acaba (um 0x5B4 em
    // andamento termina antes; nenhum começa depois). Daqui em diante m_state é só nosso.
    stopRespawnWatch();
    // Janelas de outros programas que o v2 escondeu voltam sempre, haja takeover ou não
    // (rápido, assíncrono, sem o mutex de restore: o arquivo só é apagado depois de lido).
    restoreHiddenWindows(m_sys, hiddenWindowsPath(m_dir));
    if (!m_engaged)
        return;
    m_engaged = false;

    // Mesmo sem o mutex segue em frente: o Explorer nunca pode ficar morto, e undo()
    // só religa se o shell não estiver de pé.
    RestoreLock lock;
    if (!lock.owned())
        qWarning("takeover: release sem o mutex de restore (outro restore travado?)");
    const LoadResult r = loadTakeoverState(m_dir);
    const bool ours = r.status == LoadStatus::Ok && r.state.pid == m_state.pid
        && r.state.startedUtc == m_state.startedUtc;
    if (ours) {
        undo(m_sys, r.state, m_dir, RestoreMode::Explicit, shellExitWaitMs);
    } else if (r.status == LoadStatus::Corrupt || r.status == LoadStatus::UnknownVersion) {
        if (undo(m_sys, m_state, m_dir, RestoreMode::Explicit, shellExitWaitMs)) // a cópia em memória é a nossa
            clearTakeoverState(m_dir);  // (senão o arquivo ilegível fica: o próximo restore garante o shell)
    } else {
        // Missing (outro restore já desfez) ou o estado de outro takeover: não mexe
        // nele; só garante o Explorer que este desligou.
        if (m_state.explorerWasRunning)
            recoverShell(m_sys, m_state, RestoreMode::Explicit);
    }
    qInfo("takeover: desligado");
}

void Takeover::releaseForLogoff()
{
    // Sem esperar a thread do vigia (o logoff tem pressa): ela não começa mais nenhum 0x5B4.
    m_respawnStop = true;
    if (!m_engaged)
        return;
    m_engaged = false;
    // Rápido e limitado: a sessão está acabando e o Windows pode encerrar o processo.
    RestoreLock lock(kLogoffLockMs);
    if (!lock.owned())
        qWarning("takeover: logoff sem o mutex de restore");
    const LoadResult r = loadTakeoverState(m_dir);
    const bool ours = r.status == LoadStatus::Ok && r.state.pid == m_state.pid
        && r.state.startedUtc == m_state.startedUtc;
    // Só o SeparateProcess (registro, sobrevive à sessão). A área de trabalho não: o
    // SPI_SETWORKAREA manda WM_SETTINGCHANGE em broadcast e pode travar em janelas
    // penduradas no meio do logoff, e ela é descartada com a sessão de qualquer jeito.
    const auto restoreSeparateProcess = [this](const TakeoverState &s) {
        if (m_sys->readSeparateProcess() != s.separateProcessOriginal)
            m_sys->writeSeparateProcess(s.separateProcessOriginal);
    };
    if (ours) {
        restoreSeparateProcess(r.state);
        clearTakeoverStateIf(m_state.pid, m_state.startedUtc, m_dir);
    } else if (r.status == LoadStatus::Corrupt || r.status == LoadStatus::UnknownVersion) {
        restoreSeparateProcess(m_state); // a cópia em memória é a nossa
        clearTakeoverState(m_dir);
    }
    // Missing ou estado de outro takeover: não mexe. O Explorer não é religado: o
    // Winlogon sobe o shell no próximo logon.
    qInfo("takeover: desligado para o logoff (sem religar o Explorer)");
}

Takeover::~Takeover()
{
    stopRespawnWatch();
}

TakeoverState Takeover::state() const
{
    std::lock_guard<std::mutex> g(m_mu);
    return m_state;
}

void Takeover::joinRespawnThread()
{
    if (m_respawnThread.joinable() && m_respawnThread.get_id() != std::this_thread::get_id())
        m_respawnThread.join();
}

void Takeover::stopRespawnWatch()
{
    m_respawnStop = true;
    joinRespawnThread();
}

void Takeover::respawnTick()
{
    if (!m_engaged || m_respawnStop || m_respawnOff || m_respawnBusy)
        return;
    joinRespawnThread(); // a anterior já acabou (busy falso)
    if (!m_sys->explorerShellRunning())
        return;
    m_respawnBusy = true;
    m_respawnThread = std::thread([this] {
        closeRespawnedShell();
        m_respawnBusy = false;
    });
}

Takeover::RespawnResult Takeover::closeRespawnedShell()
{
    using R = RespawnResult;
    const auto stopped = [this] { return !m_engaged || m_respawnStop || m_respawnOff; };
    if (stopped())
        return R::Stopped;
    if (!m_sys->explorerShellRunning())
        return R::NoShell;

    // Anti-loop: no máximo maxCloses fechamentos na janela; passou, desiste de vez.
    const int maxCloses = envMs("TAMASHI2_RESPAWN_MAX_CLOSES", kRespawnMaxCloses);
    const int windowMs = envMs("TAMASHI2_RESPAWN_WINDOW_MS", kRespawnWindowMs);
    bool gaveUp = false;
    {
        std::lock_guard<std::mutex> g(m_mu);
        const qint64 now = monotonicMs();
        m_respawnCloses.erase(std::remove_if(m_respawnCloses.begin(), m_respawnCloses.end(),
                                             [&](qint64 at) { return now - at >= windowMs; }),
                              m_respawnCloses.end());
        // Fix round 1 (I-2): um ciclo regular (~2 min de vida + ~3 s de respawn) nunca
        // passaria de 5 em 10 min: há também um teto total por execução.
        const int maxTotal = envMs("TAMASHI2_RESPAWN_MAX_TOTAL", kRespawnMaxTotal);
        if (m_respawnCloses.size() >= maxCloses || m_respawnTotal >= maxTotal) {
            m_respawnOff = true;
            qCritical("takeover: o Windows religou o shell %d vezes em %d s (%d no total); o v2 DESISTE de "
                      "fechá-lo nesta execução e deixa o Explorer de pé (segue com AppBars)",
                      int(m_respawnCloses.size()), windowMs / 1000, m_respawnTotal);
            gaveUp = true;
        }
    }
    if (gaveUp) {
        if (m_onRespawnGaveUp)
            m_onRespawnGaveUp();
        return R::GaveUp;
    }

    // (1) A barra tem de responder antes de qualquer 0x5B4 (respawn do Winlogon: ~3 s).
    const int waitMs = envMs("TAMASHI2_RESPAWN_RESPONSIVE_WAIT_MS", kRespawnResponsiveWaitMs);
    QElapsedTimer t;
    t.start();
    for (;;) {
        if (stopped())
            return R::Stopped;
        if (m_sys->shellTrayResponsive())
            break;
        if (!m_sys->explorerShellRunning())
            return R::NoShell;
        if (t.elapsed() >= waitMs) {
            qWarning("takeover: o shell religado pelo Windows não respondeu em %d ms; nenhum 0x5B4 enviado "
                     "(tenta de novo no próximo ciclo)", waitMs);
            return R::NotResponding;
        }
        QThread::msleep(qMin(kWinlogonPollMs, qMax(1, waitMs)));
    }

    // (2) Quem é: pid + hora de criação de cada dono de barra (sem hora, a restauração não
    // poderia encerrá-lo com segurança: não fecha).
    QList<TakeoverState::RespawnShell> found;
    for (quint32 pid : m_sys->shellProcessIds()) {
        const QDateTime created = m_sys->processCreatedUtc(pid);
        if (!created.isValid()) {
            qWarning("takeover: o shell religado (explorer.exe %u) tem hora de criação ilegível; não é fechado", pid);
            return R::Skipped;
        }
        found.push_back({pid, created.toUTC()});
    }
    if (found.isEmpty())
        return R::NoShell;

    // (3) Grava no estado ANTES do 0x5B4, com o mutex de restore (um --restore no meio não
    // vê o estado pela metade, e o 0x5B4 sai antes de ele começar ou nunca).
    RestoreLock lock(envMs("TAMASHI2_RESPAWN_LOCK_MS", kRespawnLockMs));
    if (!lock.owned()) {
        qInfo("takeover: mutex de restore ocupado; o shell religado fica para o próximo ciclo");
        return R::Skipped;
    }
    if (stopped())
        return R::Stopped;
    LoadResult r = loadTakeoverState(m_dir);
    if (r.status != LoadStatus::Ok || r.state.pid != m_state.pid || r.state.startedUtc != m_state.startedUtc) {
        m_respawnOff = true;
        qWarning("takeover: o estado do takeover não é mais este (restaurado por --restore ou pelo watchdog?); "
                 "o shell religado fica de pé e o v2 não fecha mais nada");
        return R::Stopped;
    }
    // Poda (I-2): só ficam os religados ainda vivos com a mesma hora de criação (os mortos
    // ou de pid reaproveitado não servem mais ao restore; a lista nunca cresce sem fim).
    QList<TakeoverState::RespawnShell> kept;
    for (const TakeoverState::RespawnShell &e : r.state.respawnShells)
        if (m_sys->processIsExplorer(e.pid) && m_sys->processCreatedUtc(e.pid) == e.createdUtc)
            kept << e;
    r.state.respawnShells = kept;
    QList<quint32> pids;
    for (const TakeoverState::RespawnShell &f : found) {
        pids << f.pid;
        if (!r.state.shellPids.contains(f.pid) && !r.state.respawnShells.contains(f))
            r.state.respawnShells << f;
    }
    if (!saveTakeoverState(r.state, m_dir)) {
        qWarning("takeover: não gravou o shell religado no estado; ele NÃO é fechado");
        return R::Skipped;
    }
    {
        std::lock_guard<std::mutex> g(m_mu);
        m_state.respawnShells = r.state.respawnShells;
    }

    // I-1: o que foi visto antes da espera pelo mutex pode ter mudado (o religado morreu e
    // o Winlogon subiu outro). O 0x5B4 vai a TODA barra atual: só sai se cada dono de barra
    // agora é um shell gravado (pid + hora) e a barra responde. Senão, próximo ciclo.
    const QList<quint32> nowOwners = m_sys->shellProcessIds();
    bool same = !nowOwners.isEmpty();
    for (quint32 pid : nowOwners) {
        const QDateTime c = m_sys->processCreatedUtc(pid);
        bool recorded = false;
        for (const TakeoverState::RespawnShell &f : found)
            recorded = recorded || (f.pid == pid && f.createdUtc == c);
        same = same && recorded;
    }
    if (!same || !m_sys->shellTrayResponsive()) {
        qWarning("takeover: o shell mudou durante a espera pelo mutex (ou a barra não responde); nenhum 0x5B4 "
                 "enviado (tenta de novo no próximo ciclo)");
        return R::Skipped;
    }
    int closes = 0;
    {
        std::lock_guard<std::mutex> g(m_mu);
        m_respawnCloses << monotonicMs();
        ++m_respawnTotal;
        closes = int(m_respawnCloses.size());
    }

    // (4) O mesmo caminho do engage: 0x5B4 e espera a barra sumir.
    qWarning().noquote() << "takeover: o Windows religou o shell durante o takeover (explorer.exe" << pidList(pids)
                         << "); fechando de novo (" << closes << "de" << maxCloses << "na janela)";
    if (!m_sys->closeExplorerShell()) {
        qWarning("takeover: a barra do shell religado não sumiu com 0x5B4; tenta de novo no próximo ciclo");
        return R::Skipped;
    }
    qInfo("takeover: shell religado fechado");
    return R::Closed;
}

bool Takeover::ensureShell(ISystem *sys, const TakeoverState *s, RestoreMode mode)
{
    return s ? recoverShell(sys, *s, mode) : ensureShellNoState(sys, mode);
}

Takeover::RestoreResult Takeover::restoreStale(ISystem *sys, const QString &stateDir, RestoreMode mode)
{
    // Primeiro, e sempre, ANTES do mutex (que pode estar preso): as janelas escondidas voltam
    // mesmo sem estado de takeover velho e com o restore ocupado. Idempotente (o arquivo é
    // apagado depois de lido). Explicit é emergência: vale até com dono vivo (travado?).
    restoreHiddenWindows(sys, hiddenWindowsPath(stateDir), mode == RestoreMode::Explicit);
    RestoreLock lock;
    if (!lock.owned()) {
        qWarning("takeover: outro restore segurou o mutex; saindo");
        return RestoreResult::Busy;
    }
    return restoreLocked(sys, stateDir, mode);
}

} // namespace v2
