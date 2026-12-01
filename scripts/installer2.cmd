@echo off
rem Gera dist\TAMA-Setup.exe: empacota (scripts\package2.cmd) e compila o instalador do
rem Inno Setup (installer\tama.iss).
rem Uso: scripts\installer2.cmd   (pare o tamashi2 antes: ele trava o build\)
setlocal
set ROOT=%~dp0..

set ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe
if not exist "%ISCC%" set ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe
if not exist "%ISCC%" (echo Inno Setup 6 nao encontrado & exit /b 1)

call "%~dp0package2.cmd" || exit /b 1
"%ISCC%" /Q "%ROOT%\installer\tama.iss" || exit /b 1
echo OK: %ROOT%\dist\TAMA-Setup.exe
