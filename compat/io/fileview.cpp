#include "fileview.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QJSValue>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaProperty>
#include <QQmlProperty>
#include <QSaveFile>
#include <QTimeZone>
#include <QTimer>
#include <QUrl>

// ---------------------------------------------------------------- JsonAdapter

void JsonAdapter::fromJson(const QByteArray &json)
{
    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(json, &error);
    if (!doc.isObject()) {
        qWarning().noquote() << "[FileView] JSON inválido para o JsonAdapter:" << error.errorString();
        return;
    }
    const QJsonObject obj = doc.object();
    const int first = JsonAdapter::staticMetaObject.propertyCount();
    for (auto it = obj.begin(); it != obj.end(); ++it) {
        const int index = metaObject()->indexOfProperty(it.key().toUtf8().constData());
        if (index < first)
            continue;
        QQmlProperty(this, it.key()).write(it.value().toVariant());
    }
    emit adapterUpdated();
}

QByteArray JsonAdapter::toJson() const
{
    QJsonObject obj;
    const QMetaObject *mo = metaObject();
    for (int i = JsonAdapter::staticMetaObject.propertyCount(); i < mo->propertyCount(); ++i) {
        const QMetaProperty prop = mo->property(i);
        QVariant value = prop.read(this);
        if (value.metaType() == QMetaType::fromType<QJSValue>())
            value = value.value<QJSValue>().toVariant();
        if (value.metaType().flags() & QMetaType::PointerToQObject)
            continue; // JsonObject aninhado: fora do escopo desta fase
        obj.insert(QString::fromUtf8(prop.name()), QJsonValue::fromVariant(value));
    }
    return QJsonDocument(obj).toJson(QJsonDocument::Indented);
}

// ------------------------------------------------------------------- FileView

FileView::FileState FileView::stateOf(const QString &path)
{
    QFileInfo info(path);
    info.setCaching(false);
    if (!info.exists())
        return {};
    return {true, info.size(), info.lastModified(QTimeZone::UTC).toMSecsSinceEpoch()};
}

FileView::FileView(QObject *parent)
    : QObject(parent)
{
}

QString FileView::localPath() const
{
    if (m_path.startsWith(QLatin1StringView("file:"), Qt::CaseInsensitive))
        return QUrl(m_path).toLocalFile();
    return m_path;
}

void FileView::setPath(const QString &path)
{
    if (m_path == path)
        return;
    m_path = path;
    m_data.clear();
    ++m_loadGeneration;
    m_loadPending = false;
    emit pathChanged();
    updateWatcher();
    if (m_complete && m_preload && !m_path.isEmpty())
        requestLoad();
}

void FileView::setPreload(bool preload)
{
    if (m_preload == preload)
        return;
    m_preload = preload;
    emit preloadChanged();
}

void FileView::setBlockLoading(bool block)
{
    if (m_blockLoading == block)
        return;
    m_blockLoading = block;
    emit blockLoadingChanged();
    if (m_blockLoading && m_loadPending)
        loadNow();
}

void FileView::setBlockWrites(bool block)
{
    if (m_blockWrites == block)
        return;
    m_blockWrites = block;
    emit blockWritesChanged();
}

void FileView::setBlockAllReads(bool block)
{
    if (m_blockAllReads == block)
        return;
    m_blockAllReads = block;
    emit blockAllReadsChanged();
}

void FileView::setWatchChanges(bool watch)
{
    if (m_watchChanges == watch)
        return;
    m_watchChanges = watch;
    emit watchChangesChanged();
    updateWatcher();
}

void FileView::setPrintErrors(bool print)
{
    if (m_printErrors == print)
        return;
    m_printErrors = print;
    emit printErrorsChanged();
}

void FileView::setAtomicWrites(bool atomic)
{
    if (m_atomicWrites == atomic)
        return;
    m_atomicWrites = atomic;
    emit atomicWritesChanged();
}

void FileView::setAdapter(JsonAdapter *adapter)
{
    if (m_adapter == adapter)
        return;
    if (m_adapter)
        disconnect(m_adapter, nullptr, this, nullptr);
    m_adapter = adapter;
    if (m_adapter) {
        connect(m_adapter, &JsonAdapter::adapterUpdated, this, &FileView::adapterUpdated);
        if (!m_data.isEmpty())
            m_adapter->fromJson(m_data);
    }
    emit adapterChanged();
}

