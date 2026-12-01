#pragma once

// Janelas de outros programas que o Tamashi escondeu (áreas de trabalho próprias,
// <stateDir>/hidden-windows.json). O arquivo é a rede de segurança: se o v2 cair, o
// watchdog/--restore/próximo início mostram as janelas de volta (nenhuma pode ficar
// invisível para sempre). Ler nunca lança nem cai, seja o que for que esteja no disco.

#include <QList>
#include <QString>

namespace v2 {

class ISystem;

struct HiddenWindow {
    quintptr hwnd = 0;
    quint32 pid = 0;
    QString cls; // GetClassName (identidade do HWND, junto com o pid)
};

QString hiddenWindowsPath(const QString &stateDir);
// Grava a lista (QSaveFile, atômico) como {"version":1,"owner":<pid>,"windows":[...]}. O dono
// é quem escondeu as janelas (owner = 0: este processo). Lista vazia apaga o arquivo.
// Devolve se deu certo.
bool writeHiddenWindows(const QString &path, const QList<HiddenWindow> &list, quint32 owner = 0);
// Mostra cada janela do arquivo que ainda é a mesma (ISystem::windowMatches: HWND fechado
// ou reaproveitado por outro processo é ignorado), apaga o arquivo (também se ilegível) e
// devolve quantas mostrou. Sem arquivo: 0, sem tocar em nada. Aceita também o formato antigo
// (só um array, sem dono).
// Dono: se o arquivo cita como dono outro tamashi2.exe VIVO (ISystem::processAlive; que não é
// este processo), as janelas são dele: não mostra nada e deixa o arquivo (0). Vale
// `ignoreLiveOwner` = true nos caminhos de emergência (watchdog, --restore), em que o dono
// vivo pode estar travado e nenhuma janela pode ficar invisível.
int restoreHiddenWindows(ISystem *sys, const QString &path, bool ignoreLiveOwner = false);

} // namespace v2
