// O Shell.Application (exdisp.h) precisa do OLE inteiro, que o
// WIN32_LEAN_AND_MEAN do projeto tira do windows.h.
#undef WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ole2.h>
#include <exdisp.h>
#include <shellapi.h>
#include <shldisp.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>

#include "launch.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>

#include <thread>

namespace {

template <typename T>
struct Com {
    T *p = nullptr;
    ~Com()
    {
        if (p)
            p->Release();
    }
    T **put() { return &p; }
    T *operator->() const { return p; }
    explicit operator bool() const { return p != nullptr; }
};

struct Variant {
    VARIANT v;
    Variant() { VariantInit(&v); }
    explicit Variant(const QString &s)
    {
        VariantInit(&v);
        if (!s.isEmpty()) {
            v.vt = VT_BSTR;
            v.bstrVal = SysAllocString(reinterpret_cast<const wchar_t *>(s.utf16()));
        }
    }
    explicit Variant(int i)
    {
        VariantInit(&v);
        v.vt = VT_I4;
        v.lVal = i;
    }
    ~Variant() { VariantClear(&v); }
};

// O Shell.Application da área de trabalho do Explorer (que roda sem
// elevação): o ShellExecute dele abre como o usuário comum. É o caminho que
// a Microsoft indica para um processo elevado abrir algo sem elevar.
bool viaExplorer(const QString &file, const QString &args, const QString &dir, const QString &verb)
{
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const char *step = nullptr;
    HRESULT hr = S_OK;
    {
        Com<IShellWindows> windows;
        Com<IDispatch> desktop;
        Com<IServiceProvider> provider;
        Com<IShellBrowser> browser;
        Com<IShellView> view;
        Com<IDispatch> background;
        Com<IShellFolderViewDual> folderView;
        Com<IDispatch> app;
        Com<IShellDispatch2> shell;
        Variant where(CSIDL_DESKTOP), none;
        long hwnd = 0;
        // Anota o primeiro passo que falhar, para o log dizer onde parou.
        const auto ok = [&](const char *name, HRESULT r) {
            if (SUCCEEDED(r))
                return true;
            step = name;
            hr = r;
            return false;
        };
        if (ok("ShellWindows", CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER,
                                                 IID_PPV_ARGS(windows.put())))
            // S_FALSE: o Explorer não tem a área de trabalho (reiniciando).
            && ok("FindWindowSW", [&] {
                   const HRESULT r = windows->FindWindowSW(&where.v, &none.v, SWC_DESKTOP, &hwnd,
                                                           SWFO_NEEDDISPATCH, desktop.put());
                   return r == S_FALSE || (r == S_OK && !desktop) ? E_FAIL : r;
               }())
            && ok("IServiceProvider", desktop->QueryInterface(IID_PPV_ARGS(provider.put())))
            && ok("SID_STopLevelBrowser", provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(browser.put())))
            && ok("QueryActiveShellView", browser->QueryActiveShellView(view.put()))
            && ok("GetItemObject", view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(background.put())))
            && ok("IShellFolderViewDual", background->QueryInterface(IID_PPV_ARGS(folderView.put())))
            && ok("get_Application", folderView->get_Application(app.put()))
            && ok("IShellDispatch2", app->QueryInterface(IID_PPV_ARGS(shell.put())))) {
            BSTR bfile = SysAllocString(reinterpret_cast<const wchar_t *>(file.utf16()));
            Variant vargs(args), vdir(dir), vverb(verb), vshow(SW_SHOWNORMAL);
            ok("ShellExecute", shell->ShellExecute(bfile, vargs.v, vdir.v, vverb.v, vshow.v));
            SysFreeString(bfile);
        }
    }
    if (SUCCEEDED(init))
        CoUninitialize();
    if (step)
        qWarning().nospace() << "launch: Shell.Application do Explorer falhou em " << step << " (HRESULT 0x"
                             << Qt::hex << quint32(hr) << ", CoInitializeEx 0x" << quint32(init) << ")";
    return !step;
}

