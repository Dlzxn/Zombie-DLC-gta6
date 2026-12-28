; ZombieMode v0.0.2-vise Windows Installer (Inno Setup 6, Unicode, ADR-001 / ZM-06)
; - Auto-discovers VODKA installations (launcher-config.json, %LOCALAPPDATA%\VODKA, remembered path)
; - Strictly parses vise-bundle.json as JSON and validates schema, version (>=1.1.0), platform, target_build (1.0.2.1), ABI, and required files
; - Never approves compatibility from 2 DLLs alone or unreadable manifests
; - When VISE is absent: offers "Скачать и установить VISE 1.1.0" with pinned SHA-256 verification and official Install-VISE.cmd /install
; - Offline fallback: select previously downloaded ZIP (same pinned SHA-256 check) or open official GitHub release page + "Проверить снова"
; - Never bundles VISE binaries in ZombieMode-Setup.exe; never silently overwrites broken/incompatible existing VISE installs
; - Safely disables legacy mods\ZombieMode.dll (v0.0.2-probe) to prevent double loading
; - Installs only plugins\ZombieMode.asi (+ README); preserves VISE, other mods, and %LOCALAPPDATA%\ZombieMode\Saves\ on update/uninstall

#define MyAppName "ZombieMode (GTA VI · VISE Plugin)"
#define MyAppVersion "0.0.2-vise"
#define MyAppPublisher "Zombie-DLC-gta6"
#define ViseReleaseUrl "https://github.com/letilav0/VISE/releases/tag/v1.1.0"
#define ViseDownloadUrl "https://github.com/letilav0/VISE/releases/download/v1.1.0/VISE-Runner-Bundle-1.1.0-windows-x64.zip"
#define VisePinnedSha256 "332fa77015bf4265c0bed805743c5cc403760ab1f9b37d01b5d8a366fb8755df"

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
Source: "vise_helper.ps1"; DestDir: "{tmp}"; Flags: dontcopy
Source: "..\build\v0.0.2-candidate\ZombieMode.asi"; DestDir: "{code:GetPluginsDir}"; Flags: ignoreversion
Source: "..\build\v0.0.2-candidate\ZombieModeArt\*.jpg"; DestDir: "{code:GetPluginsDir}\ZombieModeArt"; Flags: ignoreversion skipifsourcedoesntexist
Source: "..\build\v0.0.2-candidate\ZombieModeArt\*.png"; DestDir: "{code:GetPluginsDir}\ZombieModeArt"; Flags: ignoreversion skipifsourcedoesntexist
Source: "ZombieMode-README.txt"; DestDir: "{code:GetPluginsDir}"; Flags: ignoreversion
Source: "..\build\v0.0.2-candidate\ZombieMode-Launcher.exe"; DestDir: "{localappdata}\ZombieMode\Launcher"; Flags: ignoreversion

[Icons]
Name: "{userdesktop}\GTA VI — Зомби-режим"; Filename: "{localappdata}\ZombieMode\Launcher\ZombieMode-Launcher.exe"; WorkingDir: "{localappdata}\ZombieMode\Launcher"
Name: "{userprograms}\GTA VI — Зомби-режим\GTA VI — Зомби-режим"; Filename: "{localappdata}\ZombieMode\Launcher\ZombieMode-Launcher.exe"; WorkingDir: "{localappdata}\ZombieMode\Launcher"

[UninstallDelete]
; Remove ONLY ZombieMode plugin & launcher files; NEVER delete VISE, other plugins, or %LOCALAPPDATA%\ZombieMode\Saves!
Type: files; Name: "{code:GetPluginsDir}\ZombieMode.asi"
Type: files; Name: "{code:GetPluginsDir}\ZombieMode-README.txt"
Type: filesandordirs; Name: "{code:GetPluginsDir}\ZombieModeArt"
Type: files; Name: "{localappdata}\ZombieMode\Launcher\ZombieMode-Launcher.exe"

