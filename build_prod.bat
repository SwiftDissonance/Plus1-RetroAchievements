@echo off
setlocal
set "MODE=%~1"
if "%MODE%"=="" set "MODE=regen"
set "ROOT=%~dp0"
cd /d "%ROOT%"

if not exist "%ROOT%port\testwork\tmp" mkdir "%ROOT%port\testwork\tmp"
set "TEMP=%ROOT%port\testwork\tmp"
set "TMP=%ROOT%port\testwork\tmp"

set "CMAKE=cmake"
where cmake >nul 2>nul
if errorlevel 1 set "CMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

if not defined PSP2I_EBOOT set "PSP2I_EBOOT=%ROOT%FinalBuild\EBOOT.BIN"
if /i "%MODE%"=="regen" (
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

echo == Building the community build ==
rem (always named: a build folder remembers the last one, and nogame's has no game)
if not defined PSP2I_CMAKE_ARGS set "PSP2I_CMAKE_ARGS=-DPSP2I_GEN_DIR=%ROOT:\=/%port/gen"
"%CMAKE%" -S port -B port\build-prod -DPSP2I_PROD=ON %PSP2I_CMAKE_ARGS%
if errorlevel 1 goto failed
"%CMAKE%" --build port\build-prod --config Release --parallel --target psp2i
if errorlevel 1 goto failed

echo == The server window next to the game in prod\, the console server in prod\server\ ==
if not exist "server\build\CMakeCache.txt" "%CMAKE%" -S server -B server\build
if errorlevel 1 goto failed
"%CMAKE%" --build server\build --config Release --parallel --target psp2i_server_window psp2i-server
if errorlevel 1 goto failed
if not exist "prod" mkdir "prod"
copy /y "server\build\gui\Release\InfinityPlus1 Server.exe" "prod\" >nul
if errorlevel 1 goto failed
if not exist "prod\server" mkdir "prod\server"
copy /y "server\build\Release\infinityplus1-server.exe" "prod\server\" >nul
if errorlevel 1 goto failed
rem where earlier builds put it: beside the game, where players took it for the server window
if exist "prod\infinityplus1-server.exe" del "prod\infinityplus1-server.exe"

echo.
echo Done: %ROOT%prod\InfinityPlus1.exe
if "%~1"=="" pause
exit /b 0

:failed
echo.
echo BUILD FAILED. (If the copy into prod failed, close InfinityPlus1.exe first.)
if "%~1"=="" pause
exit /b 1