// Sem argumentos, o explorer.exe repassa o alvo para o Explorer que já roda
// (sem elevação) e sai: abre como o usuário comum mesmo sem o Shell.Application.
bool viaExplorerExe(const QString &file, const QString &args, const QString &verb)
{
    if (!args.isEmpty() || !(verb.isEmpty() || verb == u"open") || !FindWindowW(L"Shell_TrayWnd", nullptr))
        return false;
    wchar_t windir[MAX_PATH];
    if (!GetWindowsDirectoryW(windir, MAX_PATH))
        return false;
    const std::wstring exe = std::wstring(windir) + L"\\explorer.exe";
    std::wstring cmd = L"\"" + exe + L"\" \"" + file.toStdWString() + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        qWarning() << "launch: explorer.exe não subiu, erro" << GetLastError();
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// "shell:AppsFolder\<Pacote!App>" de app empacotado (Store): o ShellExecute desse alvo
// depende do Explorer e falha com o takeover; o IApplicationActivationManager não
// (testado em 24/11: Ferramenta de Captura abre sem o Explorer). Devolve false se não é
// alvo de pacote ou se a ativação falhou (aí segue o caminho normal).
bool activatePackagedApp(const QString &file, const QString &args)
{
    static const QString prefix = QStringLiteral("shell:AppsFolder\\");
    if (!file.startsWith(prefix, Qt::CaseInsensitive))
        return false;
    const QString aumid = file.mid(prefix.size());
    if (!aumid.contains(u'!') || aumid.contains(u'\\'))
        return false;
    IApplicationActivationManager *mgr = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER,
                                  IID_PPV_ARGS(&mgr));
    if (FAILED(hr) || !mgr) {
        qWarning() << "launch: ApplicationActivationManager indisponível" << Qt::hex << quint32(hr);
        return false;
    }
    CoAllowSetForegroundWindow(mgr, nullptr); // sem isso o app abre atrás
    DWORD pid = 0;
    hr = mgr->ActivateApplication(reinterpret_cast<LPCWSTR>(aumid.utf16()),
                                  args.isEmpty() ? nullptr : reinterpret_cast<LPCWSTR>(args.utf16()), AO_NONE,
                                  &pid);
    mgr->Release();
    if (FAILED(hr)) {
        qWarning() << "launch: ActivateApplication falhou para" << aumid << Qt::hex << quint32(hr);
        return false;
    }
    return true;
}

bool direct(const QString &file, const QString &args, const QString &dir, const QString &verb)
{
    const std::wstring f = file.toStdWString(), a = args.toStdWString(), d = dir.toStdWString(), v = verb.toStdWString();
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, v.empty() ? L"open" : v.c_str(), f.c_str(),
                                                   a.empty() ? nullptr : a.c_str(), d.empty() ? nullptr : d.c_str(),
                                                   SW_SHOWNORMAL)) > 32;
}

} // namespace

namespace launch {

bool isElevated()
{
    static const bool elevated = [] {
        HANDLE token = nullptr;
        TOKEN_ELEVATION e{};
        DWORD size = 0;
        const bool yes = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)
                         && GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size) && e.TokenIsElevated;
        if (token)
            CloseHandle(token);
        return yes;
    }();
    return elevated;
}

bool shellExecute(const QString &file, const QString &args, const QString &dir, const QString &verb)
{
    if (!isElevated() || verb == u"runas")
        return direct(file, args, dir, verb);
    if (viaExplorer(file, args, dir, verb) || viaExplorerExe(file, args, verb))
        return true;
    // Sem o Explorer (reiniciando) ou com argumentos: abre assim mesmo, já elevado.
    qWarning() << "launch: o Explorer não abriu" << file << "- abrindo como administrador";
    return direct(file, args, dir, verb);
}

void openLater(const QString &file, const QString &args, const QString &dir, const QString &verb)
{
    // Numa thread só dela: o ShellExecute (e a chamada COM ao Explorer) pode
    // levar segundos com o Explorer ou o app ocupados, e na thread da tela
    // a ilha congelava junto (só saía pelo Gerenciador de Tarefas).
    // O app aberto pode vir para a frente (o Tamashi nem sempre é a janela em primeiro
    // plano quando um atalho dispara; sem isso a captura de tela abria escondida).
    AllowSetForegroundWindow(ASFW_ANY);
    std::thread([file, args, dir, verb] {
        const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        const bool packaged = (verb.isEmpty() || verb == u"open") && activatePackagedApp(file, args);
        if (!packaged && !shellExecute(file, args, dir, verb))
            qWarning() << "launch: não abriu" << file;
        if (SUCCEEDED(init))
            CoUninitialize();
    }).detach();
}

void allowMessages(void *hwnd, std::initializer_list<unsigned> messages)
{
    for (const unsigned msg : messages)
        ChangeWindowMessageFilterEx(static_cast<HWND>(hwnd), msg, MSGFLT_ALLOW, nullptr);
}

void UrlOpener::open(const QUrl &url)
{
    openLater(url.isLocalFile() ? QDir::toNativeSeparators(url.toLocalFile()) : url.toString(QUrl::FullyEncoded));
}

void installUrlHandlers()
{
    if (!isElevated())
        return;
    static UrlOpener opener;
    for (const char *scheme : {"http", "https", "file", "mailto", "ms-settings", "ms-availablenetworks",
                               "ms-settings-connectabledevices", "steam", "tamashi"})
        QDesktopServices::setUrlHandler(QString::fromLatin1(scheme), &opener, "open");
}

} // namespace launch