[Code]
var
  VodkaPage: TInputFileWizardPage;
  VisePage: TWizardPage;
  ViseStatusLabel: TNewStaticText;
  ViseDownloadBtn: TNewButton;
  ViseLocalZipBtn: TNewButton;
  ViseOpenReleaseBtn: TNewButton;
  ViseRecheckBtn: TNewButton;

  HelperExtracted: Boolean;
  HelperScriptPath: string;

  ResolvedVodkaDir: string;
  ResolvedPluginsDir: string;
  ResolvedModsDir: string;
  DetectedVodkaVersion: string;
  DetectedViseVersion: string;
  DetectedTargetBuild: string;
  DetectedViseAbi: string;
  DetectedMultipleNotice: string;

  ViseCompatible: Boolean;
  ViseStateCode: string; // 'OK' | 'MISSING' | 'INCOMPLETE' | 'UNREADABLE_MANIFEST' | 'INCOMPATIBLE' | 'ERROR'
  ViseDetailMsg: string;
  ViseStatusText: string;
  HasLegacyProbeDll: Boolean;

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

function EnsureGameAndVodkaClosed(const PromptContext: string): Boolean;
var
  RunningList: string;
  Resp: Integer;
begin
  Result := True;
  while True do
  begin
    RunningList := '';
    if IsProcessRunning('vodka.exe') then RunningList := RunningList + 'vodka.exe ';
    if IsProcessRunning('vodka-continued.exe') then RunningList := RunningList + 'vodka-continued.exe ';
    if (not WizardSilent()) and IsProcessRunning('vodka-launcher.exe') then RunningList := RunningList + 'vodka-launcher.exe ';
    if (not WizardSilent()) and IsProcessRunning('vodka-continued-launcher.exe') then RunningList := RunningList + 'vodka-continued-launcher.exe ';
    if IsProcessRunning('game_scarlett_master.exe') then RunningList := RunningList + 'game_scarlett_master.exe ';
    RunningList := Trim(RunningList);
    if RunningList = '' then
    begin
      Result := True;
      Exit;
    end;
    if WizardSilent() then
    begin
      Result := False;
      Exit;
    end;
    Resp := MsgBox(
      PromptContext + #13#10 + #13#10 +
      'Обнаружены запущенные процессы: ' + RunningList + #13#10 +
      'Закройте VODKA и GTA VI, затем нажмите «Повтор».',
      mbError, MB_RETRYCANCEL);
    if Resp <> IDRETRY then
    begin
      Result := False;
      Exit;
    end;
  end;
end;

procedure EnsureHelperExtracted;
begin
  if not HelperExtracted then
  begin
    ExtractTemporaryFile('vise_helper.ps1');
    HelperScriptPath := ExpandConstant('{tmp}\vise_helper.ps1');
    HelperExtracted := True;
  end;
end;

function ReadKeyFromResultFile(const FilePath, KeyName: string): string;
var
  Lines: TArrayOfString;
  I: Integer;
  Prefix, Line: string;
