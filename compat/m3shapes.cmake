# Módulo QML M3Shapes (thirdparty/m3shapes, cópia do upstream soramanew/m3shapes; ver
# UPSTREAM e PATCHES.md lá) compilado com MSVC pelo nosso CMake (o CMakeLists.txt do
# upstream não é usado: flags GCC/Clang e regras de instalação Linux).
#
# Estático, como o plugin do Caelestia: quem usa liga ${TAMASHI_M3SHAPES_TARGETS} e faz
# Q_IMPORT_QML_PLUGIN(M3ShapesPlugin). O qmldir fica em build/qml/M3Shapes (e embutido
# em qrc:/qt/qml/M3Shapes), então o import path build/qml serve.

set(TAMASHI_M3SHAPES_DIR ${CMAKE_SOURCE_DIR}/thirdparty/m3shapes)

if(NOT MSVC)
    message(FATAL_ERROR "compat/m3shapes.cmake só suporta MSVC")
endif()

# Mesma lista de fontes do qt_add_qml_module do CMakeLists.txt upstream.
set(_m3 ${TAMASHI_M3SHAPES_DIR})
qt_add_library(m3shapes STATIC)
qt_add_qml_module(m3shapes
    URI M3Shapes
    VERSION 1.0
    CLASS_NAME M3ShapesPlugin
    PLUGIN_TARGET m3shapesplugin
    OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/qml/M3Shapes
    SOURCES
        ${_m3}/include/m3shapes/core/point.hpp
        ${_m3}/include/m3shapes/core/utils.hpp
        ${_m3}/include/m3shapes/core/cornerrounding.hpp
        ${_m3}/include/m3shapes/core/cubic.hpp
        ${_m3}/src/core/cubic.cpp
        ${_m3}/include/m3shapes/core/feature.hpp
        ${_m3}/src/core/feature.cpp
        ${_m3}/include/m3shapes/core/roundedpolygon.hpp
        ${_m3}/src/core/roundedpolygon.cpp
        ${_m3}/include/m3shapes/morph/floatmapping.hpp
        ${_m3}/src/morph/floatmapping.cpp
        ${_m3}/include/m3shapes/morph/polygonmeasure.hpp
        ${_m3}/src/morph/polygonmeasure.cpp
        ${_m3}/include/m3shapes/morph/featuremapping.hpp
        ${_m3}/src/morph/featuremapping.cpp
        ${_m3}/include/m3shapes/morph/morph.hpp
        ${_m3}/src/morph/morph.cpp
        ${_m3}/include/m3shapes/shapes/shapes.hpp
        ${_m3}/src/shapes/shapes.cpp
        ${_m3}/include/m3shapes/shapes/materialshapes.hpp
        ${_m3}/src/shapes/materialshapes.cpp
        ${_m3}/include/m3shapes/qml/materialshapeitem.hpp
        ${_m3}/src/qml/materialshapeitem.cpp
        ${_m3}/include/m3shapes/qml/smoothshapematerial.hpp
        ${_m3}/src/qml/smoothshapematerial.cpp
)

# Shaders em :/m3shapes/shaders/*.qsb. Sem GLSL/HLSL/MSL explícitos o qt_add_shaders
# gera todos os alvos, HLSL 50 incluso (Qt Quick roda em D3D11 no Windows).
qt_add_shaders(m3shapes "m3shapes_shaders"
    PREFIX "/m3shapes"
    BASE "${_m3}/src"
    FILES
        ${_m3}/src/shaders/smoothshape.vert
        ${_m3}/src/shaders/smoothshape.frag
)

target_include_directories(m3shapes PUBLIC ${_m3}/include)
# O qmltyperegistrar inclui <materialshapeitem.hpp> só pelo nome (como no upstream).
target_include_directories(m3shapes PRIVATE ${_m3}/include/m3shapes/qml)
# /utf-8: comentários do upstream têm caracteres não ASCII; M_PI etc. via _USE_MATH_DEFINES.
target_compile_options(m3shapes PRIVATE /W3 /permissive- /Zc:__cplusplus /utf-8)
target_compile_definitions(m3shapes PRIVATE NOMINMAX _USE_MATH_DEFINES)
target_link_libraries(m3shapes PUBLIC Qt6::Core Qt6::Gui Qt6::Quick Qt6::Qml)

set(TAMASHI_M3SHAPES_TARGETS m3shapes m3shapesplugin)
