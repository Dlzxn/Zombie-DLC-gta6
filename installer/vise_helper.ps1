param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('detect', 'inspect', 'install-vise')]
    [string]$Action,

    [string]$VodkaDir = '',
    [string]$ZipPath = '',
    [Parameter(Mandatory = $true)]
    [string]$OutFile
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

# Pinned official VISE v1.1.0 Windows Runner Bundle (ADR-001 / ZM-06)
$VISE_VERSION_REQ     = '1.1.0'
$VISE_TARGET_BUILD    = '1.0.2.1'
$VISE_BUNDLE_URL      = 'https://github.com/letilav0/VISE/releases/download/v1.1.0/VISE-Runner-Bundle-1.1.0-windows-x64.zip'
$VISE_BUNDLE_SHA256   = '332fa77015bf4265c0bed805743c5cc403760ab1f9b37d01b5d8a366fb8755df'

function Write-Result {
    param([hashtable]$Map)
    $lines = New-Object System.Collections.Generic.List[string]
    foreach ($k in ($Map.Keys | Sort-Object)) {
        $v = ''
        if ($null -ne $Map[$k]) {
            $v = [string]$Map[$k]
        }
        $v = $v -replace "`r", '' -replace "`n", '\n'
        $lines.Add("$k=$v")
    }
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    [System.IO.File]::WriteAllLines($OutFile, $lines, $utf8NoBom)
}

function Get-VodkaVersion {
    param([string]$Dir)
    if ([string]::IsNullOrWhiteSpace($Dir)) { return 'unknown' }
    $cl = Join-Path $Dir 'CHANGELOG.md'
    if (Test-Path -LiteralPath $cl) {
        try {
            foreach ($line in (Get-Content -LiteralPath $cl -TotalCount 40 -ErrorAction SilentlyContinue)) {
                if ($line -match '^##\s+([0-9]+\.[0-9]+(?:\.[0-9]+)?)') {
                    return $Matches[1]
                }
            }
        } catch {}
    }
    foreach ($exeName in @('vodka-continued.exe', 'vodka.exe')) {
        $exe = Join-Path $Dir $exeName
        if (Test-Path -LiteralPath $exe) {
            try {
                $fv = (Get-Item -LiteralPath $exe).VersionInfo.FileVersion
                if (-not [string]::IsNullOrWhiteSpace($fv)) { return $fv.Trim() }
            } catch {}
        }
    }
    return 'unknown'
}

function Parse-SemVer {
    param([string]$Ver)
    if ([string]::IsNullOrWhiteSpace($Ver)) { return $null }
    if ($Ver.Trim() -match '^v?(\d+)\.(\d+)(?:\.(\d+))?') {
        $maj = [int]$Matches[1]
        $min = [int]$Matches[2]
        $pat = if ($Matches[3]) { [int]$Matches[3] } else { 0 }
        return @($maj, $min, $pat)
    }
    return $null
}

function Compare-SemVer {
    param([int[]]$A, [int[]]$B)
    for ($i = 0; $i -lt 3; $i++) {
        if ($A[$i] -lt $B[$i]) { return -1 }
        if ($A[$i] -gt $B[$i]) { return 1 }
    }
    return 0
}

