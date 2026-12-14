# Build + flash the firmware, releasing the serial port first so esptool and
# the bridge do not fight over COM6.
#
# Run this in your OWN PowerShell window (the agent sandbox cannot run ninja).

[CmdletBinding()]
param([switch]$NoUpload)

$ErrorActionPreference = 'Continue'
. (Join-Path $PSScriptRoot 'env.ps1')

if (-not (Test-Path $env:PLATFORMIO_CORE_DIR)) {
    Write-Host "PlatformIO core missing at $env:PLATFORMIO_CORE_DIR - see docs/install.md" -ForegroundColor Red
    exit 1
}

$pauseFile = Join-Path $WS '.bridge-pause'
New-Item -ItemType File -Path $pauseFile -Force | Out-Null
Write-Host "[flash] bridge paused" -ForegroundColor DarkGray

Push-Location (Join-Path $WS 'firmware')
try {
    if ($NoUpload) {
        pio run
    } else {
        pio run -t upload
    }
    $code = $LASTEXITCODE
} finally {
    Pop-Location
    Remove-Item $pauseFile -Force -ErrorAction SilentlyContinue
    Write-Host "[flash] bridge resumed" -ForegroundColor DarkGray
}

if ($code -eq 0) {
    Write-Host ""
    Write-Host "Done. The board reboots and shows up again as COM6." -ForegroundColor Green
    Write-Host "Start the bridge with: bridge\run.cmd" -ForegroundColor Green
} else {
    Write-Host "Failed (exit $code) - see the messages above." -ForegroundColor Red
}
exit $code
