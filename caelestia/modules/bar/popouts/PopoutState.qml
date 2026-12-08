import QtQuick

QtObject {
    property string currentName
    property bool hasCurrent
    // Tamashi v2: o popout está com um campo de texto aberto (balão de evento do calendário) e
    // precisa do teclado. Abrir um popout sozinho nunca pede teclado: no Windows isso rouba o
    // foco do app em uso (ver caelestia/PATCHES.md).
    property bool wantsKeyboard
    // Tamashi v2: o popout abriu sozinho com um aviso do Claude (permissão, pergunta, pronto) e
    // não fecha quando o mouse sai: fica até ser respondido, dispensado ou o tempo acabar.
    property bool pinned

    signal detachRequested(mode: string)
}
