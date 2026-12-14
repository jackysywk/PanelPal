@echo off
rem Run the offline plugin tests: no panel, no COM port, safe while the plugin is live.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0test-panel.ps1" %*
