@echo off
rem Build the Chime TSF text service (chime_tsf.dll, x64).
rem
rem Run from anywhere; the script locates Visual Studio with vswhere, enters the x64 developer
rem environment, then drives CMake. Output lands in build-tsf\chime_tsf.dll.
rem
rem   build.bat              release build
rem   build.bat debug        debug build (PDBs next to the DLL)
rem   build.bat clean        delete build-tsf\ first
setlocal EnableDelayedExpansion

set CONFIG=Release
if /I "%~1"=="debug" set CONFIG=Debug
if /I "%~1"=="clean" (
    if exist "%~dp0build-tsf" rmdir /s /q "%~dp0build-tsf"
)

set VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe
if not exist "%VSWHERE%" (
    echo [chime] vswhere.exe not found - install Visual Studio 2022 with the C++ workload.
    exit /b 1
)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VSPATH=%%i
if not defined VSPATH (
    echo [chime] No Visual Studio installation with the x64 C++ toolchain was found.
    exit /b 1
)

call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 (
    echo [chime] vcvars64.bat failed.
    exit /b 1
)

where cmake >nul 2>nul
if errorlevel 1 (
    echo [chime] cmake not on PATH - install CMake or add it to PATH.
    exit /b 1
)

rem Ninja ships with VS; fall back to the Visual Studio generator when it is missing.
set GENERATOR=Ninja
where ninja >nul 2>nul
if errorlevel 1 set GENERATOR=Visual Studio 17 2022

cmake -S "%~dp0" -B "%~dp0build-tsf" -G "%GENERATOR%" -DCMAKE_BUILD_TYPE=%CONFIG%
if errorlevel 1 exit /b 1

cmake --build "%~dp0build-tsf" --config %CONFIG%
if errorlevel 1 exit /b 1

echo.
echo [chime] Built %~dp0build-tsf\chime_tsf.dll
echo [chime] Register (elevated):  regsvr32 "%~dp0build-tsf\chime_tsf.dll"
echo [chime] Unregister (elevated): regsvr32 /u "%~dp0build-tsf\chime_tsf.dll"
endlocal
