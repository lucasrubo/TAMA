#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QQmlParserStatus>
#include <QString>
#include <QtQml/qqmlregistration.h>

class QFileSystemWatcher;

// Erros de FileView (loadFailed/saveFailed).
class FileViewError : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("enum")

public:
    enum Enum { Success = 0, Unknown = 1, NotFound = 2, PermissionDenied = 3, NotAFile = 4 };
    Q_ENUM(Enum)
};

// Objeto cujas propriedades declaradas em QML espelham as chaves do JSON do FileView.
class JsonAdapter : public QObject
{
    Q_OBJECT
    QML_ELEMENT

public:
    explicit JsonAdapter(QObject *parent = nullptr) : QObject(parent) {}

    void fromJson(const QByteArray &json);
    QByteArray toJson() const;

signals:
    void adapterUpdated();
};

// FileView do Quickshell: lê/escreve um arquivo de texto (UTF-8) e observa mudanças.
// `path` aceita caminho local ou URL file://.
class FileView : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QString path READ path WRITE setPath NOTIFY pathChanged)
    Q_PROPERTY(bool preload READ preload WRITE setPreload NOTIFY preloadChanged)
    Q_PROPERTY(bool blockLoading READ blockLoading WRITE setBlockLoading NOTIFY blockLoadingChanged)
    Q_PROPERTY(bool blockWrites READ blockWrites WRITE setBlockWrites NOTIFY blockWritesChanged)
    Q_PROPERTY(bool blockAllReads READ blockAllReads WRITE setBlockAllReads NOTIFY blockAllReadsChanged)
    Q_PROPERTY(bool watchChanges READ watchChanges WRITE setWatchChanges NOTIFY watchChangesChanged)
    Q_PROPERTY(bool printErrors READ printErrors WRITE setPrintErrors NOTIFY printErrorsChanged)
    Q_PROPERTY(bool atomicWrites READ atomicWrites WRITE setAtomicWrites NOTIFY atomicWritesChanged)
    Q_PROPERTY(JsonAdapter *adapter READ adapter WRITE setAdapter NOTIFY adapterChanged)

public:
    explicit FileView(QObject *parent = nullptr);

    QString path() const { return m_path; }
    void setPath(const QString &path);
    bool preload() const { return m_preload; }
    void setPreload(bool preload);
    bool blockLoading() const { return m_blockLoading; }
    void setBlockLoading(bool block);
    bool blockWrites() const { return m_blockWrites; }
    void setBlockWrites(bool block);
    bool blockAllReads() const { return m_blockAllReads; }
    void setBlockAllReads(bool block);
    bool watchChanges() const { return m_watchChanges; }
    void setWatchChanges(bool watch);
    bool printErrors() const { return m_printErrors; }
    void setPrintErrors(bool print);
    bool atomicWrites() const { return m_atomicWrites; }
    void setAtomicWrites(bool atomic);
    JsonAdapter *adapter() const { return m_adapter; }
    void setAdapter(JsonAdapter *adapter);

    // Conteúdo atual; se um carregamento está pendente, carrega agora.
    Q_INVOKABLE QString text();
    Q_INVOKABLE QByteArray data();
    Q_INVOKABLE void setText(const QString &text);
    Q_INVOKABLE void setData(const QByteArray &data);
    Q_INVOKABLE void reload();
    Q_INVOKABLE bool waitForJob();
    Q_INVOKABLE void writeAdapter();

    void classBegin() override { m_complete = false; }
    void componentComplete() override;

signals:
    void pathChanged();
    void preloadChanged();
    void blockLoadingChanged();
    void blockWritesChanged();
    void blockAllReadsChanged();
    void watchChangesChanged();
    void printErrorsChanged();
    void atomicWritesChanged();
    void adapterChanged();
    void loaded();
    void loadFailed(int error);
    void saved();
    void saveFailed(int error);
    void fileChanged();
    void adapterUpdated();

private:
    struct FileState
    {
        bool exists = false;
        qint64 size = -1;
        qint64 mtime = 0;
        bool operator==(const FileState &) const = default;
    };
    static FileState stateOf(const QString &path);

    QString localPath() const;
    void requestLoad();
    void loadNow();
    bool write(const QByteArray &data);
    void updateWatcher();
    void onWatchEvent();

    QString m_path;
    QByteArray m_data;
    QPointer<JsonAdapter> m_adapter;
    QFileSystemWatcher *m_watcher = nullptr;
    FileState m_known; // último estado visto, para separar mudanças externas das nossas
    quint64 m_loadGeneration = 0;
    bool m_loadPending = false;
    bool m_preload = true;
    bool m_blockLoading = false;
    bool m_blockWrites = false;
    bool m_blockAllReads = false;
    bool m_watchChanges = false;
    bool m_printErrors = true;
    bool m_atomicWrites = true;
    bool m_complete = true; // fora do QML já nasce pronto; classBegin() desliga
};
