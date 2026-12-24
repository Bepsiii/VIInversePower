@echo off
setlocal
title VIInversePower Installer (by Bepsi)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-VIInversePower.ps1" %*
if errorlevel 1 (
    echo.
    echo Installation failed. See message above.
    pause
    exit /b 1
)
echo.
pause
