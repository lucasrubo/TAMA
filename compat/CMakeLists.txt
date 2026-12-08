# Módulos QML com a API do Quickshell (https://quickshell.org/docs/) implementados
# para Windows. Cada módulo é uma biblioteca estática + plugin estático; quem usa
# liga o plugin e importa com:
#   Q_IMPORT_QML_PLUGIN(QuickshellPlugin)
#   Q_IMPORT_QML_PLUGIN(Quickshell_IoPlugin)
# O qmldir de cada módulo fica embutido em qrc:/qt/qml/<URI>/ (import path padrão).

set(TAMASHI_COMPAT_DEFINES NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
    TAMASHI_VERSION="${PROJECT_VERSION}")

# Arquivos QML de um módulo compat: servidos na raiz do módulo (qrc:/qt/qml/<URI>/
# <Nome>.qml, como o qmldir espera), e os de `pragma Singleton` marcados como tal.
function(tamashi_qml_files out)
    cmake_parse_arguments(A "" "" "FILES;SINGLETONS" ${ARGN})
    foreach(f IN LISTS A_FILES A_SINGLETONS)
        get_filename_component(_name ${f} NAME)
        set_source_files_properties(${f} PROPERTIES QT_RESOURCE_ALIAS ${_name})
    endforeach()
    if(A_SINGLETONS)
        set_source_files_properties(${A_SINGLETONS} PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
    endif()
    set(${out} ${A_FILES} ${A_SINGLETONS} PARENT_SCOPE)
endfunction()

# --- Quickshell.Io -----------------------------------------------------------
qt_add_library(quickshell-io STATIC)
qt_add_qml_module(quickshell-io
    URI Quickshell.Io
    VERSION 1.0
    CLASS_NAME Quickshell_IoPlugin
    PLUGIN_TARGET quickshell-ioplugin
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/Quickshell/Io
    SOURCES
        io/commandrouter.cpp io/commandrouter.h
        io/datastream.cpp io/datastream.h
        io/fileview.cpp io/fileview.h
        io/ipchandler.cpp io/ipchandler.h
        io/ipcregistry.cpp io/ipcregistry.h
        io/ipcserver.cpp io/ipcserver.h
        io/launchsystem.cpp io/launchsystem.h io/launchsystem_fake.h io/launchsystem_win.cpp
        io/process.cpp io/process.h
)
target_include_directories(quickshell-io PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE io)
target_compile_definitions(quickshell-io PRIVATE ${TAMASHI_COMPAT_DEFINES})
target_link_libraries(quickshell-io PUBLIC Qt6::Core Qt6::Qml Qt6::Network user32)
# v2/usersid.h: o cliente do --ipc confere o SID do servidor do pipe.
target_link_libraries(quickshell-io PRIVATE tamashi-v2)
# launchsystem_win.cpp: launch::openLater (src/shell/launch.*), o COM do shell:AppsFolder
# e as ações de sessão (SetSuspendState/IsPwrHibernateAllowed no powrprof; advapi32 para o
# privilégio de desligar).
target_link_libraries(quickshell-io PRIVATE tamashi-backends shell32 ole32 propsys powrprof advapi32)

# --- Quickshell --------------------------------------------------------------
# Inclui PanelWindow/QsWindow/Region (wayland/): o tipo é do URI Quickshell; só o
# attached WlrLayershell fica no Quickshell.Wayland.
set(QUICKSHELL_SOURCES
    core/desktopentries.cpp core/desktopentries.h
    core/lazyloader.cpp core/lazyloader.h
    core/misc.cpp core/misc.h
    core/models.cpp core/models.h
    core/persistentproperties.cpp core/persistentproperties.h
    core/quickshell.cpp core/quickshell.h
    core/scope.cpp core/scope.h
    core/shellroot.cpp core/shellroot.h
    core/variants.cpp core/variants.h
    wayland/floatingwindow.cpp wayland/floatingwindow.h
    wayland/layergeometry.cpp wayland/layergeometry.h
    wayland/panelwindow.cpp wayland/panelwindow.h
    wayland/reservationhub.cpp wayland/reservationhub.h
    wayland/workarea.cpp wayland/workarea.h
    wayland/region.cpp wayland/region.h
)
# Stubs em QML (menus): backends reais na fase 3. DesktopEntries/DesktopEntry são C++
# (core/desktopentries.*).
tamashi_qml_files(QUICKSHELL_QML
    FILES core/qml/QsMenuButtonType.qml core/qml/QsMenuEntry.qml
          core/qml/QsMenuHandle.qml core/qml/QsMenuOpener.qml)
qt_add_library(quickshell-core STATIC)
qt_add_qml_module(quickshell-core
    URI Quickshell
    VERSION 1.0
    CLASS_NAME QuickshellPlugin
    PLUGIN_TARGET quickshell-coreplugin
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/Quickshell
    DEPENDENCIES QtQuick
    SOURCES ${QUICKSHELL_SOURCES}
    QML_FILES ${QUICKSHELL_QML}
)
target_include_directories(quickshell-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE core wayland)
target_compile_definitions(quickshell-core PRIVATE ${TAMASHI_COMPAT_DEFINES})
target_link_libraries(quickshell-core PUBLIC
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickPrivate quickshell-io tamashi-v2)
# DesktopEntries enumera os apps numa thread de trabalho (QtConcurrent::run).
target_link_libraries(quickshell-core PRIVATE Qt6::Concurrent)
# PanelWindow reaproveita taskbar::appBar (src/shell/taskbar.cpp) para a zona exclusiva.
target_link_libraries(quickshell-core PRIVATE tamashi-backends shell32)

# --- Quickshell.Wayland --------------------------------------------------------
# O attached WlrLayershell e os enums (o estado fica no PanelWindow, em Quickshell),
# mais stubs QML de IdleInhibitor/IdleMonitor (reais na fase 3) e o ScreencopyView real
# (captura pelo IScreenshotSystem: DXGI Desktop Duplication; area picker do Win+Shift+S).
tamashi_qml_files(QUICKSHELL_WAYLAND_QML
    FILES wayland/qml/IdleInhibitor.qml wayland/qml/IdleMonitor.qml)
qt_add_library(quickshell-wayland STATIC)
qt_add_qml_module(quickshell-wayland
    URI Quickshell.Wayland
    VERSION 1.0
    CLASS_NAME Quickshell_WaylandPlugin
    PLUGIN_TARGET quickshell-waylandplugin
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/Quickshell/Wayland
    DEPENDENCIES Quickshell
    SOURCES
        wayland/layershell.cpp wayland/layershell.h
        wayland/screencopyview.cpp wayland/screencopyview.h
        wayland/screenshotsystem.cpp wayland/screenshotsystem.h wayland/screenshotsystem_fake.h
        wayland/screenshotsystem_win.cpp
    QML_FILES ${QUICKSHELL_WAYLAND_QML}
)
target_include_directories(quickshell-wayland PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} PRIVATE wayland)
target_compile_definitions(quickshell-wayland PRIVATE ${TAMASHI_COMPAT_DEFINES})
target_link_libraries(quickshell-wayland PUBLIC Qt6::Core Qt6::Qml Qt6::Quick quickshell-core)
target_link_libraries(quickshell-wayland PRIVATE Qt6::GuiPrivate Qt6::QuickPrivate quickshell-io d3d11 dxgi dwmapi)

