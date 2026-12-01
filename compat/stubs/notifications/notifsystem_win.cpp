// INotificationSystem real: UserNotificationListener numa thread MTA, lido a cada 400 ms
// (o NotificationChanged não chega a app sem pacote). Leitura, remoção e clique vêm do v1
// (src/notifications/notifications.cpp), sem a Config nem o som do v1.
//
// Faixas (banners) do Windows: com o acesso liberado, desliga "Mostrar faixas de notificação"
// de cada app (HKCU\...\Notifications\Settings\<AUMID>, valor ShowBanner = 0, o mesmo das
// Configurações): o toast continua indo à Central, de onde o Tamashi lê e mostra o próprio
// popup. O que mudou fica em <stateDir>/notif-banners.json e volta ao fechar; se o processo
// caiu, volta no próximo start antes de desligar de novo.
#include "notifsystem.h"
#include "v2/paths.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>
#include <QSaveFile>
#include <QUrl>
#include <QXmlStreamReader>

#include <windows.h>
#include <notificationactivationcallback.h>
#include <shellapi.h>
#include <shlobj.h>
#include <winsqlite/winsqlite3.h>

#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <winrt/Windows.UI.Notifications.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace wun = winrt::Windows::UI::Notifications;
namespace wunm = winrt::Windows::UI::Notifications::Management;

namespace {

QString accessName(wunm::UserNotificationListenerAccessStatus status)
{
    switch (status) {
    case wunm::UserNotificationListenerAccessStatus::Allowed: return QStringLiteral("allowed");
    case wunm::UserNotificationListenerAccessStatus::Denied: return QStringLiteral("denied");
    default: return QStringLiteral("unknown");
    }
}

QString wpnDatabase()
{
    return QString::fromLocal8Bit(qgetenv("LOCALAPPDATA")) + QStringLiteral("/Microsoft/Windows/Notifications/wpndatabase.db");
}

// O clique de um toast, lido do XML dele no banco da Central (o listener não entrega o launch).
struct ToastClick
{
    QString link; // activationType="protocol": link de verdade
    QString args; // os outros: o launch, que vai para o ativador COM do app
};

ToastClick toastClick(uint id, const QString &aumid, qint64 timeMs)
{
    if (aumid.isEmpty())
        return {};
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(wpnDatabase().toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return {};
    }
    sqlite3_busy_timeout(db, 200);
    const qint64 fileTime = (timeMs + 11644473600000LL) * 10000LL; // FILETIME
    const char *sql =
        "SELECT n.Payload FROM Notification n JOIN NotificationHandler h ON h.RecordId = n.HandlerId "
        "WHERE h.PrimaryId = ?1 COLLATE NOCASE AND n.Type = 'toast' "
        "ORDER BY (n.Id = ?2) DESC, abs(n.ArrivalTime - ?3) LIMIT 1";
    QByteArray payload;
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK) {
        const QByteArray app = aumid.toUtf8();
        sqlite3_bind_text(stmt, 1, app.constData(), int(app.size()), SQLITE_TRANSIENT);
        sqlite3_bind_int64(stmt, 2, id);
        sqlite3_bind_int64(stmt, 3, fileTime);
        if (sqlite3_step(stmt) == SQLITE_ROW)
            payload = QByteArray(static_cast<const char *>(sqlite3_column_blob(stmt, 0)), sqlite3_column_bytes(stmt, 0));
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);

    QXmlStreamReader xml(payload);
    while (xml.readNextStartElement()) {
        if (xml.name() != u"toast")
            break;
        const auto attrs = xml.attributes();
        const QString launch = attrs.value(u"launch").toString();
        if (attrs.value(u"activationType") != u"protocol")
            return {{}, launch};
        // Só link de verdade: nada de caminho de arquivo, que o ShellExecute executaria.
        const QUrl url(launch.trimmed());
        if (!url.isValid() || url.scheme().size() < 2 || url.isLocalFile())
            return {};
        return {launch.trimmed(), {}};
    }
    return {};
}

