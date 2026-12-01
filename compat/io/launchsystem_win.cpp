// ILaunchSystem real: apps do shell:AppsFolder (técnica copiada de AppSearch::collectApps,
// do v1, sem chamar a classe), abrir pelo launch::openLater, terminal e ações de sessão
// (ExitWindowsEx, InitiateShutdownW, SetSuspendState). Nenhum teste constrói esta classe
// (launchsystem.cpp: TAMASHI2_TESTING/setInstanceForTest → falso).
#include "io/launchsystem.h"

#include "shell/launch.h"

#include <QCoreApplication>
#include <QDir>
#include <QDirIterator>
#include <QTimer>
#include <QFileInfo>
#include <QStandardPaths>
#include <QThread>

#include <atomic>

#include <windows.h>
#include <objbase.h>
#include <powrprof.h>
#include <propsys.h>
#include <shlobj.h>
#include <shobjidl.h>

namespace {

// PKEY_Link_TargetParsingPath e PKEY_AppUserModel_ID, sem depender de INITGUID/propkey.h.
const PROPERTYKEY kLinkTargetParsingPath = {{0xB9B4B3FC, 0x2B51, 0x4A42, {0xB5, 0xD8, 0x32, 0x41, 0x46, 0xAF, 0xCF, 0x25}}, 2};
const PROPERTYKEY kAppUserModelId = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};

// COM nesta thread (a de trabalho) enquanto o objeto vive.
struct ComScope
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~ComScope()
    {
        if (SUCCEEDED(hr))
            CoUninitialize();
    }
};

QString takeString(LPWSTR s)
{
    QString out = s ? QString::fromWCharArray(s) : QString();
    CoTaskMemFree(s);
    return out;
}

QString itemString(IShellItem2 *item, const PROPERTYKEY &key)
{
    LPWSTR s = nullptr;
    if (item && SUCCEEDED(item->GetString(key, &s)))
        return takeString(s);
    return {};
}

QString knownFolder(REFKNOWNFOLDERID id)
{
    PWSTR p = nullptr;
    QString out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)))
        out = QDir::fromNativeSeparators(QString::fromWCharArray(p));
    CoTaskMemFree(p);
    return out;
}

// Itens do shell:AppsFolder. false = a pasta não abriu (cai para os .lnk).
bool appsFolder(QList<AppInfo> &out)
{
    IShellItem *folder = nullptr;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))))
        return false;
    IEnumShellItems *items = nullptr;
    if (FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&items)))) {
        folder->Release();
        return false;
    }
    IShellItem *item = nullptr;
    while (items->Next(1, &item, nullptr) == S_OK) {
        LPWSTR display = nullptr, parsing = nullptr;
        AppInfo a;
        // O id é o nome de análise relativo à pasta (o que shell:AppsFolder\<id> abre):
        // o AUMID ("Pacote!App") ou o caminho com o GUID da pasta conhecida.
        if (SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &parsing)))
            a.id = takeString(parsing);
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &display)))
            a.name = takeString(display);
        QString aumid;
        IShellItem2 *item2 = nullptr;
        if (SUCCEEDED(item->QueryInterface(IID_PPV_ARGS(&item2)))) {
            a.execString = itemString(item2, kLinkTargetParsingPath);
            aumid = itemString(item2, kAppUserModelId);
            item2->Release();
        }
        // Item de pacote sem a propriedade: o próprio id é o AUMID. Atalho comum sem
        // AUMID: a classe vem do exe.
        if (aumid.isEmpty() && a.id.contains(QLatin1Char('!')))
            aumid = a.id;
        a.startupClass = appClassFor(a.execString, aumid);
        // Sempre pelo provedor do shell:AppsFolder: ids sem "!" nem "{" (Discord
        // "com.squirrel.Discord.Discord", jogos da Steam) caíam como nome de tema do
        // Linux no Quickshell.iconPath e ficavam sem ícone.
        a.icon = QStringLiteral("image://appicon/app/")
            + QString::fromLatin1(a.id.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
        if (!a.id.isEmpty())
            out << a;
        item->Release();
    }
    items->Release();
    folder->Release();
    return true;
}

// Plano B: os .lnk do Iniciar (usuário e comum). O id é o caminho do .lnk e o item abre
// o próprio atalho (target), não o shell:AppsFolder.
void startMenuLinks(QList<AppInfo> &out)
{
    for (const QString &root : {knownFolder(FOLDERID_Programs), knownFolder(FOLDERID_CommonPrograms)}) {
        if (root.isEmpty())
            continue;
        QDirIterator it(root, {QStringLiteral("*.lnk")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString lnk = QDir::toNativeSeparators(it.next());
            AppInfo a;
            a.name = QFileInfo(lnk).completeBaseName();
            IShellItem2 *item = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(reinterpret_cast<LPCWSTR>(lnk.utf16()), nullptr,
                                                      IID_PPV_ARGS(&item)))) {
                a.execString = itemString(item, kLinkTargetParsingPath);
                a.startupClass = appClassFor(a.execString, itemString(item, kAppUserModelId));
                item->Release();
            }
            a.id = lnk;
            a.target = lnk;
            a.icon = a.id;
            out << a;
        }
    }
}

class WinLaunchSystem : public ILaunchSystem
{
public:
    QList<AppInfo> enumerateApps() override
    {
        ComScope com;
        QList<AppInfo> out;
        if (!appsFolder(out)) {
            qWarning("launchsystem: shell:AppsFolder não abriu; lendo os atalhos do Iniciar");
            startMenuLinks(out);
        }
        return out;
    }