# --- Demais URIs Quickshell.* (compat/stubs/) --------------------------------------
# Um módulo por URI, com a API do Quickshell e valores neutros (listas vazias,
# null, 0, false) até os backends do Windows chegarem (fase 3). Exceção:
# Quickshell.Widgets é implementação de verdade (afeta o layout 1:1).
# Quem usa liga ${TAMASHI_QUICKSHELL_STUB_TARGETS} e faz Q_IMPORT_QML_PLUGIN de
# cada <URI com _>Plugin (ex.: Quickshell_Services_MprisPlugin).
set(TAMASHI_QUICKSHELL_STUB_TARGETS)
function(tamashi_qs_stub target uri)
    cmake_parse_arguments(A "" "" "FILES;SINGLETONS;SOURCES" ${ARGN})
    string(REPLACE "." "/" _path ${uri})
    string(REPLACE "." "_" _class ${uri})
    tamashi_qml_files(_qml FILES ${A_FILES} SINGLETONS ${A_SINGLETONS})
    qt_add_library(${target} STATIC)
    qt_add_qml_module(${target}
        URI ${uri}
        VERSION 1.0
        CLASS_NAME ${_class}Plugin
        PLUGIN_TARGET ${target}plugin
        OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/${_path}
        DEPENDENCIES QtQuick Quickshell
        SOURCES ${A_SOURCES}
        QML_FILES ${_qml}
    )
    foreach(_src IN LISTS A_SOURCES)
        get_filename_component(_dir ${_src} DIRECTORY)
        target_include_directories(${target} PRIVATE ${_dir})
    endforeach()
    target_compile_definitions(${target} PRIVATE ${TAMASHI_COMPAT_DEFINES})
    target_link_libraries(${target} PUBLIC Qt6::Core Qt6::Qml Qt6::Quick quickshell-core)
    set(TAMASHI_QUICKSHELL_STUB_TARGETS ${TAMASHI_QUICKSHELL_STUB_TARGETS} ${target} ${target}plugin PARENT_SCOPE)
