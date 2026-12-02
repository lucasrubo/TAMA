#pragma once

// Dados prontos para o Hyprland.qml (compat): janelas do Windows no formato do IPC do
// Hyprland, a janela ativa, os workspaces e a interpretação das strings de `dispatch`.
// A varredura (IWindowSystem::snapshot) roda numa thread de trabalho; o resultado é
// aplicado na thread principal, que nunca espera por ela.

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <memory>

#include "hyprdispatch.h"
#include "tilingmanager.h"
#include "tamashiworkspaces.h"
#include "tilingrules.h"
#include "virtualdesktops.h"
#include "windowsystem.h"

class QJSEngine;
class QQmlEngine;

class HyprBackend : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QVariantList windows READ windows NOTIFY windowsChanged)
    Q_PROPERTY(QString activeAddress READ activeAddress NOTIFY activeAddressChanged)
    Q_PROPERTY(QVariantList workspaces READ workspaces NOTIFY workspacesChanged)
    Q_PROPERTY(int activeWorkspace READ activeWorkspace NOTIFY activeWorkspaceChanged)
    // Cores da borda das janelas encaixadas (extensão de compat; o Colours.qml as repassa).
    Q_PROPERTY(QColor tilingActiveBorder READ tilingActiveBorder WRITE setTilingActiveBorder NOTIFY tilingColorsChanged)
    Q_PROPERTY(QColor tilingInactiveBorder READ tilingInactiveBorder WRITE setTilingInactiveBorder NOTIFY tilingColorsChanged)

public:
    static constexpr int kDebounceMs = 50;
    static constexpr int kFocusDelayMs = 80;  // foco depois do show assíncrono
    static constexpr int kShowGraceMs = 300;  // recém-mostradas seguem listadas como escondidas
    // Escondida por nós e ainda visível passado este tempo do hide (assíncrono): foi o próprio
    // app que se mostrou de novo, então ela vem pra área atual.
    static constexpr int kHideGraceMs = 1000;
    static constexpr int kSlowScanMs = 2000;
    // Teto de workspaces criados sob demanda (workspace N / movetoworkspace N).
    static constexpr int kMaxWorkspaces = 10;

    // Sem construtor padrão de propósito (o QML criaria uma segunda instância em vez de
    // chamar create()). Usa os sistemas de setSystemsForTest, se houver, senão
    // IWindowSystem::create()/IVirtualDesktopSystem::create(); já pede a primeira
    // varredura, a lista de áreas e liga os eventos.
    explicit HyprBackend(QObject *parent);
    ~HyprBackend() override;
    static HyprBackend *create(QQmlEngine *qmlEngine, QJSEngine *jsEngine);

    // O próximo HyprBackend construído usa estes sistemas (e o processo passa a ser de
    // teste: os create() nunca mais devolvem o real). Sem `desktops`, vem o
    // IVirtualDesktopSystem::create() (o falso, num processo de teste).
    static void setSystemsForTest(std::unique_ptr<IWindowSystem> windows,
                                  std::unique_ptr<IVirtualDesktopSystem> desktops = {});

    // O gerenciador de janelas (main.cpp liga e desliga: takeover ou modo Explorer). Vale
    // para as instâncias vivas e futuras; desligar devolve as janelas ao estado do Windows.
    static void setTilingAllowed(bool on);
    // Áreas próprias do Tamashi (só com o takeover, quando a API de áreas do Windows some).
    // No modo Explorer fica false: as áreas são as do Windows.
    static void setOwnWorkspacesAllowed(bool on);
    // Teste: caminho do tiling-rules.json. Sem ele, num processo de teste, as regras são as
    // padrão em memória e nenhum arquivo é criado.
    static void setTilingRulesPathForTest(const QString &path);

    QColor tilingActiveBorder() const { return m_activeBorder; }
    QColor tilingInactiveBorder() const { return m_inactiveBorder; }
    void setTilingActiveBorder(const QColor &c);
    void setTilingInactiveBorder(const QColor &c);

    QVariantList windows() const { return m_windows; }
    QString activeAddress() const { return m_activeAddress; }
    // Áreas virtuais na ordem do Windows (id = índice + 1); API indisponível ou travada =
    // [{id: 1, name: "1"}].
    QVariantList workspaces() const { return m_workspaces; }
    int activeWorkspace() const { return m_activeWorkspace; }

    // true = pedido aceito (a ação sai numa volta posterior do laço, nunca dentro do
    // handler QML que chamou); false = não suportado/janela desconhecida (com aviso).
    Q_INVOKABLE bool dispatch(const QString &request);

    // Pede uma varredura (juntada pelo debounce).
    Q_INVOKABLE void refresh();

    static QString addressOf(quintptr hwnd) { return QString::number(qulonglong(hwnd), 16); }

signals:
    void windowsChanged();
    void activeAddressChanged();
    void workspacesChanged();
    void activeWorkspaceChanged();
    void rawEvent(const QString &name, const QString &data);
    void tilingColorsChanged();
    void snapshotApplied(); // extensão de compat: uma varredura foi aplicada (testes)

