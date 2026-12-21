@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%SystemRoot%" || exit /b 2
echo Zephpane for Windows - install or update
echo This adds an automatic service and allows local connections on private networks.
echo An update will disconnect the current Zephpane session.
echo Remove Zephpane from Windows Settings - Apps at any time.
echo.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -File "%~dp0Setup-ZephpaneService.ps1" -Install
set "rc=%errorlevel%"
if "%rc%"=="0" (
    echo Zephpane is ready. Open it from Start or the notification area.
) else (
    echo Installation did not complete. Check the message above.
    pause
)
exit /b %rc%
