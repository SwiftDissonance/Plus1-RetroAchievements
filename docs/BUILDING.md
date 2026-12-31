# Building ∞+1

- [What you need](#what-you-need)
- [Build and play](#build-and-play)
- [The other scripts](#the-other-scripts)
- [Building without internet](#building-without-internet)
- [Linux](#linux)
- [Line endings](#line-endings)

## What you need

- Windows 10 or 11, 64-bit.
- Visual Studio 2022 or newer, or its Build Tools, with **Desktop development with C++**. That includes CMake.
- Your own English-patched *Phantasy Star Portable 2 Infinity* disc image (NPJH-50332) and its decrypted `EBOOT.BIN`.
- Optional: your own US *Phantasy Star Portable 2* disc image (ULUS-10529), for the English voices.

Nothing from the game is in this repository. The game's code is generated from your EBOOT.

## Build and play

1. Put `EBOOT.BIN` in `FinalBuild\`, or name it in the environment variable `PSP2I_EBOOT`.
2. Build:

   ```powershell
   build_port.bat regen
   ```

3. Put your disc image next to `port\build\Release\InfinityPlus1.exe`, or start the game with `--iso <file>`. The first time, make a folder `GameData` there too: your saves go in it.
4. For the English voices, run `InfinityPlus1.exe --english-voices <US .iso>` once.

After that, `build_port.bat` on its own is enough. Use `regen` again only when you change the recompiler or one of these files in `port\`: `hooks.txt`, `fixes.txt`, `switches.txt`, `fps30.txt`, `siteload.txt`.

The release's name, shown in the logs and the setups, is the one line of `VERSION` at the top of the repository. The updater (`port/host/update.c`) goes by the number after `-RA`: it has to go up with every release, and the release's tag has to be the same as `VERSION`. To try an update without a newer release, put `update_test=on` in `Plus1.ini`: the same version then counts as newer, once it is published (a draft is not seen).

## The other scripts

| Script | What it makes |
| --- | --- |
| `build_prod.bat` | the build for players, in `prod\`; `build_prod.bat quick` skips `regen` |
| `build_setup_exe.bat` | the Windows setup, `build\InfinityPlus1_Setup.exe` |
| `build_linux_setup.sh` | the Linux setup, `build/InfinityPlus1-Setup-linux.sh` |
| `tools/build_linux_server.sh` | the Linux server archive, in `build/linux/` |

**The setups carry no game code.** They hold our own code, already compiled, and the Zig compiler. On the player's PC they read the EBOOT from the player's disc and build the game from it.

**Without an EBOOT:** `build_setup_exe.bat nogame` makes the same setup, and `build_linux_setup.sh nogame` the Linux one. The number it checks the player's disc with comes from `installer\code_hash.txt`. GitHub builds both this way for every push to `main` (`.github/workflows/setup.yml`), and **Actions > Setup > Run workflow** on GitHub also makes a draft release with it, named after `VERSION`.

**The server** can be built on its own, and needs nothing from the game:

```powershell
cmake -S server -B server/build
cmake --build server/build --config Release
```

The console server lands in `server\build\Release\` and the window in `server\build\gui\Release\`.

## Building without internet

The first build downloads a few files: SDL3, FFmpeg's ATRAC and H.264 decoders, webview and the WebView2 header. The setup also needs Zig (about 100 MB) and Ninja. Each one is checked against a known SHA-256.

They are kept in the **offline kit**, the `deps\` folder, and later builds take them from there. Keep that folder and you never need the internet again.

| To | Do this |
| --- | --- |
| download everything now | `cmake -P port\cmake\Deps.cmake` |
| check the kit | `cmake -DCHECK=ON -P port\cmake\Deps.cmake` |
| fetch a file by hand | look in `deps\README.txt`, which lists every file with its address and SHA-256 |
| keep the kit somewhere else | set `PSP2I_DEPS` to that folder |
| never download | set `PSP2I_OFFLINE=1` |

Visual Studio isn't in the kit. For a PC without internet, make an offline installer on another PC with `vs_buildtools.exe --layout <folder> --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended`.

## Linux

Tried on Ubuntu 24.04 in WSL. You need cmake, ninja, xz and a C/C++ compiler, and the X11, Wayland, OpenGL, udev and sound (PulseAudio, PipeWire or ALSA) development packages for SDL3. On Ubuntu, `tools/linux_build_deps.sh` installs all of it.

**A Linux build never downloads anything.** Fill the [offline kit](#building-without-internet) first with `cmake -P port/cmake/Deps.cmake`. If a file is missing, the build stops and says which. (`PSP2I_ALLOW_DOWNLOAD=ON` lets one build download.)

**The setup and the server archive,** as players get them:

```sh
bash build_linux_setup.sh
bash tools/build_linux_server.sh
```

**Only the game,** for development. Replace `<out>` with a folder outside the repository, given as a full path:

```sh
cmake -S psprecomp -B <out>/psprecomp -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build <out>/psprecomp --target allegrexrecomp
mkdir -p <out>/gen
cd port
<out>/psprecomp/tools/allegrexrecomp/allegrexrecomp emit <EBOOT.BIN> <out>/gen recomp \
    --hooks hooks.txt --fixes fixes.txt --switches switches.txt \
    --fps30 fps30.txt --siteload siteload.txt --hook-all --parts 12
cd ..
cmake -S port -B <out>/game -G Ninja -DCMAKE_BUILD_TYPE=Release -DPSP2I_GEN_DIR=<out>/gen
cmake --build <out>/game --target psp2i
```

Run it with `./InfinityPlus1 --iso <disc image>`.

- **The setup installs the players' build** (`-DPSP2I_PROD=ON`), as on Windows: it takes no command-line options, finds the disc next to itself, and has no TESTS page or test switches. On Linux nothing is copied to `prod/`, unless `PSP2I_PROD_DIR` names a folder.
- **To run on older systems** (glibc 2.28 and newer), build with Zig, as the scripts above do: add `-DCMAKE_TOOLCHAIN_FILE=port/cmake/zig-linux-toolchain.cmake` to the last configure. `PSP2I_GLIBC` picks another version.
- **In WSL,** `GALLIUM_DRIVER=d3d12` makes OpenGL use the graphics card.
- **Not on Linux yet:** the server window (use the web panel), Direct3D 11, frame interpolation, the drawing thread (`ge_thread`), opening websites, and lowering the volume while other programs play sound.

## Line endings

Sources use LF, and the `.bat` files CRLF. `.gitattributes` keeps them that way.

Configuring a build rewrites `port\third_party\wamr\core\version.h` with CRLF. Put it back with `git checkout -- port/third_party/wamr/core/version.h`.
