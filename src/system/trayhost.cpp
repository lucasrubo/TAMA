#include "trayhost.h"
#include "shell/launch.h"
#include "windows/appwindows.h"
#include "config/config.h"
#include "shell/taskbar.h"

#include <QDebug>
#include <QFileInfo>
#include <QJSEngine>
#include <QUuid>

#include <shellapi.h>

namespace {

constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";
constexpr DWORD kTraySignature = 0x34753423;

// Formato que o Shell_NotifyIcon manda no WM_COPYDATA (dwData = 1). Os
// handles vêm em 32 bits para valer entre processos de 32 e 64 bits.
#pragma pack(push, 1)
struct NotifyIconData32 {
    DWORD cbSize;
    DWORD hWnd;
    UINT uID;
    UINT uFlags;
    UINT uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    UINT uVersion; // união com uTimeout
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct ShellTrayData {
    DWORD dwSignature;
    DWORD dwMessage; // NIM_*
    NotifyIconData32 nid;
};
// Shell_NotifyIconGetRect (dwData = 3): onde o ícone está na tela.
struct NotifyIconIdentifier {
    DWORD dwMagic;
    DWORD dwMessage; // 1 = canto superior esquerdo, 2 = inferior direito
    DWORD cbSize;
    DWORD dwPadding;
    DWORD hWnd;
    UINT uID;
    GUID guidItem;
};
#pragma pack(pop)

LRESULT CALLBACK trayProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (msg == taskbarCreated) {
        if (auto *self = TrayHost::instance())
            QMetaObject::invokeMethod(self, &TrayHost::onTaskbarCreated, Qt::QueuedConnection);
        return 0;
    }
    if (msg == WM_COPYDATA) {
        if (auto *self = TrayHost::instance())
            return self->handleCopyData(reinterpret_cast<HWND>(wp), reinterpret_cast<const COPYDATASTRUCT *>(lp));
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

QString keyFor(HWND owner, UINT uid, const GUID *guid)
{
    if (guid && !QUuid(*guid).isNull())
        return QUuid(*guid).toString(QUuid::WithoutBraces);
    return QStringLiteral("%1:%2").arg(reinterpret_cast<quintptr>(owner)).arg(uid);
}

// Repassa o WM_COPYDATA para a barra do Explorer e devolve a resposta dela.
LRESULT forwardToExplorer(HWND from, const COPYDATASTRUCT *cds)
{
    const HWND explorer = taskbar::explorerTray();
    if (!explorer)
        return 0;
    DWORD_PTR result = 0;
    SendMessageTimeoutW(explorer, WM_COPYDATA, reinterpret_cast<WPARAM>(from), reinterpret_cast<LPARAM>(cds),
                        SMTO_ABORTIFHUNG, 1000, &result);
    return static_cast<LRESULT>(result);
}

} // namespace

TrayHost *TrayHost::s_instance = nullptr;

TrayHost::TrayHost(QObject *parent)
    : QAbstractListModel(parent)
{
    s_instance = this;

    WNDCLASSW wc{};
    wc.lpfnWndProc = trayProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kTrayClass;
    RegisterClassW(&wc);
    m_window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kTrayClass, L"", WS_POPUP,
                               0, 0, 0, 0, nullptr, nullptr, wc.hInstance, nullptr);
    // Os ícones chegam dos apps (comuns) por WM_COPYDATA.
    launch::allowMessages(m_window, {WM_COPYDATA, RegisterWindowMessageW(L"TaskbarCreated")});
    m_explorerTray = taskbar::explorerTray();
    raiseAboveExplorer();
    taskbar::setTrayYield([this](bool yield) {
        if (yield)
            SetWindowPos(m_window, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        else
            raiseAboveExplorer();
    });

    // Os apps reenviam os ícones quando a "barra é recriada".
    QTimer::singleShot(400, this, [] {
        SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    });

    // A janela do Explorer volta para cima de vez em quando; e apps que caem
    // não removem o ícone.
    m_maintenance.setInterval(3000);
    connect(&m_maintenance, &QTimer::timeout, this, [this] {
        raiseAboveExplorer();
        pruneDeadOwners();
    });
    m_maintenance.start();

    m_menuWatch.setInterval(120);
    connect(&m_menuWatch, &QTimer::timeout, this, [this] {
        const HWND menu = FindWindowW(L"#32768", nullptr);
        const bool visible = menu && IsWindowVisible(menu);
        m_menuSeen = m_menuSeen || visible;
        ++m_menuWatchTicks;
        // Fechou, ou nunca abriu em ~2 s (app sem menu).
        if ((m_menuSeen && !visible) || (!m_menuSeen && m_menuWatchTicks > 16)) {
            m_menuWatch.stop();
            m_menuOpen = false;
            emit menuOpenChanged();
        }
    });
}

TrayHost::~TrayHost()
{
    taskbar::setTrayYield({});
    if (m_window)
        DestroyWindow(m_window);
    if (s_instance == this)
        s_instance = nullptr;
}

TrayHost *TrayHost::create(QQmlEngine *, QJSEngine *)
{
    QJSEngine::setObjectOwnership(s_instance, QJSEngine::CppOwnership);
    return s_instance;
}

void TrayHost::onTaskbarCreated()
{
    // O nosso próprio aviso (no começo e logo abaixo) também chega aqui: só
    // age se a barra do Explorer é outra janela.
    const HWND tray = taskbar::explorerTray();
    if (!tray || tray == m_explorerTray)
        return;
    const bool first = m_explorerTray == nullptr;
    m_explorerTray = tray;
    if (first)
        return;
    // Explorer reiniciou: a barra nova nasce na frente da nossa, e os apps
    // reenviaram os ícones só para ela. Volta para a frente e pede de novo.
    raiseAboveExplorer();
    QTimer::singleShot(1500, this, [] {
        SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    });
}

void TrayHost::raiseAboveExplorer()
{
    // FindWindow devolve a primeira na ordem Z: a nossa precisa vir antes.
    SetWindowPos(m_window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

LRESULT TrayHost::handleCopyData(HWND from, const COPYDATASTRUCT *cds)
{
    if (!cds)
        return 0;

    if (cds->dwData == 1 && cds->cbData >= sizeof(DWORD) * 2 + sizeof(DWORD) * 2) {
        const auto *data = static_cast<const ShellTrayData *>(cds->lpData);
        if (data->dwSignature == kTraySignature) {
            const DWORD nidSize = cds->cbData - sizeof(DWORD) * 2;
            const bool ok = handleNotify(data->dwMessage, &data->nid, nidSize);
            forwardToExplorer(from, cds);
            return ok;
        }
    }

    if (cds->dwData == 3 && cds->cbData >= sizeof(NotifyIconIdentifier)) {
        // O app quer saber onde está o ícone (para posicionar uma janela):
        // o mais perto que temos é o cursor, que está sobre a ilha.
        const auto *id = static_cast<const NotifyIconIdentifier *>(cds->lpData);
        POINT p;
        GetCursorPos(&p);
        return id->dwMessage == 2 ? MAKELONG(p.x + 16, p.y + 16) : MAKELONG(p.x - 16, p.y - 16);
    }

    // AppBars de outros apps e o resto: quem responde é o Explorer.
    return forwardToExplorer(from, cds);
}

bool TrayHost::handleNotify(DWORD message, const void *raw, DWORD size)
{
    NotifyIconData32 nid{};
    memcpy(&nid, raw, qMin<size_t>(size, sizeof(nid)));
    const HWND owner = reinterpret_cast<HWND>(static_cast<quintptr>(nid.hWnd));
    const bool hasGuid = (nid.uFlags & NIF_GUID) && size >= offsetof(NotifyIconData32, hBalloonIcon);
    const QString key = keyFor(owner, nid.uID, hasGuid ? &nid.guidItem : nullptr);
    int row = indexOf(key);

    switch (message) {
    case NIM_ADD:
    case NIM_MODIFY: {
        if (row < 0 && message == NIM_MODIFY)
            return false;
        Icon icon = row >= 0 ? m_icons[row] : Icon{};
        icon.key = key;
        icon.owner = owner;
        icon.uid = nid.uID;
        if (icon.stableId.isEmpty()) {
            icon.stableId = hasGuid ? key
                : QFileInfo(appwin::exePath(owner)).completeBaseName().toLower() + u':' + QString::number(nid.uID);
        }
        if (nid.uFlags & NIF_MESSAGE)
            icon.callback = nid.uCallbackMessage;
        if (nid.uFlags & NIF_TIP)
            icon.tip = QString::fromWCharArray(nid.szTip, int(wcsnlen(nid.szTip, 128)));
        if (nid.uFlags & NIF_STATE)
            icon.hidden = (nid.dwState & nid.dwStateMask & NIS_HIDDEN) != 0;
        if (nid.uFlags & NIF_ICON) {
            // O HICON é do app e pode sumir; guardamos uma cópia em imagem.
            const QImage img = QImage::fromHICON(reinterpret_cast<HICON>(static_cast<quintptr>(nid.hIcon)));
            QMutexLocker lock(&m_imagesLock);
            m_images.insert(key, img);
            ++icon.rev;
        }
        if (row < 0) {
            // Entra na posição da ordem salva; os desconhecidos vão para o fim.
            const int rank = rankOf(icon.stableId);
            int at = int(m_icons.size());
            for (int i = 0; i < m_icons.size(); ++i) {
                if (rankOf(m_icons[i].stableId) > rank) {
                    at = i;
                    break;
                }
            }
            beginInsertRows({}, at, at);
            m_icons.insert(at, icon);
            endInsertRows();
            emit countChanged();
        } else {
            m_icons[row] = icon;
            emit dataChanged(index(row), index(row));
        }
        return true;
    }
    case NIM_DELETE:
        if (row < 0)
            return false;
        beginRemoveRows({}, row, row);
        m_icons.removeAt(row);
        endRemoveRows();
        {
            QMutexLocker lock(&m_imagesLock);
            m_images.remove(key);
        }
        emit countChanged();
        return true;
    case NIM_SETVERSION:
        if (row >= 0)
            m_icons[row].version = nid.uVersion;
        return true;
    case NIM_SETFOCUS:
        return true;
    }
    return false;
}

int TrayHost::indexOf(const QString &key) const
{
    for (int i = 0; i < m_icons.size(); ++i) {
        if (m_icons[i].key == key)
            return i;
    }
    return -1;
}

void TrayHost::pruneDeadOwners()
{
    for (int i = int(m_icons.size()) - 1; i >= 0; --i) {
        if (!IsWindow(m_icons[i].owner)) {
            {
                QMutexLocker lock(&m_imagesLock);
                m_images.remove(m_icons[i].key);
            }
            beginRemoveRows({}, i, i);
            m_icons.removeAt(i);
            endRemoveRows();
            emit countChanged();
        }
    }
}

QImage TrayHost::image(const QString &key) const
{
    QMutexLocker lock(&m_imagesLock);
    return m_images.value(key);
}

int TrayHost::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_icons.size());
}

QVariant TrayHost::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_icons.size())
        return {};
    const Icon &icon = m_icons[index.row()];
    switch (role) {
    case KeyRole: return icon.key;
    case TipRole: return icon.tip;
    // Escondido pelo próprio app (NIS_HIDDEN), ou ainda sem imagem (o app
    // registrou o ícone sem NIF_ICON e manda a imagem depois): o QML não mostra.
    case HiddenRole: return icon.hidden || icon.rev == 0;
    case IconRole:
        if (icon.rev == 0)
            return QString();
        return QStringLiteral("image://trayicon/%1?v=%2")
            .arg(QString::fromLatin1(icon.key.toUtf8().toBase64(QByteArray::Base64UrlEncoding
                                                                | QByteArray::OmitTrailingEquals)))
            .arg(icon.rev);
    }
    return {};
}

