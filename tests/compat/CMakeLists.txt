# Testes dos módulos compat (Quickshell / Quickshell.Io). Os plugins são estáticos,
# então o QML importa os módulos sem import path; o PATH aponta para as DLLs do Qt.
get_target_property(_qt_core_dll Qt6::Core IMPORTED_LOCATION_RELEASE)
if(NOT _qt_core_dll)
    get_target_property(_qt_core_dll Qt6::Core IMPORTED_LOCATION)
endif()
get_filename_component(TAMASHI_QT_BIN_DIR "${_qt_core_dll}" DIRECTORY)
# Plugins do Qt instalado: o build/ só tem o platforms/qwindows do windeployqt, e o
# tamashi2.exe rodado pelos testes precisa do offscreen.
get_filename_component(TAMASHI_QT_PLUGIN_DIR "${TAMASHI_QT_BIN_DIR}/../plugins" ABSOLUTE)

function(tamashi_compat_test name)
    qt_add_executable(${name} ${name}.cpp)
    # Fora de build/: lá ficam DLLs do Qt copiadas pelo windeployqt (às vezes de
    # outra versão), e a pasta do exe vence o PATH na busca de DLL.
    set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
    target_link_libraries(${name} PRIVATE
        Qt6::Test Qt6::Qml Qt6::Quick tamashi-v2
        quickshell-core quickshell-io quickshell-wayland
        quickshell-coreplugin quickshell-ioplugin quickshell-waylandplugin)
    add_test(NAME ${name} COMMAND ${name})
    set_tests_properties(${name} PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen")
endfunction()

tamashi_compat_test(tst_core)
tamashi_compat_test(tst_io)
tamashi_compat_test(tst_panel)
tamashi_compat_test(tst_workarea)
# Area picker (ScreencopyView, cursorpos, wl-copy de imagem): só o FakeScreenshotSystem.
tamashi_compat_test(tst_screencopy)
# Apps do launcher (DesktopEntries/ILaunchSystem): só com o FakeLaunchSystem.
tamashi_compat_test(tst_apps)
# Janelas do Windows no Hyprland (IWindowSystem/HyprBackend): só com o FakeWindowSystem.
tamashi_compat_test(tst_hyprland)
target_link_libraries(tst_hyprland PRIVATE quickshell-hyprland quickshell-hyprlandplugin)
target_include_directories(tst_hyprland PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/hyprland)
# Motor dwindle do gerenciador de janelas: árvore pura (só QtCore).
tamashi_compat_test(tst_tiling)
target_link_libraries(tst_tiling PRIVATE quickshell-hyprland quickshell-hyprlandplugin)
target_include_directories(tst_tiling PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/hyprland)
# Modelo puro das áreas de trabalho próprias do Tamashi (só QtCore).
tamashi_compat_test(tst_tamashiworkspaces)
target_link_libraries(tst_tamashiworkspaces PRIVATE quickshell-hyprland quickshell-hyprlandplugin)
target_include_directories(tst_tamashiworkspaces PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/hyprland)
# Gerenciador de janelas (TilingManager) com o FakeWindowSystem.
tamashi_compat_test(tst_tilingmanager)
target_link_libraries(tst_tilingmanager PRIVATE quickshell-hyprland quickshell-hyprlandplugin)
target_include_directories(tst_tilingmanager PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/hyprland)
# Áudio do Windows no Pipewire (IAudioSystem): só funções puras e o FakeAudioSystem.
tamashi_compat_test(tst_tilingrules)
target_link_libraries(tst_tilingrules PRIVATE quickshell-hyprland quickshell-hyprlandplugin)
target_include_directories(tst_tilingrules PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/hyprland)

tamashi_compat_test(tst_audio)
target_link_libraries(tst_audio PRIVATE quickshell-pipewire quickshell-pipewireplugin)
target_include_directories(tst_audio PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/pipewire)
# warmUp com quit pedido durante a espera (processo próprio: o exit estraga o resto).
tamashi_compat_test(tst_audioquit)
target_link_libraries(tst_audioquit PRIVATE quickshell-pipewire quickshell-pipewireplugin)
target_include_directories(tst_audioquit PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/pipewire)
# Mídia do Windows no Mpris (IMediaSystem): só funções puras e o FakeMediaSystem.
tamashi_compat_test(tst_media)
target_link_libraries(tst_media PRIVATE quickshell-mpris quickshell-mprisplugin)
target_include_directories(tst_media PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/mpris)
# Notificações do Windows (INotificationSystem): só o FakeNotificationSystem.
tamashi_compat_test(tst_notifications)
target_link_libraries(tst_notifications PRIVATE quickshell-notifications quickshell-notificationsplugin)
target_include_directories(tst_notifications PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/notifications)
# Controles rápidos do Windows (Tamashi.Toggles): só o FakeToggleSystem e funções puras.
tamashi_compat_test(tst_toggles)
target_link_libraries(tst_toggles PRIVATE quickshell-toggles quickshell-togglesplugin)
target_include_directories(tst_toggles PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/toggles)
# Atualizador (Tamashi.Update): versões e o singleton no QML, sem rede.
tamashi_compat_test(tst_updater)
target_link_libraries(tst_updater PRIVATE quickshell-update quickshell-updateplugin)
target_include_directories(tst_updater PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/update)
# Bandeja do Windows no SystemTray: protocolo puro e o modelo, nunca o host real.
tamashi_compat_test(tst_systemtray)
target_link_libraries(tst_systemtray PRIVATE quickshell-systemtray quickshell-systemtrayplugin)
target_include_directories(tst_systemtray PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/systemtray)

# Plugin C++ do Caelestia (compat/caelestia-plugin.cmake): carrega cada módulo QML.
qt_add_executable(tst_plugin tst_plugin.cpp)
set_target_properties(tst_plugin PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_plugin PRIVATE Qt6::Test Qt6::Qml Qt6::Quick ${TAMASHI_CAELESTIA_PLUGIN_TARGETS})
# imagecache.hpp (teste do diretório do cache de imagens).
target_include_directories(tst_plugin PRIVATE ${TAMASHI_CAELESTIA_PLUGIN_DIR}/src/Caelestia/Multimedia)
add_test(NAME tst_plugin COMMAND tst_plugin)
set_tests_properties(tst_plugin PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI_QML_IMPORT_PATH=set:${CMAKE_BINARY_DIR}/qml")

# shell.qml inteiro (build/qml/qs) com todos os módulos compat + plugin do Caelestia.
qt_add_executable(tst_stubs tst_stubs.cpp)
set_target_properties(tst_stubs PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_stubs PRIVATE Qt6::Test Qt6::Qml Qt6::Quick tamashi-v2 tamashi-qml-modules)
add_dependencies(tst_stubs qs-stage)
add_test(NAME tst_stubs COMMAND tst_stubs)
set_tests_properties(tst_stubs PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI_QML_IMPORT_PATH=set:${CMAKE_BINARY_DIR}/qml")

# Módulo M3Shapes (compat/m3shapes.cmake): MaterialShape com morph, todas as formas.
qt_add_executable(tst_m3shapes tst_m3shapes.cpp)
set_target_properties(tst_m3shapes PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_m3shapes PRIVATE Qt6::Test Qt6::Qml Qt6::Quick ${TAMASHI_M3SHAPES_TARGETS})
add_test(NAME tst_m3shapes COMMAND tst_m3shapes)
set_tests_properties(tst_m3shapes PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen")

# Itens do Caelestia com shader próprio numa janela real (QPA windows, D3D11): os .qsb
# precisam de HLSL. Abre uma janela comum (sem AppBar) e a fecha no fim.
qt_add_executable(tst_render tst_render.cpp)
set_target_properties(tst_render PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_render PRIVATE Qt6::Test Qt6::Qml Qt6::Quick tamashi-qml-modules)
add_test(NAME tst_render COMMAND tst_render)
set_tests_properties(tst_render PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:windows;QSG_RHI_BACKEND=set:d3d11;TAMASHI_QML_IMPORT_PATH=set:${CMAKE_BINARY_DIR}/qml")

# Fontes embutidas (assets/fonts): as três famílias carregam e a ligadura de ícone vira glifo.
qt_add_executable(tst_fonts tst_fonts.cpp)
set_target_properties(tst_fonts PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_fonts PRIVATE Qt6::Test Qt6::Qml Qt6::Quick tamashi-v2)
target_compile_definitions(tst_fonts PRIVATE TAMASHI_FONTS_DIR="${CMAKE_SOURCE_DIR}/assets/fonts")
add_test(NAME tst_fonts COMMAND tst_fonts)
set_tests_properties(tst_fonts PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen")

# Identidade do v2 (src/v2/identity.*, stateDir com TAMASHI2_STATE_DIR).
qt_add_executable(tst_identity tst_identity.cpp)
set_target_properties(tst_identity PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_identity PRIVATE Qt6::Test tamashi-v2)
add_test(NAME tst_identity COMMAND tst_identity)
set_tests_properties(tst_identity PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen")

# Log rotativo e marcador de queda (src/v2/crash.*); roda o tamashi2.exe --crash-test.
qt_add_executable(tst_crash tst_crash.cpp)
set_target_properties(tst_crash PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_crash PRIVATE Qt6::Test tamashi-v2)
add_dependencies(tst_crash tamashi2)
add_test(NAME tst_crash COMMAND tst_crash)
set_tests_properties(tst_crash PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;QT_PLUGIN_PATH=set:${TAMASHI_QT_PLUGIN_DIR};TAMASHI2_EXE=set:$<TARGET_FILE:tamashi2>")

# Arquivo de estado do takeover (src/v2/takeoverstate.*).
qt_add_executable(tst_takeoverstate tst_takeoverstate.cpp)
set_target_properties(tst_takeoverstate PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_takeoverstate PRIVATE Qt6::Test tamashi-v2)
add_test(NAME tst_takeoverstate COMMAND tst_takeoverstate)
set_tests_properties(tst_takeoverstate PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen")

# Motor do takeover (src/v2/takeover.*, src/v2/system*): só com ISystem falso.
qt_add_executable(tst_takeover tst_takeover.cpp)
set_target_properties(tst_takeover PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_takeover PRIVATE Qt6::Test tamashi-v2)
add_test(NAME tst_takeover COMMAND tst_takeover)
set_tests_properties(tst_takeover PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI2_SYSTEM=unset:;TAMASHI2_STATE_DIR=unset:")

# Watchdog do v2 (src/v2/watchdog.*, hangdetector.h): roda o tamashi2.exe --watchdog
# com o sistema falso; o único processo derrubado é um dummy lançado pelo teste.
qt_add_executable(tst_watchdog tst_watchdog.cpp)
set_target_properties(tst_watchdog PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_watchdog PRIVATE Qt6::Test tamashi-v2)
add_dependencies(tst_watchdog tamashi2)
add_test(NAME tst_watchdog COMMAND tst_watchdog)
set_tests_properties(tst_watchdog PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI2_SYSTEM=unset:;TAMASHI2_STATE_DIR=unset:;TAMASHI2_HEARTBEAT_NAME=unset:;TAMASHI2_EXE=set:$<TARGET_FILE:tamashi2>")

# Partida e saída do tamashi2.exe (src/main.cpp, src/v2/startup.*, src/v2/wallpaper.*): só
# com o sistema falso, --no-ui e pasta de estado/escopo/batimento próprios.
qt_add_executable(tst_startup tst_startup.cpp)
set_target_properties(tst_startup PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_startup PRIVATE Qt6::Test tamashi-v2)
add_dependencies(tst_startup tamashi2)
add_test(NAME tst_startup COMMAND tst_startup)
set_tests_properties(tst_startup PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI2_SYSTEM=unset:;TAMASHI2_STATE_DIR=unset:;TAMASHI2_HEARTBEAT_NAME=unset:;QT_PLUGIN_PATH=set:${TAMASHI_QT_PLUGIN_DIR};TAMASHI2_EXE=set:$<TARGET_FILE:tamashi2>")

# Partida automatica (src/v2/autostartv2.*): so com FakeRunner, nunca o schtasks real.
qt_add_executable(tst_autostart tst_autostart.cpp)
set_target_properties(tst_autostart PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_autostart PRIVATE Qt6::Test tamashi-v2)
add_test(NAME tst_autostart COMMAND tst_autostart)
set_tests_properties(tst_autostart PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI2_STATE_DIR=unset:")

# Atalhos globais do Caelestia (compat/shortcuts/): parser, matcher, HookCore e o mapa.
# Nenhum teste instala o hook real, exceto realHookSmoke com TST_SHORTCUTS_HOOK=1 (opcional).
qt_add_executable(tst_shortcuts tst_shortcuts.cpp)
set_target_properties(tst_shortcuts PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(tst_shortcuts PRIVATE Qt6::Test Qt6::Qml Qt6::Quick
    quickshell-core quickshell-coreplugin quickshell-hyprland quickshell-hyprlandplugin)
target_compile_definitions(tst_shortcuts PRIVATE TAMASHI_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_test(NAME tst_shortcuts COMMAND tst_shortcuts)
set_tests_properties(tst_shortcuts PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI2_ACCEPT_INJECTED_KEYS=unset:")

# IPC por linha de comando (compat/io/ipcregistry.*, ipcserver.*): handlers QML inline e
# um teste de ponta a ponta com o tamashi2.exe --no-ui --ipc-server (sistema falso, alvo selftest).
tamashi_compat_test(tst_ipc)
target_link_libraries(tst_ipc PRIVATE Qt6::Network)
target_compile_definitions(tst_ipc PRIVATE TAMASHI_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
add_dependencies(tst_ipc tamashi2)
set_tests_properties(tst_ipc PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${TAMASHI_QT_BIN_DIR};QT_QPA_PLATFORM=set:offscreen;TAMASHI2_SYSTEM=unset:;TAMASHI2_STATE_DIR=unset:;TAMASHI2_HEARTBEAT_NAME=unset:;TAMASHI2_IPC_SELFTEST=unset:;QT_PLUGIN_PATH=set:${TAMASHI_QT_PLUGIN_DIR};TAMASHI2_EXE=set:$<TARGET_FILE:tamashi2>")

# Marca todo processo de teste (e os tamashi2.exe que ele lança): o ILaunchSystem nunca
# é o real (compat/io/launchsystem.cpp), nem nos testes que carregam o shell inteiro
# (tst_stubs: o launcher e o Icons.getAppIcon tocam o DesktopEntries).
get_property(_tamashi_compat_tests DIRECTORY PROPERTY TESTS)
foreach(_t IN LISTS _tamashi_compat_tests)
    set_property(TEST ${_t} APPEND PROPERTY ENVIRONMENT_MODIFICATION "TAMASHI2_TESTING=set:1")
endforeach()
