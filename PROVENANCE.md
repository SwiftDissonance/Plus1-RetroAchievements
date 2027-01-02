# Where everything comes from

Every part of ∞+1, who made it, and its licence. The licence texts are next to the code, and in `licenses/` next to the built game.

## In this repository

| Folder | What it is | Made by | Licence |
| --- | --- | --- | --- |
| `port/` | the PC port, from [PSP2I_Recomp](https://github.com/zmbkilla/PSP2I_Recomp) (commit `0f82d3e`), with our changes | zmbkilla, this project | MIT |
| `psprecomp/` | the PSP recompiler and runtime, from [psprecomp](https://github.com/zmbkilla/psprecomp) (commit `d27ad59`), with our changes | sp00nz (sp00nznet), zmbkilla, this project | MIT; parts from uOFW (MIT) and pspsdk (BSD), listed in `psprecomp/THIRD_PARTY.txt` (in an install: `licenses/psprecomp-THIRD_PARTY.txt`) |
| `psp2i_atrac/` | the music and movie decoder, built as its own DLL, from [psp2i_atrac](https://github.com/zmbkilla/psp2i_atrac) (commit `e814d21`), with our H.264 part | zmbkilla, this project; the decoders are FFmpeg's | LGPL 2.1 or later |
| `server/`, `net/`, `port/host/online/` | the server and the online client | this project | MIT |
| `installer/` | the Windows and Linux setups | this project | MIT |
| `tools/`, `docs/`, the build scripts | | this project; some build scripts by zmbkilla | MIT |
| `asset/`, `docs/images/` | the icons and the banner | this project; `Logo.png` by zmbkilla | MIT |
| `net/enet/` | [ENet](https://github.com/lsalzman/enet) 1.3.18 | Lee Salzman | MIT |
| `port/android/`, `port/host/android.c`, `touch.c`, `tools/build_android.sh` | the Android app and its buttons on the screen | this fork | MIT |
| `port/third_party/wamr/` | WebAssembly Micro Runtime, for plugins | Bytecode Alliance | Apache 2.0 with LLVM exception |
| `port/third_party/xxhash/` | [xxHash](https://github.com/Cyan4973/xxHash) 0.8.4 | Yann Collet | BSD 2-Clause |
| `port/third_party/stb/` | [stb](https://github.com/nothings/stb): `stb_image.h` 2.34 | Sean Barrett | MIT or public domain |
| `port/third_party/xbr/` | the notice for the xBR texture smoothing: our own code, following Hyllian's shader | Hyllian | MIT |
| `port/third_party/recomp_achievements/` | the [RecompAchievements](https://github.com/elripalda/RecompAchievements) SDK (commit `493eca8`), for RetroAchievements; unchanged | Ripalda | its own licence, which lets an open-source game use it under the game's licence: here MIT |
| `port/third_party/recomp_achievements/third_party/rcheevos/` | [rcheevos](https://github.com/RetroAchievements/rcheevos) (commit `eea6461`) | RetroAchievements | MIT |
| `port/third_party/recomp_achievements/third_party/cjson/` | [cJSON](https://github.com/DaveGamble/cJSON) | Dave Gamble and contributors | MIT |
| `port/third_party/mplus/` | [M PLUS Rounded 1c](https://github.com/coz-m/MPLUS_FONTS), cut down to Latin letters: the settings menu's font | The M+ FONTS Project Authors | SIL Open Font License 1.1 |
| `port/third_party/kenney/` | some button and key icons of [Input Prompts](https://kenney.nl/assets/input-prompts) 1.5, packed into a C file by `tools/make_button_icons.py` | Kenney (www.kenney.nl) | CC0 1.0 |
| `port/host/ui.c`, `ui_layer.c`, `menu_draw.c` | the settings menu's look: shapes drawn by this code, in the style of the game's windows, with nothing taken from the game | this fork | MIT |
| `port/host/achievements.c`, `badges.c`, `port/cmake/retroachievements/` | RetroAchievements in the game, and its settings pages | this fork | MIT |

The commits named above are the original authors' versions; whatever differs from them is this project's.

This repository is a fork of [∞+1](https://gitlab.com/rolandhazoto/Plus1) (commit `2c05d2c`), which "this project" means above. The fork adds RetroAchievements and a new look for the settings menu.

## Downloaded for a build

These aren't in the repository. Each is checked against a known SHA-256 ([docs/BUILDING.md](docs/BUILDING.md#building-without-internet)).

| What | Used for | Licence |
| --- | --- | --- |
| SDL3 | windows, controllers and sound; in the Android app also its Java part | zlib |
| FFmpeg n5.1.4: the ATRAC and H.264 decoders | music and movies | LGPL 2.1 or later |
| webview, and Microsoft's WebView2 header | the game's "open website" page on Windows | MIT; BSD-style |
| Android's NDK, build tools and platform | build the Android app; only the NDK's C++ library is in it | Apache 2.0, with LLVM exception for that library |
| Zig | builds the game on the player's PC, or in the full Android app on the device | MIT; its runtime libraries: Apache 2.0 with LLVM exception, and mingw-w64's own |
| Ninja | builds the setup; not shipped with it | Apache 2.0 |

## What is not here

- **Nothing from the game:** no code, pictures, sound, music, text or data. The game's code is generated from the player's own disc, on their PC.
- **No GPL code,** and nothing from PPSSPP or libkirk.
- **No code without a licence.** Earlier online versions of this port had none. The online client and server here were written from scratch, from written descriptions of what the game needs, by AI sessions that were not given that code. The server window and a few other parts began as our own additions to one of those versions, and came over without any of its code.
- **No PSP keys.** The save-data keys aren't included.

## What we learned from

Some file formats were written from public documentation, without copying code:

- **HD texture packs:** PPSSPP's [texture replacement guide](https://www.ppsspp.org/docs/reference/texture-replacement/) and its [`textures.ini` syntax](https://github.com/hrydgard/ppsspp/wiki/Texture-replacement-ini-syntax).
- **Steam shortcuts:** the community's [description of `shortcuts.vdf`](https://github.com/CorporalQuesadilla/Steam-Shortcut-Manager/wiki/Steam-Shortcuts-Documentation).
- **Login security:** the FIPS 180-4, RFC 2104 and RFC 8018 standards.
