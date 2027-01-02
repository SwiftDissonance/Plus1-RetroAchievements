<div align="center">

<img src="docs/images/banner.png" alt="∞+1" width="480" />

</div>

This was vibe-coded with love and care. ♥

> [!IMPORTANT]
> **This is an unofficial fork of [∞+1](https://gitlab.com/rolandhazoto/Plus1) that adds [RetroAchievements](docs/retroachievements.md) and a new settings menu.** Everything else is rolandhazoto's project. The original's setups have neither, so get this fork's from [its own releases page](https://github.com/SwiftDissonance/plus1-retroachievements/releases). Please report problems with this fork [here](https://github.com/SwiftDissonance/plus1-retroachievements/issues), not there.

∞+1 (InfinityPlus1) is a clean-room PC port of *Phantasy Star Portable 2 Infinity* for the Sony PSP, made via static recompilation, with an online server you can host yourself. **THIS DOES NOT INCLUDE THE GAME'S CODE, PICTURES, SOUND, MUSIC, TEXT OR DATA. THE SETUP BUILDS THE GAME ON YOUR PC FROM YOUR OWN DISC IMAGE (THE ISO), DUMPED FROM YOUR OWN DISC. I WILL NOT HELP YOU GET ONE.**

## Requirements

- Windows 10 or 11, 64-bit; or 64-bit Linux, the Steam Deck included (see [Linux and Steam Deck](#linux-and-steam-deck)).
- Or an Android phone, tablet or handheld, with or without a PC (see [Android](#android)).
- Your own disc image of *Phantasy Star Portable 2 Infinity* (NPJH-50332): already English-patched, or untranslated plus the English patch file (`.xdelta`).
- Free space for your disc images plus about 1.5 GB, and at least 1.5 GB of free memory (3 GB on Linux) while the game is built. That takes about 3 minutes on a 12-core PC with 16 GB of memory, longer on a smaller one.
- Optional: your own disc image of the US *Phantasy Star Portable 2* (ULUS-10529), for the English voices.
- Optional: HD Texture Pack and/or DLC from [the PSP2i wiki](https://psp2i.wiki/w/Getting_started) (**Highly recommended!!**). See [Installing Extras](#installing-extras).
- Optional: PPSSPP, for the [PSP's own fonts](#psp-system-fonts).

## Installing

Get the setup from the [releases page](https://github.com/SwiftDissonance/plus1-retroachievements/releases), run `InfinityPlus1_Setup.exe` and fill in four boxes:

1. **Infinity disc image**
2. **English patch:** only if your disc is untranslated
3. **US disc image:** optional, for the English voices
4. **Install folder**

Each box is checked as you fill it in, and tells you if something is wrong. Click **Install**, and the setup builds the game from your own disc. If you gave it the US disc, it adds the English voices too.

There are four checkboxes, the first three ticked to begin with:

- **Two desktop shortcuts:** one for the game, one for the server window.
- **Keep the build tools:** makes later updates faster, but takes about 750 MB. Untick it to save the space; updates still work.
- **Also make the game file for the Android app:** only if you want to play on a phone too. See [Android](#android).

The setup downloads nothing, and nothing outside the install folder changes except the shortcuts.

The setup is not signed, so Windows may show "Windows protected your PC" the first time: click **More info**, then **Run anyway**.

To play, start `InfinityPlus1.exe` or the shortcut.

- **Updating:** when a newer version of this fork is out, the game says so at the start. Choose **F1 > UPDATES** to see what is new, download it and install it. The game closes, updates itself and starts again; your settings, saves, voices and keys are kept. Nothing is downloaded until you say so, and you can switch the check off there.
- **Repairing, or updating by hand:** run the setup again on the same folder. The same things are kept.
- **Moving:** move the whole folder, even to a USB stick. Everything the game uses is in it.
- **Removing:** delete the folder. Your saves are in it, so copy `GameData\ms\PSP\SAVEDATA` first if you want to keep them.

### What's in the folder

Your files:

- `GameData\ms\PSP\SAVEDATA`: your saves. Keep a copy somewhere safe.
- `Plus1.ini`: the settings.
- `GameData\ms\PSP\TEXTURES\NPJH50332`: a texture pack, if you add one.
- `fonts`: fonts of your own, if you add any.
- `keys`: the PSP's save-data keys, only needed for saves from a PSP or PPSSPP.

The game's files:

- `english_voices`: the English voices, if you gave the setup the US disc.
- `server`: the console server.
- `docs`: the guides.
- `licenses`: the licences, and which file each one covers.
- `logs`: what happened, if something goes wrong. After a crash, `crash_log.txt`, `crash_dump.dmp` and `crash_memory.bin` (34 MB: the game's memory, which holds character names and chat, but never your save keys) help find the cause. The last two crashes' memory is kept, no more.
- `build`: the build tools, if you kept them.

## Features

**Your own PC port!** - 60 fps, high resolutions, Direct3D 11 or OpenGL, FXAA, texture smoothing and a longer draw distance.

> The original 30 fps is there too, and 120 fps with OpenGL and interpolation (the game at 60, with blended frames between). This fork switches off running the game itself at 120 fps, because it crashes.

**Swap X/O!** - Swap the X/O functions and their prompts, so you can play with Western-style Confirm and Cancel buttons while still getting accurate button prompts. (I didn't fix the little first-time-tutorial windows but those don't even change with the game's own settings so they were not worth it.)

> Turn it on in **F1 > CONTROLS > CIRCLE/CROSS**. It is for controllers; keyboard keys stay as they are.  

**Toggle lock-on without toggling strafing!** - Turn on **F1 > CONTROLS > ENHANCED LOCK ON** and set the game's own lock-on to HOLD: once locked on, you can let go of the button. See [docs/lockon.md](docs/lockon.md).  

**Improved menus!** - In the original game you can only move up and down by page when holding square in the Storage list, Music, and Collections. I changed it so you can do it on every item list. Also the right stick rotates the character model in costumes and salon.

**Play online!** - Meet in the lobby, form parties and play missions together, with chat, Simple Mail and partner cards.

> Put the server's address in **F1 > NETWORK > INTERNET SERVER**, then choose Internet Multi Mode in the game. **SAVED SERVERS** remembers up to 8 of them. If a server asks for an account, set **ACCOUNT** and **PASSWORD** on the same page; where sign-ups are open, your first login creates it. Use a password you don't use anywhere else: it is stored on your PC in `Plus1_online.ini`.

**Easy-access LAN parties!** - Pick **AUTO (FIND ON LAN)** under **SAVED SERVERS**, and the game finds the LAN party server on your home network by itself.

**Multi Mode with friends!** - Up to 4 players connect directly to each other, with no server. One hosts, the others type in the host's address, and friends can join late.

> Over the internet, the host forwards TCP port 27321, or everyone joins a virtual LAN such as ZeroTier, Tailscale or Radmin VPN. See [docs/multimode-direct.md](docs/multimode-direct.md).

**Splitscreen!** - Up to four players on one PC, each with their own window, saves and controller. You can even go online together and party up.

> Run this in the game's folder. Player 1 gets the keyboard and mouse; with `-Keyboard 0`, everyone gets a controller.
>
> ```powershell
> powershell -ExecutionPolicy Bypass -File tools\local_players.ps1 -Players 2
> ```

**Host your own server for hundreds of players!** - `InfinityPlus1 Server.exe` runs one from a window, with pages for players, bans, announcements, item drops and more. There is a console version for machines without a desktop. Default limit is 100 players, but a current-day "average" PC could handle 500 players comfortably and a "high-end" one upwards of 1k players, with the primary bottleneck eventually being bandwidth on a strong enough CPU. Theory-tested up to 1.6k players.

> Forward **UDP port 29001** and give your players your address. [docs/operator-guide.md](docs/operator-guide.md) covers setting one up and keeping it running; [docs/server-admin.md](docs/server-admin.md) covers every command and setting.

- **Your server, your rules!** - Set the rates for experience, drops, rare drops, meseta and type points, edit the drop tables, and choose whether players need an account or may use plugins.

- **Run it from a browser!** - The server has a built-in web panel for you and your moderators, off by default. Moderators can also type commands in the game's chat.

**Bring your save!** - Drop your `NPJH50332` save folder from PPSSPP or a PSP next to `InfinityPlus1.exe`, and the game copies it in. A newer save is never overwritten.

> Those saves are encrypted, so this needs the PSP's save-data keys in `keys\psp_keys.txt`. ∞+1 doesn't provide them. Without them the game still saves normally, but only ∞+1 can read its saves. See [docs/SAVES.md](docs/SAVES.md).

**A new settings menu!** (this fork) - **F1** opens a menu in the style of the game's own windows, sharp at any resolution, with every page beside its category and a line on what each setting does.

> It works with the controller, the keyboard and the mouse: click to choose, right-click to go back, and the wheel scrolls. **L** and **R** go from one category to the next. **Restart game** and **Quit game** ask first.

**Button prompts for your controller!** (this fork) - The settings menu and the game show the buttons of what you play with: Xbox, PlayStation, Nintendo, Steam Deck, or keyboard and mouse. They change as you pick up another one, and follow your own button settings.

> To always see the same ones, use **F1 > CONTROLS > BUTTON PROMPTS**. A few of the game's pictures, such as the D-pad, stay as they are.

**RetroAchievements!** (this fork) - Sign in with your [RetroAchievements](https://retroachievements.org) account and unlock achievements in casual mode as you play.

> Sign in under **F1 > RETROACHIEVEMENTS**. Your disc image has to be one of the [supported files](https://retroachievements.org/game/18762/hashes). See [docs/retroachievements.md](docs/retroachievements.md).

**English voices!** - With the US disc, the story movies, shop clerks, mission cheers and boss sounds are in English. Scenes played in the game's own engine stay Japanese, because the US release never dubbed them.

**HD texture packs!** - Put a PPSSPP texture pack in `GameData\ms\PSP\TEXTURES\NPJH50332` and it is used automatically. [Installing Extras](#installing-extras) has the ones we recommend. See [docs/TEXTURE_PACKS.md](docs/TEXTURE_PACKS.md) for the kinds that work.

**Type with your keyboard!** - Chat, names and searches can be typed with your PC keyboard, and chat lines can be 70 characters long instead of that garbage original 20.

> While the game's text keyboard is open: **Page Up/Page Down** switch its tabs (emoji, Japanese), the **arrow keys** and **Insert** pick a box, **Home** sets the speech bubble, **End** jumps to Send and **Delete/Esc** backs out.

**Improved HUD and better visibility!** - You can scale the hud down to 50%, scale speech bubbles down to 20%, hide the Multiplier text, hide the timer, or even hide the entire HUD!

## Controls

These are the defaults; change them in **F1 > CONTROLS**.

| Action | Keyboard and mouse | PlayStation controller | Xbox controller |
|---|---|---|---|
| Settings menu | F1 | L3 | L3 |
| Fullscreen on and off | Alt+Enter | | |
| Walk (analog stick) | W A S D | Left stick | Left stick |
| Camera (D-pad) | Arrow keys or I J K L | D-pad | D-pad |
| Circle / Cross | Space / E | Circle / Cross | B / A |
| Square / Triangle | Left click or H / right click or U | Square / Triangle | X / Y |
| L / R | Shift / Q | L1 or L2 / R1 or R2 | LB or LT / RB or RT |
| Start / Select | Tab / Enter | Start / Select | Start / Back |
| First person | F | R3 | R3 |

The right stick also turns the camera, and turns models where Square + Left Stick does, such as when trying on clothes.

In the settings menu, Circle confirms and Cross cancels (the other way round if you turn on Swap X/O).

> Each action can have two keys or mouse buttons, and two controller buttons, including triggers, back paddles, the touchpad press and Share. On a controller, the settings menu always works with the D-pad, Circle and Cross, so you can't lock yourself out.

## Installing Extras

**HD texture packs**

- For the `PSP2i Texture Restoration.7z` file, open it and copy its `PSP` folder into the `GameData\ms\` folder of your game's install folder.
- For the `PSPo2i Extra HD Textures Pack v0.2.7z` file, extract its contents into `GameData\ms\PSP\TEXTURES\NPJH50332`, overwriting the ini, so it is sitting next to the 14 other folders. **Only do this after you have installed the previous pack!**

Both packs can be found [here](https://psp2i.wiki/w/Modifications) (the site breaks often).

**DLC**

- Whether you downloaded the translated or untranslated DLC, the steps are the same: extract the `PSP` folder into `GameData\ms\` and allow the folders to merge/overwrite.

**It is recommended to do this before starting a save file.**

Without the DLC, a save with DLC items still loads. You just can't use those items until you install it, and the game tells you which folder is missing.

## PSP system fonts

> Note: [psp2i.wiki](https://psp2i.wiki/w/Modifications) also has a font pack available that looks good if you do not have PPSSPP.

The game looks best with the PSP's own fonts; without them it uses a Windows font. The setup copies them by itself if it finds PPSSPP. If the text doesn't look right, copy them by hand:

1. Run any game once in PPSSPP, so that the fonts are there.
2. Copy **all** the `.pgf` files from PPSSPP's `memstick\PSP\NAND\flash0\font` into `GameData\flash\font` in your ∞+1 folder. (If you installed PPSSPP with its installer, look in `Documents\PPSSPP\PSP\NAND\flash0\font`.)
3. Check that `jpn0.pgf` is **1,581,700 bytes**. If it is 4,316,284 bytes, you copied PPSSPP's stand-ins from its `assets` folder, which look different.
4. In the game, set **F1 > FONT** to **PSP**.

To use a font of your own instead, put its `.ttf`, `.otf` or `.ttc` file in the `fonts` folder next to the game and pick it in the same place.

## Linux and Steam Deck

> [!NOTE]
> The Linux and Steam Deck version is experimental. It has been tried on few PCs, and not yet on a Steam Deck. If something goes wrong, `logs/console_log.txt` and `logs/crash_log.txt` in the game's folder help to find out why.

You need a 64-bit Linux with glibc 2.28 or newer, which includes the Steam Deck. Everything else is as in [Requirements](#requirements).

Download `InfinityPlus1-Setup-linux.sh` from the [releases page](https://github.com/SwiftDissonance/plus1-retroachievements/releases) and start it:

```bash
sh InfinityPlus1-Setup-linux.sh
```

It asks for the same things as the Windows setup, and builds the game from your disc without downloading anything. It adds the game to your applications menu, and to the desktop and Steam if you want. **Close Steam first** if you tick that one. On a Steam Deck, run the setup in Desktop Mode with the charger plugged in.

> **What is different on Linux:** the game uses OpenGL only, and there is no server window. If the picture looks coarse, raise **F1 > GRAPHICS > RENDER SCALE**. On a screen smaller than 1920x1080, such as the Steam Deck's, the game starts in fullscreen. To host a server, use the console server in the `server` folder, with its [web panel](docs/server-admin.md#web-panel). Splitscreen has no start script yet.

## Android

> [!NOTE]
> The Android version is new and experimental. How fast it runs depends on the phone.

You need a 64-bit phone, tablet or handheld with Android 9 or newer, and free space for twice the size of your disc image plus 1 GB. The app has nothing of the game in it: the missing part, the game file, is made from your own disc, on the device itself or on a PC. There are two apps, the same but for that. You can change from one to the other at any time by installing it over the one you have.

Android asks whether your browser or file manager may install apps: allow it.

### Without a PC

1. Copy your disc image (the `.iso`) to the device. It has to have the English patch already.
2. Download `InfinityPlus1-Android-Full.apk` from the [releases page](https://github.com/SwiftDissonance/plus1-retroachievements/releases), open it and start the app.
3. Choose the disc image. The app copies it in, so you can delete yours afterwards.
4. Plug the device in, close other apps and tap **Build the game**. It takes some minutes, once. You can leave the app or switch the screen off; if Android stops it, tap **Build the game** again and it goes on from there.
5. Tap **Play**.

Building needs about 2 GB of free memory, better more. If it fails on a device with little memory, use a PC.

### With a PC

1. **On your PC,** run the setup of the same version, in your install folder if you have the game already. Tick **Also make the game file for the Android app**.
2. **Copy two files** from the install folder to your phone, by USB cable for example: `InfinityPlus1-Android.plus1` and the disc image (the `.iso`; the setup names it at the end).
3. **On your phone,** download `InfinityPlus1-Android.apk` from the [releases page](https://github.com/SwiftDissonance/plus1-retroachievements/releases) and open it. Android asks whether your browser or file manager may install apps: allow it.
4. **Open the app** and choose the two files. It copies them in, so you can delete yours afterwards. Then tap **Play**.

### Playing

The game shows buttons on the screen, and hides them when you use a controller. Swipe on the free right half to turn the camera. **MENU** at the top, or your phone's Back button, opens the settings. If the game is slow, lower **Render scale** under **Graphics**.

- **Your save:** the app's first screen can export it as a `.zip`, or import one. On the PC, unpack the zip and put its `NPJH50332` folder next to the game: it is taken in if it is the newer one. The other way, zip the `NPJH50332` folder from the PC's `GameData/ms/PSP/SAVEDATA` and import it on the phone. The app keeps a copy of the save it replaces.
- **Updating:** the app finds new versions as the PC one does, and Android asks before it installs one. Most updates work with the game file you have. When one does not, the app says so: build the game again in the full app, or update your PC too and copy the new `InfinityPlus1-Android.plus1`.
- **Removing:** uninstalling the app also deletes its save. Export it first.
- **If something goes wrong,** the first screen has **Save the logs**.

> **What is different on Android:** there is no server and no splitscreen. HD texture packs need a lot of memory and go into the app's folder, `Android/data/io.github.swiftdissonance.plus1/files/GameData/ms/PSP/TEXTURES/NPJH50332`, from a PC by USB.

## About

The game's program is recompiled into native code from your own copy, and its data is read from your disc image as you play. The online client and server were written from scratch, from written descriptions of what the game needs, never from another project's code. [PROVENANCE.md](PROVENANCE.md) records where every part comes from and under which licence.

Most of the code and documentation is written by an AI coding agent ([Claude Code](https://claude.com/claude-code) by Anthropic). The maintainer owns the game, tests every build and decides what goes in.

The project's own code is under the [MIT License](LICENSE); third-party code keeps its own licence (texts in `licenses/` next to the built game), listed in [PROVENANCE.md](PROVENANCE.md). The licence grants nothing for the game. ∞+1 is an independent, non-commercial fan project, not affiliated with or endorsed by SEGA; *Phantasy Star Portable 2 Infinity* and its trademarks belong to their owners.

**Credits:** zmbkilla, the PC port this continues (MIT); sp00nz (sp00nznet), *psprecomp*, the PSP recompiler and runtime (MIT); FFmpeg's ATRAC and H.264 decoders for music and movies (LGPL 2.1 or later, built as their own DLL with its source included); SDL3 (zlib), ENet (MIT), xxHash (BSD-2-Clause), stb (MIT or public domain), Hyllian's xBR for the texture smoothing (MIT), WAMR (Apache-2.0 with LLVM exception), webview and the WebView2 header. In this fork: RetroAchievements support powered by RetroAchievements (retroachievements.org), with its rcheevos library (MIT), through elripalda's RecompAchievements SDK, and cJSON (MIT); the menu's letters are M PLUS Rounded 1c (SIL Open Font License 1.1); the button prompts are from Kenney's Input Prompts (CC0, www.kenney.nl). Thanks to the PSP2i community for research, documentation and the fan translation, and to Blade for the logo.

## Building From Source

You need Windows 10 or 11 (x64), Visual Studio 2022 or its Build Tools with the C++ workload, and your own decrypted `EBOOT.BIN` and disc image. Put the EBOOT in `FinalBuild\`, then:

```powershell
build_port.bat regen
```

The game is `port\build\Release\InfinityPlus1.exe`; later builds are just `build_port.bat`. [docs/BUILDING.md](docs/BUILDING.md) has the rest: the setup, Linux, and building without internet.

## Contributing

Contributions are welcome, with one hard rule: **nothing from the game may ever be committed**: no game files, code, pictures, sound, text or anything extracted or generated from them. Code you write yourself is fine. Code from other projects is welcome only under a permissive licence (MIT, BSD, ISC, zlib or Apache-2.0), with its notice kept and a line added to [PROVENANCE.md](PROVENANCE.md). And, because this is a clean-room project, never base a change on code that has no licence or a GPL licence.