// Tag e grupo de um toast (o histórico do Windows remove por eles); vazios se não achar.
QPair<QString, QString> toastTagGroup(uint id)
{
    sqlite3 *db = nullptr;
    if (sqlite3_open_v2(wpnDatabase().toUtf8().constData(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return {};
    }
    sqlite3_busy_timeout(db, 200);
    QPair<QString, QString> out;
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, "SELECT Tag, \"Group\" FROM Notification WHERE Id = ?1", -1, &stmt, nullptr) == SQLITE_OK) {
        sqlite3_bind_int64(stmt, 1, id);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const auto text = [&](int col) {
                const auto *p = sqlite3_column_text(stmt, col);
                return p ? QString::fromUtf8(reinterpret_cast<const char *>(p)) : QString();
            };
            out = {text(0), text(1)};
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    return out;
}

bool inAppsFolder(const QString &aumid)
{
    IShellItem *item = nullptr;
    if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, reinterpret_cast<LPCWSTR>(aumid.utf16()),
                                         IID_PPV_ARGS(&item))))
        return false;
    item->Release();
    return true;
}

// Ativador COM do app para toasts (HKCU\Software\Classes\AppUserModelId\<AUMID>\CustomActivator).
bool callActivator(const QString &aumid, const QString &args)
{
    const std::wstring key = (QStringLiteral("Software\\Classes\\AppUserModelId\\") + aumid).toStdWString();
    wchar_t text[64] = {};
    DWORD size = sizeof(text);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"CustomActivator", RRF_RT_REG_SZ, nullptr, text, &size)
        != ERROR_SUCCESS)
        return false;
    CLSID clsid;
    if (FAILED(CLSIDFromString(text, &clsid)))
        return false;
    INotificationActivationCallback *callback = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&callback))))
        return false;
    const bool ok = SUCCEEDED(callback->Activate(reinterpret_cast<LPCWSTR>(aumid.utf16()),
                                                 reinterpret_cast<LPCWSTR>(args.utf16()), nullptr, 0));
    callback->Release();
    return ok;
}

bool shellOpen(const QString &target)
{
    const auto r = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", reinterpret_cast<LPCWSTR>(target.utf16()),
                                                           nullptr, nullptr, SW_SHOWNORMAL));
    return r > 32;
}

WinNotification readNotification(const wun::UserNotification &n)
{
    WinNotification item;
    item.id = n.Id();
    try {
        const auto info = n.AppInfo();
        item.aumid = QString::fromStdWString(std::wstring(info.AppUserModelId()));
        item.app = QString::fromStdWString(std::wstring(info.DisplayInfo().DisplayName()));
    } catch (...) {
        // Alguns remetentes (apps de sistema) não expõem AppInfo.
    }
    item.timeMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                      winrt::clock::to_sys(n.CreationTime()).time_since_epoch()).count();
    try {
        const auto binding = n.Notification().Visual().GetBinding(wun::KnownNotificationBindings::ToastGeneric());
        if (binding) {
            QStringList texts;
            for (const auto &t : binding.GetTextElements())
                texts << QString::fromStdWString(std::wstring(t.Text())).trimmed();
            texts.removeAll(QString());
            item.title = texts.value(0);
            item.body = texts.mid(1).join(u'\n');
        }
    } catch (...) {
    }
    return item;
}

// --- Faixas do Windows -------------------------------------------------------------------------

constexpr wchar_t kSettingsKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Notifications\\Settings";

std::wstring settingsKeyFor(const QString &aumid)
{
    return std::wstring(kSettingsKey) + L"\\" + aumid.toStdWString();
}

// Só na thread do WinRT. ledger: aumid -> valor anterior de ShowBanner (-1 = não existia).
class BannerGuard
{
public:
    BannerGuard() : m_path(QDir(v2::stateDir()).filePath(QStringLiteral("notif-banners.json")))
    {
        restore(); // sobra de uma execução que caiu
    }

