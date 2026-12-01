@echo off
rem Compila o Tamashi 2 (Release) e copia as DLLs do Qt para build\
rem Uso: scripts\build.cmd [Debug|Release]
setlocal
set CONFIG=%1
if "%CONFIG%"=="" set CONFIG=Release
if "%QTDIR%"=="" set QTDIR=E:\Qt\6.11.3\msvc2022_64

for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -version [17^,18^) -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
if "%VSDIR%"=="" (echo Visual Studio 2022 com C++ nao encontrado & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set ROOT=%~dp0..
cmake -S "%ROOT%" -B "%ROOT%\build" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% -DCMAKE_PREFIX_PATH="%QTDIR%" || exit /b 1
cmake --build "%ROOT%\build" || exit /b 1
"%QTDIR%\bin\windeployqt.exe" --qmldir "%ROOT%\build\qml" --no-translations --no-system-d3d-compiler --no-opengl-sw "%ROOT%\build\tamashi2.exe" >nul || exit /b 1
echo OK: %ROOT%\build\tamashi2.exe
