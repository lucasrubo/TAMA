// Quando a ilha segura um hook que espera resposta e quando solta na hora (só QtCore).
// Testes: tests/claude/claude_test.cpp.
#pragma once

#include "hookevent.h"

#include <QString>
#include <QStringList>

namespace claude {

// "permission" | "question" | "done" (Stop); vazio pros que não esperam.
QString alertType(Kind kind);
// Permissão/pergunta → holdAsk, Stop → holdDone, resto 0.
int holdSeconds(Kind kind, int holdAsk, int holdDone);
// holdAsk/holdDone da config no conjunto {0, 10, 20, 30, 60, 120}: o mais perto (empate → o menor).
int clampHold(int sec);

struct HoldInput {
    Kind kind = Kind::Unknown;
    QString mode = QStringLiteral("open"); // claude.alerts.<tipo>: "open" | "pulse" | "off"
    int holdSec = 0;
    bool quiet = true;          // claude.quiet
    bool fullscreenApp = false; // Shell.fullscreenApp
    bool hiddenProject = false; // projeto em claude.hiddenProjects
    bool sessionFocused = false; // janela em primeiro plano é de um ancestral do hook
    bool desktop = false;        // sessão do Claude Desktop
    bool interactiveDesktop = false; // claude.interactiveDesktop
    bool stopHookActive = false;
};

// false = soltar na hora (sem decisão).
bool shouldHold(const HoldInput &in);
// Pulso/som fazem sentido: false com a janela da sessão em foco ou Silêncio + tela cheia.
bool isLoud(const HoldInput &in);

// Caminhos dos exes dos ancestrais, do pai à raiz. Desktop = um claude.exe da pasta do
// app (WindowsApps\Claude_ / AnthropicClaude) ou um claude.exe acima do primeiro
// (o primeiro é o próprio CLI nativo; o Desktop roda o CLI embutido dele).
bool isDesktopChain(const QStringList &exePaths);

// Explorer/sihost: donos da área de trabalho e de janelas do sistema, nunca "a janela da sessão".
bool isShellHost(const QString &exePath);
// A janela em primeiro plano (do processo fgPid) é da sessão: fgPid é um dos ancestrais e não é
// um processo do shell do Windows. exePaths alinhado com ancestors (pode faltar).
bool sessionFocused(qint64 fgPid, const QList<qint64> &ancestors, const QStringList &exePaths);

}
