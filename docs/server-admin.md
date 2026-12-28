# Running an ∞+1 server: every command and setting

This is the reference for server owners. To set a server up, keep it running, back it up or update it, see the [operator's guide](operator-guide.md).

- [LAN party](#lan-party)
- [Commands](#commands)
- [Bans](#bans), [Mutes](#mutes) and [Announcements](#announcements)
- [Rates](#rates), [Dropping an item](#dropping-an-item) and [Drop tables](#drop-tables)
- [The game's data](#the-games-data)
- [The lobby's two big screens](#the-lobbys-two-big-screens)
- [Accounts](#accounts)
- [Plugins](#plugins)
- [Protection](#protection)
- [Web panel](#web-panel)
- [Your own program](#your-own-program)
- [Files](#files)

There are three ways to run things: the **server window** (`InfinityPlus1 Server.exe`), the **console server** (`infinityplus1-server`), and the **web panel** in a browser. They share the same commands and pages, so what is said about a command here is true for its button too.

The console server's settings are in `Plus1_server.ini`. The first start writes the file with every setting explained; remove the `#` in front of a line to change it. The window has its own pages for them.

## LAN party

Games on your home network can find the server by themselves, so nobody has to type an address.

1. **The server:** choose **LAN party** on the window's Server page, or set `lan = on` for the console server.
2. **Windows' firewall:** allow the server on **private networks** when it asks.
3. **Each player:** pick **AUTO (FIND ON LAN)** in **F1 > NETWORK > SAVED SERVERS**, then start Internet Multi Mode as usual.

**If a game doesn't find it,** type the server PC's address instead. The usual reasons are:

- Windows treats your home network as *public*. Change it to private in Windows' network settings.
- The player is on a guest Wi-Fi or a virtual LAN (ZeroTier, Tailscale, Radmin VPN), which may not pass the search on.
- There are two LAN party servers. The first to answer wins.

> The search uses **UDP port 29000**, one below the game port. You can change it with `discovery_port`; players then type `auto:<port>` as the server. It only answers home-network addresses, so never forward it on your router.

## Commands

Type them in the console server, or on the window's command line. The `/` is optional there. Moderators and admins can also type them [in the game's chat](#commands-in-the-games-chat).

`<player>` is a session number from `/players`, or a name: the online id or the account.

**Players**

| Command | What it does |
| --- | --- |
| `/players` | who is online: session number, name, account, device id, address, ping and where they are |
| `/kick <player> [reason]` | disconnect a player; they can come back |
| `/ban <player> [device\|ip] [time] [reason]` | ban a player and disconnect them ([Bans](#bans)) |
| `/ban account <name> [time] [reason]` | ban an account, online or not |
| `/ban device <id> [time] [reason]` | ban a device id |
| `/ban ip <address> [time] [reason]` | ban an address, or a whole network with `a.b.c.d/bits` |
| `/bans`, `/unban <number>` | list the bans; lift one |
| `/mute <player> [time] [reason]` | block a player's chat and mail ([Mutes](#mutes)) |
| `/mutes`, `/unmute <player or number>` | list the mutes; lift one |
| `/announce [#colour] <text>` | show a line to every player ([Announcements](#announcements)) |

**The game**

| Command | What it does |
| --- | --- |
| `/rates` | show or change the [rates](#rates) |
| `/drop <player> <item>` | [drop an item](#dropping-an-item) at a player's feet |
| `/items <search>` | find items by name, category or code; `visiphone` lists the Visiphone password items |
| `/droptable` | show or change the [drop tables](#drop-tables) |
| `/gamedata` | make the item names and drop tables from your disc ([The game's data](#the-games-data)) |

**The server**

| Command | What it does |
| --- | --- |
| `/help` | list the commands |
| `/status` | players, rooms, traffic, bans and what the limits have blocked |
| `/account` | manage [accounts](#accounts) |
| `/plugins` | manage which [plugins](#plugins) are allowed |
| `/audit [count] [search]` | the latest admin actions, newest first |
| `/reload` | read the player texts, bans and plugin whitelist from their files again |
| `/shutdown [reason]` | stop the server and tell the players why |

**Times** are written `30m` (or just `30`), `2h`, `7d`, `2w` or `perm`. Without a time, a ban or mute is permanent. Whatever follows the time is the reason, which the player sees.

## Bans

`/ban <player>` bans the player's **account** if they have one, and otherwise their **device**. Add `device` or `ip` to choose.

| Kind | Stops | Keep in mind |
| --- | --- | --- |
| **Account** | the account, on any PC | with accounts optional, they can still play as a guest |
| **Device** | one copy of the game, from any address | deleting `Plus1_online.ini` or a fresh install gets around it |
| **Address** | everyone at that address | households, schools and mobile networks share one, and it may change: use it for short times |

The player is told how long the ban lasts and why. Banning the same target again replaces the old ban.

## Mutes

A mute blocks a player's chat and Simple Mail, and nothing else. They can still play, trade and read everyone's chat.

- The player is told when it starts, when they log in, and when it ends. Nobody else is told.
- It follows their account, or a guest's device, across reconnects and restarts.
- Moderators and admins can only mute players with a lower role than their own.

## Announcements

An announcement is one line of up to 127 characters, shown at the top of every player's screen for 8 to 14 seconds.

- **Colours:** `#white`, `#yellow` (the default), `#orange`, `#red`, `#pink`, `#purple`, `#blue`, `#cyan`, `#green`, `#grey` or any `#RRGGBB`. For example: `/announce #red Restart in 5 minutes`.
- **Characters:** the game's font only has plain English ones. Accents are removed, and anything it can't show becomes `?`. The answer shows what was sent.
- **Later, or every day:** the window's Announce page can send one at a set time (`21:30`, `2026-12-24 20:00`, `+15m`). The window has to be running the server at that time. One that is missed by more than 5 minutes is skipped.

## Rates

Rates multiply what everyone on the server gets: **1** is the original game, 2 doubles, 0.5 halves and 0 gives nothing. The highest is 100.

| Rate | Short names | What it changes |
| --- | --- | --- |
| `experience` | `exp`, `xp` | experience from kills |
| `drop` | `drops` | how often enemies drop something |
| `rare` | `rares` | the chance of rare items |
| `meseta` | `money` | meseta in drops (not shop prices) |
| `type_points` | `type`, `tp` | type points for clearing a mission |

| Command | What it does |
| --- | --- |
| `/rates set exp 2 meseta 1.5` | change rates for everyone, right away |
| `/rates all 2` | set all five |
| `/rates default` | set all five back to 1 |
| `/rates save` | keep the current rates for the next start |
| `/rates revert` | go back to the saved rates |

**Changes are lost at the next restart unless you save them.** Players who leave the server go back to the original rates.

## Dropping an item

`/drop <player> <item>`, or the window's **Item spawner** page, drops an item at a player's feet. The player must be on a mission; playing alone is fine. In a party, everyone sees it like any other drop.

The item is a name (`/drop Player1 heart key spellstone`) or its 8-digit code (`03040500`). Names need [the game's data](#the-games-data). If several items match a name, use the code: `/items <search>` lists them.

The answer says whether it worked, and if not, why.

## Drop tables

The game has 710 drop tables: one for each group of areas, level range (1-99, 100-199, 200+) and mission type (Hunter, Ranger, Force, Vanguard). You can change any row in any of them, once you have made [the game's data](#the-games-data).

The easy way is the **Drop tables** page in the window or the web panel:

1. Pick the area, then the level range and type.
2. Click a row, change its values and press **Apply**. It is live for everyone right away.
3. Press **Save** to keep it after a restart, **Back to saved** to undo what you haven't saved, or **Reset this table** for the original.

[How to write a drop table row](drop-table-rows.md) explains the values and the chances. The window's **Help** button shows it too.

| Command | What it does |
| --- | --- |
| `/droptable areas` | the 34 areas, with their tables and missions |
| `/droptable list [search]` | find tables by area, field or mission; `changed` lists the ones you changed |
| `/droptable show <table> [kind] [row]` | a table's rows, with every chance as a percentage |
| `/droptable set <tables> <kind> <row> <field> <values>` | change rows ([the fields](drop-table-rows.md#changing-part-of-a-row)) |
| `/droptable reset <tables>` | back to the original tables |
| `/droptable save`, `/droptable revert` | keep the changes; go back to the saved ones |

`<tables>` is a number, a range (`600-619`), `set 3` (all the tables of area 3) or `all`. Tables 680-709 are for missions the game generates.

> In a party, the game that handles the kill rolls the drop. Everyone has the same tables, so it doesn't matter whose. (Tested with one player.)

## The game's data

Nothing from the game comes with the server. Item names and drop tables are read from your own English-patched *Phantasy Star Portable 2 Infinity* disc image.

Press **Make game data from disc** on the Drop tables page, or type `/gamedata make`. It takes a few seconds, and players can keep playing meanwhile.

- **The disc image** is found by itself if it is in the server's folder or the one above, as it is in an install. Otherwise, name it in `Plus1_server.ini` with `disc = <file>`.
- **To make the data again,** for example if a file is damaged, use `/gamedata remake`. Your saved drop table changes are kept.
- **The files belong to the game.** Don't share or publish them.

Without them the server works as usual, but items only have codes and the drop tables can't be changed.

> `infinityplus1-gamedata` does the same without a running server: `infinityplus1-gamedata data <disc.iso> <data folder>`. It comes with the Linux server and the source. It can also list, search and unpack the disc's files with `list`, `find` and `unpack`.

## The lobby's two big screens

You can put your own pictures on the two big screens in the Internet lobby. Put them in the data folder's `lobby_screens`; the window's **Player texts** page has a button that opens it.

- `lobby_screens\left\` and `lobby_screens\right\` are for each screen, as you face them. A picture in `lobby_screens\` itself is for both.
- The first picture by name is shown.
- **Best size:** 256 × 128, or a multiple such as 1024 × 512. Other shapes get black bars.
- **Best look:** large, bold lettering and flat colours. Each screen has only 127 colours, so photos show some banding.
- **Formats:** PNG, JPEG, BMP, GIF (its first frame) and TGA. Transparent parts show the game's own board.

A new picture is sent within a second. Players already in the lobby see it the next time they enter. A file that isn't a usable picture is skipped, and the log says why.

## Accounts

Accounts are **off** at first, and Multi Mode never uses them. They keep a player's name theirs, let you ban a person instead of a PC, and are needed to have moderators.

| Mode (`accounts =`) | Who can play |
| --- | --- |
| `off` | everyone, without accounts |
| `optional` | players with accounts, and guests |
| `required` | only players with accounts |

**Sign-ups** (`signups =`) are on by default: the first login with a new name creates that account. With sign-ups off, only you can make them.

You can change these live on the window's **Accounts** page. `/account mode`, `/account signups` and `/account limits` work until the next restart, so change `Plus1_server.ini` too.

### For players

Players set **ACCOUNT** and **PASSWORD** in **F1 > NETWORK**. Each saved server has its own.

- **Names** are 3-16 letters, digits, `-` and `_`. Upper and lower case count as the same.
- **Passwords** are 6-63 characters. The game stores the password in `Plus1_online.ini`, so players should keep that file private and use a password they don't use anywhere else.
- **Logging in twice** with one account closes the first game. A player whose game crashed can get straight back in.

### Making and changing accounts

The window's **Accounts** page has buttons for all of this.

| Command | What it does |
| --- | --- |
| `/account list [search]`, `/account info <name>` | show accounts |
| `/account create <name> <password>` | make one |
| `/account password <name> <password>` | set a new password |
| `/account rename <name> <new name>` | rename it |
| `/account role <name> <role>` | set its role: `player`, `moderator` or `admin` |
| `/account remove <name>` | delete it, with its bans |
| `/account settings` | show the mode, sign-ups and limits |

### Roles

| Role | What they can do |
| --- | --- |
| **Player** | play |
| **Moderator** | `/players`, `/kick`, `/ban`, `/mute`, `/announce`, `/audit` and lifting bans and mutes |
| **Admin** | everything a moderator can, and `/status`, `/rates`, `/drop`, `/items`, `/droptable`, `/gamedata`, `/plugins`, and managing accounts and moderators |
| **You** (the console, the window or [your own program](#your-own-program)) | everything: only you can make admins, change the account settings, `/reload` and `/shutdown` |

Moderators and admins can only act on players with a lower role than their own.

### Commands in the game's chat

Moderators and admins can type commands in the game's chat, starting with `/`. Other players **never** see a line that starts with `/`, whoever types it. The answer appears at the top of the sender's screen only.

### Several players on one PC

With splitscreen (`tools\local_players.ps1`), each copy is its own player with its own `Plus1_online.ini` in `profiles\player<N>\`. The copy makes it at its first start from the main game's file:

- **Player 1** is the same player as the game started on its own, with the same account. Don't run both at once: the second login closes the first.
- **Players 2 to 4** are new players without an account. If your server requires one, each sets their own.

After that, changing the server or password in one copy doesn't change the others. Four copies fit in the default limit of 4 connections from one address; for more, raise `ip_sessions` ([Protection](#protection)).

### How safe it is

- **Passwords are never sent or stored on the server.** It keeps a salted key made from the password (PBKDF2, 100,000 rounds), which can't be used to log in.
- **Keep the data folder private.** Someone with `accounts.txt` could still guess weak passwords, slowly.
- **The connection isn't encrypted,** and the game can't check that it reached the real server.
- **Accounts don't stop cheating:** characters and saves stay on the players' PCs.

**Limits against guessing and spam** (0 turns one off):

| Setting | Default | What it does |
| --- | --- | --- |
| `login_fails_per_address` | 10 | wrong passwords from one address before it has to wait |
| `login_fails_per_account` | 5 | wrong passwords for one account before it has to wait; its real owner waits too |
| `login_wait_minutes` | 15 | how long the wait is |
| `signups_per_hour` | 3 | new accounts from one address in an hour |

## Plugins

Plugins can change any part of the game, so they can be used to cheat. Each game tells the server which plugins it has loaded, and you decide who may play. Texture packs, models and English voices aren't plugins and are always allowed.

| Setting (`plugins =`) | Who can play |
| --- | --- |
| `allow` (the default) | everyone |
| `refuse` | only games without plugins |
| `whitelist` | games whose plugins are all on your whitelist, and games without any |

**To allow a plugin,** let a player try to connect with it, find its number with `/plugins`, and type `/plugins allow 1`. The window's **Plugins** page does the same. Every new version of a plugin has to be allowed again.

| Command | What it does |
| --- | --- |
| `/plugins` | the setting, the whitelist and the plugins seen so far |
| `/plugins allow`, `refuse` or `whitelist` | change the setting until the next restart |
| `/plugins allow <number or SHA-256> [name]` | add a plugin to the whitelist |
| `/plugins remove <name or SHA-256>` | take one off |

A refused player is told which plugin it was. Changes count from the next login.

**This doesn't stop a determined cheater,** because a modified game can report anything.

## Protection

The server limits what one address or player can send, so that one broken or hostile game can't spoil things for everyone else. Normal play stays far below the defaults. **Idle players are never dropped.**

Change the limits on the window's **Protection** page or in `Plus1_server.ini`. 0 turns one off.

| Setting | Default | What it limits |
| --- | --- | --- |
| `ip_sessions` | 4 | connections at once from one address (a household counts as one) |
| `ip_connects_per_minute` | 20 | new connections from one address in a minute |
| `msg_rate`, `msg_burst` | 50, 200 | messages a second from one player, and how many at once |
| `relay_rate`, `relay_burst` | 2000, 4000 | the same, for movement and other room traffic |
| `flood_drops` | 100 | how far over those limits a player may go in 10 seconds before being disconnected |
| `cooldown_s` | 60 | seconds that player's address then has to wait |
| `chat_lines`, `chat_seconds` | 5, 5 | chat lines per player: 5 at once, then one a second; the sender is told when a line is dropped |
| `movement_max_rate` | 10 | movement updates a second from one player; 0 leaves it to the players |
| `handshake_ms` | 10000 | milliseconds to log in before the connection is dropped |
| `exempt_loopback` | 1 | 1: games on the server's own PC skip the address limits |

Simple Mail is limited to 10 a minute per player, and partner cards to 20.

`/status` and the window show what has been blocked. To test the limits, `server_flood` (built with the server) plays a misbehaving game against yours.

**A real network flood (DDoS) is not something these limits can stop.** See [Network floods](operator-guide.md#network-floods-ddos).

## Web panel

The window's twelve pages, in a browser. It is built into the server and off until you turn it on: tick **Web panel** on the window's Server page, or set this in `Plus1_server.ini`:

```ini
web_panel = on
web_bind = 127.0.0.1     # this PC only
web_port = 29080
```

Then open `http://127.0.0.1:29080/` on the same PC.

**Logging in** takes a moderator or admin account. The accounts can stay off for players:

```
/account create <name> <password>
/account role <name> admin
```

Moderators get the Players, Announce, Bans and Audit log pages. Admins get all of them, but only you can make admins, change the account settings or `/reload`. Limits changed on the Protection page last until the next restart.

**From another PC at home,** set `web_bind` to the server PC's own address (such as `192.168.1.20`) and open `http://192.168.1.20:29080/`.

**Never open its port to the internet.** The panel is plain HTTP, so passwords can be read on the way. From outside, use a VPN or an SSH tunnel: run `ssh -L 29080:127.0.0.1:29080 you@your-server`, then open `http://127.0.0.1:29080/` on your own PC.

> **How it is protected:** a login ends after 30 minutes without use, or 12 hours, and only works from the address it was made from. Wrong passwords count against the same limits as in the game. Use an IP address or `localhost` in the browser: other names are refused. Changes are only accepted from the panel's own pages.

## Your own program

A website or script can run any command while the server runs, for example to make accounts with sign-ups off. It does that through a folder:

1. Make a folder called `admin_inbox` in the data folder.
2. Write the commands to a file ending in `.tmp`, one per line, then **rename** it to end in `.cmd`.
3. Within a second the server runs them, deletes that file, and writes the answers to the same name ending in `.out`: `ok` or `failed`, a tab, and the answer.
4. Read the `.out` file and delete it.

```powershell
$inbox = 'C:\InfinityPlus1\server\server_data\admin_inbox'
$id = [guid]::NewGuid().ToString('N')
Set-Content -Path "$inbox\$id.tmp" -Value @('account create newplayer Their-Pass1', 'account info newplayer')
Rename-Item "$inbox\$id.tmp" "$id.cmd"
while (-not (Test-Path "$inbox\$id.out")) { Start-Sleep -Milliseconds 200 }
Get-Content "$inbox\$id.out"
Remove-Item "$inbox\$id.out"
```

**Anyone who can write to that folder controls the server,** so keep it private.

> To build the server into a program of your own, see `server/include/psp2i_server.h` in the source. It is single-threaded: call it from the thread that runs `p2s_service()`.

## Files

Everything the server keeps is in its **data folder**:

- **The window:** `server\data`, next to `InfinityPlus1 Server.exe`. Its own settings are in `server\Plus1_window.ini` and `server\scheduled_announcements.txt`.
- **The console server:** `server_data`, in the folder it starts in. `data =` in `Plus1_server.ini` or `--data <folder>` changes that.

| File | What it holds |
| --- | --- |
| `accounts.txt` | accounts, roles and login keys (never passwords) |
| `bans.txt`, `mutes.txt` | the bans and mutes |
| `audit.log`, `audit.old.log` | who did what, and when |
| `rates.txt` | the saved rates |
| `droptables.txt` | your saved drop table changes |
| `mail.txt` | Simple Mail waiting for players who are offline |
| `plugins_whitelist.txt` | the plugins you allow |
| `terms.txt`, `notices.txt` | the texts players read before the lobby |
| `lobby_screens\` | the lobby screens' pictures |
| `items.txt`, `droptables_game.bin`, `enemies.txt`, `areas.txt` | the game's data, made from your disc |
| `admin_inbox\` | commands from your own program |

**Editing by hand:** stop the server first, or for `bans.txt` and `plugins_whitelist.txt`, type `/reload` afterwards. Never edit `accounts.txt` while the server runs. A line the server can't read is skipped, with a warning in the log.
