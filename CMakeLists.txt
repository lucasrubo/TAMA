cmake_minimum_required(VERSION 3.26)
project(tamashi2 VERSION 2.3.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(QT_NO_PRIVATE_MODULE_WARNING ON)
find_package(Qt6 6.11 REQUIRED COMPONENTS Core Gui Quick Qml QuickControls2 Concurrent Sql Network Multimedia ShaderTools Test DBus)
find_package(Qt6 6.11 REQUIRED COMPONENTS GuiPrivate QuickPrivate)
qt_standard_project_setup(REQUIRES 6.11)

enable_testing()

add_test(NAME qsgen COMMAND ${CMAKE_COMMAND}
    -DREPO=${CMAKE_SOURCE_DIR} -DWORK=${CMAKE_BINARY_DIR}/qsgen-work
    -P ${CMAKE_SOURCE_DIR}/tests/qsgen/qsgen_test.cmake)
# Nada em src/ ou compat/ usa a identidade do v1 (QSettings, pasta de dados, tarefa).
add_test(NAME check_identity COMMAND ${CMAKE_COMMAND}
    -DREPO=${CMAKE_SOURCE_DIR} -P ${CMAKE_SOURCE_DIR}/tests/identity/check_identity.cmake)

# Backends do v1 aproveitados pelo v2 (ainda nÃ£o ligados ao QML).
file(GLOB_RECURSE TAMASHI_BACKEND_SOURCES CONFIGURE_DEPENDS
    src/shell/*.cpp src/system/*.cpp src/media/*.cpp
    src/windows/*.cpp
    src/config/*.cpp)

add_library(tamashi-backends STATIC ${TAMASHI_BACKEND_SOURCES})
target_include_directories(tamashi-backends PUBLIC src)
target_compile_definitions(tamashi-backends PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
    TAMASHI_VERSION="${PROJECT_VERSION}"
    TAMASHI_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    TAMASHI_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    TAMASHI_VERSION_PATCH=${PROJECT_VERSION_PATCH})
target_link_libraries(tamashi-backends PUBLIC tamashi-v2
    Qt6::Core Qt6::Gui Qt6::GuiPrivate Qt6::Quick Qt6::Qml Qt6::Network Qt6::Concurrent Qt6::Sql Qt6::Multimedia
    user32 shell32 advapi32 crypt32 dwmapi ole32 oleaut32 propsys version dxva2 windowsapp
    powrprof setupapi cfgmgr32 iphlpapi shlwapi winmm wtsapi32 winsqlite3)

# Utilidades do v2 compartilhadas pelo exe, pelos mÃ³dulos compat e pelos testes.
add_library(tamashi-v2 STATIC src/v2/paths.cpp src/v2/paths.h src/v2/fonts.cpp src/v2/fonts.h
    src/v2/identity.cpp src/v2/identity.h src/v2/crash.cpp src/v2/crash.h
    src/v2/takeoverstate.cpp src/v2/takeoverstate.h src/v2/hiddenwindows.cpp src/v2/hiddenwindows.h
    src/v2/system.h src/v2/system_win.cpp src/v2/system_log.cpp src/v2/takeover.cpp src/v2/takeover.h
    src/v2/envvars.h src/v2/winproc.h
    src/v2/hangdetector.h src/v2/watchdog.cpp src/v2/watchdog.h
    src/v2/wallpaper.cpp src/v2/wallpaper.h src/v2/startup.cpp src/v2/startup.h
    src/v2/explorermode.cpp src/v2/explorermode.h
    src/v2/autostartv2.cpp src/v2/autostartv2.h src/v2/usersid.cpp src/v2/usersid.h
    src/v2/autostartsettings.cpp src/v2/autostartsettings.h)
target_include_directories(tamashi-v2 PUBLIC src)
target_compile_definitions(tamashi-v2 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
    TAMASHI_VERSION="${PROJECT_VERSION}")
# dbghelp: MiniDumpWriteDump do marcador de queda (src/v2/crash.cpp).
# advapi32: registro e token (src/v2/system_win.cpp).
# userenv: CreateEnvironmentBlock do Explorer relanÃ§ado (src/v2/system_win.cpp).
# shell32/ole32: ShellExecuteEx "runas" do autostart (src/v2/autostartsettings.cpp).
target_link_libraries(tamashi-v2 PUBLIC Qt6::Core Qt6::Gui Qt6::Qml dbghelp advapi32 user32 secur32 userenv shell32 ole32)

# MÃ³dulos QML compatÃ­veis com o Quickshell (Quickshell, Quickshell.Io, ...).
add_subdirectory(compat)

# Plugin C++ do Caelestia (mÃ³dulos QML Caelestia.*) compilado com MSVC.
include(compat/caelestia-plugin.cmake)

# M3Shapes (thirdparty/m3shapes, lib soramanew/m3shapes que o Caelestia usa).
include(compat/m3shapes.cmake)

# Todos os mÃ³dulos QML estÃ¡ticos que o shell usa; quem liga inclui compat/staticplugins.h
# (Q_IMPORT_QML_PLUGIN de cada um) em um .cpp.
add_library(tamashi-qml-modules INTERFACE)
target_link_libraries(tamashi-qml-modules INTERFACE
    quickshell-core quickshell-io quickshell-wayland
    quickshell-coreplugin quickshell-ioplugin quickshell-waylandplugin
    ${TAMASHI_QUICKSHELL_STUB_TARGETS}
    ${TAMASHI_M3SHAPES_TARGETS}
    ${TAMASHI_CAELESTIA_PLUGIN_TARGETS})

qt_add_executable(tamashi2 WIN32
    tamashi.rc
    src/main.cpp
)
target_compile_definitions(tamashi2 PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE
    TAMASHI_VERSION="${PROJECT_VERSION}"
    TAMASHI_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    TAMASHI_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    TAMASHI_VERSION_PATCH=${PROJECT_VERSION_PATCH})
target_include_directories(tamashi2 PRIVATE ${CMAKE_SOURCE_DIR}/compat/stubs/hyprland) # hyprbackend.h (setTilingAllowed)
target_link_libraries(tamashi2 PRIVATE Qt6::Core Qt6::Gui Qt6::Quick Qt6::Qml tamashi-v2 tamashi-backends tamashi-qml-modules user32 dwmapi)

# Fontes embutidas: assets/fonts -> <exeDir>/fonts (incremental: copy_directory sÃ³ recopia o que mudou).
add_custom_command(TARGET tamashi2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different ${CMAKE_SOURCE_DIR}/assets/fonts $<TARGET_FILE_DIR:tamashi2>/fonts
    COMMENT "Copiando assets/fonts")
# O watchdog roda de uma cÃ³pia com outro nome de imagem (src/v2/watchdog.h): matar
# "tamashi2" pelo nome nÃ£o o derruba junto com o app.
add_custom_command(TARGET tamashi2 POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:tamashi2> $<TARGET_FILE_DIR:tamashi2>/tamashi2-watchdog.exe
    COMMENT "Copiando tamashi2.exe para tamashi2-watchdog.exe")

# Ponte dos hooks do Claude Code (console, sem Gui): build\tamashi2-hook.exe, ao lado do
# tamashi2.exe (o ~/.claude/settings.json aponta pra ele; ver compat/claude/).
qt_add_executable(tamashi2-hook compat/claude/hookclient.cpp compat/claude/ancestors.cpp compat/claude/ancestors.h)
target_include_directories(tamashi2-hook PRIVATE compat/claude)
target_compile_definitions(tamashi2-hook PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
target_link_libraries(tamashi2-hook PRIVATE Qt6::Core Qt6::Network)
add_dependencies(tamashi2 tamashi2-hook)

# Testes do núcleo dos hooks do Claude (console, só QtCore): build\claude_tests.exe
qt_add_executable(claude_tests tests/claude/claude_test.cpp
    compat/claude/hookevent.cpp compat/claude/contextusage.cpp compat/claude/sessiontracker.cpp
    compat/claude/hookinstaller.cpp compat/claude/holdpolicy.cpp compat/claude/oauthrefresh.cpp)
target_include_directories(claude_tests PRIVATE compat)
target_link_libraries(claude_tests PRIVATE Qt6::Core)
add_test(NAME claude_tests COMMAND claude_tests)

# Namespace qs.* do Quickshell emulado em build/qml/qs (re-staging quando os arquivos mudam).
include(cmake/qs-qmldir.cmake)
qs_stage(SOURCE_DIR ${CMAKE_SOURCE_DIR}/caelestia OUTPUT_DIR ${CMAKE_BINARY_DIR}/qml)
add_custom_target(qs-stage ALL
    COMMAND ${CMAKE_COMMAND} -DQS_RUN=1 -DQS_SOURCE=${CMAKE_SOURCE_DIR}/caelestia
        -DQS_OUTPUT=${CMAKE_BINARY_DIR}/qml -P ${CMAKE_SOURCE_DIR}/cmake/qs-qmldir.cmake
    COMMENT "Staging do namespace qs.*")
add_dependencies(tamashi2 qs-stage)

add_subdirectory(tests/compat)
