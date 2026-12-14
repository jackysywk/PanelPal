@echo off
rem Put the board back exactly as it was when you got it (hiit_box3 firmware).
setlocal
cd /d "%~dp0.."
if not exist "backup\hiit_box3-16MB.bin" (
    echo Missing backup\hiit_box3-16MB.bin
    exit /b 1
)
echo paused > .bridge-pause
".venv\Scripts\esptool.exe" -p COM6 -b 921600 write-flash 0x0 "backup\hiit_box3-16MB.bin"
set RC=%ERRORLEVEL%
del /q .bridge-pause 2>nul
endlocal & exit /b %RC%
