@echo off
rem Build + flash the firmware (double-click friendly).
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0flash.ps1" %*