    void suppressAll()
    {
        HKEY root = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_READ, &root) != ERROR_SUCCESS)
            return;
        wchar_t name[512];
        for (DWORD i = 0;; ++i) {
            DWORD len = DWORD(std::size(name));
            if (RegEnumKeyExW(root, i, name, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            suppress(QString::fromWCharArray(name, int(len)));
        }
        RegCloseKey(root);
    }

    void suppress(const QString &aumid)
    {
        if (aumid.isEmpty() || m_seen.contains(aumid))
            return;
        m_seen.insert(aumid);
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, settingsKeyFor(aumid).c_str(), 0, nullptr, 0,
                            KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS)
            return;
        DWORD value = 0, size = sizeof(value), type = 0;
        const bool had = RegQueryValueExW(key, L"ShowBanner", nullptr, &type, reinterpret_cast<BYTE *>(&value), &size)
                             == ERROR_SUCCESS && type == REG_DWORD;
        if (!had || value != 0) {
            // Anota antes de mudar: se cair entre os dois, o restore só repõe o mesmo valor.
            m_ledger.insert(aumid, had ? qint64(value) : -1);
            save();
            const DWORD off = 0;
            RegSetValueExW(key, L"ShowBanner", 0, REG_DWORD, reinterpret_cast<const BYTE *>(&off), sizeof(off));
        }
        RegCloseKey(key);
    }

    // Devolve o que o ledger (memória ou disco) mudou e apaga o arquivo.
    void restore()
    {
        if (m_ledger.isEmpty()) {
            QFile f(m_path);
            if (f.open(QIODevice::ReadOnly))
                m_ledger = QJsonDocument::fromJson(f.readAll()).object().toVariantHash();
        }
        for (auto it = m_ledger.cbegin(); it != m_ledger.cend(); ++it) {
            const std::wstring sub = settingsKeyFor(it.key());
            const qint64 prev = it.value().toLongLong();
            if (prev < 0) {
                RegDeleteKeyValueW(HKEY_CURRENT_USER, sub.c_str(), L"ShowBanner");
            } else {
                const DWORD v = DWORD(prev);
                RegSetKeyValueW(HKEY_CURRENT_USER, sub.c_str(), L"ShowBanner", REG_DWORD, &v, sizeof(v));
            }
        }
        m_ledger.clear();
        m_seen.clear();
        QFile::remove(m_path);
    }

private:
    void save()
    {
        QDir().mkpath(QFileInfo(m_path).absolutePath());
        QSaveFile f(m_path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(QJsonDocument(QJsonObject::fromVariantHash(m_ledger)).toJson(QJsonDocument::Compact));
            f.commit();
        }
    }

    QString m_path;
    QVariantHash m_ledger;
    QSet<QString> m_seen;
};

class WinNotificationSystem : public INotificationSystem
{
public:
    WinNotificationSystem()
        : m_ctx(new QObject)
    {
        m_thread = std::thread([this] { run(); });
    }

    ~WinNotificationSystem() override
    {
        {
            std::lock_guard lock(m_lock);
            m_stop = true;
        }
        m_wake.notify_all();
        if (m_thread.joinable())
            m_thread.join();
        delete m_ctx;
    }

    void setListener(Listener listener) override
    {
        std::lock_guard lock(m_lock);
        m_listener = std::move(listener);
    }

    void remove(uint id, const QString &aumid) override
    {
        {
            std::lock_guard lock(m_lock);
            m_remove.emplace_back(id, aumid);
        }
        m_wake.notify_all();
    }

