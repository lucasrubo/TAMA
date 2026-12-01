# Roadmap

What is done, what is next and what is still open. Ideas and pull requests are welcome.

## Done

- Caelestia QML running on Windows through a Quickshell-compatible layer
- Explorer mode and takeover (replacing the Explorer shell), with a watchdog and crash recovery
- Bar with workspaces, an active-window title, status icons and a system tray (with a compact mode)
- Launcher with apps (Store apps included), actions and colour schemes
- Dashboard with media, weather, calendar and system stats
- Audio: output and input devices and per-app volume (WASAPI)
- Media sessions (GlobalSystemMediaTransportControls)
- Notifications: Windows toasts shown in the shell
- Quick toggles: Wi-Fi, Bluetooth, airplane mode, hotspot and power mode
- OSD for volume and brightness, with the power menu; session actions need a double click
- Tiling window manager (dwindle), with edge resizing and its own workspaces
- Built-in colour schemes, switchable live from the settings app
- Per-user installer (Inno Setup)
- Automatic updates from GitHub Releases

## Next

- Audio visualiser and beat detection (WASAPI loopback for the cava and beat-tracker services)
- Colour schemes generated from the wallpaper
- Better multi-monitor support (a bar per monitor, and workspaces per monitor)
- A lock screen in the Caelestia style, keeping Windows' secure desktop for the actual unlock
- English and Portuguese across the settings app
- Signed releases (code signing for the installer and the executable)

## Open questions

- Light theme variants of the built-in schemes
- How far to follow Caelestia upstream, versus diverging where Windows needs it
