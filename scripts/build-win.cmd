@echo off
setlocal
set "VSLANG=1033"
if not defined ZP_TEST_ROOT set "ZP_TEST_ROOT=%USERPROFILE%\ZephpanePhase1"
set "LK_CUSTOM_WEBRTC=%ZP_TEST_ROOT%\tools\offline\win-x64-release"
set "RUSTFLAGS=-C target-feature=+crt-static"
set "CARGO_HOME=%ZP_TEST_ROOT%\tools\cargo-cache"
for /f "usebackq tokens=*" %%v in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "ZP_VS=%%v"
call "%ZP_VS%\VC\Auxiliary\Build\vcvars64.bat" -vcvars_ver=14.44 || exit /b 1
set "PATH=%ZP_TEST_ROOT%\tools\offline\rust\bin;%ZP_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%ZP_VS%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"
cd /d "%~dp0.."
if not defined ZP_BUILD_DIR set "ZP_BUILD_DIR=build/win"
if not defined ZP_QT_KIT set "ZP_QT_KIT=%ZP_TEST_ROOT%\tools\Qt\6.11.1\msvc2022_64"
set "ZP_WINDOWS_QUICK=ON"
if "%ZP_LEGACY_WORKSPACE%"=="1" set "ZP_WINDOWS_QUICK=OFF"
if "%ZP_WINDOWS_QUICK%"=="ON" (
  if not exist "%ZP_QT_KIT%\lib\cmake\Qt6\Qt6Config.cmake" (
    echo Set ZP_QT_KIT to the Qt 6.11 MSVC x64 kit or use ZP_LEGACY_WORKSPACE=1.
    exit /b 1
  )
  set "PATH=%ZP_QT_KIT%\bin;%PATH%"
)
cargo test --locked --offline --target-dir "%ZP_BUILD_DIR%/cargo" || exit /b 1
cmake --preset win -B "%ZP_BUILD_DIR%" "-DCMAKE_PREFIX_PATH=%ZP_QT_KIT%" -DZP_WINDOWS_QUICK=%ZP_WINDOWS_QUICK% || exit /b 1
cmake --build "%ZP_BUILD_DIR%" || exit /b 1
set "ZP_CTEST_FILTER="
if "%ZP_NONINTERACTIVE%"=="1" set "ZP_CTEST_FILTER=-LE interactive"
ctest --test-dir "%ZP_BUILD_DIR%" --output-on-failure --timeout 90 %ZP_CTEST_FILTER% || exit /b 1