    void openLater(const QString &file, const QString &args, const QString &dir) override
    {
        // Numa volta posterior do laço (o handler QML que pediu já terminou) e, pelo
        // launch::openLater, numa thread à parte (o ShellExecute pode demorar).
        QTimer::singleShot(0, QCoreApplication::instance(), [file, args, dir] {
            launch::openLater(file, args, dir);
        });
    }

    QStringList startMenuFolders() override
    {
        QStringList out;
        for (const QString &p : {knownFolder(FOLDERID_Programs), knownFolder(FOLDERID_CommonPrograms)})
            if (!p.isEmpty())
                out << p;
        return out;
    }

    QString terminalExecutable() override
    {
        const QString wt = qEnvironmentVariable("LOCALAPPDATA") + QStringLiteral("\\Microsoft\\WindowsApps\\wt.exe");
        // O wt.exe do WindowsApps é um alias de execução (reparse point): exists() vê.
        if (!qEnvironmentVariable("LOCALAPPDATA").isEmpty() && QFileInfo::exists(wt))
            return wt;
        const QString comspec = qEnvironmentVariable("ComSpec");
        return comspec.isEmpty() ? QStringLiteral("cmd.exe") : comspec;
    }

    QString findExecutable(const QString &name) override
    {
        if (QDir::isAbsolutePath(name))
            return QFileInfo::exists(name) ? QDir::toNativeSeparators(name) : QString();
        return QDir::toNativeSeparators(QStandardPaths::findExecutable(name));
    }

    void sessionLater(SessionAction a) override
    {
        // Numa thread à parte: InitiateShutdownW/SetSuspendState podem demorar, e a
        // thread do QML nunca espera por elas.
        // Desligado em teste (TAMASHI2_TESTING) ou com TAMASHI2_SESSION_ACTIONS=0.
        if (!sessionActionsEnabled()) {
            qWarning("ação de sessão %s ignorada (teste ou TAMASHI2_SESSION_ACTIONS=0)",
                     qPrintable(sessionActionName(a)));
            return;
        }
        // Uma de cada vez: com uma ação pendente ou rodando (o SetSuspendState só volta
        // depois de acordar), um segundo pedido é ignorado, nunca enfileirado.
        if (m_sessionBusy.exchange(true)) {
            qWarning("launchsystem: ação de sessão já em andamento; ignorando %s",
                     qPrintable(sessionActionName(a)));
            return;
        }
        // (QThread, não std::thread: o <thread> inclui <process.h>, e o io/process.h do
        // compat o sombreia neste alvo.)
        std::atomic<bool> *busy = &m_sessionBusy;
        QThread *t = QThread::create([a, busy] {
            runSession(a);
            busy->store(false);
        });
        QObject::connect(t, &QThread::finished, t, &QObject::deleteLater);
        t->start();
        // A thread não subiu: sem isso a flag ficaria presa (nenhuma ação nunca mais) e
        // o QThread vazaria. (O deleteLater do finished só roda na thread principal, depois.)
        if (!t->isRunning() && !t->isFinished()) {
            qWarning("launchsystem: a thread da ação de sessão não iniciou");
            delete t;
            m_sessionBusy.store(false);
        }
    }

private:
    // O objeto real vive até o fim do processo (instância global; o teste nunca o cria).
    std::atomic<bool> m_sessionBusy{false};

    static bool enableShutdownPrivilege()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
            return false;
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        bool ok = LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid)
            && AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr)
            && GetLastError() == ERROR_SUCCESS;
        CloseHandle(token);
        return ok;
    }

    static void shutdown(DWORD flags)
    {
        if (!enableShutdownPrivilege())
            qWarning("launchsystem: sem o privilégio de desligar (SE_SHUTDOWN_NAME)");
        const DWORD err = InitiateShutdownW(nullptr, nullptr, 0, flags,
                                            SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_MINOR_OTHER
                                                | SHTDN_REASON_FLAG_PLANNED);
        if (err != ERROR_SUCCESS)
            qWarning("launchsystem: InitiateShutdownW falhou (%lu)", err);
    }

    static void suspend(bool hibernate)
    {
        // SetSuspendState também exige o SE_SHUTDOWN_NAME habilitado no token.
        if (!enableShutdownPrivilege())
            qWarning("launchsystem: sem o privilégio de desligar (SE_SHUTDOWN_NAME)");
        if (!SetSuspendState(hibernate ? TRUE : FALSE, FALSE, FALSE))
            qWarning("launchsystem: SetSuspendState falhou (%lu)", GetLastError());
    }

    static void runSession(SessionAction a)
    {
        switch (a) {
        case SessionAction::Logout:
            if (!ExitWindowsEx(EWX_LOGOFF, SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED))
                qWarning("launchsystem: ExitWindowsEx falhou (%lu)", GetLastError());
            break;
        case SessionAction::PowerOff:
            shutdown(SHUTDOWN_POWEROFF);
            break;
        case SessionAction::Reboot:
            shutdown(SHUTDOWN_RESTART);
            break;
        case SessionAction::Hibernate:
            // Sem hibernação (powercfg /h off): suspende, como o upstream sem hibernar.
            suspend(IsPwrHibernateAllowed() != FALSE);
            break;
        case SessionAction::Suspend:
        case SessionAction::SuspendThenHibernate: // o Windows decide hibernar depois (energia)
            suspend(false);
            break;
        }
    }
};

} // namespace

std::unique_ptr<ILaunchSystem> createWinLaunchSystem()
{
    return std::make_unique<WinLaunchSystem>();
}
