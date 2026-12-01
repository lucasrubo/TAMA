#pragma once

#include "scope.h"

#include <QObject>
#include <QtQml/qqmlregistration.h>

// `ShellRoot.settings` (propriedade agrupada).
class ShellSettings : public QObject
{
    Q_OBJECT
    QML_ANONYMOUS
    Q_PROPERTY(bool watchFiles READ watchFiles WRITE setWatchFiles NOTIFY watchFilesChanged)

public:
    explicit ShellSettings(QObject *parent = nullptr) : QObject(parent) {}

    bool watchFiles() const { return m_watchFiles; }
    void setWatchFiles(bool watch);

signals:
    void watchFilesChanged();

private:
    bool m_watchFiles = true;
};

// Raiz do shell.qml. Sem item visual: só segura os objetos filhos.
class ShellRoot : public ObjectContainer
{
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(ShellSettings *settings READ settings CONSTANT)

public:
    explicit ShellRoot(QObject *parent = nullptr);

    ShellSettings *settings() const { return m_settings; }

private:
    ShellSettings *m_settings;
};
