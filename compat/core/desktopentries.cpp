#include "desktopentries.h"

#include "io/launchsystem.h"

#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

namespace {
constexpr int kDebounceMs = 2000;
constexpr int kPeriodicMs = 10 * 60 * 1000;
const QString kAppsFolder = QStringLiteral("shell:AppsFolder\\");
} // namespace

// --- DesktopEntry --------------------------------------------------------------

QString DesktopEntry::launchTarget() const
{
    return m_target.isEmpty() ? kAppsFolder + m_id : m_target;
}

QStringList DesktopEntry::command() const
{
    return {QStringLiteral("explorer.exe"), launchTarget()};
}

void DesktopEntry::apply(const AppInfo &info)
{
    Q_ASSERT(info.id == m_id);
    const bool changed = m_target != info.target || m_name != info.name || m_startupClass != info.startupClass || m_comment != info.comment
        || m_icon != info.icon || m_execString != info.execString || m_keywords != info.keywords;
    if (!changed)
        return;
    m_target = info.target;
    m_name = info.name;
    m_startupClass = info.startupClass;
    m_comment = info.comment;
    m_icon = info.icon;
    m_execString = info.execString;
    m_keywords = info.keywords;
    emit entryChanged();
}

void DesktopEntry::execute() const
{
    if (m_id.isEmpty())
        return;
    ILaunchSystem::instance().openLater(launchTarget());
}

// --- DesktopEntries ------------------------------------------------------------

DesktopEntries::DesktopEntries(QObject *parent)
    : QObject(parent)
    , m_model(new ObjectModel(this))
{
    m_debounce.setSingleShot(true);
    m_debounce.setInterval(kDebounceMs);
    connect(&m_debounce, &QTimer::timeout, this, &DesktopEntries::refresh);
    m_periodic.setInterval(kPeriodicMs);
    connect(&m_periodic, &QTimer::timeout, this, &DesktopEntries::refresh);
    m_periodic.start();

    // Só o real tem pastas a vigiar (o falso dos testes não devolve nenhuma).
    const QStringList folders = ILaunchSystem::instance().startMenuFolders();
    if (!folders.isEmpty()) {
        m_watcher = new QFileSystemWatcher(this);
        m_watcher->addPaths(folders);
        connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, [this] { m_debounce.start(); });
    }
    startLoad();
}

DesktopEntries::~DesktopEntries() = default;

DesktopEntries *DesktopEntries::create(QQmlEngine *, QJSEngine *)
{
    // Uma instância por engine, destruída com ela.
    return new DesktopEntries(nullptr);
}

void DesktopEntries::refresh()
{
    if (m_inFlight) {
        m_pending = true;
        return;
    }
    startLoad();
}

void DesktopEntries::startLoad()
{
    m_inFlight = true;
    m_pending = false;
    // A thread de trabalho segura a instância: trocá-la (testes) não a destrói no meio.
    std::shared_ptr<ILaunchSystem> sys = ILaunchSystem::shared();
    auto *watcher = new QFutureWatcher<QList<AppInfo>>(this);
    connect(watcher, &QFutureWatcher<QList<AppInfo>>::finished, this, [this, watcher] {
        const QList<AppInfo> apps = watcher->result();
        watcher->deleteLater();
        m_inFlight = false;
        applyApps(apps);
        emit loaded();
        if (m_pending)
            startLoad();
    });
    watcher->setFuture(QtConcurrent::run([sys] { return sys->enumerateApps(); }));
}

void DesktopEntries::applyApps(const QList<AppInfo> &raw)
{
    const QList<AppInfo> apps = cleanApps(raw);
    qInfo("DesktopEntries: %d apps carregados", int(apps.size()));

    QList<QObject *> wanted;
    wanted.reserve(apps.size());
    QHash<QString, DesktopEntry *> next;
    for (const AppInfo &a : apps) {
        DesktopEntry *e = m_byId.value(a.id);
        if (!e)
            e = new DesktopEntry(a.id, this);
        e->apply(a);
        next.insert(a.id, e);
        wanted << e;
    }

    // Os que saíram: fora do modelo e destruídos depois (um delegate pode estar
    // lendo o objeto nesta volta do laço).
    for (auto it = m_byId.cbegin(); it != m_byId.cend(); ++it) {
        if (next.contains(it.key()))
            continue;
        m_model->removeObject(it.value());
        it.value()->deleteLater();
    }
    m_byId = next;

    // Primeira carga (modelo vazio): tudo de uma vez, um reset e um valuesChanged.
    if (m_model->values().isEmpty()) {
        m_model->setObjects(wanted);
        return;
    }
    // Ordem do modelo = ordem por nome; só mexe no que está fora do lugar.
    for (int i = 0; i < wanted.size(); ++i) {
        const QList<QObject *> cur = m_model->values();
        if (i < cur.size() && cur.at(i) == wanted.at(i))
            continue;
        m_model->removeObject(wanted.at(i)); // nada se ainda não estava
        m_model->insertObject(wanted.at(i), i);
    }
}

DesktopEntry *DesktopEntries::byId(const QString &id) const
{
    return m_byId.value(id, nullptr);
}

DesktopEntry *DesktopEntries::heuristicLookup(const QString &name) const
{
    const QString n = name.trimmed();
    if (n.isEmpty())
        return nullptr;
    const QList<QObject *> values = m_model->values();
    const auto find = [&](auto get) -> DesktopEntry * {
        for (QObject *o : values) {
            auto *e = static_cast<DesktopEntry *>(o);
            if (get(e).compare(n, Qt::CaseInsensitive) == 0)
                return e;
        }
        return nullptr;
    };
    if (DesktopEntry *e = find([](DesktopEntry *e) { return e->startupClass(); }))
        return e;
    if (DesktopEntry *e = find([](DesktopEntry *e) { return e->appId(); }))
        return e;
    return find([](DesktopEntry *e) { return e->name(); });
}
