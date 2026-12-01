#pragma once

// Notificações do Windows (as da Central de Notificações) atrás de uma interface, no padrão
// do IMediaSystem: o NotificationServer (notifications.h) só fala com INotificationSystem,
// então os testes usam o FakeNotificationSystem e nunca leem nem apagam notificações reais.
//
// INotificationSystem::create():
//  - sem TAMASHI2_SYSTEM e fora de teste: o real (notifsystem_win.cpp: UserNotificationListener
//    numa thread MTA, lendo a cada 400 ms, porque o NotificationChanged não chega a app sem
//    pacote; desliga a faixa (banner) do Windows de cada app enquanto roda e devolve ao sair);
//  - com TAMASHI2_SYSTEM: o falso, com o estado de TAMASHI2_FAKE_NOTIFS=<json>;
//  - processo de teste (TAMASHI2_TESTING ou markNotifTestProcess): o falso. Nenhum processo de
//    teste constrói o real (realNotificationSystemsCreated() == 0).

#include <QByteArray>
#include <QList>
#include <QString>
#include <QtGlobal>

#include <functional>
#include <memory>

struct WinNotification
{
    uint id = 0;     // UserNotification.Id (não se repete numa sessão do Windows)
    QString aumid;   // AppUserModelId do remetente (vazio em alguns apps de sistema)
    QString app;     // nome de exibição do app
    QString title;   // primeiro texto do toast
    QString body;    // demais textos, um por linha
    qint64 timeMs = 0; // CreationTime em epoch ms

    bool operator==(const WinNotification &) const = default;
};

struct NotifSnapshot
{
    QList<WinNotification> items; // mais novas primeiro, no máximo kMaxNotifications
    QString access = QStringLiteral("unknown"); // "allowed", "denied" ou "unknown"
};

constexpr int kMaxNotifications = 30;

class INotificationSystem
{
public:
    using Listener = std::function<void(NotifSnapshot)>;

    virtual ~INotificationSystem() = default;

    // Chamado na thread principal com o instantâneo completo a cada leitura.
    virtual void setListener(Listener listener) = 0;
    // Tira da Central do Windows. Só enfileira e volta.
    virtual void remove(uint id, const QString &aumid) = 0;
    // Como clicar no toast: o link dele, ou o app. Só enfileira e volta (nada de laço de
    // mensagens na thread do QML).
    virtual void open(const WinNotification &n) = 0;

    static std::unique_ptr<INotificationSystem> create();
};

std::unique_ptr<INotificationSystem> createWinNotificationSystem();

// URL de ícone do app pelo AUMID (provedor appicon, item de shell:AppsFolder); vazio sem AUMID.
QString notifAppIcon(const QString &aumid);

// JSON de TAMASHI2_FAKE_NOTIFS → instantâneo: {access (padrão "allowed"),
// items:[{id, aumid, app, title, body, timeMs}]}. Item sem id é descartado.
NotifSnapshot notifSnapshotFromJson(const QByteArray &json);

// Daqui em diante create() sempre devolve o falso.
void markNotifTestProcess();
// Quantas vezes este processo construiu o real (os testes conferem 0).
int realNotificationSystemsCreated();
