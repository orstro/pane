# Installs pane.exe for the current Windows user and puts it on PATH.
# Usage: powershell -ExecutionPolicy Bypass -File .\install.ps1

$ErrorActionPreference = 'Stop'

$source = Join-Path $PSScriptRoot 'pane.exe'
if (-not (Test-Path -LiteralPath $source)) {
    Write-Error "pane.exe was not found next to install.ps1. Download the full repository or a release."
}

$targetDir = Join-Path $env:LOCALAPPDATA 'Microsoft\WindowsApps'
New-Item -ItemType Directory -Force -Path $targetDir | Out-Null

$target = Join-Path $targetDir 'pane.exe'
Copy-Item -LiteralPath $source -Destination $target -Force

$pawnioDirs = @((Join-Path $PSScriptRoot 'third_party\pawnio'), $PSScriptRoot)
foreach ($name in @('IntelMSR.bin', 'PawnIOSetup.exe')) {
    foreach ($dir in $pawnioDirs) {
        $asset = Join-Path $dir $name
        if (Test-Path -LiteralPath $asset) {
            Copy-Item -LiteralPath $asset -Destination (Join-Path $targetDir $name) -Force
            break
        }
    }
}

Write-Host ""
Write-Host "pane installed to: $target"
Write-Host "This folder is already on your PATH."
Write-Host ""
Write-Host "Open a new terminal, then run:"
Write-Host "    pane main.py"
Write-Host ""
Write-Host "If main.py does not exist it opens an empty buffer; Ctrl+S creates it."
