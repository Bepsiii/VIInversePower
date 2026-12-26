param(
    [string]$TargetDir = "",
    [switch]$Uninstall,
    [switch]$RemoveConfig
)

$ErrorActionPreference = "Stop"

Write-Host ""
Write-Host "============================================================" -ForegroundColor Magenta
Write-Host "  VIInversePower v2.5.0 Installer  |  Created by Bepsi" -ForegroundColor Cyan
Write-Host "  Dynamic Drift Torque Compensation for GTA VI (VISE)" -ForegroundColor White
Write-Host "  Independent mod inspired by InversePower (not affiliated)" -ForegroundColor DarkGray
Write-Host "============================================================" -ForegroundColor Magenta
Write-Host ""

function Resolve-RunnerDir([string]$Explicit) {
    if ($Explicit) {
        if (-not (Test-Path $Explicit)) { throw "Specified folder does not exist: $Explicit" }
        return (Resolve-Path $Explicit).Path
    }
    $candidates = @(
        (Join-Path $env:LOCALAPPDATA "VODKA"),
        (Join-Path $env:APPDATA "VODKA")
    )
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c "vise_core.dll")) { return $c }
    }
    foreach ($c in $candidates) {
        if (Test-Path (Join-Path $c "plugins")) { return $c }
    }
    $prompted = Read-Host "Could not auto-detect VODKA/VISE folder. Paste full path (e.g. C:\Path\To\VODKA)"
    if (-not $prompted -or -not (Test-Path $prompted)) {
        throw "Invalid target folder: $prompted"
    }
    return (Resolve-Path $prompted).Path
}

$runnerDir  = Resolve-RunnerDir $TargetDir
$pluginsDir = Join-Path $runnerDir "plugins"
$scriptDir  = $PSScriptRoot

Write-Host "Target runner folder: $runnerDir" -ForegroundColor Green

if ($Uninstall) {
    $asi = Join-Path $pluginsDir "VIInversePower.asi"
    if (Test-Path $asi) {
        Remove-Item -Force $asi
        Write-Host "Removed: $asi" -ForegroundColor Yellow
    }
    if ($RemoveConfig) {
        $ini = Join-Path $pluginsDir "VIInversePower.ini"
        if (Test-Path $ini) {
            Remove-Item -Force $ini
            Write-Host "Removed: $ini" -ForegroundColor Yellow
        }
    } else {
        Write-Host "Preserved VIInversePower.ini (pass -RemoveConfig to delete it too)." -ForegroundColor DarkGray
    }
    Write-Host "`nVIInversePower uninstalled cleanly." -ForegroundColor Green
    exit 0
}

if (-not (Test-Path (Join-Path $runnerDir "vise_core.dll"))) {
    Write-Warning "vise_core.dll was not found in '$runnerDir'. Make sure VI Script Extender (VISE) is installed!"
}

New-Item -ItemType Directory -Force -Path $pluginsDir | Out-Null

$srcAsi = Join-Path $scriptDir "plugins\VIInversePower.asi"
$srcIni = Join-Path $scriptDir "plugins\VIInversePower.ini"
if (-not (Test-Path $srcAsi)) {
    throw "Missing VIInversePower.asi next to installer ($srcAsi)."
}

Copy-Item -Force $srcAsi (Join-Path $pluginsDir "VIInversePower.asi")
Write-Host "Installed plugin:  $(Join-Path $pluginsDir 'VIInversePower.asi')" -ForegroundColor Green

$dstIni = Join-Path $pluginsDir "VIInversePower.ini"
if (-not (Test-Path $dstIni)) {
    Copy-Item -Force $srcIni $dstIni
    Write-Host "Installed config:  $dstIni" -ForegroundColor Green
} else {
    Write-Host "Preserved config:  $dstIni (your tuning was kept)" -ForegroundColor Cyan
}

Write-Host ""
Write-Host "Installation complete!" -ForegroundColor Green
Write-Host "  - Headless & Frame-Generation Safe (zero overlay hooks)" -ForegroundColor White
Write-Host "  - Press Ctrl + ] (or RB/R1 + D-Pad Down) to open the menu (F/Y switches Basic/Advanced)" -ForegroundColor White
Write-Host "  - Press Ctrl + Shift + ] in-game to toggle ON/OFF" -ForegroundColor White
