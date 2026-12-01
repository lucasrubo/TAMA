import QtQml

// `QsMenuHandle` (Quickshell): referência a um menu (bandeja, etc.) que um
// QsMenuOpener abre. Base de QsMenuEntry.
QtObject {
    // Extensão de compat: os itens do menu, para o QsMenuOpener (menus montados em QML,
    // como o menu do Tamashi na bandeja).
    property list<QtObject> entries
}
