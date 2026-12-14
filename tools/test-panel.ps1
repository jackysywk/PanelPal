# Runs the offline plugin tests (no panel, no COM port needed).
#
#   .\tools\test-panel.ps1            # all test files
#   .\tools\test-panel.ps1 approval   # only test/approval.test.mjs
#
# The DSH sandbox forbids a process from spawning a child with piped stdio, so
# `node --test test/` cannot fork its per-file workers here. Each file is run
# directly instead: node:test still runs the whole file in-process.

$ErrorActionPreference = 'Stop'

$WS = Split-Path -Parent $PSScriptRoot
$plugin = Join-Path $WS 'panel-plugin'

$node = (Get-Command node -ErrorAction SilentlyContinue).Source
if (-not $node) {
    $candidate = 'C:\Users\jacky\.dsh\dsh-runtimes\dsh-primary-runtime\dependencies\node\bin\node.exe'
    if (Test-Path $candidate) { $node = $candidate }
}
if (-not $node) {
    Write-Host 'node.exe not found on PATH and the DSH runtime copy is missing.' -ForegroundColor Red
    exit 2
}

$filter = if ($args.Count -gt 0) { $args[0] } else { '' }
$files = Get-ChildItem (Join-Path $plugin 'test') -Filter '*.test.mjs' |
    Where-Object { $filter -eq '' -or $_.Name -like "*$filter*" } |
    Sort-Object Name

if ($files.Count -eq 0) {
    Write-Host "no test files matched '$filter'" -ForegroundColor Yellow
    exit 2
}

Write-Host "[test] node = $node" -ForegroundColor DarkGray
$failed = @()
foreach ($file in $files) {
    Write-Host ''
    Write-Host "== $($file.Name) ==" -ForegroundColor Cyan
    & $node $file.FullName
    if ($LASTEXITCODE -ne 0) { $failed += $file.Name }
}

Write-Host ''
if ($failed.Count -eq 0) {
    Write-Host "[test] all $($files.Count) files passed" -ForegroundColor Green
    exit 0
}
Write-Host "[test] failed: $($failed -join ', ')" -ForegroundColor Red
exit 1
