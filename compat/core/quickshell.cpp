#include "quickshell.h"

#include "io/commandrouter.h"
#include "v2/paths.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJSValue>
#include <QQmlEngine>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

namespace {

QString &defaultShellDir()
{
    static QString dir;
    return dir;
}

QVariant plain(const QVariant &v)
{
    if (v.metaType() == QMetaType::fromType<QJSValue>())
        return v.value<QJSValue>().toVariant();
    return v;
}

QString b64(const QString &s)
{
    return QString::fromLatin1(
        s.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

// Uma referência de ícone -> URL. Vazio quando não há como resolver no Windows.
QString resolveIcon(const QString &name)
{
    if (name.isEmpty())
        return {};
    if (name.startsWith(QLatin1StringView("image:")) || name.startsWith(QLatin1StringView("qrc:"))
        || name.startsWith(QLatin1StringView("file:")) || name.startsWith(QLatin1StringView("http")))
        return name;
    // Caminho local existente: imagem vai direto; exe/lnk/pasta pelo ícone do shell.
    if (QDir::isAbsolutePath(name) && QFileInfo::exists(name)) {
        static const QStringList images = {QStringLiteral("png"), QStringLiteral("svg"), QStringLiteral("jpg"),
                                           QStringLiteral("jpeg"), QStringLiteral("webp"), QStringLiteral("bmp")};
        const QFileInfo info(name);
        if (info.isFile() && images.contains(info.suffix().toLower()))
            return QUrl::fromLocalFile(name).toString(QUrl::FullyEncoded);
        return QStringLiteral("image://appicon/file/") + b64(name);
    }
    // Item de shell:AppsFolder (AUMID "Pacote!App" ou caminho com GUID de pasta conhecida).
    if (name.contains(u'!') || name.startsWith(u'{'))
        return QStringLiteral("image://appicon/app/") + b64(name);
    // Nome de tema freedesktop ("image-missing", "folder-x"): sem equivalente.
    return {};
}

} // namespace

QuickshellGlobal::QuickshellGlobal(QObject *parent)
    : QObject(parent)
    , m_shellDir(defaultShellDir())
{
    if (auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
        connect(app, &QGuiApplication::screenAdded, this, &QuickshellGlobal::syncScreens);
        connect(app, &QGuiApplication::screenRemoved, this, &QuickshellGlobal::syncScreens);
        connect(app, &QGuiApplication::primaryScreenChanged, this, &QuickshellGlobal::syncScreens);
        if (QClipboard *clipboard = QGuiApplication::clipboard())
            connect(clipboard, &QClipboard::dataChanged, this, &QuickshellGlobal::clipboardTextChanged);
    }
    syncScreens();
}

QuickshellGlobal *QuickshellGlobal::create(QQmlEngine *qmlEngine, QJSEngine *)
{
    // Uma instância por engine, destruída com ela.
    return new QuickshellGlobal(qmlEngine);
}

void QuickshellGlobal::setDefaultShellDir(const QString &dir)
{
    defaultShellDir() = QDir::fromNativeSeparators(dir);
}

void QuickshellGlobal::setShellDir(const QString &dir)
{
    const QString normalized = QDir::fromNativeSeparators(dir);
    if (m_shellDir == normalized)
        return;
    m_shellDir = normalized;
    emit shellDirChanged();
}

QQmlListProperty<QQuickScreenInfo> QuickshellGlobal::screens()
{
    return QQmlListProperty<QQuickScreenInfo>(this, &m_screens);
}

void QuickshellGlobal::syncScreens()
{
    const QList<QScreen *> current = QGuiApplication::screens();
    QList<QQuickScreenInfo *> next;
    QList<QQuickScreenInfo *> old = m_screens;
    for (QScreen *screen : current) {
        QQuickScreenInfo *info = nullptr;
        for (QQuickScreenInfo *candidate : std::as_const(old)) {
            if (candidate->wrappedScreen() == screen) {
                info = candidate;
                break;
            }
        }
        if (info)
            old.removeOne(info);
        else
            info = new QQuickScreenInfo(this, screen);
        next << info;
    }
    if (next == m_screens)
        return;
    m_screens = next;
    emit screensChanged();
    for (QQuickScreenInfo *gone : std::as_const(old))
        gone->deleteLater(); // bindings ainda podem segurar a referência neste ciclo
}

QString QuickshellGlobal::clipboardText() const
{
    QClipboard *clipboard = QGuiApplication::clipboard();
    return clipboard ? clipboard->text() : QString();
}

void QuickshellGlobal::setClipboardText(const QString &text)
{
    if (QClipboard *clipboard = QGuiApplication::clipboard())
        clipboard->setText(text);
}

qint64 QuickshellGlobal::processId() const
{
    return QCoreApplication::applicationPid();
}

QString QuickshellGlobal::shellPath(const QString &relative) const
{
    return QUrl::fromLocalFile(QDir(m_shellDir).filePath(relative)).toString(QUrl::FullyEncoded);
}

QString QuickshellGlobal::iconPath(const QVariant &name, const QVariant &fallbackOrCheck) const
{
    const QVariant n = plain(name);
    const QString icon = n.isValid() && !n.isNull() ? n.toString() : QString();
    const QString resolved = resolveIcon(icon);
    if (!resolved.isEmpty())
        return resolved;
    const QVariant fb = plain(fallbackOrCheck);
    if (fb.metaType() == QMetaType::fromType<QString>())
        return resolveIcon(fb.toString());
    return {};
}

QVariant QuickshellGlobal::env(const QString &name) const
{
    const QByteArray key = name.toLocal8Bit();
    const bool pathLike = name == u"HOME" || name == u"SHELL" || name.startsWith(u"XDG_");
    if (qEnvironmentVariableIsSet(key.constData())) {
        const QString value = qEnvironmentVariable(key.constData());
        return pathLike ? QDir::fromNativeSeparators(value) : value;
    }
    const auto state = [](const char *sub) {
        return QDir::fromNativeSeparators(v2::stateDir()) + u'/' + QLatin1StringView(sub);
    };
    if (name == u"HOME")
        return QDir::homePath();
    // SysInfo.qml faz SHELL.split("/") e lê USER, que o Windows não define.
    if (name == u"SHELL") {
        const QString comspec = qEnvironmentVariable("ComSpec");
        return QDir::fromNativeSeparators(comspec.isEmpty() ? QStringLiteral("C:/Windows/System32/cmd.exe") : comspec);
    }
    // SysInfo.qml usa XDG_CURRENT_DESKTOP || XDG_SESSION_DESKTOP como string.
    if (name == u"XDG_CURRENT_DESKTOP" || name == u"XDG_SESSION_DESKTOP")
        return QStringLiteral("Tamashi");
    if (name == u"USER" && qEnvironmentVariableIsSet("USERNAME"))
        return qEnvironmentVariable("USERNAME");
    if (name == u"XDG_CONFIG_HOME")
        return state("config");
    if (name == u"XDG_DATA_HOME")
        return state("data");
    if (name == u"XDG_STATE_HOME")
        return state("state");
    if (name == u"XDG_CACHE_HOME")
        return state("cache");
    if (name == u"XDG_PICTURES_DIR")
        return QDir::fromNativeSeparators(QStandardPaths::writableLocation(QStandardPaths::PicturesLocation));
    if (name == u"XDG_VIDEOS_DIR")
        return QDir::fromNativeSeparators(QStandardPaths::writableLocation(QStandardPaths::MoviesLocation));
    if (name == u"XDG_RUNTIME_DIR")
        return QDir::fromNativeSeparators(QDir::tempPath());
    return {};
}

void QuickshellGlobal::execDetached(const QVariant &context)
{
    QVariant ctx = plain(context);
    QString workingDirectory;
    if (ctx.metaType() == QMetaType::fromType<QVariantMap>()) {
        const QVariantMap map = ctx.toMap();
        workingDirectory = plain(map.value(QStringLiteral("workingDirectory"))).toString();
        ctx = plain(map.value(QStringLiteral("command")));
    }
    const QStringList args = ctx.toStringList();
    // Fora do handler QML: ações do shell (LockWorkStation etc.) não rodam aninhadas, e o
    // que o roteador abre ainda passa pelo openLater (outra volta do laço + thread).
    QTimer::singleShot(0, this, [args, workingDirectory] { CommandRouter::routeDetached(args, workingDirectory); });
}
