@echo off
setlocal
rem This entry point belongs to the protected installation directory.
set "ZP_MODE=invalid"
if /i "%~dp0"=="%ProgramFiles%\Zephpane\" set "ZP_MODE="
if /i "%~dp0"=="%ProgramFiles%\ZephpaneTest\" set "ZP_MODE=-TestInstance"
if "%ZP_MODE%"=="invalid" exit /b 2
cd /d "%SystemRoot%" || exit /b 2
rem Leave this batch context before the installer deletes its own files.
rem Return the PowerShell result without closing any calling command prompt.
(goto) 2>nul & "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -File "%~dp0Manage-ZephpaneService.ps1" -Action Uninstall -InteractiveUninstall %ZP_MODE%
