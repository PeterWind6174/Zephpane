@echo off
setlocal
cd /d "%~dp0"
if not exist "%~dp0ZephpaneHost.exe" exit /b 2
start "" "%~dp0ZephpaneHost.exe"
