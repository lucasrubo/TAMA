#include "autostartsettings.h"

#include "autostartv2.h"
#include "identity.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QPointer>
#include <QThread>
#include <QtQml/qqml.h>

#include <windows.h>
#include <objbase.h>
#include <shellapi.h>

namespace v2 {

namespace {

struct TaskState
{
    bool exists = false;
    bool admin = false;
};

// Roda em outra thread: o schtasks demora.
TaskState queryTask()
{
    QString xml;
    TaskState s;
    s.exists = autostart::realRunner()->schtasks(
                   {QStringLiteral("/query"), QStringLiteral("/tn"), taskName(), QStringLiteral("/xml")}, &xml)
        == 0;
    s.admin = s.exists && xml.contains(QLatin1String("HighestAvailable"));
    return s;
}

// O próprio exe com os argumentos, escondido; "runas" pede o UAC. Espera terminar.
bool runSelf(const QString &args, bool elevated, QString *error)
{
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const std::wstring exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath()).toStdWString();
    const std::wstring params = args.toStdWString();
    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    sei.lpVerb = elevated ? L"runas" : L"open";
    sei.lpFile = exe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    bool ok = false;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) {
        const DWORD err = GetLastError();
        *error = err == ERROR_CANCELLED ? QStringLiteral("cancelado no UAC")
                                        : QStringLiteral("não rodou (erro %1)").arg(err);
    } else {
        WaitForSingleObject(sei.hProcess, 60000);
        DWORD code = 1;
        GetExitCodeProcess(sei.hProcess, &code);
        CloseHandle(sei.hProcess);
        ok = code == 0;
        if (!ok)
            *error = QStringLiteral("a tarefa não foi alterada (ver autostart.log)");
    }
    CoUninitialize();
    return ok;
}

} // namespace

void registerAutostartQml()
{
    qmlRegisterSingletonType<AutostartSettings>("Tamashi", 1, 0, "Autostart",
                                                [](QQmlEngine *, QJSEngine *) { return new AutostartSettings; });
}

AutostartSettings::AutostartSettings(QObject *parent)
    : QObject(parent)
{
    // Teste nunca roda o schtasks de verdade.
    if (!qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        refresh();
}

bool AutostartSettings::runningElevated() const
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return false;
    TOKEN_ELEVATION e{};
    DWORD len = 0;
    const bool elevated = GetTokenInformation(token, TokenElevation, &e, sizeof(e), &len) && e.TokenIsElevated;
    CloseHandle(token);
    return elevated;
}

void AutostartSettings::setBusy(bool b)
{
    if (m_busy == b)
        return;
    m_busy = b;
    emit busyChanged();
}

void AutostartSettings::setState(bool enabled, bool admin)
{
    if (m_enabled == enabled && m_admin == admin)
        return;
    m_enabled = enabled;
    m_admin = admin;
    emit changed();
}

void AutostartSettings::refresh()
{
    QPointer<AutostartSettings> self(this);
    QThread *t = QThread::create([self] {
        const TaskState s = queryTask();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, s] {
            if (self)
                self->setState(s.exists, s.admin);
        }, Qt::QueuedConnection);
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

void AutostartSettings::apply(bool enabled, bool admin)
{
    if (m_busy || qEnvironmentVariableIsSet("TAMASHI2_TESTING"))
        return;
    setBusy(true);
    // Mexer numa tarefa elevada (criar, trocar ou apagar) pede elevação.
    const bool elevated = (enabled && admin) || m_admin;
    const QString args = enabled ? (admin ? QStringLiteral("--install-autostart --admin")
                                          : QStringLiteral("--install-autostart"))
                                 : QStringLiteral("--uninstall-autostart");
    QPointer<AutostartSettings> self(this);
    QThread *t = QThread::create([self, args, elevated] {
        QString error;
        const bool ok = runSelf(args, elevated, &error);
        const TaskState s = queryTask();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, s, ok, error] {
            if (!self)
                return;
            self->setState(s.exists, s.admin);
            self->setBusy(false);
            if (!ok) {
                qWarning().noquote() << "[autostart]" << error;
                emit self->failed(error);
            }
        }, Qt::QueuedConnection);
    });
    connect(t, &QThread::finished, t, &QObject::deleteLater);
    t->start();
}

} // namespace v2
