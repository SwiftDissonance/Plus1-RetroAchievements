@echo off
rem Build InfinityPlus1_Setup.exe: one portable file that installs InfinityPlus1 on a Windows 10/11 PC
rem without build tools. It carries NO code made from the game: the build kit (our code, prebuilt with
rem Zig), Zig itself, the server and the movie decoder. At install it reads the EBOOT from the player's
rem English disc, recompiles it and builds InfinityPlus1.exe on their PC.
rem The user gives it their English-patched PSP2i .iso (or the untranslated one and the English patch),
rem optionally their US Phantasy Star Portable 2 .iso (English voices) and a folder (installer\setup.c).
rem
rem Needs what build_port.bat needs, and FinalBuild\EBOOT.BIN (PSP2I_EBOOT names another file): the
rem setup keeps only a hash of its code to check the player's disc. Zig and Ninja come from the offline
rem kit (deps\, or PSP2I_DEPS) or are downloaded into it, SHA-256 checked (port\cmake\Deps.cmake;
rem docs\BUILDING.md "Building without internet"). Result: build\InfinityPlus1_Setup.exe
rem
rem   build_setup_exe.bat nogame    the same setup without an EBOOT, as GitHub builds it: the hash comes from
rem                                 installer\code_hash.txt, and port\nogame\gen stands in for the game's code
setlocal
set "ROOT=%~dp0"
cd /d "%ROOT%"

set "CMAKE=cmake"
where cmake >nul 2>nul
if errorlevel 1 set "CMAKE=C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"

set "PSP2I_CMAKE_ARGS="
set HASH=--code-hash-file installer\code_hash.txt
if /i "%~1"=="nogame" goto nogame
set "EBOOT=%ROOT%FinalBuild\EBOOT.BIN"
if defined PSP2I_EBOOT set "EBOOT=%PSP2I_EBOOT%"
if not exist "%EBOOT%" goto no_eboot
set HASH=--eboot "%EBOOT%"

echo == 1/5 The game (build_port.bat) ==
set "REGEN="
if not exist "%ROOT%port\gen\recomp_funcs.c" set "REGEN=regen"
call "%ROOT%build_port.bat" %REGEN%
if errorlevel 1 goto failed
goto prod

:nogame
set "PSP2I_CMAKE_ARGS=-DPSP2I_GEN_DIR=%ROOT:\=/%port/nogame/gen"

:prod

echo.
echo == 2/5 The community build's other files (build_prod.bat, into prod\; its InfinityPlus1.exe is not packed) ==
call "%ROOT%build_prod.bat" quick
if errorlevel 1 goto failed

echo.
echo == 3/5 Zig and the build kit (port\build-zig-prod\kit) ==
set "ROOTF=%ROOT:\=/%"
"%CMAKE%" -DOUT="%ROOTF%build/tools" -P installer/build_tools.cmake
if errorlevel 1 goto failed
"%CMAKE%" -G Ninja -S port -B port\build-zig-prod -DCMAKE_BUILD_TYPE=Release -DPSP2I_PROD=ON %PSP2I_CMAKE_ARGS% ^
    -DCMAKE_MAKE_PROGRAM="%ROOTF%build/tools/ninja/ninja.exe" -DCMAKE_TOOLCHAIN_FILE="%ROOTF%port/cmake/zig-toolchain.cmake" ^
    -DPSP2I_ZIG="%ROOTF%build/tools/zig/zig.exe"
if errorlevel 1 goto failed
rem (a configure that stops half-way has no build.ninja)
if not exist "port\build-zig-prod\build.ninja" goto failed
"%CMAKE%" --build port\build-zig-prod --target psp2i_kit
if errorlevel 1 goto failed

echo.
echo == 4/5 The setup program ==
"%CMAKE%" -S installer -B build\installer
if errorlevel 1 goto failed
"%CMAKE%" --build build\installer --config Release
if errorlevel 1 goto failed

echo.
echo == 5/5 InfinityPlus1_Setup.exe ==
rem README.md and every file it links to, at the same paths (build_linux_setup.sh packs the same);
rem docs\: the 9 docs for players and server owners, and BUILDING (not protocol);
rem tools\: the ones that run from an install (the others are for building).
rem The console server goes in the install's server\ folder (prod\server\ is otherwise left out: the
rem server window's own files at run time), so players don't take it for the window.
if not exist "prod\server\infinityplus1-server.exe" goto no_server
set "Z=build\tools\zig"
"build\installer\Release\psp2i_pack.exe" --stub "build\installer\Release\psp2i_setup.exe" --out "build\InfinityPlus1_Setup.exe" %HASH% ^
    --dir "prod" "" --dir "port\build-zig-prod\kit" build/kit --dir "%Z%" build/zig ^
    --file "prod\server\infinityplus1-server.exe" server/infinityplus1-server.exe --file "installer\keys_README.txt" keys/README.txt ^
    --file "README.md" README.md --file "LICENSE" LICENSE --file "PROVENANCE.md" PROVENANCE.md ^
    --file "docs\BUILDING.md" docs/BUILDING.md --file "docs\images\banner.png" docs/images/banner.png ^
    --file "installer\licenses_README.txt" licenses/README.txt ^
    --file "docs\server-admin.md" docs/server-admin.md --file "docs\operator-guide.md" docs/operator-guide.md ^
    --file "docs\drop-table-rows.md" docs/drop-table-rows.md --file "docs\SAVES.md" docs/SAVES.md ^
    --file "docs\TEXTURE_PACKS.md" docs/TEXTURE_PACKS.md --file "docs\lockon.md" docs/lockon.md ^
    --file "docs\movement.md" docs/movement.md --file "docs\multimode-direct.md" docs/multimode-direct.md ^
    --file "docs\retroachievements.md" docs/retroachievements.md ^
    --file "tools\local_players.ps1" tools/local_players.ps1 --file "tools\find_discs.ps1" tools/find_discs.ps1 ^
    --file "tools\find_ppsspp_fonts.ps1" tools/find_ppsspp_fonts.ps1 ^
    --file "%Z%\LICENSE" licenses/zig.txt --file "%Z%\lib\libcxx\LICENSE.TXT" licenses/libc++.txt ^
    --file "%Z%\lib\libcxxabi\LICENSE.TXT" licenses/libc++abi.txt --file "%Z%\lib\libunwind\LICENSE.TXT" licenses/libunwind.txt ^
    --file "%Z%\lib\libc\mingw\COPYING" licenses/mingw-w64-runtime.txt
if errorlevel 1 goto failed
echo.
echo Done: %ROOT%build\InfinityPlus1_Setup.exe
exit /b 0

:no_server
echo No prod\server\infinityplus1-server.exe: build_prod.bat puts it there.
goto failed
:no_eboot
echo No %EBOOT%: put the decrypted EBOOT.BIN of your English-patched PSP2i disc there (or name it in PSP2I_EBOOT).
goto failed
:failed
echo.
echo BUILD FAILED.
exit /b 1
