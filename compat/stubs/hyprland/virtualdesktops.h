#pragma once

// Áreas de trabalho virtuais do Windows atrás de uma interface (como o IWindowSystem): o
// HyprBackend só fala com IVirtualDesktopSystem, então os testes usam o
// FakeVirtualDesktopSystem (virtualdesktops_fake.h) e nunca leem, criam nem trocam as áreas
// reais.
//
// IVirtualDesktopSystem::create():
//  - sem TAMASHI2_SYSTEM e fora de teste: a versão real (virtualdesktops_win.cpp: a API COM
//    interna do Explorer, escolhida pelo build do Windows e validada antes do uso, numa
//    thread STA própria);
//  - com TAMASHI2_SYSTEM (v2::sys::usingFakeSystem()): o falso, com TAMASHI2_FAKE_DESKTOPS=<n>
//    áreas (0 ou ausente = indisponível);
//  - processo de teste (TAMASHI2_TESTING, ou depois de HyprBackend::setSystemsForTest): o
//    falso. Nenhum processo de teste constrói o real (realVirtualDesktopSystemsCreated() == 0).

#include <QList>
#include <QString>
#include <QtGlobal>

#include <functional>
#include <memory>

// Versão da API interna (IVirtualDesktopManagerInternal & cia.) pelo build do Windows.
enum class VdApi { None, Win11_22H2, Win11_24H2 };

// Pura: < 22621 → None; 22621..26099 → Win11_22H2; >= 26100 → Win11_24H2 (o 26300 entra
// aqui até prova em contrário; o real valida antes de usar).
VdApi vdApiForBuild(int build);

// Builds em que o real chama CreateDesktop e MoveViewToDesktop: 22621 e 22631 (fontes do
// MScholtes/VirtualDesktop) e 26100 em diante (layout do 24H2; no 26300 conferido com uma
// sonda em 25/11/2026: create + remove mudaram a contagem certa). Nos demais fica só
// leitura + SwitchDesktop (slot 9, igual em todos os layouts conhecidos). O IID ainda
// decide (vdLayoutFor): um IID desconhecido nunca passa do slot 9.
bool vdCanCreate(int build);

// Layout do vtable a usar, pelo IID que o QueryService aceitou e pelo build (pura):
//  - A3175F2D (22H2 antigo) → Layout22H2 em 22621/22631;
//  - 53F5CA0B → Layout24H2 em 26100+ e Layout22H2 em 22621/22631 (o MScholtes declara o
//    mesmo IID com os dois layouts: VirtualDesktop11.cs e VirtualDesktop11-24H2.cs);
//  - qualquer outro caso → ReadOnly (nenhum slot depois do 9 é chamado).
enum class VdLayout { ReadOnly, Layout22H2, Layout24H2 };
enum class VdIid { Other, Iid53F5, IidA317 };
VdLayout vdLayoutFor(int build, VdIid iid);

// Teto de áreas que o sistema cria (createDesktops nunca passa disso).
constexpr int kMaxVirtualDesktops = 10;

struct DesktopInfo
{
    QString id;   // GUID "{XXXXXXXX-...}" (StringFromGUID2), como WindowInfo.desktopId
    QString name; // vazio = sem nome (o backend usa o número)

    bool operator==(const DesktopInfo &o) const { return id == o.id && name == o.name; }
};

class IVirtualDesktopSystem
{
public:
    using Listener = std::function<void(QList<DesktopInfo> desktops, QString current)>;

    virtual ~IVirtualDesktopSystem() = default;

    // false = API ausente/inválida neste build ou Explorer fora (o backend cai para 1
    // workspace). Barato, na thread principal.
    virtual bool available() = 0;
    // false = criar áreas e mover janelas recusados (build não conferido): só trocar.
    virtual bool canCreate() = 0;
    // Chamado na thread principal: depois de cada trabalho e a cada mudança vista pela
    // thread (registro VirtualDesktops). Indisponível = lista vazia.
    virtual void setListener(Listener listener) = 0;
    // Todos só enfileiram trabalho na thread do sistema; quem chama nunca espera. Cada
    // trabalho termina com uma chamada do listener.
    virtual void requestRefresh() = 0;
    virtual void switchTo(const QString &id) = 0;
    // Cria até haver min(total, kMaxVirtualDesktops) áreas (alvo total, não quantidade:
    // repetir o pedido nunca cria a mais).
    virtual void createDesktops(int total) = 0;
    virtual void moveWindow(quintptr hwnd, const QString &id) = 0;

    static std::unique_ptr<IVirtualDesktopSystem> create();
};

std::unique_ptr<IVirtualDesktopSystem> createWinVirtualDesktopSystem();

// Daqui em diante create() sempre devolve o falso (HyprBackend::setSystemsForTest chama).
void markVirtualDesktopTestProcess();

// Quantas vezes este processo construiu o IVirtualDesktopSystem real (os testes conferem 0).
int realVirtualDesktopSystemsCreated();
