# RetroAchievements

This fork can unlock [RetroAchievements](https://retroachievements.org) while you play. RetroAchievements support is powered by RetroAchievements (retroachievements.org), through the [RecompAchievements](https://github.com/elripalda/RecompAchievements) SDK.

This is not part of the original ∞+1. Please don't ask its maintainer, or RetroAchievements, for help with it.

## Signing in

1. Make a free account at [retroachievements.org](https://retroachievements.org).
2. In the game, open **F1 > RETROACHIEVEMENTS**.
3. Type your **USER NAME** and **PASSWORD**, then choose **SIGN IN**.

You stay signed in for the next time. **ACHIEVEMENTS** lists them all, with what each one asks for: the ones you have come first. Left and right switch between **All**, **Unlocked** and **Locked**. An unlock slides in at the top right of the screen.

Each achievement shows its own picture from RetroAchievements. A picture is downloaded the first time it is needed and kept in the `ra_badges` folder, next to `Plus1.ini`. Until it is there, or without a connection, a cup or a lock stands in. You can delete the folder at any time.

Until you sign in, nothing is sent to RetroAchievements.

- **Your password is not kept.** After signing in, the game keeps your user name and a sign-in token from RetroAchievements in `retroachievements.json`, next to `Plus1.ini`. The token works like a password for your account: don't share that file. **SIGN OUT** deletes it.
- **On Linux,** this needs libcurl (`libcurl.so.4`), which most systems have. Without it the page says **Not available**.

## Which discs work

RetroAchievements recognises a disc image by its fingerprint. Yours has to be one of the [supported files for this game](https://retroachievements.org/game/18762/hashes). With any other, the page says **None for this disc** and the game plays as usual.

Which achievements there are, and what they ask for, is decided on RetroAchievements, not here.

## Casual mode only

Achievements unlock in **casual** mode (also called softcore). There is no hardcore mode and there are no leaderboards: RetroAchievements doesn't offer them to recompiled games.

Unlocking pauses while something changes the game's own rules:

| Paused while | The page says |
| --- | --- |
| a plugin is on | Paused: plugin on |
| you are on a server whose rates for experience, drops, meseta or type points are not the game's own | Paused: server rates |

What you do during a pause doesn't unlock anything later.

## Without a connection

If you start without a connection, the page says **Saved; no connection yet**, and the game tries again every minute. Achievements only count once you are signed in and the list has loaded.

If the connection drops while you play, unlocks are sent when it comes back. **If you close the game first, they are lost.**

## If something goes wrong

The lines that start with `[achievements]` in `logs\game_log.txt` say what happened. They hold your user name, but never your password or token.

An achievement can also misbehave because this port differs from a PSP: 60 fps, longer chat lines and its own online play. If one unlocks wrongly here but is right in PPSSPP, report it to this fork, not to the achievement's author.

## For developers

- `port/host/achievements.c` connects the SDK to the game: it reads the emulated PSP's 32 MB of memory after each vblank, and hands messages and the list to the overlay and the menu.
- `port/host/badges.c` fetches and keeps the pictures.
- The SDK is in `port/third_party/recomp_achievements`, unchanged. `port/cmake/retroachievements` builds it as a static library, which is also in the setup's kit.
- The program names itself `InfinityPlus1-RA/<version>` to RetroAchievements. **If you make your own fork, change `CLIENT_NAME`** in `port/host/achievements.c`.
- `test_achievements` plays through signing in, unlocking, pausing and signing out against a pretend server. It needs neither the game nor the internet.
