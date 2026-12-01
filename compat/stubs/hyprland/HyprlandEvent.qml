import QtQml

// `HyprlandEvent` (Quickshell.Hyprland): evento cru do socket (`name>>data`).
QtObject {
    property string name
    property string data

    function parse(argumentCount: int): list<string> {
        const parts = data.split(",");
        if (argumentCount <= 0 || parts.length <= argumentCount)
            return parts;
        return [...parts.slice(0, argumentCount - 1), parts.slice(argumentCount - 1).join(",")];
    }
}