begin
  Result := '';
  if not LoadStringsFromFile(FilePath, Lines) then Exit;
  Prefix := KeyName + '=';
  for I := 0 to GetArrayLength(Lines) - 1 do
  begin
    Line := Lines[I];
    if Copy(Line, 1, Length(Prefix)) = Prefix then
    begin
      Result := Copy(Line, Length(Prefix) + 1, MaxInt);
      StringChangeEx(Result, '\n', #13#10, True);
      Exit;
    end;
  end;
end;

function RunViseHelper(const ActionName, VodkaDirArg, ZipPathArg: string; out ResultFile: string): Boolean;
var
  PsExe, Args: string;
  ExitCode: Integer;
begin
  EnsureHelperExtracted();
  ResultFile := ExpandConstant('{tmp}\vise_helper_out.txt');
  if FileExists(ResultFile) then
    DeleteFile(ResultFile);

  PsExe := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
  if not FileExists(PsExe) then
    PsExe := 'powershell.exe';

  Args := '-NoProfile -ExecutionPolicy Bypass -File "' + HelperScriptPath +
          '" -Action "' + ActionName +
          '" -OutFile "' + ResultFile + '"';
  if VodkaDirArg <> '' then
    Args := Args + ' -VodkaDir "' + VodkaDirArg + '"';
  if ZipPathArg <> '' then
    Args := Args + ' -ZipPath "' + ZipPathArg + '"';

  Result := Exec(PsExe, Args, '', SW_HIDE, ewWaitUntilTerminated, ExitCode) and FileExists(ResultFile);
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
    ErrMsg := 'Укажите путь к файлу vodka.exe или vodka-continued.exe (либо лаунчеру рядом с ним).';
    Exit;
  end;

  if not FileExists(SelectedPath) then
  begin
    ErrMsg := 'Выбранный файл не существует: ' + SelectedPath;
    Exit;
  end;

  FileNameLower := LowerCase(ExtractFileName(SelectedPath));
  DirPath := RemoveBackslashUnlessRoot(ExtractFileDir(SelectedPath));

  if (FileNameLower = 'vodka.exe') or (FileNameLower = 'vodka-continued.exe') then
    VodkaDir := DirPath
  else if (FileNameLower = 'vodka-launcher.exe') or (FileNameLower = 'vodka-continued-launcher.exe') then
  begin
    CandidateVodkaExe := AddBackslash(DirPath) + 'vodka-continued.exe';
    if not FileExists(CandidateVodkaExe) then
      CandidateVodkaExe := AddBackslash(DirPath) + 'vodka.exe';
    if not FileExists(CandidateVodkaExe) then
    begin
      ErrMsg := 'Рядом с лаунчером не найден vodka-continued.exe или vodka.exe. Выберите корневой каталог VODKA.';
      Exit;
    end;
    VodkaDir := DirPath;
  end
  else
  begin
    ErrMsg := 'Неверный файл: «' + ExtractFileName(SelectedPath) + '». Требуется vodka-continued.exe или vodka.exe (либо их лаунчер).';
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
  ResFile: string;
begin
  ViseCompatible := False;
  ViseStateCode := 'ERROR';
  ViseDetailMsg := '';
  ViseStatusText := '';
  DetectedViseVersion := '';
  DetectedTargetBuild := '';
  DetectedViseAbi := '';
  DetectedVodkaVersion := 'unknown';
  HasLegacyProbeDll := False;

  if not RunViseHelper('inspect', ResolvedVodkaDir, '', ResFile) then
  begin
    ViseStateCode := 'ERROR';
    ViseStatusText := 'Не удалось выполнить строгую проверку vise-bundle.json. Нажмите «Проверить снова».';
    Exit;
  end;

  ViseStateCode := ReadKeyFromResultFile(ResFile, 'STATE');
  ViseDetailMsg := ReadKeyFromResultFile(ResFile, 'DETAIL');
  DetectedViseVersion := ReadKeyFromResultFile(ResFile, 'VISE_VERSION');
  DetectedTargetBuild := ReadKeyFromResultFile(ResFile, 'TARGET_BUILD');
  DetectedViseAbi := ReadKeyFromResultFile(ResFile, 'ABI');
  DetectedVodkaVersion := ReadKeyFromResultFile(ResFile, 'VODKA_VERSION');
  HasLegacyProbeDll := (ReadKeyFromResultFile(ResFile, 'HAS_PROBE_DLL') = '1');

  if ViseStateCode = 'OK' then
  begin
    ViseCompatible := True;
    ViseStatusText :=
      'Среда проверена — совместимый VISE установлен:' + #13#10 +
      '  • VODKA: ' + DetectedVodkaVersion + ' (' + ResolvedVodkaDir + ')' + #13#10 +
      '  • VISE: ' + DetectedViseVersion + ' (target_build ' + DetectedTargetBuild + ', ABI ' + DetectedViseAbi + ')' + #13#10 +
      '  • Целевой плагин: ' + ResolvedPluginsDir + '\ZombieMode.asi' + #13#10 +
      '  • Настройки VISE, другие моды и сохранения не изменяются.';
    if HasLegacyProbeDll then
    begin
      ViseStatusText := ViseStatusText + #13#10 + #13#10 +
        'Обнаружена старая сборка mods\ZombieMode.dll (v0.0.2-probe) — будет переименована в ZombieMode.dll.probe-disabled.';
    end;
  end
  else if ViseStateCode = 'MISSING' then
  begin
    ViseStatusText :=
      'VISE 1.1.0 не обнаружен в каталоге VODKA (' + DetectedVodkaVersion + '):' + #13#10 +
      '  • Назначение: ' + ResolvedVodkaDir + #13#10 +
      '  • Источник: github.com/letilav0/VISE (v1.1.0 Windows Runner Bundle)' + #13#10 +
      '  • Закреплённый SHA-256: ' + Copy('{#VisePinnedSha256}', 1, 16) + '...' + Copy('{#VisePinnedSha256}', 57, 8) + #13#10 + #13#10 +
      'Нажмите «Скачать и установить VISE 1.1.0» или выберите ранее скачанный ZIP (с той же проверкой SHA-256).';
  end
  else if ViseStateCode = 'UNREADABLE_MANIFEST' then
  begin
    ViseStatusText :=
      'Ошибка манифеста VISE (UNREADABLE_MANIFEST):' + #13#10 + ViseDetailMsg + #13#10 + #13#10 +
      'Установщик не подтверждает совместимость по наличию DLL и не перезаписывает чужую установку молча. Восстановите VISE 1.1.0 и нажмите «Проверить снова».';
  end
  else if ViseStateCode = 'INCOMPLETE' then
  begin
    ViseStatusText :=
      'Неполная установка VISE (INCOMPLETE):' + #13#10 + ViseDetailMsg + #13#10 + #13#10 +
      'Установщик не перезаписывает повреждённую установку автоматически. Восстановите VISE 1.1.0 и нажмите «Проверить снова».';
  end
  else if ViseStateCode = 'INCOMPATIBLE' then
  begin
    ViseStatusText :=
      'Несовместимая версия VISE (INCOMPATIBLE):' + #13#10 + ViseDetailMsg + #13#10 + #13#10 +
      'Обновите VISE до v1.1.0 (target_build 1.0.2.1, ABI 1.1) вручную и нажмите «Проверить снова».';
  end
  else
  begin
    ViseStatusText := 'Ошибка проверки VISE: ' + ViseDetailMsg;
  end;
end;

procedure RefreshVisePageUI;
var
  CanAutoInstall: Boolean;
begin
  InspectViseEnvironment();
  if ViseStatusLabel <> nil then
    ViseStatusLabel.Caption := ViseStatusText;

  CanAutoInstall := (ViseStateCode = 'MISSING');
  if ViseDownloadBtn <> nil then
    ViseDownloadBtn.Enabled := CanAutoInstall;
  if ViseLocalZipBtn <> nil then
    ViseLocalZipBtn.Enabled := CanAutoInstall;

  if WizardForm.CurPageID = VisePage.ID then
    WizardForm.NextButton.Enabled := ViseCompatible;
end;

function RunViseInstallFlow(const LocalZipPath: string; const Interactive: Boolean): Boolean;
var
  ResFile, Status, Detail: string;
begin
  Result := False;
  if not EnsureGameAndVodkaClosed('Для установки VISE 1.1.0 необходимо закрыть VODKA и GTA VI.') then
    Exit;

  if Interactive then
  begin
    if ViseStatusLabel <> nil then
      ViseStatusLabel.Caption := 'Выполняется проверка SHA-256 и установка VISE 1.1.0 (Install-VISE.cmd /install)... Пожалуйста, подождите.';
    WizardForm.Update;
  end;

  if not RunViseHelper('install-vise', ResolvedVodkaDir, LocalZipPath, ResFile) then
  begin
    if Interactive then
      MsgBox('Не удалось запустить установку VISE 1.1.0.', mbError, MB_OK);
    RefreshVisePageUI();
    Exit;
  end;

  Status := ReadKeyFromResultFile(ResFile, 'STATUS');
  Detail := ReadKeyFromResultFile(ResFile, 'DETAIL');

  if Status = 'INSTALLED' then
  begin
    Result := True;
    if Interactive then
    begin
      MsgBox(Detail, mbInformation, MB_OK);
      RefreshVisePageUI();
    end
    else
      InspectViseEnvironment();
    Exit;
  end;

  if Interactive then
  begin
    if Status = 'DOWNLOAD_FAILED' then
      MsgBox(Detail + #13#10 + #13#10 + 'Если нет доступа к сети, нажмите «Установить из ZIP...» или «Открыть релиз», затем «Проверить снова».', mbError, MB_OK)
    else
      MsgBox(Detail, mbError, MB_OK);
    RefreshVisePageUI();
  end;
end;

procedure OnViseDownloadClick(Sender: TObject);
var
  Resp: Integer;
begin
  Resp := MsgBox(
    'Скачать и установить официальный пакет VISE 1.1.0?' + #13#10 + #13#10 +
    'Источник: {#ViseDownloadUrl}' + #13#10 +
    'Проверка SHA-256: {#VisePinnedSha256}' + #13#10 +
    'Каталог установки: ' + ResolvedVodkaDir + #13#10 +
    'Команда: Install-VISE.cmd /install "<каталог VODKA>"',
    mbConfirmation, MB_YESNO);
  if Resp = IDYES then
    RunViseInstallFlow('', True);
end;

procedure OnViseLocalZipClick(Sender: TObject);
var
  SelectedZip: string;
begin
  SelectedZip := '';
  if GetOpenFileName('Выберите архив VISE-Runner-Bundle-1.1.0-windows-x64.zip', SelectedZip, '', 'ZIP архивы (*.zip)|*.zip|Все файлы (*.*)|*.*', '.zip') then
    RunViseInstallFlow(SelectedZip, True);
end;

procedure OnViseOpenReleaseClick(Sender: TObject);
var
  ErrCode: Integer;
begin
  ShellExec('open', '{#ViseReleaseUrl}', '', '', SW_SHOWNORMAL, ewNoWait, ErrCode);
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
  ParamVodka, ParamViseZip, ErrMsg: string;
begin
  Result := True;
  HelperExtracted := False;
  ResolvedVodkaDir := '';
  ResolvedPluginsDir := '';
  ResolvedModsDir := '';
  ViseCompatible := False;
  HadPreviousAsi := False;
  BackupAsiPath := '';
  MovedLegacyProbeDll := False;
  LegacyProbePath := '';
  LegacyProbeBackupPath := '';

  if not EnsureGameAndVodkaClosed('Перед установкой ZombieMode необходимо закрыть VODKA и игру.') then
  begin
    Result := False;
    Exit;
  end;

  ParamVodka := ExpandConstant('{param:VODKAEXE|}');
  ParamViseZip := ExpandConstant('{param:VISEZIP|}');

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

    // Optional silent/scripted VISE installation from local verified ZIP (for automated Test 08 / offline setup)
    if (not ViseCompatible) and (ViseStateCode = 'MISSING') and (ParamViseZip <> '') then
    begin
      if not RunViseInstallFlow(ParamViseZip, False) then
      begin
        Result := False;
        Exit;
      end;
    end;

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
  if IsProcessRunning('vodka.exe') or IsProcessRunning('vodka-continued.exe') or
     ((not UninstallSilent()) and (IsProcessRunning('vodka-launcher.exe') or IsProcessRunning('vodka-continued-launcher.exe'))) or
     IsProcessRunning('game_scarlett_master.exe') then
  begin
    if not UninstallSilent() then
      MsgBox('Закройте VODKA и GTA VI перед удалением ZombieMode.', mbError, MB_OK);
    Result := False;
    Exit;
  end;

  if not RegQueryStringValue(HKCU, 'Software\ZombieMode', 'PluginsDir', ResolvedPluginsDir) then
    ResolvedPluginsDir := ExpandConstant('{localappdata}\VODKA\plugins');
end;

procedure InitializeWizard;
var
  ResFile, PrimaryExe, PrimaryVer, AllExes, SubText: string;
  FoundCount: Integer;
begin
  DetectedMultipleNotice := '';
  PrimaryExe := '';
  PrimaryVer := '';
  FoundCount := 0;

  if ResolvedVodkaDir <> '' then
  begin
    if FileExists(AddBackslash(ResolvedVodkaDir) + 'vodka-continued.exe') then
      PrimaryExe := AddBackslash(ResolvedVodkaDir) + 'vodka-continued.exe'
    else
      PrimaryExe := AddBackslash(ResolvedVodkaDir) + 'vodka.exe';
  end
  else if RunViseHelper('detect', '', '', ResFile) then
  begin
    FoundCount := StrToIntDef(ReadKeyFromResultFile(ResFile, 'COUNT'), 0);
    PrimaryExe := ReadKeyFromResultFile(ResFile, 'PRIMARY_EXE');
    PrimaryVer := ReadKeyFromResultFile(ResFile, 'PRIMARY_VERSION');
    AllExes := ReadKeyFromResultFile(ResFile, 'ALL_EXES');
    if FoundCount > 1 then
      DetectedMultipleNotice := 'Найдено несколько установок VODKA (' + IntToStr(FoundCount) + '). Выберите нужный vodka.exe: ' + AllExes;
  end;

  if FoundCount = 1 then
    SubText := 'Автоматически найден VODKA ' + PrimaryVer + '. При необходимости выберите другой vodka.exe.'
  else if FoundCount > 1 then
    SubText := DetectedMultipleNotice
  else
    SubText := 'Укажите путь к файлу vodka.exe (один раз; путь будет запомнен для обновлений).';

  VodkaPage := CreateInputFilePage(
    wpWelcome,
    'Выбор установки VODKA',
    'Автопоиск и проверка каталога VODKA',
    SubText
  );
  VodkaPage.Add(
    'Путь к vodka-continued.exe или vodka.exe:',
    'VODKA / VODKA Continued|vodka-continued.exe;vodka-continued-launcher.exe;vodka.exe;vodka-launcher.exe|Все файлы (*.*)|*.*',
    '.exe'
  );
  if PrimaryExe <> '' then
    VodkaPage.Values[0] := PrimaryExe;

  VisePage := CreateCustomPage(
    VodkaPage.ID,
    'Зависимость VISE 1.1.0 (ADR-001)',
    'Проверка манифеста vise-bundle.json и установка VISE при необходимости'
  );

  ViseStatusLabel := TNewStaticText.Create(VisePage);
  ViseStatusLabel.Parent := VisePage.Surface;
  ViseStatusLabel.Left := 0;
  ViseStatusLabel.Top := 0;
  ViseStatusLabel.Width := VisePage.SurfaceWidth;
  ViseStatusLabel.Height := 155;
  ViseStatusLabel.AutoSize := False;
  ViseStatusLabel.WordWrap := True;

  ViseDownloadBtn := TNewButton.Create(VisePage);
  ViseDownloadBtn.Parent := VisePage.Surface;
  ViseDownloadBtn.Left := 0;
  ViseDownloadBtn.Top := 162;
  ViseDownloadBtn.Width := 230;
  ViseDownloadBtn.Height := 28;
  ViseDownloadBtn.Caption := 'Скачать и установить VISE 1.1.0';
  ViseDownloadBtn.OnClick := @OnViseDownloadClick;

  ViseLocalZipBtn := TNewButton.Create(VisePage);
  ViseLocalZipBtn.Parent := VisePage.Surface;
  ViseLocalZipBtn.Left := 240;
  ViseLocalZipBtn.Top := 162;
  ViseLocalZipBtn.Width := 170;
  ViseLocalZipBtn.Height := 28;
  ViseLocalZipBtn.Caption := 'Установить из ZIP...';
  ViseLocalZipBtn.OnClick := @OnViseLocalZipClick;

  ViseOpenReleaseBtn := TNewButton.Create(VisePage);
  ViseOpenReleaseBtn.Parent := VisePage.Surface;
  ViseOpenReleaseBtn.Left := 0;
  ViseOpenReleaseBtn.Top := 196;
  ViseOpenReleaseBtn.Width := 180;
  ViseOpenReleaseBtn.Height := 26;
  ViseOpenReleaseBtn.Caption := 'Открыть страницу релиза';
  ViseOpenReleaseBtn.OnClick := @OnViseOpenReleaseClick;

  ViseRecheckBtn := TNewButton.Create(VisePage);
  ViseRecheckBtn.Parent := VisePage.Surface;
  ViseRecheckBtn.Left := 190;
  ViseRecheckBtn.Top := 196;
  ViseRecheckBtn.Width := 150;
  ViseRecheckBtn.Height := 26;
  ViseRecheckBtn.Caption := 'Проверить снова';
  ViseRecheckBtn.OnClick := @OnViseRecheckClick;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = VisePage.ID then
    RefreshVisePageUI()
  else if CurPageID = wpFinished then
  begin
    WizardForm.FinishedLabel.Caption :=
      'Статус: Файлы установлены (' + ResolvedPluginsDir + '\ZombieMode.asi и ярлык «GTA VI — Зомби-режим» на рабочем столе).' + #13#10 + #13#10 +
      'VODKA: ' + DetectedVodkaVersion + ' | VISE: ' + DetectedViseVersion + ' (target_build ' + DetectedTargetBuild + ')' + #13#10 + #13#10 +
      'Как запускать:' + #13#10 +
      '  • Запускайте игру через ярлык «GTA VI — Зомби-режим» — в нём выбирается профиль, слот (1/2) и режим (Зомби-DLC или Обычная кампания).' + #13#10 +
      '  • Зомби-режим запускается в физически отдельной папке данных VODKA — сюжетные сохранения кампании не подключаются и не затрагиваются.';
  end;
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
    RegWriteStringValue(HKCU, 'Software\ZombieMode', 'VodkaDir', ResolvedVodkaDir);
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
  if not EnsureGameAndVodkaClosed('Закройте VODKA и GTA VI перед копированием ZombieMode.asi.') then
  begin
    Result := 'Установка прервана: VODKA или игра остаются запущенными.';
    Exit;
  end;

  if (ResolvedPluginsDir = '') or (not ViseCompatible) then
  begin
    Result := 'Не подтверждена совместимая среда VODKA + VISE 1.1.0.';
    Exit;
  end;

  if not ForceDirectories(ResolvedPluginsDir) then
  begin
    Result := 'Нет прав на запись в каталог: ' + ResolvedPluginsDir;
    Exit;
  end;

  TargetAsi := AddBackslash(ResolvedPluginsDir) + 'ZombieMode.asi';
  if FileExists(TargetAsi) then
  begin
    HadPreviousAsi := True;
    BackupAsiPath := ExpandConstant('{tmp}\ZombieMode.asi.prev');
    FileCopy(TargetAsi, BackupAsiPath, False);
  end;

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
