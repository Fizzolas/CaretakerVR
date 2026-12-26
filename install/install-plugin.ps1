# CaretakerVR plugin installer (backward-compatible wrapper).
# Delegates to CaretakerVR.ps1 for the dual-DLL hot-reload architecture
# (plugins\CaretakerVR.dll + plugins\CaretakerVR\CaretakerVR_Core.dll).
[CmdletBinding()]
param(
    [string]$Profile = 'VoyageSteam-Win64-Shipping',
    [string]$UevrDir = '',
    [switch]$DryRun,
    [switch]$NoBackup
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$mgr = Join-Path $repoRoot 'CaretakerVR.ps1'

if ($DryRun) {
    if ($UevrDir) {
        & $mgr -Action status -Profile $Profile -UevrDir $UevrDir
    } else {
        & $mgr -Action status -Profile $Profile
    }
    exit $LASTEXITCODE
}

if ($UevrDir) {
    & $mgr -Action install -Profile $Profile -UevrDir $UevrDir
} else {
    & $mgr -Action install -Profile $Profile
}
exit $LASTEXITCODE
