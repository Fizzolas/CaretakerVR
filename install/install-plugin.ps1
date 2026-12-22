# CaretakerVR plugin installer (backward-compatible wrapper).
# Delegates to CaretakerVR.ps1 for the dual-DLL hot-reload architecture
# (plugins\CaretakerVR.dll + plugins\CaretakerVR\CaretakerVR_Core.dll).
[CmdletBinding()]
param(
    [string]$Profile = 'VoyageSteam-Win64-Shipping',
    [switch]$DryRun,
    [switch]$NoBackup
)

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$mgr = Join-Path $repoRoot 'CaretakerVR.ps1'

if ($DryRun) {
    & $mgr -Action status -Profile $Profile
    exit $LASTEXITCODE
}

& $mgr -Action install -Profile $Profile
exit $LASTEXITCODE
