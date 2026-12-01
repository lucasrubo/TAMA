#pragma once

// Declarações da API COM interna de áreas de trabalho virtuais do Explorer (não
// documentada), por versão do Windows. Só virtualdesktops_win.cpp inclui isto.
//
// Fonte: MScholtes/VirtualDesktop (https://github.com/MScholtes/VirtualDesktop), branch
// master, arquivos VirtualDesktop11.cs (Windows 11 22H2/23H2, builds 22621/22631) e
// VirtualDesktop11-24H2.cs (Windows 11 24H2, build 26100), lidos em 2026-11-19 (interfaces
// ComImport/InterfaceIsIUnknown; métodos sem PreserveSig viram HRESULT com o retorno como
// último parâmetro de saída). IApplicationViewCollection segue a forma C++ usual
// (HRESULT + saída), como nos acessórios C++ da comunidade.
//
// Atenção: o VirtualDesktop11.cs atual (22621/22631 com as atualizações de 2024) usa o MESMO
// IID 53F5CA0B do 24H2, mas sem SwitchDesktopAndMoveForegroundView (CreateDesktop no slot
// 10); o IID antigo do 22H2 (A3175F2D, versões anteriores do mesmo arquivo) também é tentado.
// Como o IID sozinho não distingue os dois layouts nessas fontes, o layout vem do par
// (IID aceito, build) e só para os builds conferidos à mão (vdLayoutFor/vdCanCreate:
// 22621, 22631, 26100). Em qualquer outro build só os slots 3..9 são chamados (leitura e
// SwitchDesktop); CreateDesktop e MoveViewToDesktop são recusados. O real ainda confere a
// contagem depois de criar. O build 26300 (26H2) usa o layout do 24H2 até
// prova em contrário: o uso real só acontece depois da validação em tempo de execução
// (QueryService ok e GetCount igual ao número de VirtualDesktopIDs do registro); qualquer
// falha = API indisponível (1 workspace), nunca uma chamada num vtable errado.
//
// Só os slots usados aqui são declarados com tipo; os demais ficam como marcadores para
// manter a posição do vtable.

#include <windows.h>
#include <objbase.h>
#include <objectarray.h>
#include <servprov.h>

namespace vdcom {

// CLSID_ImmersiveShell (o provedor de serviços do Explorer).
inline constexpr CLSID CLSID_ImmersiveShell = {
    0xC2F03A33, 0x21F5, 0x47FA, {0xB4, 0xBB, 0x15, 0x63, 0x62, 0xA2, 0xF2, 0x39}};
// SID do IVirtualDesktopManagerInternal no QueryService.
inline constexpr GUID CLSID_VirtualDesktopManagerInternal = {
    0xC5E0CDCA, 0x7B6E, 0x41B2, {0x9F, 0xC4, 0xD9, 0x39, 0x75, 0xCC, 0x46, 0x7B}};

// IApplicationViewCollection: igual no 22H2 e no 24H2.
inline constexpr IID IID_IApplicationViewCollection = {
    0x1841C6D7, 0x4F9D, 0x42C0, {0xAF, 0x41, 0x87, 0x47, 0x53, 0x8F, 0x10, 0xE5}};

// IVirtualDesktop: 3F07F4BE-B107-441A-AF0F-39D82529072C no 22H2 (22621.2215+) e no 24H2.
inline constexpr IID IID_IVirtualDesktop = {
    0x3F07F4BE, 0xB107, 0x441A, {0xAF, 0x0F, 0x39, 0xD8, 0x25, 0x29, 0x07, 0x2C}};

// IVirtualDesktopManagerInternal:
//  - 53F5CA0B-158F-4124-900C-057158060B27: 24H2 (VirtualDesktop11-24H2.cs) e 22H2/23H2
//    atualizados (VirtualDesktop11.cs atual), layouts diferentes (ver acima);
//  - A3175F2D-239C-4BD2-8AA0-EEBA8B0B138E: 22H2/23H2 antes das atualizações de 2024
//    (layout do 22H2).
inline constexpr IID IID_IVirtualDesktopManagerInternal_53F5 = {
    0x53F5CA0B, 0x158F, 0x4124, {0x90, 0x0C, 0x05, 0x71, 0x58, 0x06, 0x0B, 0x27}};
inline constexpr IID IID_IVirtualDesktopManagerInternal_A317 = {
    0xA3175F2D, 0x239C, 0x4BD2, {0x8A, 0xA0, 0xEE, 0xBA, 0x8B, 0x0B, 0x13, 0x8E}};

// IApplicationView: só passado adiante (opaco).
using IApplicationView = IUnknown;

struct IVirtualDesktop : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE IsViewVisible(IApplicationView *view, BOOL *visible) = 0; // 3
    virtual HRESULT STDMETHODCALLTYPE GetId(GUID *id) = 0;                                       // 4
    // 5 GetName (HSTRING), 6 GetWallpaperPath, 7 IsRemote: não usados (o nome vem do registro).
};

struct IApplicationViewCollection : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetViews(IObjectArray **array) = 0;                          // 3
    virtual HRESULT STDMETHODCALLTYPE GetViewsByZOrder(IObjectArray **array) = 0;                  // 4
    virtual HRESULT STDMETHODCALLTYPE GetViewsByAppUserModelId(LPCWSTR id, IObjectArray **array) = 0; // 5
    virtual HRESULT STDMETHODCALLTYPE GetViewForHwnd(HWND hwnd, IApplicationView **view) = 0;     // 6
    // 7.. GetViewForApplication, GetViewForAppUserModelId, GetViewInFocus, ...: não usados.
};

// Slots 3..9 iguais nas duas versões; o 24H2 insere SwitchDesktopAndMoveForegroundView no
// slot 10, empurrando CreateDesktop para o 11.
struct IVirtualDesktopManagerInternalCommon : public IUnknown
{
    virtual HRESULT STDMETHODCALLTYPE GetCount(int *count) = 0;                                          // 3
    virtual HRESULT STDMETHODCALLTYPE MoveViewToDesktop(IApplicationView *view, IVirtualDesktop *d) = 0; // 4
    virtual HRESULT STDMETHODCALLTYPE CanViewMoveDesktops(IApplicationView *view, BOOL *can) = 0;       // 5
    virtual HRESULT STDMETHODCALLTYPE GetCurrentDesktop(IVirtualDesktop **desktop) = 0;                 // 6
    virtual HRESULT STDMETHODCALLTYPE GetDesktops(IObjectArray **desktops) = 0;                         // 7
    virtual HRESULT STDMETHODCALLTYPE GetAdjacentDesktop(IVirtualDesktop *from, int direction,
                                                         IVirtualDesktop **desktop) = 0;                 // 8
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktop(IVirtualDesktop *desktop) = 0;                      // 9
};

struct IVirtualDesktopManagerInternal_22H2 : public IVirtualDesktopManagerInternalCommon
{
    virtual HRESULT STDMETHODCALLTYPE CreateDesktop(IVirtualDesktop **desktop) = 0; // 10
};

struct IVirtualDesktopManagerInternal_24H2 : public IVirtualDesktopManagerInternalCommon
{
    virtual HRESULT STDMETHODCALLTYPE SwitchDesktopAndMoveForegroundView(IVirtualDesktop *desktop) = 0; // 10
    virtual HRESULT STDMETHODCALLTYPE CreateDesktop(IVirtualDesktop **desktop) = 0;                      // 11
};

} // namespace vdcom
