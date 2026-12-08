; Instalador do TAMA (Tamashi v2, Inno Setup 6). Gerado por scripts\installer2.cmd a partir
; de dist\TAMA (scripts\package2.cmd).
;
; Instala por usuário (sem administrador) em %LOCALAPPDATA%\Programs\TAMA. AppId próprio:
; convive com a instalação do Tamashi v1 sem mexer nela.

#define AppName "TAMA"
; A versão vem do tamashi2.exe (que a recebe do CMakeLists.txt).
#define AppVersion GetStringFileInfo(SourcePath + "..\dist\TAMA\tamashi2.exe", "ProductVersion")
#define AppExe "tamashi2.exe"

[Setup]
AppId={{8E2B5C41-7D3A-4F96-B1E8-2C6A9D0F7B35}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Lucas Rubo
AppCopyright=Copyright (c) 2026 Lucas Rubo. GPL-3.0.
AppPublisherURL=https://github.com/lucasrubo/TAMA
AppSupportURL=https://github.com/lucasrubo/TAMA/issues
AppUpdatesURL=https://github.com/lucasrubo/TAMA/releases
LicenseFile=..\LICENSE
DefaultDirName={localappdata}\Programs\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=TAMA-Setup
SetupIconFile=..\assets\icon\tama.ico
UninstallDisplayIcon={app}\{#AppExe}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; O TAMA aberto é fechado pelo próprio --quit (devolve a barra do Explorer).
CloseApplications=no

[Languages]
Name: "ptbr"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Tasks]
Name: "autostart"; Description: "Iniciar o TAMA junto com o Windows"
Name: "desktopicon"; Description: "Criar atalho na área de trabalho"; Flags: unchecked

[Files]
Source: "..\dist\TAMA\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{userprograms}\{#AppName}"; Filename: "{app}\{#AppExe}"
Name: "{userdesktop}\{#AppName}"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
; O Windows guarda o ícone do exe em cache (Gerenciador de Tarefas, atalhos).
Filename: "{sys}\ie4uinit.exe"; Parameters: "-show"; Flags: runhidden waituntilterminated skipifdoesntexist
Filename: "{app}\{#AppExe}"; Parameters: "--install-autostart"; Flags: runhidden waituntilterminated; Tasks: autostart
Filename: "{app}\{#AppExe}"; Description: "Abrir o TAMA agora"; Flags: postinstall nowait skipifsilent
; Atualização automática (Tamashi.Update): instalador em silêncio com /RELAUNCH abre o TAMA novo.
Filename: "{app}\{#AppExe}"; Flags: nowait runasoriginaluser; Check: WantsRelaunch

[UninstallRun]
Filename: "{app}\{#AppExe}"; Parameters: "--quit"; Flags: runhidden waituntilterminated; RunOnceId: "quit"
Filename: "{app}\{#AppExe}"; Parameters: "--uninstall-autostart"; Flags: runhidden waituntilterminated; RunOnceId: "autostart"
; Tira os hooks do TAMA do ~/.claude/settings.json (senão o Claude roda um exe que não existe mais).
Filename: "{app}\{#AppExe}"; Parameters: "--claude-hooks off"; Flags: runhidden waituntilterminated; RunOnceId: "claudehooks"

[Code]
function WantsRelaunch: Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), '/RELAUNCH') = 0 then
      Result := True;
end;

// Processos do TAMA instalado ({app}): o tamashi2.exe e o tamashi2-watchdog.exe (uma cópia
// dele, com as mesmas DLLs do Qt). Com Kill, encerra os que achar. Devolve quantos achou.
function TamaProcesses(Kill: Boolean): Integer;
var
  Locator, Service, Procs, P: Variant;
  AppDir, Path: String;
  I: Integer;
begin
  Result := 0;
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Procs := Service.ExecQuery('SELECT ProcessId, ExecutablePath FROM Win32_Process ' +
      'WHERE Name = ''tamashi2.exe'' OR Name = ''tamashi2-watchdog.exe''');
    AppDir := Lowercase(AddBackslash(ExpandConstant('{app}')));
    for I := 0 to Procs.Count - 1 do
    begin
      P := Procs.ItemIndex(I);
      Path := '';
      if not VarIsNull(P.ExecutablePath) then
        Path := P.ExecutablePath;
      if (Path <> '') and (Pos(AppDir, Lowercase(Path)) = 1) then
        begin
          Result := Result + 1;
          if Kill then
          begin
            Log('Encerrando o processo ' + Path);
            P.Terminate(0);
          end;
        end;
    end;
  except
    Log('Consulta de processos falhou: ' + GetExceptionMessage);
    Result := 0;
  end;
end;

// Atualização: fecha o TAMA aberto (--quit) e espera ele E o watchdog saírem antes de trocar
// os arquivos. O watchdog fica uns 8 s depois do TAMA (confere se o Explorer voltou) e segura
// as DLLs do Qt; copiar antes disso falhava e, em silêncio (/SUPPRESSMSGBOXES), a instalação
// era cancelada: TAMA fechado e na versão antiga.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code, Waited: Integer;
  Exe: String;
begin
  Result := '';
  Exe := ExpandConstant('{app}\{#AppExe}');
  if FileExists(Exe) then
  begin
    Exec(Exe, '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code);
    Log(Format('--quit terminou com %d', [Code]));
  end;
  Waited := 0;
  while (TamaProcesses(False) > 0) and (Waited < 30000) do
  begin
    Sleep(250);
    Waited := Waited + 250;
  end;
  Log(Format('Esperou %d ms pelo TAMA e o watchdog', [Waited]));
  if TamaProcesses(False) > 0 then
  begin
    TamaProcesses(True);
    Sleep(1000);
  end;
end;
