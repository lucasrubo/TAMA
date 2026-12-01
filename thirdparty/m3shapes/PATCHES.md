# Patches no M3Shapes vendorizado

Cópia do upstream (ver `UPSTREAM`) sem nenhuma alteração nos arquivos: todos batem
byte a byte com o commit anotado.

O que muda é só a compilação, feita por `compat/m3shapes.cmake` (o `CMakeLists.txt`
daqui fica como referência e não é usado):

- Biblioteca e plugin **estáticos** (`m3shapes` + `m3shapesplugin`, classe
  `M3ShapesPlugin`), como o plugin do Caelestia; qmldir em `build/qml/M3Shapes`.
- Flags MSVC (`/W3 /permissive- /Zc:__cplusplus /utf-8`, `NOMINMAX`,
  `_USE_MATH_DEFINES`) no lugar das flags `-W...` de GCC/Clang.
- Sem regras de `install`/pacote CMake nem o exemplo `shape_gallery`.
- Shaders: o `qt_add_shaders` upstream não restringe as linguagens (sem
  `NOHLSL`/`GLSL` explícito), então o `.qsb` já sai com HLSL 50 para o D3D11 do
  Windows. Nenhum patch necessário; o mesmo `qt_add_shaders` é usado.
