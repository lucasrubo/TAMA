pragma Singleton

import QtQuick
import Quickshell
import Quickshell.Io
import Caelestia.Config
import qs.services
import qs.utils
import qs.modules.launcher

Searcher {
    id: root

    // Tamashi v2: lista e esquema atual vêm do SchemeCatalog/Colours (no Linux eram
    // `caelestia scheme list/get`). Ver caelestia/PATCHES.md.
    readonly property string currentScheme: `${SchemeCatalog.find(Colours.scheme)?.label ?? Colours.scheme} `
    property string currentVariant

    function transformSearch(search: string): string {
        return search.slice(`${GlobalConfig.launcher.actionPrefix}scheme `.length);
    }

    function selector(item: var): string {
        return `${item.name} ${item.flavour}`;
    }

    function reload(): void {
    }

    list: schemes.instances
    useFuzzy: GlobalConfig.launcher.useFuzzy.schemes
    keys: ["name", "flavour"]
    weights: [0.9, 0.1]

    Variants {
        id: schemes

        model: SchemeCatalog.schemes

        Scheme {}
    }

    component Scheme: QtObject {
        required property var modelData
        readonly property string name: modelData.label
        readonly property string flavour: ""
        readonly property var colours: modelData.colours

        function onClicked(list: AppList): void {
            list.screenState.launcher = false;
            Colours.setScheme(modelData.name);
        }
    }
}
