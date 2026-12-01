#include "notifications.h"

#include <QCoreApplication>
#include <QMetaObject>

// --- NotifBackend -------------------------------------------------------------------------------

namespace {
NotifBackend *g_backend = nullptr;
}

NotifBackend *NotifBackend::instance()
{
    if (!g_backend)
        g_backend = new NotifBackend(INotificationSystem::create());
    return g_backend;
}

void NotifBackend::setSystemForTest(std::unique_ptr<INotificationSystem> sys)
{
    markNotifTestProcess();
    NotifBackend *b = instance();
    b->m_snap = {};
    b->m_has = false;
    b->m_dismissed.clear();
    b->attach(std::move(sys));
}

NotifBackend::NotifBackend(std::unique_ptr<INotificationSystem> sys)
    : QObject(QCoreApplication::instance())
{
    attach(std::move(sys));
    // O real devolve as faixas do Windows ao morrer: garante isso antes do fim do laço.
    if (auto *app = QCoreApplication::instance())
        connect(app, &QCoreApplication::aboutToQuit, this, [this] { m_sys.reset(); });
}

void NotifBackend::attach(std::unique_ptr<INotificationSystem> sys)
{
    m_sys = std::move(sys);
    if (!m_sys)
        return;
    QPointer<NotifBackend> self(this);
    INotificationSystem *raw = m_sys.get();
    m_sys->setListener([self, raw](NotifSnapshot s) {
        if (self && self->m_sys.get() == raw)
            self->apply(std::move(s));
    });
}

void NotifBackend::apply(NotifSnapshot s)
{
    // Uma leitura que começou antes do remove ainda traz a dispensada.
    s.items.removeIf([this](const WinNotification &n) { return m_dismissed.contains(n.id); });
    if (m_has && s.items == m_snap.items && s.access == m_snap.access)
        return;
    m_snap = std::move(s);
    m_has = true;
    emit snapshotChanged();
}

void NotifBackend::remove(const WinNotification &n)
{
    m_dismissed.insert(n.id);
    if (m_snap.items.removeIf([&](const WinNotification &x) { return x.id == n.id; }) > 0)
        emit snapshotChanged();
    if (m_sys)
        m_sys->remove(n.id, n.aumid);
}

void NotifBackend::open(const WinNotification &n)
{
    if (m_sys)
        m_sys->open(n);
}

// --- NotificationAction ---------------------------------------------------------------------

NotificationAction::NotificationAction(const QString &identifier, const QString &text, QObject *parent)
    : QObject(parent)
    , m_identifier(identifier)
    , m_text(text)
{
}

void NotificationAction::invoke()
{
    // Na próxima volta: dispensar tira o cartão cujo onClicked ainda está rodando.
    QPointer<Notification> n(qobject_cast<Notification *>(parent()));
    QMetaObject::invokeMethod(QCoreApplication::instance(), [n] {
        if (n)
            n->openAndDismiss();
    }, Qt::QueuedConnection);
}

// --- Notification ---------------------------------------------------------------------------

Notification::Notification(NotificationServer *server, const WinNotification &n, bool lastGeneration)
    : QObject(server)
    , m_server(server)
    , m_n(n)
    , m_lastGeneration(lastGeneration)
{
    m_actions << new NotificationAction(QStringLiteral("default"), QCoreApplication::translate("Notification", "Abrir"), this);
}

void Notification::setTracked(bool t)
{
    if (t == m_tracked)
        return;
    m_tracked = t;
    if (m_server)
        m_server->setTracked(this, t);
    emit trackedChanged();
}

QQmlListProperty<NotificationAction> Notification::actions()
{
    return QQmlListProperty<NotificationAction>(this, &m_actions);
}

void Notification::expire()
{
    close(1, true);
}

void Notification::dismiss()
{
    close(2, true);
}

void Notification::close(int reason, bool removeFromWindows)
{
    if (!m_open)
        return;
    m_open = false;
    if (removeFromWindows)
        NotifBackend::instance()->remove(m_n);
    setTracked(false);
    if (m_server)
        m_server->untrack(this);
    emit closed(reason);
    deleteLater();
}

void Notification::openAndDismiss()
{
    if (!m_open)
        return;
    NotifBackend::instance()->open(m_n);
    dismiss();
}

// --- NotificationServer ---------------------------------------------------------------------

NotificationServer::NotificationServer(QObject *parent)
    : QObject(parent)
    , m_tracked(new ObjectModel(this))
{
    NotifBackend *b = NotifBackend::instance();
    connect(b, &NotifBackend::snapshotChanged, this, &NotificationServer::sync);
    // Depois do componente completo: o onNotification do QML já está ligado.
    if (b->hasSnapshot())
        QMetaObject::invokeMethod(this, &NotificationServer::sync, Qt::QueuedConnection);
}

NotificationServer::~NotificationServer() = default;

void NotificationServer::untrack(Notification *n)
{
    m_live.remove(n->id());
    m_tracked->removeObject(n);
}

void NotificationServer::setTracked(Notification *n, bool tracked)
{
    if (tracked) {
        if (m_tracked->indexOf(n) < 0)
            m_tracked->insertObject(n);
    } else {
        m_tracked->removeObject(n);
    }
}

void NotificationServer::sync()
{
    const NotifSnapshot &s = NotifBackend::instance()->snapshot();
    if (s.access != m_access) {
        m_access = s.access;
        emit accessChanged();
    }
    if (s.access != u"allowed")
        return; // sem acesso a lista vem vazia: não é "apagaram tudo"

    QSet<uint> present;
    for (const WinNotification &n : s.items)
        present.insert(n.id);
    // Apagadas no Windows (ou além das 30 mais novas).
    const auto live = m_live.values();
    for (Notification *n : live) {
        if (!present.contains(n->id()))
            n->close(1, false);
    }
    // Novas, da mais antiga para a mais nova (a mais nova fica no topo da lista do Caelestia).
    const bool first = !m_primed;
    m_primed = true;
    for (auto it = s.items.crbegin(); it != s.items.crend(); ++it) {
        if (m_live.contains(it->id))
            continue;
        auto *n = new Notification(this, *it, first);
        m_live.insert(it->id, n);
        emit notification(n);
    }
}
