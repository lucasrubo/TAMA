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

// Atualização: fecha o TAMA aberto (--quit) antes de trocar os arquivos.
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Exe: String;
begin
  Result := '';
  Exe := ExpandConstant('{app}\{#AppExe}');
  if FileExists(Exe) then
  begin
    Exec(Exe, '--quit', '', SW_HIDE, ewWaitUntilTerminated, Code);
    Sleep(3000);
  end;
end;
