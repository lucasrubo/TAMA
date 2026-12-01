#pragma once

// Área de trabalho de cada monitor (o retângulo onde as janelas maximizam). Com o
// Explorer rodando quem a calcula é ele (AppBars); sem ele, o v2 é o dono e a
// aplica com SPI_SETWORKAREA (ReservationHub, backend WorkArea).

#include "v2/takeoverstate.h" // v2::MonitorWorkArea

#include <QList>
#include <QMargins>
#include <QRect>

#include <functional>
#include <memory>

namespace v2 {

// Pura: o retângulo de trabalho de um monitor dadas as bordas reservadas (em px
// físicos, ≥ 0). Nunca sai do monitor nem fica com largura/altura negativa.
QRect computeWorkArea(const QRect &monitor, const QMargins &reserved);

// Quanto `work` recua de cada borda de `monitor` (o inverso de computeWorkArea).
QMargins workAreaInsets(const QRect &monitor, const QRect &work);

// O sistema por trás da área de trabalho (falso nos testes).
class IWorkAreaSystem
{
public:
    virtual ~IWorkAreaSystem() = default;
    // Monitores atuais, com o retângulo e a área de trabalho (px físicos, tela virtual).
    virtual QList<MonitorWorkArea> monitors() = 0;
    virtual bool setWorkArea(const QRect &monitor, const QRect &work) = 0;
    // O shell do Explorer (Shell_TrayWnd de um explorer.exe) está de pé E a barra
    // responde (WM_NULL com SMTO_ABORTIFHUNG, 500 ms). Barra travada = false: ela
    // não atende AppBar, e o hub passa à área de trabalho.
    virtual bool explorerShellRunning() = 0;
};

// Implementação real: EnumDisplayMonitors, SPI_SETWORKAREA (SPIF_SENDCHANGE, sem
// gravar no perfil) e a Shell_TrayWnd do Explorer.
// O SPI_SETWORKAREA roda numa thread de trabalho com espera limitada (1 s): o
// broadcast WM_SETTINGCHANGE trava numa barra do Explorer travada. Estourou:
// setWorkArea devolve false, e as seguintes falham na hora enquanto a presa não volta.
std::unique_ptr<IWorkAreaSystem> createWin32WorkAreaSystem();

// Testes: troca o SPI_SETWORKAREA (o que roda na thread de trabalho) por um falso;
// vazio = o real. E quantas escritas ainda rodam.
using WorkAreaWriter = std::function<bool(const QRect &work)>;
void setWorkAreaWriterForTest(WorkAreaWriter writer);
int workAreaWritesInFlight();

// A do processo: a real, ou, com o sistema falso ligado (TAMASHI2_SYSTEM, ver
// v2/system.h), uma que repassa ao ISystem::create() falso (anota no mesmo log e
// nunca chama SPI_SETWORKAREA de verdade).
std::unique_ptr<IWorkAreaSystem> createProcessWorkAreaSystem();

} // namespace v2
