<div align="center">

<img src="docs/images/banner.png" alt="∞+1" width="480" />

</div>

This was vibe-coded with love and care. ♥

This is the ∞+1 (InfinityPlus1) server for Linux: the community server that ∞+1, the PC port of *Phantasy Star Portable 2 Infinity*, plays online and LAN parties on. **THIS DOES NOT INCLUDE THE GAME'S CODE, PICTURES, SOUND, MUSIC, TEXT OR DATA. THE SERVER READS THE FEW THINGS IT NEEDS (ITEM NAMES, DROP TABLES) FROM YOUR OWN DISC IMAGE (THE ISO), DUMPED FROM YOUR OWN DISC. I WILL NOT HELP YOU GET ONE.**

## Requirements

- 64-bit Linux (x86_64) with glibc 2.28 or newer (`ldd --version` shows yours). Nothing else to install.
- UDP port 29001 open for the players (at home, forwarded on your router).
- Optional: your own English-patched disc image of *Phantasy Star Portable 2 Infinity*, for item names and drop tables.

## Installing

Unpack the archive where you want the server to live, and start it in its folder:

```sh
tar -xzf InfinityPlus1-server-linux-x86_64-*.tar.gz -C ~
cd ~/InfinityPlus1-server
./infinityplus1-server
```

The first start writes `Plus1_server.ini`, with every setting explained; remove a `#` to change one. Type `/help` for the commands, and `/shutdown` or Ctrl+C to stop it. Run it as a normal user, not as root.

[docs/operator-guide.md](docs/operator-guide.md#linux) shows how to keep it running as a service, open the firewall and read the game data from your disc.

## Features

**The whole server!** - Everything the Windows one does: online play, parties, accounts, bans, rates, Simple Mail and drop tables. [docs/server-admin.md](docs/server-admin.md) explains every command and setting.

**Web panel!** - Turn on `web_panel` and run the server from a browser, with every admin page built in.

**LAN party!** - With `lan = on`, games on your home network set to AUTO find the server on their own.

**Nothing to install!** - No libraries and no downloads, and everything the server keeps stays in its folder.

## About

The ∞+1 server is the project's own code, under the MIT licence (`licenses/InfinityPlus1-LICENSE.txt`); it also uses ENet and stb_image, under their own licences (`licenses/`). Phantasy Star Portable 2 Infinity is SEGA's; nothing of it is in this archive.

## Building From Source

`bash tools/build_linux_server.sh` in the project's source builds both programs with cmake and the distribution's C compiler (gcc or clang) and packs this archive into `build/linux/`; nothing is downloaded. On Windows it runs in WSL: `wsl -d Ubuntu-24.04 -- bash tools/build_linux_server.sh`.