QHash<int, QByteArray> TrayHost::roleNames() const
{
    return {{KeyRole, "key"}, {TipRole, "tip"}, {IconRole, "icon"}, {HiddenRole, "hidden"}};
}

void TrayHost::click(const QString &key, const QString &button)
{
    const int row = indexOf(key);
    if (row < 0)
        return;
    const Icon &icon = m_icons[row];
    if (!IsWindow(icon.owner) || !icon.callback)
        return;

    // O app vai abrir janela ou menu: deixa ele vir para frente.
    DWORD pid = 0;
    GetWindowThreadProcessId(icon.owner, &pid);
    AllowSetForegroundWindow(pid);

    POINT p;
    GetCursorPos(&p);
    const bool v4 = icon.version >= NOTIFYICON_VERSION_4;
    auto post = [&](UINT msg) {
        const WPARAM wp = v4 ? MAKEWPARAM(p.x, p.y) : icon.uid;
        const LPARAM lp = v4 ? MAKELPARAM(msg, icon.uid) : msg;
        PostMessageW(icon.owner, icon.callback, wp, lp);
    };

    if (button == u"right") {
        post(WM_RBUTTONDOWN);
        post(WM_RBUTTONUP);
        if (v4)
            post(WM_CONTEXTMENU);
        watchMenu();
    } else if (button == u"double") {
        post(WM_LBUTTONDBLCLK);
        post(WM_LBUTTONUP);
    } else {
        post(WM_LBUTTONDOWN);
        post(WM_LBUTTONUP);
        if (v4)
            post(NIN_SELECT);
    }
}

