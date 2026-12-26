@echo off
setlocal
set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=all"
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0selfsign.ps1" -Arch "%ARCH%"
exit /b %ERRORLEVEL%
