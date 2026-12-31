Which licence covers which file (the texts are in this folder)

  InfinityPlus1.exe (Linux: InfinityPlus1): the game port (MIT, PSP2I_Recomp-LICENSE.txt);
    psprecomp (MIT, psprecomp-LICENSE.txt; psprecomp-THIRD_PARTY.txt carries the notices of
    the code it uses); ENet (MIT, ENet-LICENSE.txt), for online play; xxHash (BSD 2-Clause,
    xxHash-LICENSE.txt); stb_image (MIT, stb-LICENSE.txt); our own implementation of
    Hyllian's xBR rules for texture scaling (MIT, xBR-Hyllian-LICENSE.txt); WAMR, for .wasm
    plugins (Apache 2.0 with LLVM exceptions, WAMR-LICENSE.txt; its WASI part:
    WAMR-WASI-LICENSE.txt); for RetroAchievements, the RecompAchievements SDK
    (RecompAchievements-LICENSE.txt), rcheevos (MIT, rcheevos-LICENSE.txt) and cJSON (MIT,
    cJSON-LICENSE.txt); the settings menu's letters, M PLUS Rounded 1c (SIL Open Font License
    1.1, MPLUS-Rounded-OFL.txt); button and key icons by Kenney (CC0,
    Kenney-Input-Prompts-LICENSE.txt).
    Windows only: webview (MIT, webview-LICENSE.txt) and Microsoft's WebView2.h (BSD-style,
    WebView2-LICENSE.txt) for "open website", whose page Windows' own Edge WebView2 draws.

  The game is built on your PC with Zig, so it also holds parts of Zig's runtime.
    Windows: Zig (MIT, zig.txt), libc++, libc++abi and libunwind (Apache 2.0 with LLVM
    exceptions: libc++.txt, libc++abi.txt, libunwind.txt) and the mingw-w64 runtime
    (mingw-w64-runtime.txt).
    Linux: Zig (MIT, zig-LICENSE.txt).
    The folder build/zig, if you kept the build tools, is Zig itself, with its licences.

  InfinityPlus1 Server.exe (Windows only) and the console server in the folder server:
    ENet (MIT, ENet-LICENSE.txt); stb_image (MIT, stb-LICENSE.txt).

  SDL3.dll (Linux: libSDL3.so.0): zlib licence (SDL3-LICENSE.txt).

  psp2i_atrac.dll (Linux: libpsp2i_atrac.so), the music and movie decoder: FFmpeg's
    ATRAC3/ATRAC3plus and H.264 decoders under the LGPL 2.1 or later (COPYING.LGPLv2.1,
    psp2i_atrac.txt). Its complete source is psp2i_atrac-source.zip: you may change it and
    replace the file.
