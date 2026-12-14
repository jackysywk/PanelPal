# One-time: move the ESP-IDF / PlatformIO toolchain to a stable ASCII path
# under your user profile, and rebuild the IDF Python environment there.
#
# Run this once, in your OWN PowerShell window:
#   powershell -ExecutionPolicy Bypass -File .\tools\setup-toolchain.ps1

$ErrorActionPreference = 'Continue'
. (Join-Path $PSScriptRoot 'env.ps1')

# Source of a possible previous install (older layout used C:\esp32)
$old = 'C:\esp32'
$new = $env:ESP32_HOME
$uv = Join-Path $PSScriptRoot 'uv\uv.exe'

Write-Host "target home: $new"
New-Item -ItemType Directory -Force -Path $new | Out-Null

# 1. move the core (7 GB, same volume -> fast; /MOVE deletes the source)
if ((Test-Path (Join-Path $old 'core')) -and -not (Test-Path (Join-Path $new 'core'))) {
    Write-Host "moving $old\core -> $new\core ..."
    robocopy (Join-Path $old 'core') (Join-Path $new 'core') /E /MOVE /NFL /NDL /NJH /NJS /NP | Out-Null
    Write-Host "move finished (robocopy code $LASTEXITCODE)"
}

if (-not (Test-Path (Join-Path $new 'core\packages\framework-espidf'))) {
    Write-Host "ERROR: toolchain not found at $new\core" -ForegroundColor Red
    exit 1
}

# 2. recreate the IDF python venv (venvs are not relocatable)
$penv = Join-Path $new 'core\penv\.espidf-6.1.1'
if (Test-Path $penv) { Remove-Item -Recurse -Force $penv -ErrorAction SilentlyContinue }
Write-Host "creating IDF python venv ..."
& $uv venv --python 3.12 $penv | Out-Null
& $uv pip install --python (Join-Path $penv 'Scripts\python.exe') `
    "urllib3<2" "cryptography~=46.0.0" "pyparsing>=3.1.0,<4" `
    "idf-component-manager~=3.1" "esp-idf-kconfig~=3.13.0" "pydantic~=2.14.0" | Out-Null

$pyver = & (Join-Path $penv 'Scripts\python.exe') -c "import sys;print('{0}.{1}.{2}-{3}.{4}'.format(*list(sys.version_info)))"
$marker = '{"version": "1.0.0", "python_version": "' + $pyver + '"}'
Set-Content -LiteralPath (Join-Path $penv 'pio-idf-venv.json') -Value $marker -Encoding ASCII -NoNewline

Write-Host ""
Write-Host "OK - toolchain ready at $new\core" -ForegroundColor Green
Write-Host "Next: tools\flash.cmd" -ForegroundColor Green
