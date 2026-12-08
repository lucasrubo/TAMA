@echo off
rem Gera uma pasta limpa do TAMA (v2) para distribuir: dist\TAMA (exe, watchdog, Qt,
rem QML, fontes e o runtime do Visual C++).
rem Uso: scripts\package2.cmd   (pare o tamashi2 antes: ele trava o build\)
setlocal
set ROOT=%~dp0..

call "%~dp0build.cmd" Release || exit /b 1

rem vcvars de novo: VCToolsRedistDir aponta para as DLLs do runtime.
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -version [17^,18^) -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSDIR=%%i
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

set B=%ROOT%\build
set DIST=%ROOT%\dist\TAMA
if exist "%DIST%" rmdir /s /q "%DIST%"
mkdir "%DIST%" || exit /b 1

copy /y "%B%\tamashi2.exe" "%DIST%\" >nul || exit /b 1
copy /y "%B%\tamashi2-watchdog.exe" "%DIST%\" >nul || exit /b 1
rem Ponte dos hooks do Claude Code (compat/claude/hookclient.cpp).
copy /y "%B%\tamashi2-hook.exe" "%DIST%\" >nul || exit /b 1
copy /y "%B%\*.dll" "%DIST%\" >nul || exit /b 1
for %%d in (generic iconengines imageformats multimedia networkinformation platforms sqldrivers tls qml fonts) do (
    if exist "%B%\%%d" xcopy /e /i /q /y "%B%\%%d" "%DIST%\%%d" >nul || exit /b 1
)
rem Runtime do Visual C++ ao lado do exe (em vez do vc_redist).
copy /y "%VCToolsRedistDir%x64\Microsoft.VC143.CRT\*.dll" "%DIST%\" >nul || exit /b 1
copy /y "%ROOT%\LICENSE" "%DIST%\LICENSE.txt" >nul || exit /b 1

echo OK: %DIST%\tamashi2.exe
