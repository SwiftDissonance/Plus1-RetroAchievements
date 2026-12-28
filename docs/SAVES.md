# Saves

Your save is a folder called `NPJH50332`, the same as on a PSP and in PPSSPP. The game keeps it here, next to `InfinityPlus1.exe`:

```
GameData\ms\PSP\SAVEDATA\NPJH50332
```

## Moving saves

PSP and PPSSPP saves are encrypted, so you need the [key file](#the-key-file) to use them in ∞+1, or ∞+1's saves in PPSSPP.

**From PPSSPP or a PSP to ∞+1:** put the `NPJH50332` folder next to `InfinityPlus1.exe` and start the game. It copies the save in, and says so on screen.

- If you already have a save, only a newer one replaces it, and yours is backed up first.
- The folder you put there is never changed.

**From ∞+1 to PPSSPP:** copy `GameData\ms\PSP\SAVEDATA\NPJH50332` into PPSSPP's `memstick\PSP\SAVEDATA\`. Keep a copy of the one that is there first. (Tried with PPSSPP 1.20.4.)

## Backups

The game copies a save to `GameData\ms\PSP\SAVEDATA_BACKUP\`, in a new folder with the date and time, before it:

- replaces it with a newer one you put next to the game;
- saves over one it can't read. If it can't make the copy, it doesn't save;
- saves over one that PPSSPP or a PSP wrote, the first time.

## The key file

∞+1 doesn't include the PSP's save-data keys, and doesn't say where to get them. If you have them, put them in `keys\psp_keys.txt` next to `InfinityPlus1.exe`. **Never share that file.**

**Without it** the game still saves and loads normally, but only ∞+1 can read its saves. An encrypted save is treated as if it weren't there, and a message says so.

One key per line. Each value is 32 hex digits, and `#` starts a comment:

```
kirk3   = <32 hex digits>
kirk16  = <32 hex digits>
kirk18  = <32 hex digits>
kirk100 = <32 hex digits>
sd1     = <32 hex digits>
sd2     = <32 hex digits>
sd3     = <32 hex digits>
sd4     = <32 hex digits>
sd5     = <32 hex digits>
sd6     = <32 hex digits>
```

These are all that this game's saves need. Setup and updates never change or delete the file.

`logs\console_log.txt` says at start whether it worked:

| Log line | Meaning |
| --- | --- |
| `savedata: keys loaded; saves are read and written encrypted` | it works |
| `savedata: no keys\psp_keys.txt -- saves are written unencrypted` | there is no file |
| `savedata: no keys in keys\psp_keys.txt (only comments or placeholders)...` | the file has no keys in it yet |
| `savedata: ...: sd5 is not the right value -- saves are written unencrypted` | that key is wrong, so none are used (this one is also shown on screen) |

## If a save won't load

A damaged save is refused, and backed up before anything is saved over it. To try loading it anyway, copy it somewhere safe, then start the game with the environment variable `PSPRECOMP_SAVEDATA_IGNORE_HASH=1`.

## Technical details

- **Encryption:** saves are written as PPSSPP writes them for this game: mode 5, with the same `PARAM.SFO` layout and hashes. A mode 3 save stays mode 3.
- **Other modes:** mode 3 needs `kirk3`, `kirk12`, `kirk14`, `kirk87` and `sd1` to `sd3`; mode 1 needs `kirk3`, `kirk4` and `kirk83`. `kirk5`, `kirk13` and `kirk17` are also accepted.
- **The console hash** (`PARAM.SFO` + 0x20) is left empty, because it is made with a key each PSP has for itself. PPSSPP loads the save without it.
- **Another memory stick:** `--ms <folder>` uses that folder instead of `GameData\ms`.
