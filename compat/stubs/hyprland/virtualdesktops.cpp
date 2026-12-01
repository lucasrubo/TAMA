// Função pura vdApiForBuild e a escolha real/falso do IVirtualDesktopSystem.
#include "virtualdesktops.h"
#include "virtualdesktops_fake.h"

#include "v2/system.h"

#include <atomic>

VdApi vdApiForBuild(int build)
{
    if (build < 22621)
        return VdApi::None;
    if (build < 26100)
        return VdApi::Win11_22H2;
    return VdApi::Win11_24H2;
}

// 26100 em diante: layout do 24H2 (slot 11 = CreateDesktop). Conferido de verdade no
// 26300 em 25/11/2026, com o Explorer vivo: o QueryService aceita o 53F5 (o A317 não), e
// CreateDesktop no slot 11 + RemoveDesktop no slot 13 levaram a contagem de 1 a 2 e de volta a 1.
bool vdCanCreate(int build)
{
    return build == 22621 || build == 22631 || build >= 26100;
}

VdLayout vdLayoutFor(int build, VdIid iid)
{
    if (!vdCanCreate(build) || iid == VdIid::Other)
        return VdLayout::ReadOnly;
    if (build >= 26100)
        return iid == VdIid::Iid53F5 ? VdLayout::Layout24H2 : VdLayout::ReadOnly;
    return VdLayout::Layout22H2; // 22621/22631, com qualquer um dos dois IIDs
}

namespace {

std::atomic<int> g_realCreated{0};
std::atomic<bool> g_testProcess{false};

// Mesma regra do IWindowSystem/ILaunchSystem: processo de teste ou sistema falso nunca
// recebe o real (ele mexeria nas áreas de trabalho do usuário).
bool mustBeFake()
{
    return g_testProcess.load() || v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

} // namespace

void markVirtualDesktopTestProcess()
{
    g_testProcess = true;
}

int realVirtualDesktopSystemsCreated()
{
    return g_realCreated.load();
}

std::unique_ptr<IVirtualDesktopSystem> IVirtualDesktopSystem::create()
{
    if (!mustBeFake()) {
        ++g_realCreated;
        qInfo("[Hyprland] usando o IVirtualDesktopSystem real");
        return createWinVirtualDesktopSystem();
    }
    static std::atomic<bool> warned{false};
    if (!v2::sys::usingFakeSystem() && qEnvironmentVariableIsSet("TAMASHI2_TESTING") && !warned.exchange(true))
        qWarning("[Hyprland] IVirtualDesktopSystem: usando FAKE porque TAMASHI2_TESTING está definido");
    auto fake = std::make_unique<FakeVirtualDesktopSystem>();
    const int n = qMax(0, qEnvironmentVariableIntValue("TAMASHI2_FAKE_DESKTOPS"));
    fake->isAvailable = n > 0;
    fake->desktops = FakeVirtualDesktopSystem::makeDesktops(n);
    if (n > 0)
        fake->current = fake->desktops.first().id;
    return fake;
}
