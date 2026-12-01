#pragma once

// Modo Explorer (sem takeover): o Explorer continua rodando (Configurações, Win+V, áreas de
// trabalho do Windows...) e o v2 só tira a barra de tarefas dele da frente. Sonda de
// 2026-11-25: com o
// "ocultar automaticamente" ligado, ShowWindow(SW_HIDE) na Shell_TrayWnd fica escondida e a
// área de trabalho não perde faixa.

namespace v2::explorermode {

// Esconde as barras do Explorer (Shell_TrayWnd e Shell_SecondaryTrayWnd de outro processo) e
// as esconde de novo quando o Explorer as mostra (Win, Explorer reiniciado). Chamar na thread
// principal, com o loop de eventos rodando. Sem efeito com o sistema falso ou nos testes.
void start();
// Mostra as barras de volta (saída normal). Idempotente.
void stop();
// Só mostra as barras de volta, sem estado: para o watchdog depois de uma queda.
void showExplorerTaskbars();

bool active();

} // namespace v2::explorermode
