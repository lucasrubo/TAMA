#include "systemtray.h"

#include "v2/paths.h"
#include "v2/system.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSaveFile>

#include <atomic>

namespace {

std::atomic<int> g_realCreated{0};

// Mesma regra do IMediaSystem: processo de teste ou sistema falso nunca cria a janela
// Shell_TrayWnd de verdade (ela receberia os ícones dos apps do usuário).
bool mustBeFake()
{
    return v2::sys::usingFakeSystem() || qEnvironmentVariableIsSet("TAMASHI2_TESTING");
}

QString encodeKey(const QString &key)
{
    return QString::fromLatin1(
        key.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

} // namespace

int realTrayHostsCreated()
{
    return g_realCreated.load();
}

// ---- SystemTrayItem ---------------------------------------------------------

SystemTrayItem::SystemTrayItem(TrayModel *model, const QString &key, const QString &stableId)
    : QObject(model)
    , m_model(model)
    , m_key(key)
    , m_stableId(stableId)
{
}

QString SystemTrayItem::icon() const
{
    if (m_rev == 0)
        return QString();
    return QStringLiteral("image://qstray/%1?v=%2").arg(encodeKey(m_key)).arg(m_rev);
}

void SystemTrayItem::update(const QString &tip, bool hidden, bool newIcon)
{
    const bool same = tip == m_tip && hidden == m_hidden && !newIcon;
    m_tip = tip;
    m_hidden = hidden;
    if (newIcon)
        ++m_rev;
    if (!same)
        emit changed();
}

int SystemTrayItem::status() const
{
    return (m_hidden || m_rev == 0 || m_model->userHidden(m_stableId)) ? 0 : 1;
}

QObject *SystemTrayItem::menu()
{
    if (m_menu || !m_model->engine)
        return m_menu;
    // Menu do Tamashi (QsMenuHandle do compat, com `entries`), no estilo do TrayMenu do Caelestia.
    static const QByteArray qml = R"QML(
import QtQml
import Quickshell
import Quickshell.Services.SystemTray
QsMenuHandle {
    id: handle
    property QtObject item
    entries: [
        QsMenuEntry { text: "Abrir"; onTriggered: handle.item.activate() },
        QsMenuEntry { text: "Menu do app"; onTriggered: handle.item.secondaryActivate() },
        QsMenuEntry { isSeparator: true },
        QsMenuEntry { text: "Esconder ícone"; onTriggered: handle.item.hideIcon() },
        QsMenuEntry {
            text: "Mostrar ícones escondidos (" + SystemTray.hiddenCount + ")"
            enabled: SystemTray.hiddenCount > 0
            onTriggered: SystemTray.showHiddenIcons()
        }
    ]
}
)QML";
    QQmlComponent c(m_model->engine);
    c.setData(qml, QUrl(QStringLiteral("qrc:/tamashi/traymenu.qml")));
    m_menu = c.create();
    if (!m_menu) {
        qWarning().noquote() << "[SystemTray] menu do Tamashi não criado:" << c.errorString();
        return nullptr;
    }
    QQmlEngine::setObjectOwnership(m_menu, QQmlEngine::CppOwnership);
    m_menu->setParent(this);
    m_menu->setProperty("item", QVariant::fromValue<QObject *>(this));
    return m_menu;
}

void SystemTrayItem::hideIcon()
{
    m_model->setUserHidden(m_stableId, true);
}

void SystemTrayItem::activate()
{
    m_model->click(*this, TrayClick::Left);
}

void SystemTrayItem::secondaryActivate()
{
    m_model->click(*this, TrayClick::Right);
}

// ---- TrayModel --------------------------------------------------------------

TrayModel::TrayModel(QObject *parent)
    : QObject(parent)
{
}

TrayModel *TrayModel::instance()
{
    static TrayModel *model = [] {
        auto *m = new TrayModel(QCoreApplication::instance());
        if (!mustBeFake()) {
            m->setHiddenFile(v2::stateDir() + QStringLiteral("/tray-hidden.json"));
            ++g_realCreated;
            qInfo("[SystemTray] usando a bandeja real (host Shell_TrayWnd quando não há Explorer)");
            startWinTrayHost(m);
        } else if (!v2::sys::usingFakeSystem()) {
            qWarning("[SystemTray] bandeja: sem host porque TAMASHI2_TESTING está definido");
        }
        return m;
    }();
    return model;
}

bool TrayModel::apply(const TrayEvent &e, const QImage &image)
{
    const QString key = trayKey(e.owner, e.uid, e.guid);
    SystemTrayItem *item = m_byKey.value(key);

    switch (e.kind) {
    case TrayEvent::Add:
    case TrayEvent::Modify: {
        if (!item && e.kind == TrayEvent::Modify)
            return false;
        const bool isNew = !item;
        if (isNew) {
            // id estável (Icons.getTrayIcon troca ícones por ele): GUID, ou exe + uid.
            const QString stableId = !e.guid.isEmpty() ? e.guid
                : !e.exe.isEmpty()                     ? e.exe.toLower() + QLatin1Char(':') + QString::number(e.uid)
                                                       : key;
            item = new SystemTrayItem(this, key, stableId);
            item->owner = e.owner;
            item->uid = e.uid;
        }
        if (e.flags & traywire::kNifMessage)
            item->callback = e.callback;
        const bool newIcon = (e.flags & traywire::kNifIcon) && !image.isNull();
        if (newIcon) {
            QMutexLocker lock(&m_imagesLock);
            m_images.insert(key, image);
        }
        item->update((e.flags & traywire::kNifTip) ? e.tip : item->tip(),
                     (e.flags & traywire::kNifState) ? e.hidden : item->hidden(),
                     newIcon);
        if (isNew) {
            m_byKey.insert(key, item);
            m_items.insertObject(item);
        }
        return true;
    }
    case TrayEvent::Delete: {
        if (!item)
            return false;
        m_byKey.remove(key);
        m_items.removeObject(item);
        {
            QMutexLocker lock(&m_imagesLock);
            m_images.remove(key);
        }
        item->deleteLater();
        return true;
    }
    case TrayEvent::SetVersion:
        if (item)
            item->version = e.version;
        return true;
    case TrayEvent::SetFocus:
        return true;
    }
    return false;
}

void TrayModel::prune(const std::function<bool(quint32)> &dead)
{
    const QList<SystemTrayItem *> all = m_byKey.values();
    for (SystemTrayItem *item : all) {
        if (!dead(item->owner))
            continue;
        m_byKey.remove(item->key());
        m_items.removeObject(item);
        {
            QMutexLocker lock(&m_imagesLock);
            m_images.remove(item->key());
        }
        item->deleteLater();
    }
}

void TrayModel::clear()
{
    prune([](quint32) { return true; });
}

QImage TrayModel::image(const QString &key) const
{
    QMutexLocker lock(&m_imagesLock);
    return m_images.value(key);
}

SystemTrayItem *TrayModel::find(const QString &key) const
{
    return m_byKey.value(key);
}

void TrayModel::click(const SystemTrayItem &item, TrayClick button)
{
    if (m_clicker)
        m_clicker(item, button);
}

void TrayModel::setHiddenFile(const QString &file)
{
    m_hiddenFile = file;
    m_userHidden.clear();
    QFile f(file);
    if (f.open(QIODevice::ReadOnly)) {
        for (const QJsonValue &v : QJsonDocument::fromJson(f.readAll()).array())
            if (v.isString())
                m_userHidden.insert(v.toString());
    }
}

void TrayModel::saveHidden() const
{
    if (m_hiddenFile.isEmpty())
        return;
    QDir().mkpath(QFileInfo(m_hiddenFile).absolutePath());
    QJsonArray a;
    for (const QString &id : m_userHidden)
        a.append(id);
    QSaveFile f(m_hiddenFile);
    if (f.open(QIODevice::WriteOnly)) {
        f.write(QJsonDocument(a).toJson(QJsonDocument::Compact));
        f.commit();
    }
}

void TrayModel::setUserHidden(const QString &stableId, bool hidden)
{
    if (stableId.isEmpty() || m_userHidden.contains(stableId) == hidden)
        return;
    if (hidden)
        m_userHidden.insert(stableId);
    else
        m_userHidden.remove(stableId);
    saveHidden();
    for (SystemTrayItem *item : std::as_const(m_byKey))
        if (item->id() == stableId)
            item->notifyChanged();
    emit userHiddenChanged();
}

void TrayModel::clearUserHidden()
{
    if (m_userHidden.isEmpty())
        return;
    m_userHidden.clear();
    saveHidden();
    for (SystemTrayItem *item : std::as_const(m_byKey))
        item->notifyChanged();
    emit userHiddenChanged();
}

// ---- TrayImageProvider ------------------------------------------------------

QImage TrayImageProvider::requestImage(const QString &id, QSize *size, const QSize &requestedSize)
{
    QString enc = id;
    const qsizetype q = enc.indexOf(QLatin1Char('?'));
    if (q >= 0)
        enc.truncate(q);
    const QString key = QString::fromUtf8(QByteArray::fromBase64(
        enc.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
    QImage img = TrayModel::instance()->image(key);
    if (!img.isNull() && requestedSize.isValid() && requestedSize != img.size())
        img = img.scaled(requestedSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (size)
        *size = img.size();
    return img;
}

// ---- SystemTray -------------------------------------------------------------

SystemTray::SystemTray(TrayModel *model)
    : m_model(model)
{
    connect(model, &TrayModel::userHiddenChanged, this, &SystemTray::hiddenCountChanged);
}

SystemTray *SystemTray::create(QQmlEngine *qmlEngine, QJSEngine *)
{
    if (qmlEngine && !qmlEngine->imageProvider(QStringLiteral("qstray")))
        qmlEngine->addImageProvider(QStringLiteral("qstray"), new TrayImageProvider);
    TrayModel *model = TrayModel::instance();
    if (qmlEngine && !model->engine)
        model->engine = qmlEngine;
    return new SystemTray(model);
}
