#pragma once

#include <QString>
#include <QStringList>

#include <functional>
#include <optional>

// Resultado de um comando Linux traduzido para o Windows.
struct RouteResult
{
    bool handled = false;
    int exitCode = 127;
    QString stdoutText;
};

// Tabela de comandos que o Caelestia dispara (Process/execDetached). Nunca cria
// processo para comando Linux: o que não tem rota devolve {false, 127, ""}.
class CommandRouter
{
public:
    // Para o Process: só o que roda dentro do v2 (versões, lock-session). Nunca cria
    // processo, nunca desliga nem abre nada.
    static RouteResult route(const QStringList &args);

    // Para o Quickshell.execDetached (launcher, ações): route() primeiro; depois ação de
    // sessão (como o SessionManager.exec do upstream), apelido de terminal (foot, kitty,
    // alacritty, wezterm, ghostty, xdg-terminal-exec; descarta o wrap_term_launch.sh; opção
    // logo depois (-e, start) = sem rota; sem wt o programa precisa resolver para um .exe
    // absoluto pelo findExecutable e abre por esse caminho),
    // xdg-open <alvo> e comando do Windows (caminho absoluto do Windows existente ou nome
    // com .exe/.com/.bat/.cmd achado no PATH). Nome nu do Linux (sh, bash, find...) nunca
    // vira processo, mesmo existindo no PATH. Tudo sai pelo ILaunchSystem, numa volta
    // posterior do laço (openLater/sessionLater); handled=true com exitCode 0 ao rotear.
    static RouteResult routeDetached(const QStringList &args, const QString &workingDirectory = {});

    // Ponto de teste: troca o que `loginctl lock-session` faz (padrão:
    // LockWorkStation). Devolve a ação anterior.
    static std::function<void()> setLockAction(std::function<void()> action);

    // Comando sem rota avisa uma vez por comando distinto (TAMASHI2_TRACE_CMDS=1
    // avisa sempre). Ponto de teste: esquece os comandos já avisados.
    static void resetWarnings();

    // Rota extra de outro módulo (ex.: o area picker do Quickshell.Wayland põe aqui
    // `hyprctl cursorpos -j` e `wl-copy` de imagem, que precisam do Qt Gui). Olhada antes
    // das demais, no route() e no routeDetached() (detached diz qual). nullopt = não é
    // dela. Mesma chave substitui; função vazia remove.
    using ExtraRoute = std::function<std::optional<RouteResult>(const QStringList &args, bool detached)>;
    static void setExtraRoute(const QString &key, ExtraRoute route);
};
