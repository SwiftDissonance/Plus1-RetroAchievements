Vendored for texture packs (port/host/texture_pack.c), unchanged copies:

xxhash/xxhash.h      xxHash v0.8.4, https://github.com/Cyan4973/xxHash (tag v0.8.4)
                     https://raw.githubusercontent.com/Cyan4973/xxHash/v0.8.4/xxhash.h
                     SHA-256 3dc8d161e867a62d3417f7885b55fdaded8b7b497e2f165d05c94f4fe24f2ca4
                     BSD 2-Clause (xxhash/LICENSE, from the same tag)
stb/stb_image.h      stb_image v2.34, https://github.com/nothings/stb (commit 1da9ade1e66195252114f5da497f244704a6c58d)
                     https://raw.githubusercontent.com/nothings/stb/1da9ade1e66195252114f5da497f244704a6c58d/stb_image.h
                     SHA-256 dfc2aadda6295f67f677587773f25e5bf8c8ad427ed0db7c518525c91e72e020
                     MIT or public domain, the reader's choice (stb/LICENSE: the end of the file)
stb/stb_truetype.h   stb_truetype v1.28, the same stb commit; for the settings menu (port/host/ui.c) and for the game's text on Linux without the PSP fonts
                     (port/host/font_win.c: a system TrueType font, as Windows draws with its own)
                     https://raw.githubusercontent.com/nothings/stb/1da9ade1e66195252114f5da497f244704a6c58d/stb_truetype.h
                     SHA-256 428cfe93520f2aed5e413a220b0db5bba5b17e2ebe5a64e4a8efa9eeeb67ec5f
                     MIT or public domain, the reader's choice (the end of the file)

Vendored for RetroAchievements (port/host/achievements.c, port/cmake/retroachievements), unchanged copies:

recomp_achievements/ RecompAchievements SDK, https://github.com/elripalda/RecompAchievements
                     (commit 493eca89f4951a6055008bcdba83e00ed39aeae5): its LICENSE, and sdk/include, sdk/src
                     and sdk/third_party
                     its own licence (recomp_achievements/LICENSE), which lets an open-source game use the SDK
                     under the game's licence, here MIT
  third_party/rcheevos  rcheevos, https://github.com/RetroAchievements/rcheevos
                     (commit eea6461f172d37d36b0d56568f13a505e0a9fd86), MIT (its LICENSE)
  third_party/cjson  cJSON, https://github.com/DaveGamble/cJSON, MIT (its LICENSE)

Vendored for the settings menu's letters (port/host/ui.c):

mplus/mplus_rounded.c  M PLUS Rounded 1c, Medium and Bold, https://github.com/coz-m/MPLUS_FONTS, from the npm
                     package @expo-google-fonts/m-plus-rounded-1c 0.4.4 (MPLUSRounded1c_500Medium.ttf, SHA-256
                     eb0a4d475a4d9c0438b11c3d58f302fe465e15b570132569b2d4dc12617b3309, and _700Bold.ttf,
                     7cc22dbfebb98959d01f4dd86efcb8283ee9754319bfecb03e222ccfa82c65fb), cut down to Latin
                     letters with fontTools (pyftsubset --no-hinting, U+0020-007E, U+00A0-017F and a few
                     signs), as a C array
                     SIL Open Font License 1.1 (mplus/OFL.txt); no reserved font name

kenney/button_icons.c  Kenney's Input Prompts 1.5 (1.5A), https://kenney.nl/assets/input-prompts: the button and key
                     icons the prompts use, their 64 x 64 PNGs repacked into a C array by tools/make_button_icons.py
                     Creative Commons Zero, CC0 (kenney/LICENSE.txt)

Notice only (no code vendored):

xbr/LICENSE          Hyllian's xBR-lv2 (MIT), https://github.com/libretro/glsl-shaders (xbr/shaders/xbr-lv2.glsl):
                     the rules our texture scaling implements (port/host/texscale.c, XBR_SRC in
                     d3d11.c, XBR_FS in gl_ge.c); shipped as licenses/xBR-Hyllian-LICENSE.txt