endfunction()

set(_s ${CMAKE_CURRENT_SOURCE_DIR}/stubs)
# Quickshell.Hyprland mistura C++ e QML num módulo só (um URI = um qt_add_qml_module):
# GlobalShortcut é o tipo C++ de compat/shortcuts/ (hook de teclado, Task 9); os demais
# tipos continuam stubs QML de compat/stubs/hyprland/.
set(_k ${CMAKE_CURRENT_SOURCE_DIR}/shortcuts)
tamashi_qs_stub(quickshell-hyprland Quickshell.Hyprland
    SOURCES ${_k}/chord.cpp ${_k}/chord.h ${_k}/globalshortcut.cpp ${_k}/globalshortcut.h
            ${_k}/keyboardhook.cpp ${_k}/keyboardhook.h
            ${_s}/hyprland/windowsystem.h ${_s}/hyprland/windowsystem.cpp
            ${_s}/hyprland/windowsystem_win.cpp
            ${_s}/hyprland/windowsystem_fake.h ${_s}/hyprland/windowsystem_fake.cpp
            ${_s}/hyprland/virtualdesktops.h ${_s}/hyprland/virtualdesktops.cpp
            ${_s}/hyprland/virtualdesktops_win.cpp ${_s}/hyprland/vdcom.h
            ${_s}/hyprland/virtualdesktops_fake.h ${_s}/hyprland/virtualdesktops_fake.cpp
            ${_s}/hyprland/hyprdispatch.h ${_s}/hyprland/hyprdispatch.cpp
            ${_s}/hyprland/hyprbackend.h ${_s}/hyprland/hyprbackend.cpp
            ${_s}/hyprland/tiling.h ${_s}/hyprland/tiling.cpp
            ${_s}/hyprland/tilingrules.h ${_s}/hyprland/tilingrules.cpp
            ${_s}/hyprland/tilingmanager.h ${_s}/hyprland/tilingmanager.cpp
            ${_s}/hyprland/tamashiworkspaces.h ${_s}/hyprland/tamashiworkspaces.cpp
            ${_s}/hyprland/focusgrab.h ${_s}/hyprland/focusgrab.cpp
    FILES ${_s}/hyprland/HyprlandEvent.qml
          ${_s}/hyprland/HyprlandMonitor.qml
          ${_s}/hyprland/HyprlandToplevel.qml ${_s}/hyprland/HyprlandWorkspace.qml
    SINGLETONS ${_s}/hyprland/Hyprland.qml)
# Mapa de teclas embutido (:/tamashi/shortcuts/caelestia-keys.json).
qt_add_resources(quickshell-hyprland tamashi_shortcut_keys
    PREFIX /tamashi/shortcuts
    BASE ${_k}
    FILES ${_k}/caelestia-keys.json)
target_link_libraries(quickshell-hyprland PUBLIC user32)
# HyprBackend/IWindowSystem: appwin:: (src/windows/appwindows.*), DWM, COM do
# IVirtualDesktopManager; a varredura roda por QtConcurrent::run.
target_link_libraries(quickshell-hyprland PRIVATE tamashi-backends dwmapi ole32 shell32 advapi32 uuid Qt6::Concurrent quickshell-wayland)
# (quickshell-wayland: o fade por overlay captura a região pelo IScreenshotSystem; sem ciclo)
target_include_directories(quickshell-hyprland PUBLIC ${_s})
tamashi_qs_stub(quickshell-widgets Quickshell.Widgets
    SOURCES ${_s}/widgets/wrappermanager.cpp ${_s}/widgets/wrappermanager.h
    FILES ${_s}/widgets/ClippingRectangle.qml ${_s}/widgets/ClippingWrapperRectangle.qml
          ${_s}/widgets/IconImage.qml ${_s}/widgets/WrapperItem.qml
          ${_s}/widgets/WrapperMouseArea.qml ${_s}/widgets/WrapperRectangle.qml)