int TrayHost::rankOf(const QString &stableId) const
{
    const QVariantList order = Config::instance()->shell().value(QStringLiteral("tray")).toMap()
                                   .value(QStringLiteral("order")).toList();
    for (int i = 0; i < order.size(); ++i) {
        if (order[i].toString() == stableId)
            return i;
    }
    return INT_MAX;
}

void TrayHost::move(int from, int to)
{
    if (from == to || from < 0 || to < 0 || from >= m_icons.size() || to >= m_icons.size())
        return;
    beginMoveRows({}, from, from, {}, to > from ? to + 1 : to);
    m_icons.move(from, to);
    endMoveRows();
}

void TrayHost::saveOrder()
{
    // Mantém na lista quem está fechado agora, depois dos que estão abertos.
    QVariantList order;
    QStringList seen;
    for (const Icon &icon : std::as_const(m_icons)) {
        order << icon.stableId;
        seen << icon.stableId;
    }
    const QVariantList old = Config::instance()->shell().value(QStringLiteral("tray")).toMap()
                                 .value(QStringLiteral("order")).toList();
    for (const QVariant &id : old) {
        if (!seen.contains(id.toString()))
            order << id;
    }
    Config::instance()->setValue(QStringLiteral("shell"), QStringLiteral("tray.order"), order);
}

// Menus do Windows são janelas da classe #32768. Depois de um clique
// direito, acompanha se o menu do app abriu e quando fechou.
void TrayHost::watchMenu()
{
    m_menuSeen = false;
    m_menuWatchTicks = 0;
    if (!m_menuOpen) {
        m_menuOpen = true; // já segura a ilha enquanto o menu aparece
        emit menuOpenChanged();
    }
    if (!m_menuWatch.isActive())
        m_menuWatch.start();
}

namespace {
void winChord(WORD vk)
{
    INPUT in[4]{};
    for (INPUT &i : in)
        i.type = INPUT_KEYBOARD;
    in[0].ki.wVk = VK_LWIN;
    in[1].ki.wVk = vk;
    in[2].ki.wVk = vk;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP;
    in[3].ki.wVk = VK_LWIN;
    in[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, in, sizeof(INPUT));
}
} // namespace

void TrayHost::openNotifications()
{
    winChord('N');
}

void TrayHost::openQuickSettings()
{
    winChord('A');
}
