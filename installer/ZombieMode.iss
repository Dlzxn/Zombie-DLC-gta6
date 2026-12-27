; ZombieMode v0.0.2-probe Windows Installer (Inno Setup 6, Unicode)
; Installs ONLY ZombieMode.dll + README into <vodka-dir>\mods\ without modifying VODKA or game files.
; Preserves %LOCALAPPDATA%\ZombieMode\Saves\ on uninstall and rollback.

#define MyAppName "ZombieMode (GTA VI VODKA Probe)"
#define MyAppVersion "0.0.2-probe"
#define MyAppPublisher "Zombie-DLC-gta6"

[Setup]
AppId={{7E4B6C1D-8B4E-4C12-9F53-0A6D5C9B0002}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={localappdata}\ZombieMode\Uninstall
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
OutputDir=..\build\v0.0.2-candidate
OutputBaseFilename=ZombieMode-Setup
UninstallFilesDir={localappdata}\ZombieMode\Uninstall
DisableWelcomePage=no

[Languages]
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Files]
Source: "..\build\v0.0.2-candidate\ZombieMode.dll"; DestDir: "{code:GetModsDir}"; Flags: ignoreversion
Source: "ZombieMode-README.txt"; DestDir: "{code:GetModsDir}"; Flags: ignoreversion

[UninstallDelete]
; Remove ONLY our own files; NEVER delete %LOCALAPPDATA%\ZombieMode\Saves or other mods!
Type: files; Name: "{code:GetModsDir}\ZombieMode.dll"
Type: files; Name: "{code:GetModsDir}\ZombieMode-README.txt"

[Code]
var
  VodkaPage: TInputFileWizardPage;
  ResolvedVodkaDir: string;
  ResolvedModsDir: string;
  NativeModsDisabledWarning: Boolean;
  HadPreviousDll: Boolean;
  BackupDllPath: string;

function IsProcessRunning(const ExeName: string): Boolean;
var
  ResultCode: Integer;
  CmdArgs: string;
begin
  Result := False;
  CmdArgs := '/C tasklist /FI "IMAGENAME eq ' + ExeName + '" /NH | find /I "' + ExeName + '" >nul';
  if Exec(ExpandConstant('{cmd}'), CmdArgs, '', SW_HIDE, ewWaitUntilTerminated, ResultCode) then
    Result := (ResultCode = 0);
end;

function ResolveAndValidateVodkaExe(const SelectedPath: string; out VodkaDir: string; out ModsDir: string; out ErrMsg: string): Boolean;
var
  FileNameLower: string;
  DirPath: string;
  DirLeafLower: string;
  CandidateVodkaExe: string;
begin
  Result := False;
  VodkaDir := '';
  ModsDir := '';
  ErrMsg := '';

  if Trim(SelectedPath) = '' then
  begin
    ErrMsg := 'Укажите путь к файлу vodka.exe (или vodka-launcher.exe рядом с vodka.exe).';
    Exit;
  end;

  if not FileExists(SelectedPath) then
  begin
    ErrMsg := 'Выбранный файл не существует: ' + SelectedPath;
    Exit;
  end;

  FileNameLower := LowerCase(ExtractFileName(SelectedPath));
  DirPath := RemoveBackslashUnlessRoot(ExtractFileDir(SelectedPath));

  if FileNameLower = 'vodka.exe' then
  begin
    VodkaDir := DirPath;
  end
  else if FileNameLower = 'vodka-launcher.exe' then
  begin
    CandidateVodkaExe := AddBackslash(DirPath) + 'vodka.exe';
    if not FileExists(CandidateVodkaExe) then
    begin
      ErrMsg := 'Рядом с vodka-launcher.exe не найден файл vodka.exe. Выберите каталог, содержащий vodka.exe.';
      Exit;
    end;
    VodkaDir := DirPath;
  end
  else
  begin
    ErrMsg := 'Неверный файл: «' + ExtractFileName(SelectedPath) + '». Требуется vodka.exe (либо vodka-launcher.exe рядом с vodka.exe).';
    Exit;
  end;

  // Guard against mods\mods nesting
  DirLeafLower := LowerCase(ExtractFileName(VodkaDir));
  if DirLeafLower = 'mods' then
  begin
    ErrMsg := 'Выбран каталог mods. Укажите файл vodka.exe в корневом каталоге VODKA, чтобы избежать mods\mods.';
    Exit;
  end;

  ModsDir := AddBackslash(VodkaDir) + 'mods';
  Result := True;
end;

procedure CheckLauncherNativeModsFlag;
var
  CfgPath: string;
  CfgText: AnsiString;
begin
  NativeModsDisabledWarning := False;
  CfgPath := ExpandConstant('{userappdata}\app.skuza.vodka\launcher-config.json');
  if FileExists(CfgPath) then
  begin
    if LoadStringFromFile(CfgPath, CfgText) then
    begin
      if Pos('"disableNativeMods": true', String(CfgText)) > 0 then
        NativeModsDisabledWarning := True;
    end;
  end;
end;

function GetModsDir(Param: string): string;
begin
  Result := ResolvedModsDir;
