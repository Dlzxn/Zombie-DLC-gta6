; ZombieMode v0.0.2-vise Windows Installer (Inno Setup 6, Unicode, ADR-001 VISE-aware)
; - Selects ONLY vodka.exe (accepts vodka-launcher.exe with adjacent vodka.exe)
; - Detects compatible VISE installation (vise-bundle.json + vise_core.dll + xinput1_4.dll)
; - Guides user with "Проверить снова" button if VISE is missing (never bundles VISE binaries)
; - Safely disables legacy mods\ZombieMode.dll (v0.0.2-probe) to prevent double loading
; - Installs plugins\ZombieMode.asi without modifying VODKA, game files, or other VISE mods
; - Preserves VISE and %LOCALAPPDATA%\ZombieMode\Saves\ on uninstall

#define MyAppName "ZombieMode (GTA VI · VISE Plugin)"
#define MyAppVersion "0.0.2-vise"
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
Source: "..\build\v0.0.2-candidate\ZombieMode.asi"; DestDir: "{code:GetPluginsDir}"; Flags: ignoreversion
Source: "ZombieMode-README.txt"; DestDir: "{code:GetPluginsDir}"; Flags: ignoreversion

[UninstallDelete]
; Remove ONLY ZombieMode plugin files; NEVER delete VISE, other plugins, or %LOCALAPPDATA%\ZombieMode\Saves!
Type: files; Name: "{code:GetPluginsDir}\ZombieMode.asi"
Type: files; Name: "{code:GetPluginsDir}\ZombieMode-README.txt"

[Code]
var
  VodkaPage: TInputFileWizardPage;
  VisePage: TWizardPage;
  ViseStatusLabel: TNewStaticText;
  ViseRecheckBtn: TNewButton;

  ResolvedVodkaDir: string;
  ResolvedPluginsDir: string;
  ResolvedModsDir: string;

  ViseCompatible: Boolean;
  ViseStateCode: string; // 'OK' | 'MISSING' | 'INCOMPATIBLE' | 'BROKEN'
  ViseStatusText: string;

  HadPreviousAsi: Boolean;
  BackupAsiPath: string;
  MovedLegacyProbeDll: Boolean;
  LegacyProbePath: string;
  LegacyProbeBackupPath: string;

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

function ResolveAndValidateVodkaExe(const SelectedPath: string; out VodkaDir: string; out PluginsDir: string; out ModsDir: string; out ErrMsg: string): Boolean;
var
  FileNameLower: string;
  DirPath: string;
  DirLeafLower: string;
  CandidateVodkaExe: string;
begin
  Result := False;
  VodkaDir := '';
  PluginsDir := '';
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
    VodkaDir := DirPath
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

  DirLeafLower := LowerCase(ExtractFileName(VodkaDir));
  if (DirLeafLower = 'mods') or (DirLeafLower = 'plugins') then
  begin
    ErrMsg := 'Укажите vodka.exe в корневом каталоге VODKA, а не внутри mods/ или plugins/.';
    Exit;
  end;

  PluginsDir := AddBackslash(VodkaDir) + 'plugins';
  ModsDir := AddBackslash(VodkaDir) + 'mods';
  Result := True;
end;

procedure InspectViseEnvironment;
var
  BundlePath, CoreDll, ProxyDll, ProbeDll: string;
  RawText: AnsiString;
  JsonText: string;
  HasCore, HasProxy, HasBundle, HasProbe: Boolean;
