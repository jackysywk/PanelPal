@echo off
rem Launch the bridge. Ctrl+C to stop.
setlocal
cd /d "%~dp0.."
set PYTHONUTF8=1
set PYTHONIOENCODING=utf-8
".venv\Scripts\python.exe" "bridge\main.py" %*
endlocal
