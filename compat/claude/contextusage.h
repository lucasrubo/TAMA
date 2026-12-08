// Contexto % e título de uma sessão do Claude Code, lidos do fim do transcript (.jsonl), só QtCore.
// Testes: tests/claude/claude_test.cpp.
#pragma once

#include <QString>

namespace claude {

struct ContextUsage {
    qint64 used = 0;   // input + cache lido + cache escrito da última resposta
    qint64 window = 0; // tamanho da janela do modelo
    QString model;
    QString title; // último custom-title (nome dado pelo app ou pelo /rename), ou vazio
    double ratio() const { return window > 0 ? double(used) / double(window) : 0.0; }
};

// Lê só os últimos tailBytes do arquivo; sem arquivo ou sem uso → used 0.
// O Claude regrava o custom-title de tempos em tempos, então o fim basta.
ContextUsage readContextUsage(const QString &transcriptPath, qint64 tailBytes = 256 * 1024);
// "[1m]" ou "-1m" no id → 1'000'000; senão 200'000.
qint64 contextWindow(const QString &model);

}