private:
    void startScan();
    void applySnapshot(const QList<WindowInfo> &list);
    // Áreas próprias do Tamashi: valem com o tiling permitido (takeover) e sem a API de
    // áreas do Windows. Nesse modo o desktopId do Windows não é usado.
    bool ownMode() const;
    int workspaceOfWindow(const WindowInfo &w) const;
    bool dispatchOwn(const HyprDispatch &d, const QString &request);
    void runOwnSwitch(const WsSwitch &sw);
    void leaveOwnMode();   // mostra tudo, apaga o arquivo e zera o modelo
    void applyShellHidden(); // setShellHidden = escondidas + em carência
    void adoptSelfShown(const QList<WindowInfo> &list); // escondida por nós mas visível: o app se mostrou, vem pra área atual
    void syncHiddenFile(); // encolhe o arquivo quando janelas escondidas fecham
    bool writeHiddenFile(const QSet<quintptr> &hidden);
    void warnOnce(HyprDispatch::Kind kind, const QString &request);
    QVariantList buildWindows() const;
    void noteFlash(quintptr hwnd);
    void pruneFlashing(const QHash<quintptr, int> &index, quintptr active);
    int workspaceOfDesktop(const QString &desktopId) const;
    bool desktopsUsable() const { return m_vdAvailable && !m_vdHung && !m_desktops.isEmpty(); }
    void applyDesktops(const QList<DesktopInfo> &desktops, const QString &current);
    void updateWorkspaces();
    void vdJobQueued();
    bool dispatchWorkspace(const HyprDispatch &d, const QString &request);
    void finishPending();
    void clearPending();
    void warnKey(const QString &key, const QString &request);
    void updateTiling();
    void pushTilingColors();
    void minimizeLater(const QList<quintptr> &hwnds);
    void kickAnimation(); // liga o timer de 16 ms se o tiling tem janela deslizando

    std::shared_ptr<IWindowSystem> m_sys;
    std::unique_ptr<IVirtualDesktopSystem> m_vd;
    QList<DesktopInfo> m_desktops;
    QString m_currentDesktop;
    bool m_vdAvailable = false;
    bool m_vdHung = false;
    bool m_warnedHung = false;
    bool m_warnedCap = false;
    int m_vdOutstanding = 0;   // trabalhos enfileirados sem resposta (aprox.)
    QTimer m_vdTimeout;        // sem resposta nesse tempo = indisponível até voltar
    int m_pendingWorkspace = 0; // criar e depois ir para este (0 = nada)
    quintptr m_pendingMove = 0; // ... levando esta janela
    int m_createTarget = 0;     // alvo total do createDesktops em andamento (0 = nenhum)
    QTimer m_pendingTimer;      // o pendente expira (3x o tempo de resposta)
    qint64 m_flashQuietUntil = 0; // ms: a troca de área faz o Windows piscar janelas; não conta
    QSet<quintptr> m_flashing; // janelas piscando na barra (até ganharem foco ou fecharem)
    QSet<QString> m_warnedKeys;
    QVariantList m_workspaces;
    int m_activeWorkspace = 1;
    QTimer m_debounce;
    QTimer m_slow;
    QTimer m_stateTimer; // 400 ms: grava o estado de opacidade do tiling (no máximo uma vez)
    QTimer m_animTimer; // 16 ms: passos da animação do tiling enquanto houver
    QTimer m_previewTimer; // 30 ms: preview do arrasto do tiling enquanto uma janela é arrastada
    QPoint m_dragStartCursor;
    bool m_inFlight = false;
    bool m_pending = false;
    bool m_warnedSlow = false;
    QSet<int> m_warnedKinds;

    std::unique_ptr<TilingRules> m_rules;   // só com o tiling permitido
    std::unique_ptr<TilingManager> m_tiling; // só se permitido e `enabled`
    QColor m_activeBorder{0x89, 0xb4, 0xfa};
    QColor m_inactiveBorder{0x6c, 0x70, 0x86};

    TamashiWorkspaces m_own;
    bool m_ownFirstScan = true;
    int m_ownPending = 0;        // trocas enfileiradas ainda não executadas
    int m_ownEpoch = 0;          // sobe a cada troca executada
    int m_scanEpoch = 0;         // m_ownEpoch quando a varredura em andamento começou
    QString m_hiddenPath;        // vazio = sem arquivo (teste sem caminho)
    QSet<quintptr> m_fileHidden; // o que o arquivo cita hoje
    int m_ownGen = 0;            // sobe ao sair do modo: trocas/timers antigos não valem mais
    QSet<quintptr> m_shellHiddenNow; // o que a última troca deixou escondido
    QSet<quintptr> m_graceShown;     // recém-mostradas: ainda no setShellHidden por kShowGraceMs
    qint64 m_ownHideAt = 0;          // quando a última troca escondeu janelas (ms desde a época)

    QList<WindowInfo> m_last;          // última varredura (ordem do EnumWindows)
    QHash<quintptr, QString> m_initialTitle;
    QList<quintptr> m_focusHistory;      // mais recente primeiro
    QVariantList m_windows;
    quintptr m_active = 0;
    QString m_activeAddress;
};
