@echo off
rem Build PSP2i for Windows into port\build\Release\InfinityPlus1.exe, and the server window
rem "InfinityPlus1 Server.exe" next to it (server\build: cmake -S server -B server\build).
rem   build_port.bat          compile
rem   build_port.bat regen    first build the recompiler and generate port\gen from
rem                           FinalBuild\EBOOT.BIN, or the file PSP2I_EBOOT names (the first
rem                           build, and after the recompiler or
rem                           port\hooks.txt, fixes.txt, switches.txt, fps30.txt, siteload.txt change)
rem The files the build downloads (SDL3, FFmpeg's ATRAC and H.264 decoder
rem files, webview) come from deps\ first (the offline kit, or the folder in PSP2I_DEPS),
rem SHA-256 checked, and what it downloads lands there: port\cmake\Deps.cmake,
rem docs\BUILDING.md "Building without internet".
setlocal
set "ROOT=%~dp0"
cd /d "%ROOT%"

if not exist "%ROOT%port\testwork\tmp" mkdir "%ROOT%port\testwork\tmp"
set "TEMP=%ROOT%port\testwork\tmp"
set "TMP=%ROOT%port\testwork\tmp"

set "CMAKE=cmake"
where cmake >nul 2>nul
if errorlevel 1 set "CMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

if not defined PSP2I_EBOOT set "PSP2I_EBOOT=%ROOT%FinalBuild\EBOOT.BIN"
if /i "%~1"=="regen" (
    echo == Rebuilding the recompiler ==
    "%CMAKE%" -S psprecomp -B psprecomp\build
    if errorlevel 1 goto failed
    "%CMAKE%" --build psprecomp\build --config Release --target allegrexrecomp
    if errorlevel 1 goto failed
    echo == Regenerating port\gen from %PSP2I_EBOOT% ==
    if not exist "port\gen" mkdir "port\gen"
    pushd port
    ..\psprecomp\build\tools\allegrexrecomp\Release\allegrexrecomp.exe emit "%PSP2I_EBOOT%" gen recomp --hooks hooks.txt --fixes fixes.txt --switches switches.txt --fps30 fps30.txt --siteload siteload.txt --hook-all --parts 12
    if errorlevel 1 (popd & goto failed)
    popd
)

echo == Building the port ==
if not exist "port\build\CMakeCache.txt" "%CMAKE%" -S port -B port\build
if errorlevel 1 goto failed
"%CMAKE%" --build port\build --config Release --parallel --target psp2i
if errorlevel 1 goto failed

echo == Building the server window ==
if not exist "server\build\CMakeCache.txt" "%CMAKE%" -S server -B server\build
if errorlevel 1 goto failed
"%CMAKE%" --build server\build --config Release --parallel --target psp2i_server_window
if errorlevel 1 goto failed
copy /y "server\build\gui\Release\InfinityPlus1 Server.exe" "port\build\Release\" >nul
if errorlevel 1 goto failed

echo.
echo Done: %ROOT%port\build\Release\InfinityPlus1.exe and InfinityPlus1 Server.exe
exit /b 0

:failed
echo.
echo BUILD FAILED.
exit /b 1
