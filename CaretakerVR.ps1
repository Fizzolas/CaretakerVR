# CaretakerVR Swappable Mod Manager (ASCII-only, Windows PowerShell 5.1)
#
# Usage:
#   .\CaretakerVR.ps1 status
#   .\CaretakerVR.ps1 check-vr
#   .\CaretakerVR.ps1 apply-profile
#   .\CaretakerVR.ps1 install
#   .\CaretakerVR.ps1 enable
#   .\CaretakerVR.ps1 disable
#   .\CaretakerVR.ps1 uninstall
#   .\CaretakerVR.ps1 hot-reload
#   .\CaretakerVR.ps1 inject [-ForceInject]
#   .\CaretakerVR.ps1 launch-vr [-ForceInject]
#   .\CaretakerVR.ps1 launch-flat
#   .\CaretakerVR.ps1 package

[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [ValidateSet('status','check-vr','apply-profile','install','enable','disable','uninstall','hot-reload','inject','launch-vr','launch-flat','package')]
    [string]$Action = 'status',
    [string]$Profile = 'VoyageSteam-Win64-Shipping',
    [string]$UevrDir = '',
    [string]$Version = '0.5.2',
    [switch]$ForceInject
)

$ErrorActionPreference = 'Stop'

$RepoRoot    = $PSScriptRoot
$BuildDir    = Join-Path $RepoRoot 'build\Release'
$SrcLoader   = Join-Path $BuildDir 'CaretakerVR.dll'
$SrcCore     = Join-Path $BuildDir 'CaretakerVR_Core.dll'
$SrcXrCheck  = Join-Path $BuildDir 'CaretakerVR_XRCheck.exe'
$SrcInject   = Join-Path $BuildDir 'CaretakerVR_Inject.exe'
$ProfilesDir = Join-Path $RepoRoot ('profiles\' + $Profile)
$ProfileDir  = Join-Path $env:APPDATA ('UnrealVRMod\' + $Profile)
$PluginsDir  = Join-Path $ProfileDir 'plugins'
$CoreDir     = Join-Path $PluginsDir 'CaretakerVR'
$DisabledDir = Join-Path $PluginsDir 'disabled'
$DstLoader   = Join-Path $PluginsDir 'CaretakerVR.dll'
$DstLoaderOff= Join-Path $DisabledDir 'CaretakerVR.dll'
$DstCore     = Join-Path $CoreDir 'CaretakerVR_Core.dll'
$DstXrCheck  = Join-Path $CoreDir 'CaretakerVR_XRCheck.exe'
$DstInject   = Join-Path $CoreDir 'CaretakerVR_Inject.exe'
$IniPath     = Join-Path $PluginsDir 'CaretakerVR.ini'
$PathsFile   = Join-Path $PluginsDir 'CaretakerVR-paths.txt'
$CfgPath     = Join-Path $ProfileDir 'config.txt'
$CfgBackup   = Join-Path $ProfileDir 'config.txt.pre-caretaker.bak'
$UsrPath     = Join-Path $ProfileDir 'user_script.txt'
$UsrBackup   = Join-Path $ProfileDir 'user_script.txt.pre-caretaker.bak'
$CamPath     = Join-Path $ProfileDir 'cameras.txt'
$CamBackup   = Join-Path $ProfileDir 'cameras.txt.pre-caretaker.bak'
$DistDir     = Join-Path $RepoRoot 'dist'
$SteamAppUri = 'steam://rungameid/1783560'
$GameProc    = 'VoyageSteam-Win64-Shipping'
$TelemetryUrl = 'http://127.0.0.1:17835'
$RequiredUevrForkUrl = 'https://github.com/joeyhodge/UEVR/releases'

function Info([string]$Msg) {
    Write-Host ('[CaretakerVR] ' + $Msg)
}

function Trim-DirPath([string]$Dir) {
    if (-not $Dir) { return '' }
    return $Dir.Trim().TrimEnd('\', '/')
}

function Test-UevrDir([string]$Dir) {
    $clean = Trim-DirPath $Dir
    if (-not $clean) { return $false }
    if (-not (Test-Path -LiteralPath $clean -PathType Container)) { return $false }
    return (Test-Path -LiteralPath (Join-Path $clean 'UEVRBackend.dll') -PathType Leaf)
}

function Test-UevrUe58Support([string]$Dir) {
    $clean = Trim-DirPath $Dir
    if (-not $clean) { return $false }
    $dll = Join-Path $clean 'UEVRBackend.dll'
    if (-not (Test-Path -LiteralPath $dll -PathType Leaf)) { return $false }
    try {
        $bytes = [System.IO.File]::ReadAllBytes($dll)
        $text = [System.Text.Encoding]::ASCII.GetString($bytes)
        if ($text.Contains('UE58UITextureOwner') -or $text.Contains('UE57SlateSymbols') -or $text.Contains('joeyhodge/UEVR')) {
            return $true
        }
    } catch {
        return $false
    }
    return $false
}

function Warn-IfLegacyUevr {
    if ($ResolvedUevrDir -and -not $ResolvedUevrUe58) {
        Info ('WARNING: UEVRBackend.dll in ' + $ResolvedUevrDir + ' appears to be stock pre-UE 5.8 UEVR.')
        Info '  The Last Caretaker runs on UE 5.8.2 and requires the joeyhodge/UEVR fork'
        Info '  until upstream praydog/UEVR merges full UE 5.8 support:'
        Info ('  ' + $RequiredUevrForkUrl)
    }
}

function Read-SavedUevrDir {
    if (-not (Test-Path -LiteralPath $PathsFile -PathType Leaf)) { return $null }
    $lines = Get-Content -LiteralPath $PathsFile -ErrorAction SilentlyContinue
    foreach ($line in $lines) {
        if ($line -match '^\s*uevr_dir\s*=\s*(.+?)\s*$') {
            $val = Trim-DirPath $matches[1]
            if ($val) { return $val }
        }
    }
    return $null
}

function Save-UevrDir([string]$Dir) {
    $clean = Trim-DirPath $Dir
    if (-not $clean) { return }
    if (-not (Test-Path -LiteralPath $PluginsDir)) {
        New-Item -ItemType Directory -Path $PluginsDir -Force | Out-Null
    }
    Set-Content -LiteralPath $PathsFile -Value ('uevr_dir=' + $clean) -Encoding ASCII
}

function Resolve-UevrDir([string]$ExplicitDir) {
    if ($ExplicitDir -and $ExplicitDir.Trim()) {
        $clean = Trim-DirPath $ExplicitDir
        if (-not (Test-UevrDir $clean)) {
            throw ('Specified -UevrDir does not contain UEVRBackend.dll: ' + $clean)
        }
        return $clean
    }

    if ($env:UEVR_DIR -and (Test-UevrDir $env:UEVR_DIR)) {
        return (Trim-DirPath $env:UEVR_DIR)
    }

    $saved = Read-SavedUevrDir
    if ($saved -and (Test-UevrDir $saved)) {
        return $saved
    }

    $candidates = New-Object System.Collections.Generic.List[string]
    $candidates.Add((Join-Path $RepoRoot 'UEVR'))
    $parent = Split-Path -Parent $RepoRoot
    if ($parent) { $candidates.Add((Join-Path $parent 'UEVR')) }
    $candidates.Add('C:\UEVR-fork')
    $candidates.Add('C:\UEVR')
    if ($env:LOCALAPPDATA) { $candidates.Add((Join-Path $env:LOCALAPPDATA 'UEVR')) }
    if ($env:USERPROFILE) { $candidates.Add((Join-Path $env:USERPROFILE 'UEVR')) }

    $globPatterns = New-Object System.Collections.Generic.List[string]
    $globPatterns.Add('C:\UEVR*')
    if ($env:USERPROFILE) {
        $globPatterns.Add((Join-Path $env:USERPROFILE 'Desktop\UEVR*'))
        $globPatterns.Add((Join-Path $env:USERPROFILE 'Downloads\UEVR*'))
    }
    foreach ($pat in $globPatterns) {
        $dirs = Get-ChildItem -Path $pat -Directory -ErrorAction SilentlyContinue | Sort-Object LastWriteTime -Descending
        foreach ($d in $dirs) {
            $candidates.Add($d.FullName)
        }
    }

    $seen = New-Object 'System.Collections.Generic.HashSet[string]' ([System.StringComparer]::OrdinalIgnoreCase)
    $valid = New-Object System.Collections.Generic.List[string]
    foreach ($c in $candidates) {
        $clean = Trim-DirPath $c
        if (-not $clean) { continue }
        if (-not $seen.Add($clean)) { continue }
        if (Test-UevrDir $clean) {
            $valid.Add($clean)
        }
    }

    foreach ($v in $valid) {
        if (Test-UevrUe58Support $v) { return $v }
    }
    if ($valid.Count -gt 0) { return $valid[0] }
    return $null
}

$ExplicitUevr = $UevrDir
$ResolvedUevrDir = Resolve-UevrDir $ExplicitUevr
$ResolvedUevrUe58 = if ($ResolvedUevrDir) { Test-UevrUe58Support $ResolvedUevrDir } else { $false }
if ($ExplicitUevr -and $ResolvedUevrDir -and ($Action -ne 'uninstall')) {
    Save-UevrDir $ResolvedUevrDir
}

function Set-ConfigKV([string]$Path, [string]$Key, [string]$Value) {
    if (-not (Test-Path -LiteralPath $Path)) { return }
    $lines = Get-Content -LiteralPath $Path
    $found = $false
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($line in $lines) {
        if ($line -match ('^' + [regex]::Escape($Key) + '=')) {
            $out.Add($Key + '=' + $Value)
            $found = $true
        } else {
            $out.Add($line)
        }
    }
    if (-not $found) {
        $out.Add($Key + '=' + $Value)
    }
    Set-Content -LiteralPath $Path -Value $out -Encoding ASCII
}

function Apply-TunedProfile {
    if (-not (Test-Path -LiteralPath $ProfileDir)) {
        New-Item -ItemType Directory -Path $ProfileDir -Force | Out-Null
    }
    if ((Test-Path -LiteralPath $CfgPath) -and -not (Test-Path -LiteralPath $CfgBackup)) {
        Copy-Item -LiteralPath $CfgPath -Destination $CfgBackup -Force
        Info ('backed up stock UEVR config -> ' + $CfgBackup)
    }
    if ((Test-Path -LiteralPath $UsrPath) -and -not (Test-Path -LiteralPath $UsrBackup)) {
        Copy-Item -LiteralPath $UsrPath -Destination $UsrBackup -Force
    }
    if ((Test-Path -LiteralPath $CamPath) -and -not (Test-Path -LiteralPath $CamBackup)) {
        Copy-Item -LiteralPath $CamPath -Destination $CamBackup -Force
    }

    $ovrFile = Join-Path $ProfilesDir 'profile-overrides.txt'
    if (Test-Path -LiteralPath $ovrFile) {
        if (-not (Test-Path -LiteralPath $CfgPath)) {
            Set-Content -LiteralPath $CfgPath -Value @() -Encoding ASCII
        }
        $lines = Get-Content -LiteralPath $ovrFile
        $applied = 0
        foreach ($line in $lines) {
            $trim = $line.Trim()
            if (-not $trim -or $trim.StartsWith('#')) { continue }
            $eq = $trim.IndexOf('=')
            if ($eq -le 0) { continue }
            $k = $trim.Substring(0, $eq).Trim()
            $v = $trim.Substring($eq + 1).Trim()
            Set-ConfigKV $CfgPath $k $v
            $applied++
        }
        Info ('applied tuned baseline profile (' + $applied + ' keys; zero UEVR GUI at startup)')
    } else {
        Set-ConfigKV $CfgPath 'FrameworkConfig_RememberMenuState' 'true'
        Set-ConfigKV $CfgPath 'FrameworkConfig_MenuOpen' 'false'
        Set-ConfigKV $CfgPath 'VR_AimMethod' '0'
        Set-ConfigKV $CfgPath 'VR_AimModifyPlayerControlRotation' 'false'
        Set-ConfigKV $CfgPath 'VR_DecoupledPitch' 'true'
        Set-ConfigKV $CfgPath 'VR_MovementOrientation' '1'
        Set-ConfigKV $CfgPath 'VR_DesktopRecordingFix_V2' 'false'
        Info 'applied fallback decoupled VR camera + zero-GUI settings in config.txt'
    }

    $srcUsr = Join-Path $ProfilesDir 'user_script.txt'
    if (Test-Path -LiteralPath $srcUsr) {
        Copy-Item -LiteralPath $srcUsr -Destination $UsrPath -Force
        Info ('installed CVars -> ' + $UsrPath)
    }
    $srcCam = Join-Path $ProfilesDir 'cameras.txt'
    if (Test-Path -LiteralPath $srcCam) {
        Copy-Item -LiteralPath $srcCam -Destination $CamPath -Force
        Info ('installed cameras -> ' + $CamPath)
    }
    Ensure-FlatscreenSafeIni
}

function Restore-VrCameraConfig {
    if (Test-Path -LiteralPath $CfgBackup) {
        Copy-Item -LiteralPath $CfgBackup -Destination $CfgPath -Force
        Info ('restored stock UEVR config from ' + $CfgBackup)
    }
    if (Test-Path -LiteralPath $UsrBackup) {
        Copy-Item -LiteralPath $UsrBackup -Destination $UsrPath -Force
    }
    if (Test-Path -LiteralPath $CamBackup) {
        Copy-Item -LiteralPath $CamBackup -Destination $CamPath -Force
    }
}

function Invoke-HeadlessInject {
    if (-not $ResolvedUevrDir) {
        Info 'UEVR folder not found (UEVRBackend.dll missing).'
        Info 'Fix with any one of these options:'
        Info '  1. Place your UE 5.8 UEVR folder at .\UEVR next to this script'
        Info '  2. Pass -UevrDir "D:\Path\To\UEVR" once (remembered automatically)'
        Info '  3. Set the UEVR_DIR environment variable'
        Info '  4. Open Launch-CaretakerVR.bat and click Browse UEVR...'
        exit 1
    }
    $exe = $null
    if (Test-Path -LiteralPath $SrcInject) { $exe = $SrcInject }
    elseif (Test-Path -LiteralPath $DstInject) { $exe = $DstInject }
    if (-not $exe) {
        throw 'CaretakerVR_Inject.exe missing; run build or install first'
    }
    Info ('headless inject (zero UEVRInjector GUI) via ' + $exe)
    $out = & $exe --process ($GameProc + '.exe') --uevr-dir $ResolvedUevrDir --json 2>&1
    $code = $LASTEXITCODE
    Info ('inject result: ' + (($out | ForEach-Object { $_.ToString() }) -join ' ').Trim())
    if ($code -ne 0) {
        exit $code
    }
}

function Ensure-FlatscreenSafeIni {
    if (-not (Test-Path -LiteralPath $IniPath)) { return }
    $lines = Get-Content -LiteralPath $IniPath
    $inSim = $false
    $changed = $false
    $out = New-Object System.Collections.Generic.List[string]
    foreach ($line in $lines) {
        if ($line -match '^\s*\[([^\]]+)\]\s*$') {
            $inSim = ($matches[1].Trim().ToLower() -eq 'sim')
            $out.Add($line)
            continue
        }
        if ($inSim -and $line -match '^\s*enabled\s*=\s*true\s*$') {
            $out.Add('enabled=false')
            $changed = $true
            continue
        }
        if ($inSim -and $line -match '^\s*keys\s*=\s*true\s*$') {
            $out.Add('keys=false')
            $changed = $true
            continue
        }
        $out.Add($line)
    }
    if ($changed) {
        Set-Content -LiteralPath $IniPath -Value $out -Encoding ASCII
        Info 'updated CaretakerVR.ini [sim] enabled=false for zero-interference flatscreen'
    }
}

function Copy-WithHash([string]$Src, [string]$Dst) {
    $parent = Split-Path -Parent $Dst
    if (-not (Test-Path -LiteralPath $parent)) {
        New-Item -ItemType Directory -Path $parent -Force | Out-Null
    }
    Copy-Item -LiteralPath $Src -Destination $Dst -Force
    $h1 = (Get-FileHash -LiteralPath $Src -Algorithm SHA256).Hash
    $h2 = (Get-FileHash -LiteralPath $Dst -Algorithm SHA256).Hash
    if ($h1 -ne $h2) {
        throw ('SHA256 mismatch copying ' + $Src + ' -> ' + $Dst)
    }
    Info ('installed ' + $Dst + ' (sha256 ' + $h2.Substring(0, 16) + '...)')
}

function Test-VrHeadset {
    $exe = $null
    if (Test-Path -LiteralPath $SrcXrCheck) { $exe = $SrcXrCheck }
    elseif (Test-Path -LiteralPath $DstXrCheck) { $exe = $DstXrCheck }
    if (-not $exe) {
        return @{ Ready = $false; Code = 2; Detail = 'CaretakerVR_XRCheck.exe missing (rebuild or install first)' }
    }
    $loader = if ($ResolvedUevrDir) { Join-Path $ResolvedUevrDir 'openxr_loader.dll' } else { $null }
    if ($loader -and (Test-Path -LiteralPath $loader -PathType Leaf)) {
        $out = & $exe --loader $loader 2>&1
    } else {
        $out = & $exe 2>&1
    }
    $code = $LASTEXITCODE
    return @{ Ready = ($code -eq 0); Code = $code; Detail = (($out | ForEach-Object { $_.ToString() }) -join ' ').Trim() }
}

function Show-Status {
    $on = Test-Path -LiteralPath $DstLoader
    $off = Test-Path -LiteralPath $DstLoaderOff
    $core = Test-Path -LiteralPath $DstCore
    $bak = Test-Path -LiteralPath $CfgBackup
    $proc = Get-Process -Name $GameProc -ErrorAction SilentlyContinue
    $xr = Test-VrHeadset

    $state = if ($on -and $core) { 'ENABLED' }
             elseif ($off) { 'DISABLED (swapped out)' }
             else { 'NOT INSTALLED' }

    $uevrLabel = if (-not $ResolvedUevrDir) {
        'NOT FOUND (install joeyhodge/UEVR, set UEVR_DIR, pass -UevrDir "<path>", or click Browse UEVR in Studio)'
    } elseif ($ResolvedUevrUe58) {
        $ResolvedUevrDir + ' (UE 5.8 fork detected)'
    } else {
        $ResolvedUevrDir + ' (WARNING: stock pre-UE 5.8 build -- see joeyhodge/UEVR)'
    }
    Info ('mod state     : ' + $state)
    Info ('uevr folder   : ' + $uevrLabel)
    Warn-IfLegacyUevr
    Info ('loader dll    : ' + $(if ($on) { $DstLoader } elseif ($off) { $DstLoaderOff } else { 'missing' }))
    Info ('core dll      : ' + $(if ($core) { $DstCore } else { 'missing' }))
    Info ('config backup : ' + $(if ($bak) { $CfgBackup } else { 'none' }))
    Info ('hmd preflight : ' + $(if ($xr.Ready) { 'HMD READY (' + $xr.Detail + ')' } else { 'NO HMD DETECTED (' + $xr.Detail + ')' }))
    Info ('game process  : ' + $(if ($proc) { 'RUNNING (PID ' + $proc.Id + ')' } else { 'stopped' }))
    try {
        $resp = Invoke-RestMethod -Uri ($TelemetryUrl + '/status') -TimeoutSec 1 -ErrorAction Stop
        Info ('telemetry     : ONLINE (source=' + $resp.pose_source + ' fps=' + $resp.fps + ' arms=' + $resp.arms_mode + ')')
    } catch {
        Info 'telemetry     : offline'
    }
}

switch ($Action) {
    'status' {
        Show-Status
    }
    'check-vr' {
        $xr = Test-VrHeadset
        if ($xr.Ready) {
            Info ('HMD READY: ' + $xr.Detail)
            exit 0
        } else {
            Info ('NO HMD DETECTED: ' + $xr.Detail)
            exit 2
        }
    }
    'apply-profile' {
        Apply-TunedProfile
    }
    'install' {
        if (-not (Test-Path -LiteralPath $SrcLoader)) { throw ('missing build artifact: ' + $SrcLoader) }
        if (-not (Test-Path -LiteralPath $SrcCore)) { throw ('missing build artifact: ' + $SrcCore) }
        New-Item -ItemType Directory -Path $PluginsDir -Force | Out-Null
        New-Item -ItemType Directory -Path $CoreDir -Force | Out-Null
        if (Test-Path -LiteralPath $DstLoaderOff) {
            Remove-Item -LiteralPath $DstLoaderOff -Force
        }
        Copy-WithHash $SrcLoader $DstLoader
        Copy-WithHash $SrcCore $DstCore
        if (Test-Path -LiteralPath $SrcXrCheck) {
            Copy-WithHash $SrcXrCheck $DstXrCheck
        }
        if (Test-Path -LiteralPath $SrcInject) {
            Copy-WithHash $SrcInject $DstInject
        }
        Apply-TunedProfile
        if ($ResolvedUevrDir) {
            Info ('uevr folder   : ' + $ResolvedUevrDir + $(if ($ResolvedUevrUe58) { ' (UE 5.8 fork detected)' } else { '' }))
            Warn-IfLegacyUevr
        } else {
            Info ('note: UEVR folder not auto-detected yet. Download joeyhodge/UEVR (' + $RequiredUevrForkUrl + '), then set UEVR_DIR, pass -UevrDir "<path>", or click Browse UEVR in Studio.')
        }
        Info 'install complete (zero game files modified)'
    }
    'enable' {
        if (Test-Path -LiteralPath $DstLoaderOff) {
            Move-Item -LiteralPath $DstLoaderOff -Destination $DstLoader -Force
            Info ('enabled loader -> ' + $DstLoader)
        } elseif (-not (Test-Path -LiteralPath $DstLoader)) {
            if (-not (Test-Path -LiteralPath $SrcLoader)) { throw 'CaretakerVR not built yet; run install first' }
            Copy-WithHash $SrcLoader $DstLoader
        }
        if (-not (Test-Path -LiteralPath $DstCore) -and (Test-Path -LiteralPath $SrcCore)) {
            Copy-WithHash $SrcCore $DstCore
        }
        Apply-TunedProfile
        Info 'CaretakerVR ENABLED'
    }
    'disable' {
        if (Test-Path -LiteralPath $DstLoader) {
            New-Item -ItemType Directory -Path $DisabledDir -Force | Out-Null
            Move-Item -LiteralPath $DstLoader -Destination $DstLoaderOff -Force
            Info ('moved loader to ' + $DstLoaderOff)
        }
        Restore-VrCameraConfig
        Info 'CaretakerVR DISABLED (clean swap out)'
    }
    'uninstall' {
        if (Test-Path -LiteralPath $DstLoader) { Remove-Item -LiteralPath $DstLoader -Force }
        if (Test-Path -LiteralPath $DstLoaderOff) { Remove-Item -LiteralPath $DstLoaderOff -Force }
        if (Test-Path -LiteralPath $CoreDir) { Remove-Item -LiteralPath $CoreDir -Recurse -Force }
        if (Test-Path -LiteralPath $PathsFile) { Remove-Item -LiteralPath $PathsFile -Force }
        Restore-VrCameraConfig
        Info 'CaretakerVR uninstalled (stock UEVR config restored; zero game files touched)'
    }
    'hot-reload' {
        cmake --build (Join-Path $RepoRoot 'build') --target CaretakerVR_Core --config Release
        if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
        Copy-WithHash $SrcCore $DstCore
        try {
            Invoke-RestMethod -Method Post -Uri ($TelemetryUrl + '/reload') -TimeoutSec 2 | Out-Null
            Info 'sent live hot-reload trigger to running game'
        } catch {
            Info 'game not running or telemetry offline; new CaretakerVR_Core.dll will load on next VR launch'
        }
    }
    'inject' {
        if (-not $ResolvedUevrDir) {
            Info ('UEVR folder not found (UEVRBackend.dll missing). Download joeyhodge/UEVR from ' + $RequiredUevrForkUrl)
            exit 1
        }
        Warn-IfLegacyUevr
        $xr = Test-VrHeadset
        if (-not $xr.Ready -and -not $ForceInject) {
            Info ('NO VR HEADSET DETECTED: ' + $xr.Detail)
            Info 'Injection BLOCKED (pass -ForceInject for Virtual HMD / headless diagnostics).'
            exit 2
        }
        if (-not (Test-Path -LiteralPath $DstLoader)) {
            if ($ResolvedUevrDir) {
                & $PSCommandPath -Action enable -Profile $Profile -UevrDir $ResolvedUevrDir
            } else {
                & $PSCommandPath -Action enable -Profile $Profile
            }
        } else {
            Apply-TunedProfile
        }
        Invoke-HeadlessInject
    }
    'launch-vr' {
        if (-not $ResolvedUevrDir) {
            Info ('UEVR folder not found (UEVRBackend.dll missing). Download joeyhodge/UEVR from ' + $RequiredUevrForkUrl)
            Info 'Pass -UevrDir "<path>", set UEVR_DIR, place it at .\UEVR, or click Browse UEVR in Studio.'
            exit 1
        }
        Warn-IfLegacyUevr
        $xr = Test-VrHeadset
        if (-not $xr.Ready -and -not $ForceInject) {
            Info ('NO VR HEADSET DETECTED: ' + $xr.Detail)
            Info 'UEVR injection was BLOCKED to prevent flatscreen black screen, trailing GUI ghosts, and freezes.'
            Info 'Wake your VR headset (and Virtual Desktop/OpenXR runtime) and retry launch-vr,'
            Info 'or run .\CaretakerVR.ps1 launch-flat for clean vanilla flatscreen gameplay.'
            Info '(Developers can pass -ForceInject for headless diagnostics.)'
            exit 2
        }
        if (-not $xr.Ready -and $ForceInject) {
            Info ('WARNING: -ForceInject specified with NO HMD (' + $xr.Detail + '). In-plugin no-HMD failsafe will activate.')
        }
        if (-not (Test-Path -LiteralPath $DstLoader)) {
            if ($ResolvedUevrDir) {
                & $PSCommandPath -Action enable -Profile $Profile -UevrDir $ResolvedUevrDir
            } else {
                & $PSCommandPath -Action enable -Profile $Profile
            }
        } else {
            Apply-TunedProfile
        }
        $proc = Get-Process -Name $GameProc -ErrorAction SilentlyContinue
        if (-not $proc) {
            Info 'launching The Last Caretaker via Steam...'
            Start-Process $SteamAppUri
            $ready = $false
            for ($i = 0; $i -lt 35; $i++) {
                Start-Sleep -Seconds 2
                $proc = Get-Process -Name $GameProc -ErrorAction SilentlyContinue
                if ($proc -and $proc.MainWindowHandle -ne 0) { $ready = $true; break }
            }
            if (-not $ready) { throw 'timed out waiting for game window' }
            Start-Sleep -Seconds 8
        }
        Invoke-HeadlessInject
        Info 'VR launch complete (headless, zero UEVR GUI)'
    }
    'launch-flat' {
        Info 'launching vanilla The Last Caretaker (no UEVR injection, 100% flatscreen)...'
        Start-Process $SteamAppUri
    }
    'package' {
        if (-not (Test-Path -LiteralPath $SrcLoader)) { throw ('missing build artifact: ' + $SrcLoader) }
        if (-not (Test-Path -LiteralPath $SrcCore)) { throw ('missing build artifact: ' + $SrcCore) }
        New-Item -ItemType Directory -Path $DistDir -Force | Out-Null
        $stage = Join-Path $DistDir ('CaretakerVR-v' + $Version)
        if (Test-Path -LiteralPath $stage) { Remove-Item -LiteralPath $stage -Recurse -Force }
        New-Item -ItemType Directory -Path (Join-Path $stage 'build\Release') -Force | Out-Null
        New-Item -ItemType Directory -Path (Join-Path $stage 'tools') -Force | Out-Null
        New-Item -ItemType Directory -Path (Join-Path $stage 'install') -Force | Out-Null

        Copy-Item $SrcLoader (Join-Path $stage 'build\Release\CaretakerVR.dll') -Force
        Copy-Item $SrcCore (Join-Path $stage 'build\Release\CaretakerVR_Core.dll') -Force
        if (Test-Path -LiteralPath $SrcXrCheck) {
            Copy-Item $SrcXrCheck (Join-Path $stage 'build\Release\CaretakerVR_XRCheck.exe') -Force
        }
        if (Test-Path -LiteralPath $SrcInject) {
            Copy-Item $SrcInject (Join-Path $stage 'build\Release\CaretakerVR_Inject.exe') -Force
        }
        if (Test-Path -LiteralPath $ProfilesDir) {
            $dstProf = Join-Path $stage ('profiles\' + $Profile)
            New-Item -ItemType Directory -Path $dstProf -Force | Out-Null
            Copy-Item (Join-Path $ProfilesDir '*') $dstProf -Force
        }
        Copy-Item (Join-Path $RepoRoot 'CaretakerVR.ps1') $stage -Force
        Copy-Item (Join-Path $RepoRoot 'Install-CaretakerVR.bat') $stage -Force
        Copy-Item (Join-Path $RepoRoot 'Launch-CaretakerVR.bat') $stage -Force
        if (Test-Path -LiteralPath (Join-Path $RepoRoot 'README.md')) {
            Copy-Item (Join-Path $RepoRoot 'README.md') $stage -Force
        }
        Copy-Item (Join-Path $RepoRoot 'install\install-plugin.ps1') (Join-Path $stage 'install\') -Force
        Copy-Item (Join-Path $RepoRoot 'tools\CaretakerVR-Manager.py') (Join-Path $stage 'tools\') -Force
        Copy-Item (Join-Path $RepoRoot 'tools\README-TOOLS.md') (Join-Path $stage 'tools\') -Force

        $readme = @(
            ('CaretakerVR v' + $Version + ' -- Portable Native VR Mod for The Last Caretaker'),
            '=================================================================================',
            '',
            'Zero game files are modified. Flatscreen gameplay is completely untouched when no',
            'VR headset is active (or when launched normally through Steam).',
            '',
            'REQUIRED UEVR FORK (UE 5.8.2):',
            '  The Last Caretaker runs on Unreal Engine 5.8.2 (D3D12). Until upstream praydog/UEVR',
            '  merges full UE 5.8 support, download the joeyhodge/UEVR fork (ue57performance branch):',
            '    https://github.com/joeyhodge/UEVR/releases',
            '  Standard pre-UE 5.8 UEVR builds may crash or show broken UI/stereo on injection.',
            '',
            'Portable Quick Start (works from ANY folder):',
            '  1. Extract this zip into any folder.',
            '  2. Double-click Launch-CaretakerVR.bat to open CaretakerVR Studio.',
            '  3. If your joeyhodge/UEVR folder is not auto-detected, click "Browse UEVR..."',
            '     and select the folder containing UEVRBackend.dll (saved automatically).',
            '  4. Click "Install Mod", then "Launch VR (No GUI)".',
            '',
            'Zero-Python CLI alternative:',
            '  Install : Double-click Install-CaretakerVR.bat (or run CaretakerVR.ps1 install -UevrDir "D:\Path\To\UEVR")',
            '  Play VR : powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 launch-vr',
            '  Flat    : Launch through Steam or run CaretakerVR.ps1 launch-flat',
            '  Disable : powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 disable',
            '',
            'See README.md for the full controls guide, 8 diegetic body zones, and troubleshooting.'
        )
        Set-Content -LiteralPath (Join-Path $stage 'README-INSTALL.txt') -Value $readme -Encoding ASCII

        $zipPath = Join-Path $DistDir ('CaretakerVR-v' + $Version + '.zip')
        if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }
        Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $zipPath -Force
        Remove-Item -LiteralPath $stage -Recurse -Force
        $item = Get-Item -LiteralPath $zipPath
        Info ('packaged ' + $item.FullName + ' (' + $item.Length + ' bytes)')
    }
}