tamashi_qs_stub(quickshell-bluetooth Quickshell.Bluetooth
    FILES ${_s}/bluetooth/BluetoothAdapter.qml ${_s}/bluetooth/BluetoothAdapterState.qml
          ${_s}/bluetooth/BluetoothDevice.qml ${_s}/bluetooth/BluetoothDeviceState.qml
    SINGLETONS ${_s}/bluetooth/Bluetooth.qml)
tamashi_qs_stub(quickshell-pipewire Quickshell.Services.Pipewire
    SOURCES ${_s}/pipewire/audiosystem.h ${_s}/pipewire/audiosystem.cpp
            ${_s}/pipewire/audiosystem_win.cpp ${_s}/pipewire/policyconfig.h
            ${_s}/pipewire/audiosystem_fake.h ${_s}/pipewire/audiosystem_fake.cpp
            ${_s}/pipewire/audiobackend.h ${_s}/pipewire/audiobackend.cpp
            ${_s}/pipewire/pipewire.h ${_s}/pipewire/pipewire.cpp
    FILES ${_s}/pipewire/PwObjectTracker.qml)
# IAudioSystem (audiosystem*.cpp): Core Audio + IPolicyConfig (ole32/uuid), FileDescription
# do exe (version), nome indireto da sessão (SHLoadIndirectString, shlwapi); v2/system.h.
target_link_libraries(quickshell-pipewire PRIVATE tamashi-v2 ole32 uuid version shlwapi Qt6::Concurrent)
target_include_directories(quickshell-pipewire PUBLIC ${_s})
tamashi_qs_stub(quickshell-mpris Quickshell.Services.Mpris
    SOURCES ${_s}/mpris/mediasystem.h ${_s}/mpris/mediasystem.cpp
            ${_s}/mpris/mediasystem_win.cpp
            ${_s}/mpris/mediasystem_fake.h ${_s}/mpris/mediasystem_fake.cpp
            ${_s}/mpris/mediabackend.h ${_s}/mpris/mediabackend.cpp
            ${_s}/mpris/mpris.h ${_s}/mpris/mpris.cpp
    FILES ${_s}/mpris/MprisLoopState.qml ${_s}/mpris/MprisPlaybackState.qml)
# IMediaSystem (mediasystem*.cpp): C++/WinRT do SDK (windowsapp), nome de exibição do app
# por shell:AppsFolder (shell32/ole32); v2/paths.h e v2/system.h.
target_link_libraries(quickshell-mpris PRIVATE tamashi-v2 windowsapp ole32 shell32 Qt6::Concurrent)
target_include_directories(quickshell-mpris PUBLIC ${_s})
tamashi_qs_stub(quickshell-upower Quickshell.Services.UPower
    FILES ${_s}/upower/PerformanceDegradationReason.qml ${_s}/upower/PowerProfile.qml
          ${_s}/upower/UPowerDevice.qml ${_s}/upower/UPowerDeviceState.qml ${_s}/upower/UPowerDeviceType.qml
    SINGLETONS ${_s}/upower/PowerProfiles.qml ${_s}/upower/UPower.qml)
tamashi_qs_stub(quickshell-notifications Quickshell.Services.Notifications
    SOURCES ${_s}/notifications/notifsystem.h ${_s}/notifications/notifsystem.cpp
            ${_s}/notifications/notifsystem_fake.h ${_s}/notifications/notifsystem_win.cpp
            ${_s}/notifications/notifications.h ${_s}/notifications/notifications.cpp
    FILES ${_s}/notifications/NotificationCloseReason.qml ${_s}/notifications/NotificationUrgency.qml)
# Notificações do Windows (notifsystem_win.cpp): UserNotificationListener (C++/WinRT), banco da
# Central (winsqlite3), faixas no registro (advapi32), abrir o app (shell32/ole32); v2/paths.h.
target_link_libraries(quickshell-notifications PRIVATE tamashi-v2 windowsapp winsqlite3 advapi32 shell32 ole32)
target_include_directories(quickshell-notifications PUBLIC ${_s})
tamashi_qs_stub(quickshell-systemtray Quickshell.Services.SystemTray
    SOURCES ${_s}/systemtray/traywire.h ${_s}/systemtray/traywire.cpp
            ${_s}/systemtray/systemtray.h ${_s}/systemtray/systemtray.cpp
            ${_s}/systemtray/systemtray_win.cpp
    FILES ${_s}/systemtray/Category.qml ${_s}/systemtray/Status.qml)
