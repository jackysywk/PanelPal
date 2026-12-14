# Build the firmware.
#
# Run this from your OWN PowerShell window - not from inside the agent sandbox.
# ESP-IDF drives the build with ninja, and ninja needs to start compiler
# processes, which the agent's file sandbox blocks (every child process hangs).
#
# Usage:
#   tools\build.ps1            # build
#   tools\build.ps1 -t clean   # clean
#   tools\build.ps1 -t upload  # build + flash (or just use tools\flash.cmd)

[CmdletBinding()]
param([Parameter(ValueFromRemainingArguments = $true)] $PioArgs)

$ErrorActionPreference = 'Continue'
. (Join-Path $PSScriptRoot 'env.ps1')

if (-not (Test-Path $env:PLATFORMIO_CORE_DIR)) {
    Write-Host "PlatformIO core missing at $env:PLATFORMIO_CORE_DIR" -ForegroundColor Red
    Write-Host "See docs/install.md." -ForegroundColor Red
    exit 1
}

Push-Location (Join-Path $WS 'firmware')
try {
    if ($PioArgs -and $PioArgs.Count -gt 0) {
        & pio run @PioArgs
    } else {
        pio run
    }
    $code = $LASTEXITCODE
} finally {
    Pop-Location
}
exit $code
