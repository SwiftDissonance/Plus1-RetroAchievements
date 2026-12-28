# Running a public ∞+1 server

How to set up a server, keep it running, and look after it. Every command and setting is explained in [server-admin.md](server-admin.md).

- [First start](#first-start)
- [Ports](#ports)
- [Keeping it running on Windows](#keeping-it-running-on-windows)
- [Linux](#linux)
- [Backups](#backups)
- [Updates](#updates)
- [Moderation](#moderation)
- [Network floods (DDoS)](#network-floods-ddos)
- [How big a machine](#how-big-a-machine)

## First start

**On a PC with a desktop,** open `InfinityPlus1 Server.exe` in the game's folder, or its shortcut. Choose **Online** on the Server page, give the server a name and press **Start**. To keep it running out of the taskbar, tick **Minimize to the system tray** there: minimizing then leaves only an icon by the clock (double-click it to open the window). While the server runs, closing the window asks first, because it stops the server.

**Without a desktop,** run the console server, `server\infinityplus1-server.exe`. You can copy it to a folder of its own. It keeps its settings (`Plus1_server.ini`) and its files (`server_data`) in the folder it starts in. Type `/help` for the commands and `/shutdown` to stop it.

Before you invite people:

1. Open the [port](#ports).
2. Write your **Terms of Use** and **Notices** on the window's Player texts page, or in `terms.txt` and `notices.txt` in the [data folder](server-admin.md#files).
3. Decide whether players need [accounts](server-admin.md#accounts) and may use [plugins](server-admin.md#plugins).

## Ports

Players only need one port, **UDP 29001**.

| Port | For | Open it |
| --- | --- | --- |
| **UDP 29001** (`port`) | the game | always |
| **UDP 29000** (`discovery_port`) | LAN parties | in the PC's firewall, for your home network only |
| **TCP 29080** (`web_port`) | the web panel | in the PC's firewall, for your home network only, and only if you use the panel from another PC |

- **At home:** forward UDP 29001 on your router to the server's PC, and allow the server through its firewall. Give players your public address, which any "what is my IP" page shows. It can change; a free dynamic DNS name keeps up with it.
- **On a rented server:** open UDP 29001 in the provider's firewall and the machine's own.

Players enter the address in **F1 > NETWORK > INTERNET SERVER**. If you use another port, they add it at the end, like `example.com:29005`.

## Keeping it running on Windows

Windows' **Task Scheduler** can start the console server when the PC starts, with nobody logged on. The examples use `C:\InfinityPlus1`; use your own folder.

**1. Make a start file.** Save this as `C:\InfinityPlus1\server\run-server.cmd`. It also keeps a log:

```bat
@echo off
cd /d "%~dp0"
infinityplus1-server.exe < NUL >> server.log 2>&1
```

**2. Make the task,** in PowerShell as administrator:

```powershell
schtasks /create /tn "InfinityPlus1 Server" /tr "C:\InfinityPlus1\server\run-server.cmd" /sc onstart /ru SYSTEM /f
```

**3. Change two settings** in the Task Scheduler window, on the task's **Settings** tab: untick "Stop the task if it runs longer than", and tick "If the task fails, restart every".

**4. Allow UDP 29001** in Windows Defender Firewall with an inbound rule. Nobody is there to answer Windows' question when the PC starts.

**5. Start it** without restarting the PC:

```powershell
schtasks /run /tn "InfinityPlus1 Server"
```

> If your folder's name has spaces, put quotes inside the quotes: `/tr "\"C:\My Games\InfinityPlus1\server\run-server.cmd\""`. To use another user than SYSTEM, replace `/ru SYSTEM` with `/ru <user> /rp *`. That user must be able to write in the `server` folder.

**To stop it,** send `/shutdown` through the [`admin_inbox` folder](server-admin.md#your-own-program), which you make once in `server_data`:

```powershell
$inbox = 'C:\InfinityPlus1\server\server_data\admin_inbox'
Set-Content "$inbox\stop.tmp" '/shutdown Restarting, back in a minute'
Rename-Item "$inbox\stop.tmp" 'stop.cmd'
```

This tells the players and writes everything to disk. Ending the task instead just cuts the players off, and can lose the last few seconds of mail.

**The log,** `server.log`, keeps growing. Move it away now and then while the server is stopped.

> It can't run as a Windows service made with `sc create`, because it isn't written as one.

## Linux

The console server for 64-bit Linux comes as an archive, `InfinityPlus1-server-linux-x86_64-<version>.tar.gz`. It needs glibc 2.28 or newer (`ldd --version` shows yours) and nothing else. There is no server window; use the [web panel](server-admin.md#web-panel) instead.

**Start it** as a normal user, not as root:

```sh
tar -xzf InfinityPlus1-server-linux-x86_64-*.tar.gz -C ~
cd ~/InfinityPlus1-server
./infinityplus1-server
```

**The firewall:** `sudo ufw allow 29001/udp`, or with firewalld `sudo firewall-cmd --permanent --add-port=29001/udp` and then `sudo firewall-cmd --reload`.

**Item names and drop tables** come from [your disc image](server-admin.md#the-games-data). Put the `.iso`, or a link to it, next to the server.

**To keep it running,** install it as a service of your user. If you unpacked it somewhere other than `~/InfinityPlus1-server`, change the three paths in the `.service` file first:

```sh
mkdir -p ~/.config/systemd/user
cp ~/InfinityPlus1-server/infinityplus1-server.service ~/.config/systemd/user/
systemctl --user daemon-reload
systemctl --user enable --now infinityplus1-server
loginctl enable-linger "$USER"
```

The last line keeps it running after you log out and starts it with the machine. (Starting with the machine hasn't been tested yet.)

- **Stop it:** `systemctl --user stop infinityplus1-server`, or `./stop-server.sh Back in 5 minutes` to add a message.
- **See the log:** `journalctl --user -u infinityplus1-server -f`.
- **Give commands:** use the web panel, the game's chat or [`admin_inbox`](server-admin.md#your-own-program).
- **After a crash** it starts again by itself.

> **In WSL,** a game on the same PC reaches the server at WSL's own address (`ip -4 addr show eth0` shows it), not at `127.0.0.1`. For players on other PCs, run the Windows server instead.

## Backups

Copy the whole [data folder](server-admin.md#files) and the settings file somewhere else, for example every day and before each update. The settings file is `Plus1_server.ini`, or `server\Plus1_window.ini` for the window.

You can copy while the server runs. Keep several old copies, because a mistake is often only noticed days later. The files that matter most are `accounts.txt` and `bans.txt`: without them, every account is gone and every ban is lifted.

**To restore,** stop the server, put the files back and start it.

## Updates

1. Read the release notes. They say if players have to update too.
2. Back up the data folder.
3. Stop the server: `/shutdown Update, back in 5 minutes`.
4. Run the new setup over the old one, or replace the server's program. Then start it.

Your settings and data are kept. If a player's game is too old or too new for the server, the game tells them which one needs the update.

## Moderation

- **Get help:** give people you trust the [moderator role](server-admin.md#roles). They can then use the commands in the game's chat and the web panel.
- **Start small:** a [mute](server-admin.md#mutes) stops someone flooding the chat without ending their game. A kick comes next, then a ban.
- **Ban accounts first,** then devices. Ban addresses only for a short time, because other people may share them.
- **See who did what:** `/audit`, or the Audit log page.

## Network floods (DDoS)

The server's [own limits](server-admin.md#protection) stop a misbehaving game. **They can't stop a real flood,** which fills your connection before the server sees any of it. Only your host, your provider or a DDoS protection service can do that. If you run a public server:

- choose a host with DDoS protection for UDP game traffic;
- open only the game's port;
- remember that at home, a flood takes down your whole internet connection.

## How big a machine

A small one. The server uses one processor core and very little memory (13 MB with 3000 players), and your upload speed usually runs out first.

| Players | One core of a Ryzen 5 5600G | Upload |
| --- | --- | --- |
| 400 | 15% | 6 Mbit/s |
| 800 | 43% | 11 Mbit/s |
| 1600 | 91% | 22 Mbit/s |

That is about **14 kbit/s per player**. Keep 30% of your upload free for busy moments. At 3000 players this machine was overloaded.

`max_players` is 100 until you raise it. The default 32 lobby rooms hold 384 players; for more, raise `lobby_rooms` too (12 players each).

> Measured on 2026-12-17 with simulated players walking around in the lobby, all on the same PC; parties and missions weren't part of it. To measure your own machine, build the server from source and run `server_load --host <address> --port 29001 --players 400 --seconds 60 --movement new`.
