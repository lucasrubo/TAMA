# Compila o plugin C++ do Caelestia (caelestia/plugin, upstream) no Windows com MSVC.
#
# O CMakeLists raiz do caelestia/ não é usado (exige git describe, liga flags -W do
# GCC e instala o shell). Este wrapper faz o papel dele só para o plugin:
#  - define VERSION / INSTALL_QMLDIR que o upstream espera;
#  - troca as flags -W* do GCC por /W3 /permissive- /Zc:__cplusplus /utf-8, só
#    nos alvos caelestia-* (o diretório guarda/restaura COMPILE_OPTIONS);
#  - cria alvos vazios no lugar de PkgConfig::Qalculate/Pipewire/Aubio/Cava e
#    Sensors::Sensors (o caelestia/plugin/CMakeLists.txt pula pkg-config no WIN32);
#  - troca os .cpp que dependem de libs Linux por shims de compat/linuxshims/
#    (mesma API QML, valores neutros; backends reais na fase 3).
#
# Bibliotecas ESTÁTICAS (backing + plugin), como os módulos compat do Quickshell:
# o código upstream não tem __declspec(dllexport) e os módulos usam classes uns dos
# outros (incluindo staticMetaObject, que é dado e não exporta sem dllimport), então
# DLLs exigiriam editar todos os headers. Quem usa liga ${TAMASHI_CAELESTIA_PLUGIN_TARGETS}
# e faz Q_IMPORT_QML_PLUGIN(<Classe>); os qmldir ficam em build/qml/Caelestia/...
# (e embutidos em qrc:/qt/qml/Caelestia/...), então o import path build/qml serve.

set(TAMASHI_CAELESTIA_DIR ${CMAKE_SOURCE_DIR}/caelestia)
set(TAMASHI_CAELESTIA_PLUGIN_DIR ${TAMASHI_CAELESTIA_DIR}/plugin)
set(TAMASHI_LINUXSHIMS_DIR ${CMAKE_CURRENT_LIST_DIR}/linuxshims)

# Sufixos dos alvos caelestia-<m> (backing) e caelestia-<m>plugin (plugin estático).
set(TAMASHI_CAELESTIA_MODULES
    core components config state models services blobs images i18n multimedia shaders settings)

function(_tamashi_caelestia_plugin)
    # Versão do shell exposta pelo CUtils: o commit do upstream vendorizado.
    file(STRINGS ${TAMASHI_CAELESTIA_DIR}/UPSTREAM _upstream LIMIT_COUNT 1)
    string(REGEX MATCH "[0-9a-f]+ " _sha "${_upstream}")
    string(STRIP "${_sha}" _sha)
    set(VERSION "${_sha}")
    set(INSTALL_QMLDIR qml)
    set(CAELESTIA_QML_MODULE_TYPE STATIC)

    if(NOT MSVC)
        message(FATAL_ERROR "compat/caelestia-plugin.cmake só suporta MSVC")
    endif()

    # Dependências Linux: alvos vazios (o código que as usa é trocado pelos shims).
    foreach(_dep PkgConfig::Qalculate PkgConfig::Pipewire PkgConfig::Aubio PkgConfig::Cava Sensors::Sensors)
        if(NOT TARGET ${_dep})
            add_library(${_dep} INTERFACE IMPORTED)
        endif()
    endforeach()

    get_directory_property(_old_options COMPILE_OPTIONS)
    get_directory_property(_old_defs COMPILE_DEFINITIONS)
    # Equivalentes MSVC das flags do caelestia/CMakeLists.txt.
    add_compile_options(/W3 /permissive- /Zc:__cplusplus /utf-8)
    add_compile_definitions(QT_NO_CAST_FROM_ASCII QT_NO_CAST_TO_ASCII QT_NO_CAST_FROM_BYTEARRAY
        NOMINMAX _USE_MATH_DEFINES)

    add_subdirectory(${TAMASHI_CAELESTIA_PLUGIN_DIR} ${CMAKE_BINARY_DIR}/caelestia-plugin)

    set_directory_properties(PROPERTIES COMPILE_OPTIONS "${_old_options}" COMPILE_DEFINITIONS "${_old_defs}")

    # .cpp com dependência Linux -> shim do Windows (mesmo header upstream).
    _tamashi_caelestia_swap(caelestia-core qalculator.cpp ${TAMASHI_LINUXSHIMS_DIR}/qalculator.cpp)
    foreach(_svc audiocollector beattracker cavaprovider cpu memory sensorslib sessionmanager)
        _tamashi_caelestia_swap(caelestia-services ${_svc}.cpp ${TAMASHI_LINUXSHIMS_DIR}/services/${_svc}.cpp)
    endforeach()
    # Headers falsos (<pipewire/pipewire.h>, <aubio/aubio.h>, <cava/cavacore.h>,
    # <sys/sysmacros.h>): só os tipos que os .hpp upstream declaram, para que os
    # headers e o storage.cpp upstream compilem sem alteração.
    target_include_directories(caelestia-services PRIVATE ${TAMASHI_LINUXSHIMS_DIR}/include)
endfunction()

# Tira <upstream_cpp> das fontes de <target> e põe <shim> no lugar. O .hpp upstream
# entra explicitamente nas fontes para o AUTOMOC continuar gerando o moc dele (sem o
# .cpp ao lado, o AUTOMOC não acharia o header).
function(_tamashi_caelestia_swap target upstream_cpp shim)
    get_target_property(_dir ${target} SOURCE_DIR)
    get_target_property(_sources ${target} SOURCES)
    list(FIND _sources ${upstream_cpp} _idx)
    if(_idx EQUAL -1)
        message(FATAL_ERROR "${target}: ${upstream_cpp} não está nas fontes (upstream mudou?)")
    endif()
    list(REMOVE_AT _sources ${_idx})
    string(REGEX REPLACE "\\.cpp$" ".hpp" _header ${upstream_cpp})
    if(EXISTS ${_dir}/${_header})
        list(APPEND _sources ${_dir}/${_header})
    endif()
    list(APPEND _sources ${shim})
    set_property(TARGET ${target} PROPERTY SOURCES ${_sources})
    target_include_directories(${target} PRIVATE ${_dir})
endfunction()

_tamashi_caelestia_plugin()

set(TAMASHI_CAELESTIA_PLUGIN_TARGETS)
foreach(_m IN LISTS TAMASHI_CAELESTIA_MODULES)
    list(APPEND TAMASHI_CAELESTIA_PLUGIN_TARGETS caelestia-${_m} caelestia-${_m}plugin)
endforeach()