begin
  ViseCompatible := False;
  ViseStateCode := 'MISSING';
  ViseStatusText := '';

  BundlePath := AddBackslash(ResolvedVodkaDir) + 'vise-bundle.json';
  CoreDll := AddBackslash(ResolvedVodkaDir) + 'vise_core.dll';
  ProxyDll := AddBackslash(ResolvedVodkaDir) + 'xinput1_4.dll';
  ProbeDll := AddBackslash(ResolvedModsDir) + 'ZombieMode.dll';

  HasBundle := FileExists(BundlePath);
  HasCore := FileExists(CoreDll);
  HasProxy := FileExists(ProxyDll);
  HasProbe := FileExists(ProbeDll);

  if (not HasBundle) and (not HasCore) then
  begin
    ViseStateCode := 'MISSING';
    ViseStatusText :=
      'VISE не обнаружен в каталоге: ' + ResolvedVodkaDir + #13#10 + #13#10 +
      'Для работы ZombieMode (ADR-001) требуется VISE v1.1.0+ для GTA VI 1.0.2.1.' + #13#10 +
      'Как установить VISE:' + #13#10 +
      '  1. Откройте VODKA → Mods → VISE и установите VISE, либо' + #13#10 +
      '  2. Распакуйте официальный релиз github.com/letilav0/VISE (v1.1.0) рядом с vodka.exe.' + #13#10 +
      'После установки нажмите «Проверить снова».';
    Exit;
  end;

  if (not HasCore) or (not HasProxy) then
  begin
    ViseStateCode := 'BROKEN';
    ViseStatusText :=
      'Обнаружена неполная или повреждённая установка VISE (отсутствует vise_core.dll или xinput1_4.dll).' + #13#10 +
      'Установщик не перезаписывает чужую установку автоматически. Восстановите VISE и нажмите «Проверить снова».';
    Exit;
  end;

  if HasBundle and LoadStringFromFile(BundlePath, RawText) then
  begin
    JsonText := String(RawText);
    if Pos('"1.0.2.1"', JsonText) = 0 then
    begin
      ViseStateCode := 'INCOMPATIBLE';
      ViseStatusText :=
        'Найденная версия VISE несовместима с целевой сборкой GTA VI 1.0.2.1 (проверен vise-bundle.json).' + #13#10 +
        'Обновите VISE до v1.1.0 (target_build 1.0.2.1) и нажмите «Проверить снова».';
      Exit;
    end;
  end;

  ViseCompatible := True;
  ViseStateCode := 'OK';
  ViseStatusText :=
    'Совместимый VISE найден (GTA VI 1.0.2.1):' + #13#10 +
    '  • Каталог VODKA: ' + ResolvedVodkaDir + #13#10 +
    '  • Каталог плагина: ' + ResolvedPluginsDir + '\ZombieMode.asi' + #13#10 +
    '  • Существующие настройки VISE и другие моды останутся без изменений.';

  if HasProbe then
  begin
    ViseStatusText := ViseStatusText + #13#10 + #13#10 +
      'Обнаружена старая диагностическая сборка mods\ZombieMode.dll (v0.0.2-probe).' + #13#10 +
      'Она будет автоматически переименована в ZombieMode.dll.probe-disabled, чтобы исключить двойную загрузку.';
  end;
end;

procedure RefreshVisePageUI;
begin
  InspectViseEnvironment();
  if ViseStatusLabel <> nil then
    ViseStatusLabel.Caption := ViseStatusText;
  if WizardForm.CurPageID = VisePage.ID then
    WizardForm.NextButton.Enabled := ViseCompatible;
end;

procedure OnViseRecheckClick(Sender: TObject);
begin
  RefreshVisePageUI();
end;

function GetPluginsDir(Param: string): string;
begin
  Result := ResolvedPluginsDir;
end;

function InitializeSetup(): Boolean;
var
  ParamVodka, ErrMsg: string;
begin
  Result := True;
  ResolvedVodkaDir := '';
  ResolvedPluginsDir := '';
  ResolvedModsDir := '';
  ViseCompatible := False;
  HadPreviousAsi := False;
  BackupAsiPath := '';
  MovedLegacyProbeDll := False;
  LegacyProbePath := '';
  LegacyProbeBackupPath := '';

  if IsProcessRunning('vodka.exe') or IsProcessRunning('vodka-launcher.exe') then
  begin
    if not WizardSilent() then
      MsgBox('Закройте VODKA (vodka.exe / vodka-launcher.exe) и игру перед установкой.', mbError, MB_OK);
    Result := False;
    Exit;
  end;

  ParamVodka := ExpandConstant('{param:VODKAEXE|}');
  if ParamVodka <> '' then
  begin
    if not ResolveAndValidateVodkaExe(ParamVodka, ResolvedVodkaDir, ResolvedPluginsDir, ResolvedModsDir, ErrMsg) then
    begin
      if not WizardSilent() then
        MsgBox(ErrMsg, mbError, MB_OK);
      Result := False;
      Exit;
    end;
    InspectViseEnvironment();
    if not ViseCompatible then
    begin
      if not WizardSilent() then
        MsgBox(ViseStatusText, mbError, MB_OK);
      Result := False;
      Exit;
    end;
  end;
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

  if not RegQueryStringValue(HKCU, 'Software\ZombieMode', 'PluginsDir', ResolvedPluginsDir) then
    ResolvedPluginsDir := ExpandConstant('{localappdata}\VODKA\plugins');
end;

procedure InitializeWizard;
var
  DefaultExe: string;