end;

function InitializeSetup(): Boolean;
var
  ParamVodka: string;
  ErrMsg: string;
begin
  Result := True;
  ResolvedVodkaDir := '';
  ResolvedModsDir := '';
  HadPreviousDll := False;
  BackupDllPath := '';

  if IsProcessRunning('vodka.exe') or IsProcessRunning('vodka-launcher.exe') then
  begin
    if not WizardSilent() then
      MsgBox('Обнаружен запущенный процесс VODKA (vodka.exe / vodka-launcher.exe). Закройте игру и лаунчер перед установкой.', mbError, MB_OK);
    Result := False;
    Exit;
  end;

  ParamVodka := ExpandConstant('{param:VODKAEXE|}');
  if ParamVodka <> '' then
  begin
    if not ResolveAndValidateVodkaExe(ParamVodka, ResolvedVodkaDir, ResolvedModsDir, ErrMsg) then
    begin
      if not WizardSilent() then
        MsgBox(ErrMsg, mbError, MB_OK);
      Result := False;
      Exit;
    end;
  end;

  CheckLauncherNativeModsFlag();
end;

function InitializeUninstall(): Boolean;
begin
  Result := True;
  if IsProcessRunning('vodka.exe') or IsProcessRunning('vodka-launcher.exe') then
  begin
    if not UninstallSilent() then
      MsgBox('Закройте VODKA (vodka.exe / vodka-launcher.exe) перед удалением ZombieMode.', mbError, MB_OK);
    Result := False;
    Exit;
  end;

  // Recover installed mods dir from registry saved during install
  if not RegQueryStringValue(HKCU, 'Software\ZombieMode', 'ModsDir', ResolvedModsDir) then
    ResolvedModsDir := ExpandConstant('{localappdata}\VODKA\mods');
end;

procedure InitializeWizard;
var
  DefaultExe: string;
begin
  VodkaPage := CreateInputFilePage(
    wpWelcome,
    'Выбор установки VODKA',
    'Укажите расположение файла vodka.exe',
    'Установщик добавит только ZombieMode.dll в папку mods рядом с vodka.exe. Файлы игры, VODKA и ваши сохранения кампании не изменяются.'
  );
  VodkaPage.Add(
    'Путь к vodka.exe:',
    'VODKA (vodka.exe; vodka-launcher.exe)|vodka.exe;vodka-launcher.exe|Все файлы (*.*)|*.*',
    '.exe'
  );

  if ResolvedVodkaDir <> '' then
  begin
    VodkaPage.Values[0] := AddBackslash(ResolvedVodkaDir) + 'vodka.exe';
  end
  else
  begin
    DefaultExe := ExpandConstant('{localappdata}\VODKA\vodka.exe');
    if FileExists(DefaultExe) then
      VodkaPage.Values[0] := DefaultExe;
  end;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  ErrMsg: string;
begin
  Result := True;
  if CurPageID = VodkaPage.ID then
  begin
    if not ResolveAndValidateVodkaExe(VodkaPage.Values[0], ResolvedVodkaDir, ResolvedModsDir, ErrMsg) then
    begin
      MsgBox(ErrMsg, mbError, MB_OK);
      Result := False;
      Exit;
    end;

    if not ForceDirectories(ResolvedModsDir) then
    begin
      MsgBox('Нет прав на запись в каталог: ' + ResolvedModsDir, mbError, MB_OK);
      Result := False;
      Exit;
    end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  TargetDll: string;
begin
  Result := '';
  if ResolvedModsDir = '' then
  begin
    Result := 'Не выбран корректный путь к vodka.exe.';
    Exit;
  end;

  if not ForceDirectories(ResolvedModsDir) then
  begin
    Result := 'Нет прав на создание или запись в каталог: ' + ResolvedModsDir;
    Exit;
  end;

  // Backup existing ZombieMode.dll on update for safe rollback
  TargetDll := AddBackslash(ResolvedModsDir) + 'ZombieMode.dll';
  if FileExists(TargetDll) then
  begin
    HadPreviousDll := True;
    BackupDllPath := ExpandConstant('{tmp}\ZombieMode.dll.prev');
    FileCopy(TargetDll, BackupDllPath, False);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'VodkaDir', ResolvedVodkaDir);
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'ModsDir', ResolvedModsDir);
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'Version', '{#MyAppVersion}');

    if NativeModsDisabledWarning and (not WizardSilent()) then
    begin
      MsgBox(
        'Установка завершена, но в настройках VODKA отключён параметр Native mods.' + #13#10 +
        'Откройте VODKA → Mods → включите Native mods (остальные моды не изменялись).',
        mbInformation,
        MB_OK
      );
    end;
  end;
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
var
  TargetDll: string;
begin
  // If an update failed/cancelled after backup, restore previous working DLL
  if HadPreviousDll and (BackupDllPath <> '') and FileExists(BackupDllPath) and (ResolvedModsDir <> '') then
  begin
    TargetDll := AddBackslash(ResolvedModsDir) + 'ZombieMode.dll';
    FileCopy(BackupDllPath, TargetDll, False);
  end;
end;
