@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Local trial only. Run from Explorer, never from an elevated console.
"%SystemRoot%\System32\chcp.com" 65001 >nul
set "ZP_BACKUP=%USERPROFILE%\ZephpanePhase1\round5\releases\phase1-7fb30e09244c"
set "ZP_SETUP=%ProgramFiles%\Zephpane\Uninstall-ZephpaneService.cmd"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
"%PS%" -NoProfile -NonInteractive -Command "$env:PSModulePath=$PSHOME+'\Modules'; $ErrorActionPreference='Stop'; if ((Get-FileHash -LiteralPath ($env:ZP_BACKUP+'\ZephpaneHost.exe')).Hash -ne '4c133a40d0b6a4596a4d96d8bd7ee6352ff682bda20bcdba7ab1fb7a92e3fc4c') {exit 1}"
if errorlevel 1 goto missing
if not exist "%ZP_BACKUP%\Qt6Core.dll" goto missing
if not exist "%ZP_BACKUP%\Qt6Gui.dll" goto missing
if not exist "%ZP_BACKUP%\platforms\qwindows.dll" goto missing
if /i "%~1"=="--check" exit /b 0
if not "%~1"=="" exit /b 2
"%PS%" -NoProfile -NonInteractive -Command "if (([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {exit 1}"
if errorlevel 1 (
    echo 请用普通用户双击本文件，无需以管理员身份运行。
    goto stopped
)
echo 请保存工作，并退出两端的 Zephpane。此操作将断开连接。
echo 将卸载安装版，保留用户设置，打开 09244c 便携版。旧版仅适用于已登录桌面。
"%SystemRoot%\System32\choice.exe" /C YN /M "确认回退"
if not "%errorlevel%"=="1" exit /b 0
if not exist "%ZP_SETUP%" goto ready
start "" /wait "%SystemRoot%\System32\cmd.exe" /d /c call "%ZP_SETUP%"
if errorlevel 1 goto stopped
:ready
if exist "%ZP_SETUP%" goto stopped
"%PS%" -NoProfile -NonInteractive -Command "$env:PSModulePath=$PSHOME+'\Modules'; $ErrorActionPreference='Stop'; if (Get-Service -Name Zephpane -ErrorAction SilentlyContinue) {exit 1}; if (Get-Process -Name ZephpaneHost -ErrorAction SilentlyContinue) {exit 1}; exit 0"
if errorlevel 1 goto stopped
start "" /d "%ZP_BACKUP%" "%ZP_BACKUP%\ZephpaneHost.exe"
exit /b %errorlevel%
:missing
echo 未找到可用的 09244c 便携版。请先完整解压原始备份到下列目录。
echo "%ZP_BACKUP%"
:stopped
echo 已停止。请确认 Zephpane 安装状态，并关闭仍在运行的程序后重试。
if /i not "%~1"=="--check" pause
exit /b 1
