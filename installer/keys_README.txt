The keys folder: PSP save-data keys (optional)
==============================================

The game saves and loads fine without anything here.

If you add the PSP's save-data keys, it can also use encrypted saves, the kind a PSP
and PPSSPP make. You can then move your save between them and InfinityPlus1.
InfinityPlus1 doesn't include the keys and doesn't provide them.

Put them in this folder, in a text file called psp_keys.txt, one per line:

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

If one is wrong, the game says so on screen and uses none of them.

Never share psp_keys.txt. The setup and its updates never change or delete it.

More: docs/SAVES.md
