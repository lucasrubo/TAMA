# TAMA

A desktop shell for Windows 11, built on [Caelestia](https://github.com/caelestia-dots/shell).

TAMA runs the Caelestia shell on Windows: the bar, launcher, dashboard, notifications,
quick toggles, OSD and session menu. It does not replace Explorer. Underneath, a
compatibility layer re-implements the
[Quickshell](https://quickshell.org) QML API (and the Hyprland, PipeWire, MPRIS, UPower,
system tray and notification services Caelestia expects) on Win32, so the Caelestia QML
runs almost unchanged.

> Status: early and moving fast. It is used daily on Windows 11, but expect rough edges.

## Features

- **Caelestia on Windows.** The upstream QML, with every local change listed in
  [`caelestia/PATCHES.md`](caelestia/PATCHES.md).
- **Two modes.** *Explorer mode* keeps Explorer running and only hides its taskbar.
  *Takeover* replaces the Explorer shell, and a watchdog restores it if TAMA crashes.
- **Tiling window manager.** A dwindle layout for normal Windows apps: borders, opacity
  for unfocused windows, resizing by dragging an edge, its own workspaces, and per-app
  rules in `tiling-rules.json`.
- **Real Windows services.** Audio devices and per-app volume, media sessions, Wi-Fi and
  Bluetooth, battery, brightness, the system tray (with a compact mode), and toast
  notifications.
- **Colour schemes.** Built-in schemes, switchable live from the settings app
  ("grafite" is the default).
- **Automatic updates.** TAMA checks this repository's GitHub Releases. The installer it
  downloads is verified against its SHA-256 before it runs. Updates can be turned off in
  *Settings → About*.

## Install

Download `TAMA-Setup.exe` from the [latest release](../../releases/latest) and run it.
TAMA installs per user, in `%LOCALAPPDATA%\Programs\TAMA`, and needs no admin rights.

## Build

Requirements:

- Windows 11, x64
- Visual Studio 2022 with the C++ workload
- CMake 3.26 or newer, and Ninja
- Qt 6.11 for MSVC 2022 x64 (the default path is `E:\Qt\6.11.3\msvc2022_64`; set `QTDIR`
  to use another one)
- [Inno Setup 6](https://jrsoftware.org/isinfo.php), only for the installer

```bat
scripts\build.cmd            :: build\tamashi2.exe (Release)
scripts\installer2.cmd       :: dist\TAMA-Setup.exe
```

To run the tests, use `ctest --test-dir build`.

### Repository layout

| Path | What it is |
|---|---|
| `caelestia/` | Caelestia shell QML and plugin (upstream + documented patches) |
| `compat/` | Quickshell-compatible QML modules and Windows back-ends for each service |
| `src/` | The executable: takeover, Explorer mode, watchdog, autostart and helpers |
| `tests/` | Qt Test suites for the compat layer, plus build checks |
| `installer/`, `scripts/` | Inno Setup script, build, packaging and release scripts |
| `thirdparty/m3shapes` | Material 3 shapes library used by Caelestia |

## Updating Caelestia

`scripts/caelestia-sync.ps1 -Commit <sha>` pulls a new upstream commit into `caelestia/`
and prints the patched files from `PATCHES.md` so the patches can be reapplied by hand.

## Releasing

`scripts/release.ps1 -Notes "..."` builds the installer, then creates the tag `v<version>`
and a GitHub Release with `TAMA-Setup.exe` and its `.sha256` attached. The version comes
from `project(... VERSION x.y.z)` in `CMakeLists.txt`. Release notes are in English, one
change per line.

## Roadmap

See [ROADMAP.md](ROADMAP.md).

## License

TAMA is licensed under the [GNU General Public License v3.0](LICENSE), the same license
as Caelestia.

Third-party code and assets:

- [Caelestia shell](https://github.com/caelestia-dots/shell): GPL-3.0
- [m3shapes](https://github.com/soramanew/m3shapes): Apache-2.0
- Fonts: Material Symbols (Apache-2.0), Rubik and CaskaydiaCove Nerd Font (OFL-1.1). See
  [`assets/fonts/SOURCES.md`](assets/fonts/SOURCES.md).

TAMA is not affiliated with the Caelestia, Quickshell or Hyprland projects.
