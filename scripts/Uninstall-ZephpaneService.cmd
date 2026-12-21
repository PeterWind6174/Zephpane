@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Outside Program Files, delegate to the installed copy only.
set "ZP_MODE=invalid"
if /i "%~dp0"=="%ProgramFiles%\Zephpane\" set "ZP_MODE="
if /i "%~dp0"=="%ProgramFiles%\ZephpaneTest\" set "ZP_MODE=-TestInstance"
if not "%ZP_MODE%"=="invalid" goto installed
if not exist "%ProgramFiles%\Zephpane\Uninstall-ZephpaneService.cmd" (
    echo No installed copy of Zephpane was found.
    exit /b 0
)
"%SystemRoot%\System32\choice.exe" /C YN /M "Remove the installed Zephpane service and application"
if not "%errorlevel%"=="1" exit /b 0
"%ProgramFiles%\Zephpane\Uninstall-ZephpaneService.cmd"
exit /b 2
:installed
cd /d "%SystemRoot%" || exit /b 2
rem Leave this batch context before the installer deletes its own files.
rem Return the PowerShell result without closing any calling command prompt.
(goto) 2>nul & "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -File "%~dp0Manage-ZephpaneService.ps1" -Action Uninstall -InteractiveUninstall %ZP_MODE%
