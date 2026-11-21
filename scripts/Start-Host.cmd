@echo off
setlocal
cd /d "%~dp0"
echo Zephpane Phase 1
echo Start the Mac viewer first. Enter the Mac Wi-Fi IPv4 address below.
set /p "ZP_MAC=Mac IPv4: "
if not defined ZP_MAC exit /b 2
powershell -NoProfile -Command "$ip=$null; if (![Net.IPAddress]::TryParse($env:ZP_MAC,[ref]$ip) -or $ip.AddressFamily -ne 'InterNetwork') {exit 2}; & .\ZephpaneHost.exe ('dial@'+$ip.ToString()+':48730') blacklist.txt 2>&1 | Tee-Object -FilePath host-last.log; exit $LASTEXITCODE"
pause