begin
  VodkaPage := CreateInputFilePage(
    wpWelcome,
    'Выбор установки VODKA',
    'Укажите путь к файлу vodka.exe',
    'Установщик проверит совместимый VISE и добавит только plugins\ZombieMode.asi. Файлы игры, VODKA и сохранения кампании не изменяются.'
  );
  VodkaPage.Add(
    'Путь к vodka.exe:',
    'VODKA (vodka.exe; vodka-launcher.exe)|vodka.exe;vodka-launcher.exe|Все файлы (*.*)|*.*',
    '.exe'
  );

  if ResolvedVodkaDir <> '' then
    VodkaPage.Values[0] := AddBackslash(ResolvedVodkaDir) + 'vodka.exe'
  else
  begin
    DefaultExe := ExpandConstant('{localappdata}\VODKA\vodka.exe');
    if FileExists(DefaultExe) then
      VodkaPage.Values[0] := DefaultExe;
  end;

  VisePage := CreateCustomPage(
    VodkaPage.ID,
    'Проверка зависимости VISE (ADR-001)',
    'Состояние VISE и целевой каталог плагина'
  );

  ViseStatusLabel := TNewStaticText.Create(VisePage);
  ViseStatusLabel.Parent := VisePage.Surface;
  ViseStatusLabel.Left := 0;
  ViseStatusLabel.Top := 0;
  ViseStatusLabel.Width := VisePage.SurfaceWidth;
  ViseStatusLabel.Height := 170;
  ViseStatusLabel.AutoSize := False;
  ViseStatusLabel.WordWrap := True;

  ViseRecheckBtn := TNewButton.Create(VisePage);
  ViseRecheckBtn.Parent := VisePage.Surface;
  ViseRecheckBtn.Left := 0;
  ViseRecheckBtn.Top := 180;
  ViseRecheckBtn.Width := 160;
  ViseRecheckBtn.Height := 28;
  ViseRecheckBtn.Caption := 'Проверить снова';
  ViseRecheckBtn.OnClick := @OnViseRecheckClick;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = VisePage.ID then
    RefreshVisePageUI();
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  ErrMsg: string;
begin
  Result := True;
  if CurPageID = VodkaPage.ID then
  begin
    if not ResolveAndValidateVodkaExe(VodkaPage.Values[0], ResolvedVodkaDir, ResolvedPluginsDir, ResolvedModsDir, ErrMsg) then
    begin
      MsgBox(ErrMsg, mbError, MB_OK);
      Result := False;
      Exit;
    end;
  end
  else if CurPageID = VisePage.ID then
  begin
    InspectViseEnvironment();
    if not ViseCompatible then
    begin
      MsgBox(ViseStatusText, mbError, MB_OK);
      Result := False;
      Exit;
    end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  TargetAsi, ProbeDll: string;
begin
  Result := '';
  if (ResolvedPluginsDir = '') or (not ViseCompatible) then
  begin
    Result := 'Не подтверждена совместимая среда VODKA + VISE.';
    Exit;
  end;

  if not ForceDirectories(ResolvedPluginsDir) then
  begin
    Result := 'Нет прав на запись в каталог: ' + ResolvedPluginsDir;
    Exit;
  end;

  // Backup existing ZombieMode.asi on update for rollback safety
  TargetAsi := AddBackslash(ResolvedPluginsDir) + 'ZombieMode.asi';
  if FileExists(TargetAsi) then
  begin
    HadPreviousAsi := True;
    BackupAsiPath := ExpandConstant('{tmp}\ZombieMode.asi.prev');
    FileCopy(TargetAsi, BackupAsiPath, False);
  end;

  // Safely disable legacy diagnostic probe DLL (mods\ZombieMode.dll) to prevent double loading (Test 13)
  ProbeDll := AddBackslash(ResolvedModsDir) + 'ZombieMode.dll';
  if FileExists(ProbeDll) then
  begin
    LegacyProbePath := ProbeDll;
    LegacyProbeBackupPath := AddBackslash(ResolvedModsDir) + 'ZombieMode.dll.probe-disabled';
    if FileExists(LegacyProbeBackupPath) then
      DeleteFile(LegacyProbeBackupPath);
    if RenameFile(LegacyProbePath, LegacyProbeBackupPath) then
      MovedLegacyProbeDll := True;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
  begin
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'VodkaDir', ResolvedVodkaDir);
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'PluginsDir', ResolvedPluginsDir);
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'Version', '{#MyAppVersion}');
  end;
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
var
  TargetAsi: string;
begin
  if HadPreviousAsi and (BackupAsiPath <> '') and FileExists(BackupAsiPath) and (ResolvedPluginsDir <> '') then
  begin
    TargetAsi := AddBackslash(ResolvedPluginsDir) + 'ZombieMode.asi';
    FileCopy(BackupAsiPath, TargetAsi, False);
  end;
  if MovedLegacyProbeDll and FileExists(LegacyProbeBackupPath) and (not FileExists(LegacyProbePath)) then
    RenameFile(LegacyProbeBackupPath, LegacyProbePath);
end;
