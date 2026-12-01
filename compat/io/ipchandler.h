#pragma once

#include <QObject>
#include <QString>
#include <QtQml/qqmlparserstatus.h>
#include <QtQml/qqmlregistration.h>

// Alvo de IPC (`tamashi2.exe --ipc <target> <função> [args…]`, o `caelestia shell
// <target> <função>` do Linux). As funções declaradas no QML do handler são as
// chamáveis (v2::ipc::IpcRegistry, compat/io/ipcregistry.h).
// Registro: no fim da criação (componentComplete); trocas de target/enabled atualizam;
// sai do registro ao ser destruído. Quem cria em C++ chama componentComplete().
class IpcHandler : public QObject, public QQmlParserStatus
{
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT
    Q_PROPERTY(QString target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)

public:
    explicit IpcHandler(QObject *parent = nullptr) : QObject(parent) {}
    ~IpcHandler() override;

    QString target() const { return m_target; }
    void setTarget(const QString &target);
    bool enabled() const { return m_enabled; }
    void setEnabled(bool enabled);

    void classBegin() override {}
    void componentComplete() override;

signals:
    void targetChanged();
    void enabledChanged();

private:
    QString m_target;
    bool m_enabled = true;
    bool m_complete = false;
};
