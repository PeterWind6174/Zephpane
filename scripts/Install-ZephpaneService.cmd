@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%SystemRoot%" || exit /b 2
echo Zephpane for Windows - install for the signed-in user
echo This adds an automatic Windows service for the ordinary desktop.
echo To remove it, use Uninstall-ZephpaneService.cmd in Program Files\Zephpane.
echo.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -File "%~dp0Setup-ZephpaneService.ps1" -Install
set "rc=%errorlevel%"
if "%rc%"=="0" (
    echo Zephpane installation finished.
) else (
    echo Installation did not complete. Check the message above.
)
pause
exit /b %rc%