function Invoke-DetectVodka {
    $candidates = New-Object System.Collections.Generic.List[string]
    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)

    $addCandidate = {
        param([string]$ExePath)
        if ([string]::IsNullOrWhiteSpace($ExePath)) { return }
        try {
            $norm = [System.IO.Path]::GetFullPath($ExePath)
            if ((Test-Path -LiteralPath $norm) -and $seen.Add($norm)) {
                $candidates.Add($norm)
            }
        } catch {}
    }

    # 1. Official VODKA / VODKA Continued launcher-config.json -> paths.larpExe (highest priority: active runner!)
    try {
        $cfgPath = Join-Path $env:APPDATA 'app.skuza.vodka\launcher-config.json'
        if (Test-Path -LiteralPath $cfgPath) {
            $cfg = Get-Content -LiteralPath $cfgPath -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($cfg -and $cfg.paths -and $cfg.paths.larpExe) {
                & $addCandidate ([string]$cfg.paths.larpExe)
            }
        }
    } catch {}

    # 2. Previously remembered path from ZombieMode installer
    try {
        $regDir = (Get-ItemProperty -Path 'HKCU:\Software\ZombieMode' -Name 'VodkaDir' -ErrorAction SilentlyContinue).VodkaDir
        if (-not [string]::IsNullOrWhiteSpace($regDir)) {
            & $addCandidate (Join-Path $regDir 'vodka-continued.exe')
            & $addCandidate (Join-Path $regDir 'vodka.exe')
        }
    } catch {}

    # 3. Standard user-local VODKA Continued and classic VODKA paths
    if (-not [string]::IsNullOrWhiteSpace($env:LOCALAPPDATA)) {
        & $addCandidate (Join-Path $env:LOCALAPPDATA 'vodka-continued-win64\vodka-continued.exe')
        & $addCandidate (Join-Path $env:LOCALAPPDATA 'VODKA\vodka.exe')
    }
    if (-not [string]::IsNullOrWhiteSpace($env:USERPROFILE)) {
        & $addCandidate (Join-Path $env:USERPROFILE 'Downloads\vodka-continued-win64\vodka-continued.exe')
    }

    $primary = if ($candidates.Count -ge 1) { $candidates[0] } else { '' }
    $primaryVer = if ($primary -ne '') { Get-VodkaVersion (Split-Path -Parent $primary) } else { '' }

    Write-Result @{
        COUNT           = $candidates.Count
        PRIMARY_EXE     = $primary
        PRIMARY_VERSION = $primaryVer
        ALL_EXES        = ($candidates -join '|')
    }
}

function Get-ViseInspection {
    param([string]$Dir)
    $res = @{
        STATE         = 'MISSING'
        VISE_VERSION  = ''
        TARGET_BUILD  = ''
        ABI           = ''
        VODKA_VERSION = Get-VodkaVersion $Dir
        HAS_PROBE_DLL = '0'
        DETAIL        = ''
    }

    if ([string]::IsNullOrWhiteSpace($Dir) -or -not (Test-Path -LiteralPath $Dir)) {
        $res.STATE = 'MISSING'
        $res.DETAIL = 'Каталог VODKA не существует.'
        return $res
    }

    $bundlePath  = Join-Path $Dir 'vise-bundle.json'
    $coreDll     = Join-Path $Dir 'vise_core.dll'
    $proxyDll    = Join-Path $Dir 'xinput1_4.dll'
    $profileJson = Join-Path $Dir 'profiles\1.0.2.1.json'
    $probeDll    = Join-Path $Dir 'mods\ZombieMode.dll'

    $hasBundle  = Test-Path -LiteralPath $bundlePath
    $hasCore    = Test-Path -LiteralPath $coreDll
    $hasProxy   = Test-Path -LiteralPath $proxyDll
    $hasProfile = Test-Path -LiteralPath $profileJson
    if (Test-Path -LiteralPath $probeDll) { $res.HAS_PROBE_DLL = '1' }

    if ((-not $hasBundle) -and (-not $hasCore) -and (-not $hasProxy)) {
        $res.STATE = 'MISSING'
        $res.DETAIL = 'VISE не установлен в выбранный каталог VODKA.'
        return $res
    }

    # Strict rule: two DLLs without readable manifest MUST NOT pass as OK!
    if (-not $hasBundle) {
        $res.STATE = 'UNREADABLE_MANIFEST'
        $res.DETAIL = 'Найдены файлы VISE, но отсутствует манифест vise-bundle.json. Совместимость нельзя подтвердить по одним DLL.'
        return $res
    }

    $missingFiles = New-Object System.Collections.Generic.List[string]
    if (-not $hasCore)    { $missingFiles.Add('vise_core.dll') }
    if (-not $hasProxy)   { $missingFiles.Add('xinput1_4.dll') }
    if (-not $hasProfile) { $missingFiles.Add('profiles\1.0.2.1.json') }
    if ($missingFiles.Count -gt 0) {
        $res.STATE = 'INCOMPLETE'
        $res.DETAIL = 'Неполная установка VISE — отсутствуют обязательные файлы: ' + ($missingFiles -join ', ') + '.'
        return $res
    }

    # Parse vise-bundle.json strictly as JSON
    $jsonObj = $null
    try {
        $raw = Get-Content -LiteralPath $bundlePath -Raw -Encoding UTF8
        if ([string]::IsNullOrWhiteSpace($raw)) { throw 'empty file' }
        $jsonObj = $raw | ConvertFrom-Json
        if ($null -eq $jsonObj -or ($jsonObj -isnot [PSCustomObject])) {
            throw 'not a JSON object'
        }
    } catch {
        $res.STATE = 'UNREADABLE_MANIFEST'
        $res.DETAIL = 'Файл vise-bundle.json повреждён или не является корректным JSON: ' + $_.Exception.Message
        return $res
    }

    $getProp = {
        param([string]$Name)
        if ($jsonObj.PSObject.Properties.Match($Name).Count -gt 0) {
            return [string]$jsonObj.$Name
        }
        return ''
    }

    $schema      = & $getProp 'schema'
    $version     = & $getProp 'version'
    $platform    = & $getProp 'platform'
    $targetBuild = & $getProp 'target_build'
    $abi         = & $getProp 'abi'
    $entryProxy  = & $getProp 'entry_proxy'
    $coreLib     = & $getProp 'core_library'

    $res.VISE_VERSION = $version
    $res.TARGET_BUILD = $targetBuild
    $res.ABI          = $abi

    if ($schema -ne 'vise.bundle_manifest.v1') {
        $res.STATE = 'UNREADABLE_MANIFEST'
        $res.DETAIL = "Неизвестная схема манифеста vise-bundle.json: '$schema' (ожидается 'vise.bundle_manifest.v1')."
        return $res
    }

    $parsedVer = Parse-SemVer $version
    $reqVer    = Parse-SemVer $VISE_VERSION_REQ
    if ($null -eq $parsedVer) {
        $res.STATE = 'INCOMPATIBLE'
        $res.DETAIL = "Неизвестная или некорректная версия VISE в vise-bundle.json: '$version' (требуется >= $VISE_VERSION_REQ)."
        return $res
    }
    if ((Compare-SemVer $parsedVer $reqVer) -lt 0) {
        $res.STATE = 'INCOMPATIBLE'
        $res.DETAIL = "Установлена устаревшая версия VISE $version (требуется $VISE_VERSION_REQ или новее)."
        return $res
    }
    if ($platform -ne 'windows-x64') {
        $res.STATE = 'INCOMPATIBLE'
        $res.DETAIL = "Неподдерживаемая платформа VISE: '$platform' (требуется 'windows-x64')."
        return $res
    }
    if ($targetBuild -ne $VISE_TARGET_BUILD) {
        $res.STATE = 'INCOMPATIBLE'
        $res.DETAIL = "VISE собран для сборки игры '$targetBuild', но требуется '$VISE_TARGET_BUILD'."
        return $res
    }
    if (-not ($abi -match '^1\.(\d+)$') -or ([int]$Matches[1] -lt 1)) {
        $res.STATE = 'INCOMPATIBLE'
        $res.DETAIL = "Несовместимая версия ABI VISE: '$abi' (требуется 1.1+)."
        return $res
    }
    if ($entryProxy -ne 'xinput1_4.dll' -or $coreLib -ne 'vise_core.dll') {
        $res.STATE = 'INCOMPATIBLE'
        $res.DETAIL = "Нестандартная конфигурация библиотек VISE (entry_proxy='$entryProxy', core_library='$coreLib')."
        return $res
    }

    $res.STATE = 'OK'
    $res.DETAIL = "Совместимый VISE $version подтверждён (целевая сборка $targetBuild, ABI $abi)."
    return $res
}