    void open(const WinNotification &n) override
    {
        // Thread própria: abrir o app pode levar segundos e o ShellExecute roda laço de mensagens.
        std::thread([n] {
            if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE)))
                return;
            const ToastClick click = toastClick(n.id, n.aumid, n.timeMs);
            bool done = false;
            if (!click.link.isEmpty())
                done = shellOpen(click.link);
            else if (!n.aumid.isEmpty() && inAppsFolder(n.aumid))
                done = shellOpen(QStringLiteral("shell:AppsFolder\\") + n.aumid);
            else if (!n.aumid.isEmpty())
                done = callActivator(n.aumid, click.args);
            if (!done)
                qWarning().noquote() << "[Notifs] não deu para abrir o app" << n.aumid;
            CoUninitialize();
        }).detach();
    }

private:
    void run()
    {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        {
            BannerGuard banners;
            loop(banners);
            banners.restore();
        }
        winrt::uninit_apartment();
    }

    void loop(BannerGuard &banners)
    {
        wunm::UserNotificationListener listener{nullptr};
        try {
            listener = wunm::UserNotificationListener::Current();
            if (listener.GetAccessStatus() == wunm::UserNotificationListenerAccessStatus::Unspecified)
                listener.RequestAccessAsync().get();
        } catch (...) {
            listener = nullptr;
        }

        bool suppressed = false;
        std::unique_lock lock(m_lock);
        while (!m_stop) {
            const auto remove = std::exchange(m_remove, {});
            lock.unlock();

            NotifSnapshot snap;
            bool readOk = true;
            if (listener) {
                for (const auto &[id, app] : remove) {
                    try {
                        listener.RemoveNotification(id);
                    } catch (...) {
                    }
                    // O listener, num app fora da Store, aceita e não tira nada da Central; o
                    // histórico do app tira de verdade.
                    const auto [tag, group] = toastTagGroup(id);
                    if (app.isEmpty() || tag.isEmpty())
                        continue;
                    try {
                        wun::ToastNotificationManager::History().Remove(winrt::hstring(tag.toStdWString()),
                            winrt::hstring(group.toStdWString()), winrt::hstring(app.toStdWString()));
                    } catch (...) {
                    }
                }
                try {
                    const auto status = listener.GetAccessStatus();
                    snap.access = accessName(status);
                    if (status == wunm::UserNotificationListenerAccessStatus::Allowed) {
                        for (const auto &n : listener.GetNotificationsAsync(wun::NotificationKinds::Toast).get())
                            snap.items << readNotification(n);
                    }
                } catch (...) {
                    // Leitura isolada falhou: não aplica (lista vazia faria tudo voltar como novo).
                    readOk = false;
                }
            }
            if (readOk && snap.access == u"allowed") {
                // Só com o acesso liberado: sem ele o Tamashi não mostraria nada no lugar.
                if (!suppressed) {
                    banners.suppressAll();
                    suppressed = true;
                }
                for (const auto &n : std::as_const(snap.items))
                    banners.suppress(n.aumid);
            } else if (readOk && suppressed) {
                banners.restore();
                suppressed = false;
            }
            std::sort(snap.items.begin(), snap.items.end(),
                      [](const WinNotification &a, const WinNotification &b) { return a.timeMs > b.timeMs; });
            if (snap.items.size() > kMaxNotifications)
                snap.items.resize(kMaxNotifications);

            lock.lock();
            if (readOk && m_listener) {
                Listener l = m_listener;
                QMetaObject::invokeMethod(m_ctx, [l, snap] { l(snap); }, Qt::QueuedConnection);
            }
            m_wake.wait_for(lock, std::chrono::milliseconds(400), [this] { return m_stop || !m_remove.empty(); });
        }
    }

    QObject *m_ctx; // vive na thread principal; morre antes dos pendentes dispararem
    std::thread m_thread;
    std::mutex m_lock;
    std::condition_variable m_wake;
    bool m_stop = false;
    Listener m_listener;
    std::vector<std::pair<uint, QString>> m_remove;
};

} // namespace

std::unique_ptr<INotificationSystem> createWinNotificationSystem()
{
    return std::make_unique<WinNotificationSystem>();
}
