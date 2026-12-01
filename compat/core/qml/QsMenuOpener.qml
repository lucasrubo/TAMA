import QtQml
import Quickshell

// `QsMenuOpener` (Quickshell): expõe os filhos de `menu` como modelo. No compat os
// filhos vêm de `menu.entries` (extensão do QsMenuHandle).
QtObject {
    id: root

    property QsMenuHandle menu: null
    readonly property ObjectModel children: ObjectModel {}

    function reload(): void {
        children.clear();
        const list = root.menu?.entries ?? [];
        for (let i = 0; i < list.length; i++)
            children.insertObject(list[i]);
    }

    onMenuChanged: reload()
    Component.onCompleted: reload()
}