function Invoke-InstallVise {
    param([string]$Dir, [string]$LocalZip)

    # Guard: NEVER silently overwrite an existing/broken/incompatible VISE install
    $before = Get-ViseInspection $Dir
    if ($before.STATE -ne 'MISSING') {
        Write-Result @{
            STATUS = 'CONFLICT'
            STATE  = $before.STATE
            DETAIL = 'Обнаружена существующая или неполная установка VISE (' + $before.STATE + '). Автоматическая перезапись запрещена: ' + $before.DETAIL
        }
        return
    }

    # Guard: ensure VODKA / VODKA Continued and GTA VI are closed
    foreach ($procName in @('vodka', 'vodka-launcher', 'vodka-continued', 'vodka-continued-launcher', 'game_scarlett_master')) {
        if (Get-Process -Name $procName -ErrorAction SilentlyContinue) {
            Write-Result @{
                STATUS = 'PROCESS_RUNNING'
                STATE  = 'MISSING'
                DETAIL = "Обнаружен запущенный процесс $procName.exe. Закройте VODKA и игру, затем повторите."
            }
            return
        }
    }

    $workDir = Join-Path ([System.IO.Path]::GetTempPath()) ('zm-vise-' + [System.Guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $workDir -Force | Out-Null
    try {
        $archivePath = ''
        if (-not [string]::IsNullOrWhiteSpace($LocalZip)) {
            if (-not (Test-Path -LiteralPath $LocalZip)) {
                Write-Result @{
                    STATUS = 'ZIP_NOT_FOUND'
                    STATE  = 'MISSING'
                    DETAIL = "Указанный архив не найден: $LocalZip"
                }
                return
            }
            $archivePath = $LocalZip
        } else {
            $archivePath = Join-Path $workDir 'VISE-Runner-Bundle-1.1.0-windows-x64.zip'
            try {
                [System.Net.ServicePointManager]::SecurityProtocol = [System.Net.SecurityProtocolType]::Tls12
                $wc = New-Object System.Net.WebClient
                $wc.Headers.Add('User-Agent', 'ZombieMode-Setup/0.0.2')
                $wc.DownloadFile($VISE_BUNDLE_URL, $archivePath)
            } catch {
                Write-Result @{
                    STATUS = 'DOWNLOAD_FAILED'
                    STATE  = 'MISSING'
                    DETAIL = 'Не удалось скачать VISE 1.1.0 (проверьте интернет или выберите локальный ZIP): ' + $_.Exception.Message
                }
                return
            }
        }

        # Verify pinned SHA-256 BEFORE extracting or executing anything!
        $actualHash = (Get-FileHash -LiteralPath $archivePath -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actualHash -ne $VISE_BUNDLE_SHA256) {
            Write-Result @{
                STATUS = 'SHA256_MISMATCH'
                STATE  = 'MISSING'
                DETAIL = "Контрольная сумма SHA-256 архива не совпадает! Ожидалось: $VISE_BUNDLE_SHA256; получено: $actualHash. Установка остановлена."
            }
            return
        }

        $extractDir = Join-Path $workDir 'unpacked'
        Expand-Archive -LiteralPath $archivePath -DestinationPath $extractDir -Force

        $installCmd = Get-ChildItem -LiteralPath $extractDir -Filter 'Install-VISE.cmd' -Recurse -File | Select-Object -First 1
        if ($null -eq $installCmd) {
            Write-Result @{
                STATUS = 'INSTALLER_MISSING'
                STATE  = 'MISSING'
                DETAIL = 'В распакованном архиве не найден Install-VISE.cmd.'
            }
            return
        }

        $cmdArg = '/C ""' + $installCmd.FullName + '" /install "' + $Dir + '""'
        $p = Start-Process -FilePath $env:ComSpec -ArgumentList $cmdArg -WorkingDirectory $installCmd.DirectoryName -WindowStyle Hidden -Wait -PassThru
        $code = $p.ExitCode
        if ($code -ne 0) {
            $reason = switch ($code) {
                2 { 'в пакете отсутствуют DLL VISE (код 2)' }
                3 { 'VODKA или игра запущены / файлы заблокированы (код 3)' }
                default { "Install-VISE.cmd завершился с кодом $code" }
            }
            Write-Result @{
                STATUS = 'INSTALL_FAILED'
                STATE  = 'MISSING'
                DETAIL = "Ошибка штатного установщика VISE: $reason."
            }
            return
        }

        # Re-verify installation strictly via JSON manifest + required files
        $after = Get-ViseInspection $Dir
        if ($after.STATE -ne 'OK') {
            Write-Result @{
                STATUS = 'POSTCHECK_FAILED'
                STATE  = $after.STATE
                DETAIL = 'После запуска Install-VISE.cmd проверка не пройдена: ' + $after.DETAIL
            }
            return
        }

        Write-Result @{
            STATUS       = 'INSTALLED'
            STATE        = 'OK'
            VISE_VERSION = $after.VISE_VERSION
            TARGET_BUILD = $after.TARGET_BUILD
            ABI          = $after.ABI
            DETAIL       = "VISE $($after.VISE_VERSION) успешно установлен и проверен в $Dir."
        }
    } finally {
        Remove-Item -LiteralPath $workDir -Recurse -Force -ErrorAction SilentlyContinue
    }
}

try {
    switch ($Action) {
        'detect' { Invoke-DetectVodka }
        'inspect' {
            $r = Get-ViseInspection $VodkaDir
            Write-Result $r
        }
        'install-vise' { Invoke-InstallVise -Dir $VodkaDir -LocalZip $ZipPath }
    }
} catch {
    Write-Result @{
        STATUS = 'ERROR'
        STATE  = 'ERROR'
        DETAIL = 'Внутренняя ошибка проверки VISE: ' + $_.Exception.Message
    }
    exit 1
}
