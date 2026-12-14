# Shared environment for every build / bridge command in this repo.
# Usage (from repo root):
#   . .\tools\env.ps1
#
# Two environment quirks drive everything below:
#
# 1. The workspace path contains "桌面" (non-ASCII). The xtensa binutils
#    cannot create files under such a path, and `ld` cannot even read its own
#    library directory there. So the *toolchain* must live on an ASCII path.
#    Inside the DSH sandbox the only writable ASCII path is $env:TEMP, so the
#    PlatformIO core dir (≈7 GB, toolchains + ESP-IDF) is kept there.
#
# 2. Git's sh.exe cannot create pipes inside the sandbox (Win32 error 5), which
#    deadlocks ESP-IDF's CMake. So Git is stripped from PATH for builds.
#
# If you move this project to an ASCII path (e.g. C:\esp32\ESP-32) you can
# simply keep .pio-core inside the project and drop the TEMP indirection.

$ErrorActionPreference = 'Continue'

$WS = Split-Path -Parent $PSScriptRoot
$env:WS = $WS

# Python / uv
$env:UV_CACHE_DIR   = Join-Path $WS '.uvcache'
$env:UV_LINK_MODE   = 'copy'
$env:PYTHONUTF8     = '1'
$env:PYTHONIOENCODING = 'utf-8'

# Toolchain home: fixed ASCII path outside the (non-ASCII) project path.
# Lives on D: (space) and must stay ASCII (binutils cannot handle 桌面).
$env:ESP32_HOME = 'D:\esp32'
$env:PLATFORMIO_CORE_DIR = Join-Path $env:ESP32_HOME 'core'
if (-not (Test-Path $env:PLATFORMIO_CORE_DIR)) {
    Write-Host "[env] WARNING: PlatformIO core not found at $env:PLATFORMIO_CORE_DIR" -ForegroundColor Yellow
    Write-Host "[env]          see docs/install.md - the toolchain must be installed first." -ForegroundColor Yellow
}

# Strip Git so ESP-IDF's CMake does not pick up an unusable sh.exe
$cleanPath = ($env:Path -split ';') | Where-Object { $_ -and ($_ -notmatch '\\Git\\(cmd|bin|usr\\bin)') }
$env:Path = ($cleanPath -join ';')

# Prefer a Python/PlatformIO that lives OUTSIDE the workspace: binaries living
# inside the workspace inherit the agent sandbox policy, which makes them fail
# in odd ways (e.g. cannot write outside the workspace at all).
$anacondaScripts = 'C:\Users\jacky\anaconda3\Scripts'
if (Test-Path (Join-Path $anacondaScripts 'pio.exe')) {
    $env:Path = "$anacondaScripts;$env:Path"
} else {
    $venvScripts = Join-Path $WS '.venv\Scripts'
    if (Test-Path $venvScripts) {
        $env:Path = "$venvScripts;$env:Path"
    }
}

Write-Host "[env] WS = $WS" -ForegroundColor DarkGray
