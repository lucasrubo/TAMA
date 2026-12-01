#pragma once

// Quickshell.Services.SystemTray (compat) sobre a bandeja do Windows.
//
// TrayModel (um por processo) guarda os ícones que os apps mandam por Shell_NotifyIcon.
// Quem os recebe é o host real (systemtray_win.cpp): uma janela Shell_TrayWnd do v2, que só
// existe enquanto NENHUM Explorer tem a barra (takeover ligado). Com o Explorer de pé a
// bandeja dele segue funcionando e a nossa fica vazia. Processo de teste (TAMASHI2_TESTING
// ou sistema falso) nunca cria o host: os testes chamam apply() direto.

#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QQuickImageProvider>
#include <QSet>
#include <QString>
#include <QVariant>
#include <QtQml/qqmlregistration.h>

#include <functional>

#include "core/models.h"
#include "traywire.h"

class QJSEngine;
class QQmlEngine;
class TrayModel;

enum class TrayClick { Left, Right };

class SystemTrayItem : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("SystemTrayItem vem do SystemTray.items")
    Q_PROPERTY(QString id READ id CONSTANT)
    Q_PROPERTY(QString title READ tip NOTIFY changed)
    Q_PROPERTY(int status READ status NOTIFY changed)
    Q_PROPERTY(int category READ category CONSTANT)
    Q_PROPERTY(QString icon READ icon NOTIFY changed)
    Q_PROPERTY(QString tooltipTitle READ tip NOTIFY changed)
    Q_PROPERTY(QString tooltipDescription READ empty CONSTANT)
    // Tamashi v2: o clique direito abre um menu do Tamashi (Abrir, Menu do app, Esconder
    // ícone), montado em QML (menuComponent) na primeira leitura.
    Q_PROPERTY(bool hasMenu READ yes CONSTANT)
    Q_PROPERTY(QObject *menu READ menu CONSTANT)
    Q_PROPERTY(bool onlyMenu READ no CONSTANT)

public:
    SystemTrayItem(TrayModel *model, const QString &key, const QString &stableId);

    QString id() const { return m_stableId; }
    QString tip() const { return m_tip; }
    // Status.Passive (0) escondido pelo app, pelo usuário ou sem imagem ainda; Active (1) no resto.
    int status() const;
    int category() const { return 0; } // Category.ApplicationStatus
    QString icon() const;
    QString empty() const { return QString(); }
    bool no() const { return false; }
    bool yes() const { return true; }
    QObject *menu();

    Q_INVOKABLE void activate();
    Q_INVOKABLE void secondaryActivate();
    // Esconde o ícone na barra (lembrado entre execuções); SystemTray.showHiddenIcons() traz de volta.
    Q_INVOKABLE void hideIcon();
    Q_INVOKABLE void scroll(int, bool) {}
    Q_INVOKABLE void display(QObject *, int, int) {}

    // Pelo TrayModel.
    QString key() const { return m_key; }
    quint32 owner = 0;
    uint uid = 0;
    uint callback = 0;
    uint version = 0;
    int rev() const { return m_rev; }
    bool hidden() const { return m_hidden; }
    void update(const QString &tip, bool hidden, bool newIcon);
    void notifyChanged() { emit changed(); }

signals:
    void changed();

private:
    TrayModel *m_model;
    QObject *m_menu = nullptr;
    QString m_key;
    QString m_stableId;
    QString m_tip;
    bool m_hidden = false;
    int m_rev = 0;
};

class TrayModel : public QObject
{
    Q_OBJECT

public:
    explicit TrayModel(QObject *parent = nullptr);

    // O do processo (cria o host real fora dos testes, na primeira chamada).
    static TrayModel *instance();

    ObjectModel *items() { return &m_items; }

    // Aplica um evento do Shell_NotifyIcon. `image`: o HICON já convertido (só com NIF_ICON;
    // imagem nula = ícone ilegível). Devolve a resposta do WM_COPYDATA (TRUE/FALSE).
    bool apply(const TrayEvent &e, const QImage &image = QImage());
    // Tira os ícones cujo dono `dead(owner)` diz que morreu.
    void prune(const std::function<bool(quint32 owner)> &dead);
    void clear();

    QImage image(const QString &key) const;
    SystemTrayItem *find(const QString &key) const;

    // Quem entrega o clique ao app (o host real; nos testes, um gravador).
    using Clicker = std::function<void(const SystemTrayItem &, TrayClick)>;
    void setClicker(Clicker c) { m_clicker = std::move(c); }
    void click(const SystemTrayItem &item, TrayClick button);

    // Ícones que o usuário escondeu (id estável). `file` vazio = não grava (testes).
    bool userHidden(const QString &stableId) const { return m_userHidden.contains(stableId); }
    void setUserHidden(const QString &stableId, bool hidden);
    void clearUserHidden();
    int userHiddenCount() const { return int(m_userHidden.size()); }
    void setHiddenFile(const QString &file);

    // Engine do QML (o SystemTray::create guarda) para montar os menus.
    QQmlEngine *engine = nullptr;

signals:
    void userHiddenChanged();

private:
    void saveHidden() const;
    QSet<QString> m_userHidden;
    QString m_hiddenFile;
    ObjectModel m_items;
    QHash<QString, SystemTrayItem *> m_byKey;
    mutable QMutex m_imagesLock; // o provedor de imagens roda fora da thread principal
    QHash<QString, QImage> m_images;
    Clicker m_clicker;
};

// `image://qstray/<chave em base64url>?v=<rev>`
class TrayImageProvider : public QQuickImageProvider
{
public:
    TrayImageProvider() : QQuickImageProvider(QQuickImageProvider::Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override;
};

class SystemTray : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(ObjectModel *items READ items CONSTANT)
    Q_PROPERTY(int hiddenCount READ hiddenCount NOTIFY hiddenCountChanged)

public:
    int hiddenCount() const { return m_model->userHiddenCount(); }
    Q_INVOKABLE void showHiddenIcons() { m_model->clearUserHidden(); }

signals:
    void hiddenCountChanged();

public:
    // Sem construtor padrão de propósito: o QML usa create() (registra o provedor de imagens).
    explicit SystemTray(TrayModel *model);
    static SystemTray *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    ObjectModel *items() const { return m_model->items(); }

private:
    TrayModel *m_model;
};

// Quantos hosts reais foram criados (os testes conferem 0).
int realTrayHostsCreated();
// Cria o host real (systemtray_win.cpp) para `model`.
void startWinTrayHost(TrayModel *model);