QString FileView::text()
{
    if (m_loadPending)
        loadNow();
    return QString::fromUtf8(m_data);
}

QByteArray FileView::data()
{
    if (m_loadPending)
        loadNow();
    return m_data;
}

void FileView::setText(const QString &text)
{
    setData(text.toUtf8());
}

void FileView::setData(const QByteArray &data)
{
    ++m_loadGeneration; // o que estava pendente ficou velho
    m_loadPending = false;
    if (write(data)) {
        m_data = data;
        emit saved();
    }
}

void FileView::reload()
{
    if (!m_path.isEmpty())
        requestLoad();
}

bool FileView::waitForJob()
{
    if (m_loadPending)
        loadNow();
    return true;
}

void FileView::writeAdapter()
{
    if (m_adapter)
        setData(m_adapter->toJson());
}

void FileView::componentComplete()
{
    m_complete = true;
    updateWatcher();
    if (m_preload && !m_path.isEmpty())
        requestLoad();
}

void FileView::requestLoad()
{
    if (m_blockLoading || m_blockAllReads) {
        loadNow();
        return;
    }
    m_loadPending = true;
    const quint64 generation = ++m_loadGeneration;
    QTimer::singleShot(0, this, [this, generation] {
        if (generation == m_loadGeneration && m_loadPending)
            loadNow();
    });
}

void FileView::loadNow()
{
    m_loadPending = false;
    ++m_loadGeneration;
    const QString path = localPath();
    QFileInfo info(path);
    int error = FileViewError::Success;
    QByteArray content;
    if (!info.exists()) {
        error = FileViewError::NotFound;
    } else if (!info.isFile()) {
        error = FileViewError::NotAFile;
    } else {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly))
            content = file.readAll();
        else
            error = file.error() == QFileDevice::PermissionsError ? FileViewError::PermissionDenied
                                                                  : FileViewError::Unknown;
    }
    m_known = stateOf(path);

    if (error != FileViewError::Success) {
        m_data.clear();
        if (m_printErrors)
            qWarning().noquote() << "[FileView] falha ao ler" << path << "erro" << error;
        emit loadFailed(error);
        return;
    }
    m_data = content;
    if (m_adapter)
        m_adapter->fromJson(m_data);
    emit loaded();
}

bool FileView::write(const QByteArray &data)
{
    const QString path = localPath();
    if (path.isEmpty())
        return false;
    QDir().mkpath(QFileInfo(path).absolutePath());
    bool ok = false;
    if (m_atomicWrites) {
        QSaveFile file(path);
        ok = file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
    } else {
        QFile file(path);
        ok = file.open(QIODevice::WriteOnly | QIODevice::Truncate) && file.write(data) == data.size();
    }
    m_known = stateOf(path);
    if (!ok) {
        if (m_printErrors)
            qWarning().noquote() << "[FileView] falha ao gravar" << path;
        emit saveFailed(FileViewError::Unknown);
        return false;
    }
    updateWatcher(); // a troca atômica cria um arquivo novo
    return true;
}

void FileView::updateWatcher()
{
    if (!m_complete)
        return;
    const QString path = localPath();
    if (!m_watchChanges || path.isEmpty()) {
        delete m_watcher;
        m_watcher = nullptr;
        return;
    }
    if (!m_watcher) {
        m_known = stateOf(path);
        m_watcher = new QFileSystemWatcher(this);
        connect(m_watcher, &QFileSystemWatcher::fileChanged, this, &FileView::onWatchEvent);
        connect(m_watcher, &QFileSystemWatcher::directoryChanged, this, &FileView::onWatchEvent);
    }
    const QString file = QFileInfo(path).absoluteFilePath();
    const QString dir = QFileInfo(path).absolutePath();
    QStringList wanted;
    if (QFileInfo::exists(file))
        wanted << file;
    if (QFileInfo(dir).isDir())
        wanted << dir; // vê criação e troca atômica (rename por cima)
    const QStringList current = m_watcher->files() + m_watcher->directories();
    for (const QString &p : current)
        if (!wanted.contains(p))
            m_watcher->removePath(p);
    for (const QString &p : wanted)
        if (!current.contains(p))
            m_watcher->addPath(p);
}

void FileView::onWatchEvent()
{
    const QString path = localPath();
    const FileState now = stateOf(path);
    updateWatcher();
    if (m_known == now)
        return; // outro arquivo da pasta ou gravação nossa
    m_known = now;
    emit fileChanged();
}