# Bandeja (systemtray*.cpp): Shell_TrayWnd própria sem Explorer (user32); v2/system.h.
# tamashi-backends: taskbar::setTrayYield (AppBars do v2 passam direto ao Explorer no modo Explorer).
target_link_libraries(quickshell-systemtray PRIVATE tamashi-v2 tamashi-backends user32 Qt6::Quick)
target_include_directories(quickshell-systemtray PUBLIC ${_s})
# Controles rápidos do Windows (Tamashi.Toggles, singleton WinToggles) para o card de quick
# toggles: rádios/avião/hotspot do v1 (tamashi-backends: hardware::), energia (powrprof),
# registro (advapi32), Lupa/Narrador/Legendas (shell32), projeção e teclas de aderência (user32).
tamashi_qs_stub(quickshell-toggles Tamashi.Toggles
    SOURCES ${_s}/toggles/togglesystem.h ${_s}/toggles/togglesystem.cpp
            ${_s}/toggles/togglesystem_fake.h ${_s}/toggles/togglesystem_win.cpp
            ${_s}/toggles/wintoggles.h ${_s}/toggles/wintoggles.cpp)
target_link_libraries(quickshell-toggles PRIVATE tamashi-v2 tamashi-backends powrprof advapi32 shell32 ole32 user32
    iphlpapi bthprops shlwapi) # rede com fio, adaptador Bluetooth, nome do teclado
target_include_directories(quickshell-toggles PUBLIC ${_s})
# Atualização automática pelos GitHub Releases (Tamashi.Update, singleton Updater): rede (TLS do
# Qt), v2/paths.h para o update.json. O repositório vem de TAMA_UPDATE_REPO.
set(TAMA_UPDATE_REPO "lucasrubo/TAMA" CACHE STRING "Repositório GitHub (dono/nome) das atualizações")
tamashi_qs_stub(quickshell-update Tamashi.Update
    SOURCES ${_s}/update/updater.h ${_s}/update/updater.cpp)
target_link_libraries(quickshell-update PRIVATE tamashi-v2 Qt6::Network)
target_compile_definitions(quickshell-update PRIVATE TAMA_UPDATE_REPO="${TAMA_UPDATE_REPO}"
    TAMA_VERSION="${PROJECT_VERSION}")
target_include_directories(quickshell-update PUBLIC ${_s})
# Integração com o Claude Code (Tamashi.Claude, singletons ClaudeSessions, ClaudeUsage e
# ClaudeConfig): hooks pelo pipe "tamashi2-claude" (o tamashi2-hook.exe é do CMakeLists raiz),
# uso pelos transcripts de ~/.claude/projects e limites pela API do /usage (rede).
set(_c ${CMAKE_CURRENT_SOURCE_DIR}/claude)
tamashi_qs_stub(quickshell-claude Tamashi.Claude
    SOURCES ${_c}/claudeconfig.h ${_c}/claudeconfig.cpp
            ${_c}/claudesessions.h ${_c}/claudesessions.cpp
            ${_c}/claudeusage.h ${_c}/claudeusage.cpp
            ${_c}/hookevent.h ${_c}/hookevent.cpp
            ${_c}/hookinstaller.h ${_c}/hookinstaller.cpp
            ${_c}/holdpolicy.h ${_c}/holdpolicy.cpp
            ${_c}/sessiontracker.h ${_c}/sessiontracker.cpp
            ${_c}/contextusage.h ${_c}/contextusage.cpp
            ${_c}/oauthrefresh.h ${_c}/oauthrefresh.cpp
            ${_c}/ancestors.h ${_c}/ancestors.cpp)
target_link_libraries(quickshell-claude PRIVATE tamashi-v2 Qt6::Network user32)
target_include_directories(quickshell-claude PUBLIC ${_c})
tamashi_qs_stub(quickshell-pam Quickshell.Services.Pam
    FILES ${_s}/pam/PamContext.qml ${_s}/pam/PamError.qml ${_s}/pam/PamResult.qml)
set(TAMASHI_QUICKSHELL_STUB_TARGETS ${TAMASHI_QUICKSHELL_STUB_TARGETS} PARENT_SCOPE)

