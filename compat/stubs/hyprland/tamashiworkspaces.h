#pragma once

// Modelo puro das áreas de trabalho próprias do Tamashi (1..kMax), usadas quando o
// Explorer está fechado e a API de áreas virtuais do Windows não existe. Só QtCore: não
// toca em janela nenhuma; devolve o que esconder/mostrar/focar e quem chama executa.

#include <QHash>
#include <QList>
#include <QSet>
#include <QtGlobal>

struct WsSwitch {
    QList<quintptr> hide, show;
    quintptr focus = 0;
};

class TamashiWorkspaces
{
public:
    static constexpr int kMax = 10;

    // Cada varredura: janelas novas → área atual (as da 1ª varredura → 1); fechadas saem.
    void sync(const QList<quintptr> &present, bool firstScan);
    WsSwitch switchTo(int id);                  // 1..kMax (preso); mesmo id = vazio
    WsSwitch moveWindow(quintptr hwnd, int id); // a janela vai pra área id; esconde se id != atual
    void noteFocus(quintptr hwnd);              // última focada por área
    int current() const { return m_cur; }
    int workspaceOf(quintptr hwnd) const;       // 0 = desconhecida
    QList<int> existing() const;                // com janela ou a atual, em ordem
    QSet<quintptr> hidden() const;              // as das áreas não atuais

private:
    static int clampId(int id);
    QList<quintptr> inWorkspace(int id) const;

    int m_cur = 1;
    QList<quintptr> m_order;       // ordem de chegada (resultado estável)
    QHash<quintptr, int> m_ws;
    QHash<int, quintptr> m_lastFocus;
};
