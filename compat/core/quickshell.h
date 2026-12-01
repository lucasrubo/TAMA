#pragma once

#include <QList>
#include <QObject>
#include <QQmlListProperty>
#include <QString>
#include <QVariant>
#include <QtQml/qqmlregistration.h>
#include <QtQuick/private/qquickscreen_p.h>

class QJSEngine;
class QQmlEngine;
class QScreen;

// `ShellScreen` do Quickshell = o mesmo objeto de `Qt.application.screens`
// (QQuickScreenInfo). Atenção: QQuickScreenInfo != QScreen; para chegar ao
// QScreen use wrappedScreen() ou compare por `name`.
struct ShellScreenForeign
{
    Q_GADGET
    QML_FOREIGN(QQuickScreenInfo)
    QML_NAMED_ELEMENT(ShellScreen)
    QML_UNCREATABLE("ShellScreen vem de Quickshell.screens")
};

// Singleton `Quickshell`. Não tem construtor padrão de propósito: com ele o QML
// criaria uma segunda instância em vez de chamar create().
class QuickshellGlobal : public QObject
{
    Q_OBJECT
    QML_NAMED_ELEMENT(Quickshell)
    QML_SINGLETON
    Q_PROPERTY(QString shellDir READ shellDir NOTIFY shellDirChanged)
    Q_PROPERTY(QQmlListProperty<QQuickScreenInfo> screens READ screens NOTIFY screensChanged)
    Q_PROPERTY(QString clipboardText READ clipboardText WRITE setClipboardText NOTIFY clipboardTextChanged)
    Q_PROPERTY(qint64 processId READ processId CONSTANT)

public:
    explicit QuickshellGlobal(QObject *parent);
    static QuickshellGlobal *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    // Pasta do shell (main usa <exeDir>/qml/qs). O padrão vale para instâncias novas.
    static void setDefaultShellDir(const QString &dir);
    QString shellDir() const { return m_shellDir; }
    void setShellDir(const QString &dir);

    QQmlListProperty<QQuickScreenInfo> screens();
    QList<QQuickScreenInfo *> screenList() const { return m_screens; }
    QString clipboardText() const;
    void setClipboardText(const QString &text);
    qint64 processId() const;

    // URL file:/// (percent-encoded) de `relative` dentro de shellDir.
    Q_INVOKABLE QString shellPath(const QString &relative) const;
    // Nome de ícone -> URL do image://appicon/ do v1. Segundo argumento: nome de
    // fallback (string) ou `check` (bool). Nome sem equivalente no Windows -> "".
    Q_INVOKABLE QString iconPath(const QVariant &name, const QVariant &fallbackOrCheck = {}) const;
    // Variável de ambiente; HOME, SHELL, USER e XDG_* ganham equivalentes Windows quando faltam.
    // Inexistente -> undefined.
    Q_INVOKABLE QVariant env(const QString &name) const;
    // Lista de argumentos ou {command: [...]}; despacho enfileirado pelo CommandRouter.
    Q_INVOKABLE void execDetached(const QVariant &context);

signals:
    void shellDirChanged();
    void screensChanged();
    void clipboardTextChanged();

private:
    void syncScreens();

    QString m_shellDir;
    QList<QQuickScreenInfo *> m_screens;
};
