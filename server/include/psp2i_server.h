/* The PSP2i server as a library: start, service, stop, status, the player list, events.
 *
 * The console program (server/console) wraps it; the Windows server window will too. Portable C99;
 * one thread: call p2s_service() in a loop from the thread that created the server.
 *
 * MIT License (see LICENSE at the repository root).
 */
#ifndef PSP2I_SERVER_H
#define PSP2I_SERVER_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define P2S_PATH_MAX 512

typedef struct {
    uint16_t port;               /* UDP, default 29001 */
    char bind_addr[64];          /* "" = every address */
    char server_name[64];
    int max_players;             /* 1-4000, default 100 */
    int spare_slots;             /* 1-256, default 16: reconnects, and "server full" replies
                                  * (players + spare slots stay within ENet's 4095 peers) */
    int lobby_rooms_max;         /* 0-2000, default 32 (enough for 384 players) */
    int lobby_room_size;         /* 12, the game's own limit */
    int party_rooms_max;         /* Internet party rooms; 0 (default): as many as max_players */
    int party_room_size;         /* 4 */
    int other_rooms_max;         /* rooms of neither kind, default 16 */
    int handshake_ms;            /* a connection must say HELLO within this */
    int timeout_ms;              /* a silent connection is dropped after this */
    int health_s;                /* a health line in the log every this many seconds; 0: none */
    /* Protection (docs/server-admin.md "Protection"); 0 turns a limit off. */
    int ip_max_sessions;         /* connections open at once from one address, default 4 */
    int ip_connects_per_min;     /* new connections from one address in a minute, default 20 */
    int msg_rate, msg_burst;     /* messages a second per session (not the room's traffic), default 50, burst 200 */
    int relay_rate, relay_burst; /* the room's datagrams and streams a second per session, default 2000, burst 4000 */
    int flood_drops;             /* over-limit messages in 10 s that drop the session, default 100 */
    int cooldown_s;              /* a dropped flooder's address is refused this long, default 60 */
    int chat_lines, chat_seconds; /* chat lines per session, default 5 in 5 s; more are dropped quietly */
    int exempt_loopback;         /* 1 (default): this PC's own addresses (127.x) skip the address limits */
    int movement_max_rate;       /* the most movement updates a second each player sends (MOVEMENT), default 10; 0 = the players' own */
    /* Accounts (docs/server-admin.md "Accounts"): P2S_ACCOUNTS_*, off by default. */
    int accounts;                /* off, optional, required */
    int signups;                 /* 1 (default): a login with a new name registers it; 0: only the operator makes accounts */
    int login_fails_ip;          /* wrong passwords from one address before it waits, default 10 (0: no limit) */
    int login_fails_account;     /* wrong passwords for one account before it waits, default 5 (0: no limit) */
    int login_wait_min;          /* that wait and the counting window, minutes, default 15 */
    int signups_per_hour;        /* sign-ups from one address in an hour, default 3 (0: no limit) */
    int login_iterations;        /* PBKDF2 iterations of new passwords, default 100000 (10000-10000000) */
    int plugins;                 /* P2S_PLUGINS_*: the game's .wasm plugins at login, allow (default), refuse or whitelist */
    char data_dir[P2S_PATH_MAX]; /* texts and pictures (see docs/protocol.md) */
    /* The web panel (docs/server-admin.md "Web panel"): off by default; HTTP on TCP, this PC only
     * unless web_bind names a LAN address. */
    int web_panel;               /* 1: on */
    char web_bind[64];           /* default 127.0.0.1 */
    int web_port;                /* TCP, default 29080 */
    char disc[P2S_PATH_MAX];     /* the game's disc image, for "Make game data from disc" ("": none found) */
    /* LAN party mode (docs/server-admin.md "LAN party"): off by default. On: the server also answers
     * games on the home network that look for a server (their server set to "auto"), on UDP
     * discovery_port (0: the game port - 1). */
    int lan;                     /* 1: on */
    uint16_t discovery_port;
} p2s_config;

/* The defaults: port 29001, 100 players, 16 spare slots, 32 lobby rooms of 12, party rooms of 4
 * (as many as players), a health line every 60 s. */
void p2s_config_defaults(p2s_config *c);

/* Read a settings file (key = value lines, # comments) over `c`. 0, or -1 when it cannot be read
 * (`err` says why). Unknown keys are reported in `err` but do not fail. */
int p2s_config_load(p2s_config *c, const char *path, char *err, size_t errcap);

/* The settings file was renamed after the project (psp2i_server.ini -> Plus1_server.ini). With
 * old_path there and new_path not, renames it (every setting kept): 1, or -1 when the rename failed.
 * With both there, leaves the old one as it is: 2. With no old one: 0. `msg` says what happened. */
int p2s_config_rename_old(const char *old_path, const char *new_path, char *msg, size_t cap);

/* A new settings file at path, every key at its default and explained, all commented out (so the
 * defaults stay in force): 0 written, 1 there already (left alone), -1 could not write. */
int p2s_config_write_default(const char *path);

/* Clamp every setting into its range. */
void p2s_config_check(p2s_config *c);

typedef struct p2s_server p2s_server;

/* Start a server (binds the port). NULL on failure, with the reason in `err`. */
p2s_server *p2s_start(const p2s_config *c, char *err, size_t errcap);

/* Run the network for up to `timeout_ms` (0: only what is waiting). Returns the number of
 * network events handled, or -1 on a socket error. */
int p2s_service(p2s_server *s, int timeout_ms);

/* Disconnect everyone (they are told the server is shutting down) and free the server. */
void p2s_stop(p2s_server *s);

/* Logging: every line the server writes (joins, leaves, rooms, refusals). Level 0 info, 1 warning,
 * 2 detail. Default: stderr, levels 0-1. */
typedef void (*p2s_log_fn)(void *ctx, int level, const char *line);
void p2s_set_log(p2s_server *s, p2s_log_fn fn, void *ctx, int max_level);

typedef struct {
    int players, max_players, connections;
    int rooms[3];                /* lobby, party, other */
    uint64_t started_ms, now_ms;
    /* Counters since the start. */
    uint64_t msgs_in, msgs_out, relayed_dgrams;
    uint64_t dropped_bad;        /* malformed, short, oversized, unknown */
    uint64_t dropped_spoof;      /* claimed another player's address */
    uint64_t dropped_scope;      /* addressed outside the sender's room */
    uint64_t dropped_early;      /* sent before the handshake */
    uint64_t refused;
    uint64_t bytes_in, bytes_out; /* UDP payload bytes, ENet's headers included */
    double cpu_s;                /* the process's CPU time (user + kernel), seconds */
    uint64_t mem_bytes;          /* the process's memory (working set / resident) */
    uint64_t mail_sent;          /* mails delivered or held, one per recipient */
    uint64_t mail_dropped;       /* over a sender's limit, or a held mail pushed out */
    /* Protection. */
    uint64_t refused_limit;      /* connections refused: too many from one address, or a cool-down */
    uint64_t limited;            /* messages dropped over a session's rate limit */
    uint64_t flood_kicks;        /* sessions dropped for flooding */
    uint64_t cooldowns;          /* addresses paused after a flood */
    uint64_t chat_dropped;       /* chat lines over the chat limit */
    /* Accounts. */
    uint64_t logins, login_fails;   /* logins with an account; wrong passwords */
    uint64_t login_limited;      /* logins refused by the wrong-password or sign-up limits */
    uint64_t signups;            /* accounts made by players (sign-ups) */
    uint64_t mute_dropped;       /* chat lines and mails of muted players dropped */
    uint64_t lan_answers;        /* LAN party: answers sent to games looking for a server */
    int lan_port;                /* LAN party: the discovery port answering; 0: off (or it could not open) */
} p2s_status;

void p2s_get_status(p2s_server *s, p2s_status *out);

typedef struct {
    uint32_t session;            /* this connection's number */
    uint32_t user;               /* user number */
    char online_id[17];
    char name[33];               /* the name the client asked for */
    uint8_t mac[6];
    uint8_t device[16];          /* the client's install id */
    char ip[64];                 /* address:port the server sees */
    char local_ip[16];           /* the address the client reports */
    uint32_t ping_ms;
    uint64_t online_ms;
    uint32_t room;               /* 0: none */
    int room_class;              /* PO_CLASS_*, -1: none */
    char device_hex[33];         /* `device` as 32 hex digits (what a device ban names) */
    char account[17];            /* the account logged in, "" for a guest */
    int role;                    /* P2S_ROLE_* (a guest: player) */
    int muted;                   /* 1: muted now (chat and Simple Mail dropped) */
    uint64_t muted_until_ms;     /* its end, 0: until unmuted */
} p2s_player;

/* The players with a finished handshake; returns how many (up to `max` written). */
int p2s_players(p2s_server *s, p2s_player *out, int max);

/* Events, for the console and the window (in addition to the log). */
enum {
    P2S_EV_JOIN = 1, P2S_EV_LEAVE, P2S_EV_REFUSED, P2S_EV_ROOM_OPEN, P2S_EV_ROOM_CLOSE,
    P2S_EV_CONTENT,
    P2S_EV_ADMIN                 /* an admin operation (text: what, as in the audit log): bans, kicks, ... */
};
typedef struct {
    int type;
    uint32_t session, user, room;
    int code;                    /* refusal code, room class, ... */
    const char *text;            /* a short description */
} p2s_event;
typedef void (*p2s_event_fn)(void *ctx, const p2s_event *ev);
void p2s_set_event(p2s_server *s, p2s_event_fn fn, void *ctx);

/* ---- Administration (docs/server-admin.md) -------------------------------------------------
 *
 * One set of operations for the console, the server window and anything later (a web panel).
 * Each takes `by`, who asks ("console", "window", later an account name), and writes one entry
 * in the audit log (data folder, audit.log), success or not. `out` (may be NULL) gets one line
 * for the admin: what was done, or why not. They return 0 when done, -1 when not. */

/* Disconnect a player; they see "You were removed from the server: <reason>". */
int p2s_kick(p2s_server *s, const char *by, uint32_t session, const char *reason, char *out, size_t cap);

enum { P2S_BAN_DEVICE = 1, P2S_BAN_IP = 2, P2S_BAN_ACCOUNT = 3 };

typedef struct {
    uint32_t id;                 /* the ban's number (unban uses it) */
    int kind;                    /* P2S_BAN_* */
    char target[64];             /* device: its id, 32 hex digits; IP: a.b.c.d or a.b.c.d/bits */
    char name[33];               /* the player's name, when banned from the player list; else "" */
    uint64_t created_ms;
    uint64_t expires_ms;         /* 0: permanent */
    char by[32];
    char reason[128];
} p2s_ban_entry;

/* Ban a device (its id, 32 hex digits, as the player list shows it) or an IP address (a.b.c.d,
 * or a.b.c.d/bits for a whole network) for `seconds` (0: for good), with a reason the player
 * sees. Players online that it covers are disconnected at once. Bans are kept in the data
 * folder (bans.txt) across restarts. */
int p2s_ban(p2s_server *s, const char *by, int kind, const char *target, uint32_t seconds, const char *reason,
            char *out, size_t cap);
/* Ban the player in `session`: their device (P2S_BAN_DEVICE) or their IP address (P2S_BAN_IP). */
int p2s_ban_player(p2s_server *s, const char *by, uint32_t session, int kind, uint32_t seconds, const char *reason,
                   char *out, size_t cap);
/* Lift a ban by its number. */
int p2s_unban(p2s_server *s, const char *by, uint32_t ban_id, char *out, size_t cap);
/* The bans in force, oldest first; returns how many (up to `max` written). */
int p2s_bans(p2s_server *s, p2s_ban_entry *out, int max);

/* Announcements: a line every player online sees at the top of the screen, in a colour. */
#define P2S_ANNOUNCE_MAX 127     /* bytes, after the conversion to the game's ASCII */
/* Send one: `text` UTF-8, `rgb` 0xRRGGBB. */
int p2s_announce(p2s_server *s, const char *by, const char *text, uint32_t rgb, char *out, size_t cap);
/* Exactly what players will see (the game's font is ASCII: accents dropped, other characters
 * '?', one line) and for how long. Returns the length in bytes (more than P2S_ANNOUNCE_MAX:
 * too long, p2s_announce refuses it); `ascii` gets it (cut to fit `cap`), *ms the time on screen. */
int p2s_announce_preview(const char *text, char *ascii, size_t cap, uint32_t *ms);
/* A colour by name (white yellow orange red pink purple blue cyan green grey) or #RRGGBB.
 * 0, or -1 when not understood. P2S_ANNOUNCE_COLOUR is the default (yellow). */
#define P2S_ANNOUNCE_COLOUR 0xFFD040u
int p2s_colour(const char *text, uint32_t *rgb);

/* Read the settings files again now: the texts (otherwise checked every second) and bans.txt. */
int p2s_reload(p2s_server *s, const char *by, char *out, size_t cap);
/* Check the content folder now (texts, pictures) instead of at the next second; no audit entry. */
void p2s_reload_content(p2s_server *s);

/* Ask the program that runs the server to stop it (it watches p2s_stop_requested()). */
int p2s_request_stop(p2s_server *s, const char *by, const char *reason, char *out, size_t cap);
int p2s_stop_requested(p2s_server *s);

/* The audit log, newest first: up to `max` entries whose line contains `filter` (any case;
 * NULL or "": all). Returns how many were written. */
typedef struct {
    uint64_t ms;                 /* when (ms since 1970) */
    char by[32];
    char action[16];             /* kick, ban, unban, announce, reload, shutdown, ... */
    char target[96];
    int ok;                      /* 1 done, 0 not */
    char detail[200];            /* the reason, the text, or why not */
} p2s_audit_entry;
int p2s_audit(p2s_server *s, const char *filter, p2s_audit_entry *out, int max);

/* The console's command line (the console program's stdin, the window's command line): one
 * command, with or without a leading '/'. `/help` lists them. The answer, one or more lines,
 * goes in `out`. 0, or 1 when the command failed or was not understood. */
int p2s_command(p2s_server *s, const char *by, const char *line, char *out, size_t cap);

/* ---- Rates (docs/server-admin.md "Rates") -------------------------------------------------
 *
 * Five multipliers every player gets: 1 is the game as made, 0-100, kept to 0.001. A change is
 * live for every player online at once; rates.txt (data folder) keeps them only when saved, and
 * the server starts with what it holds. */
enum { P2S_RATE_EXP, P2S_RATE_DROP, P2S_RATE_RARE, P2S_RATE_MESETA, P2S_RATE_TYPE, P2S_RATES };
#define P2S_RATE_MAX 100.0
typedef struct { double v[P2S_RATES]; } p2s_rates;
const char *p2s_rate_name(int which);    /* rates.txt's key: experience, drop, rare, meseta, type_points */
const char *p2s_rate_label(int which);   /* for people: experience, drop rate, rare drops, meseta, type points */
int p2s_rate_which(const char *name);    /* a key or a short name (exp, tp, ...): P2S_RATE_*, or -1 */
/* "2", "1.5", "x2", "2x", "150%": 0, or -1 when not a number from 0 to 100. */
int p2s_rate_parse(const char *text, double *out);
/* The live rates and the saved ones (either may be NULL). */
void p2s_rates_get(p2s_server *s, p2s_rates *live, p2s_rates *saved);
/* Make `r` live for everyone (not saved). */
int p2s_rates_set(p2s_server *s, const char *by, const p2s_rates *r, char *out, size_t cap);
/* Save the live rates in rates.txt: the server starts with them. */
int p2s_rates_save(p2s_server *s, const char *by, char *out, size_t cap);
/* Back to the saved rates (rates.txt read again; none: all 1), live for everyone. */
int p2s_rates_revert(p2s_server *s, const char *by, char *out, size_t cap);

/* ---- Protection limits, live (docs/server-admin.md "Protection") -------------------------
 *
 * The limits of p2s_config, changed while the server runs: connected players pick the new
 * rates up at once. 0 turns a limit off. Values are clamped as p2s_config_check does. Not saved
 * by the server: the settings file is the owner's. */
typedef struct {
    int ip_max_sessions, ip_connects_per_min;
    int msg_rate, msg_burst, relay_rate, relay_burst;
    int flood_drops, cooldown_s;
    int chat_lines, chat_seconds;
    int exempt_loopback;         /* 1: this PC's own addresses skip the address limits */
} p2s_protect;
void p2s_protect_get(p2s_server *s, p2s_protect *out);
/* 0, or -1 (`out` says why); one audit entry. */
int p2s_protect_set(p2s_server *s, const char *by, const p2s_protect *p, char *out, size_t cap);

/* ---- Plugins (docs/server-admin.md "Plugins") ----------------------------------------------
 * The game reports its .wasm plugins at login (name, version, SHA-256 of the file). `plugins =`
 * allow lets every game in; refuse turns away a game with any plugin; whitelist lets in only
 * plugins whose hash is in plugins_whitelist.txt (data folder). Cosmetic mods (texture packs,
 * models, voices) are not plugins and are never reported. A modified game can lie: this stops
 * casual use, not a determined cheater. Changes are audited. */
enum { P2S_PLUGINS_ALLOW, P2S_PLUGINS_REFUSE, P2S_PLUGINS_WHITELIST };
const char *p2s_plugins_mode_name(int mode);     /* allow, refuse, whitelist */
int p2s_plugins_mode_parse(const char *name);    /* P2S_PLUGINS_*, or -1 */
typedef struct {
    char sha256[65];             /* hex, lower case */
    char name[32];               /* the plugin's name (and version) as reported, or as the admin typed it */
    char by[32];                 /* who added it (whitelist), or the last player who had it (seen) */
    uint64_t when_ms;            /* added (whitelist), or last seen (seen) */
    int allowed;                 /* seen: on the whitelist */
    int refused;                 /* seen: a game with it was refused last time */
} p2s_plugin_entry;
int p2s_plugins_get(p2s_server *s);              /* the live setting, P2S_PLUGINS_* */
/* Change the setting live (until a restart: Plus1_server.ini's plugins = keeps it). */
int p2s_plugins_set(p2s_server *s, const char *by, int mode, char *out, size_t cap);
int p2s_plugins_whitelist(p2s_server *s, p2s_plugin_entry *out, int max);   /* how many in all */
/* The plugins seen at logins since the start, newest first (at most 64 kept). */
int p2s_plugins_seen(p2s_server *s, p2s_plugin_entry *out, int max);
/* Add a hash (64 hex digits) to the whitelist, with a name for people; saved at once. */
int p2s_plugin_allow(p2s_server *s, const char *by, const char *sha256_hex, const char *name, char *out, size_t cap);
/* Take an entry off: its hash, or its name when only one entry has it. */
int p2s_plugin_remove(p2s_server *s, const char *by, const char *hash_or_name, char *out, size_t cap);

/* ---- Accounts (docs/server-admin.md "Accounts") --------------------------------------------
 *
 * Off by default. Kept in the data folder (accounts.txt): a name, a role, when made and last
 * seen, the last address, and a salted slow hash of the password (never the password). Every
 * operation writes an audit entry. The operator's own program (a website) uses the data
 * folder's admin_inbox (docs/server-admin.md). Roles: a moderator may list players, kick, ban,
 * unban, announce and read the audit log; an admin every command but /shutdown, /reload and
 * the accounts settings, and makes and unmakes moderators; only the operator (console, window,
 * program) makes admins. */
enum { P2S_ACCOUNTS_OFF, P2S_ACCOUNTS_OPTIONAL, P2S_ACCOUNTS_REQUIRED };
enum { P2S_ROLE_PLAYER, P2S_ROLE_MODERATOR, P2S_ROLE_ADMIN, P2S_ROLE_OPERATOR };
const char *p2s_role_name(int role);             /* player, moderator, admin, operator */
int p2s_role_parse(const char *name);            /* P2S_ROLE_*, or -1 (mod and op count) */

typedef struct {
    char name[17];               /* as registered */
    int role;                    /* P2S_ROLE_PLAYER .. P2S_ROLE_ADMIN */
    uint64_t created_ms, seen_ms; /* ms since 1970; seen 0: never logged in */
    char last_ip[48];            /* the address of the last login, "" none */
    int online;                  /* 1: logged in now */
    uint32_t session;            /* its session when online */
    uint32_t ban_id;             /* a ban in force on it, 0 none */
    uint64_t ban_expires_ms;     /* that ban's end (0: permanent) */
} p2s_account;
/* The accounts whose name contains `filter` (any case; NULL or "": all), by name; returns how
 * many match (up to `max` written). */
int p2s_accounts(p2s_server *s, const char *filter, p2s_account *out, int max);
/* Make an account (a name 3-16 of A-Z a-z 0-9 - _; a password of 6-63 printable characters). */
int p2s_account_create(p2s_server *s, const char *by, const char *name, const char *password, int role, char *out, size_t cap);
/* Remove one: its bans go too; if online, it is disconnected. */
int p2s_account_remove(p2s_server *s, const char *by, const char *name, char *out, size_t cap);
int p2s_account_password(p2s_server *s, const char *by, const char *name, const char *password, char *out, size_t cap);
/* A new name (online: disconnected, to log in with the new one). */
int p2s_account_rename(p2s_server *s, const char *by, const char *name, const char *new_name, char *out, size_t cap);
int p2s_account_role(p2s_server *s, const char *by, const char *name, int role, char *out, size_t cap);
/* Ban an account by name (any PC, any address) for `seconds` (0: for good). */
int p2s_ban_account(p2s_server *s, const char *by, const char *name, uint32_t seconds, const char *reason, char *out, size_t cap);

typedef struct {
    int mode;                    /* P2S_ACCOUNTS_* */
    int signups;
    int login_fails_ip, login_fails_account, login_wait_min, signups_per_hour;
} p2s_account_settings;
void p2s_accounts_settings(p2s_server *s, p2s_account_settings *out);
/* Live for the next logins (players online stay as they are). Not saved: the settings file is
 * the owner's. */
int p2s_accounts_configure(p2s_server *s, const char *by, const p2s_account_settings *in, char *out, size_t cap);

/* A command line with a role's rights (the console's p2s_command is the operator's). */
int p2s_command_as(p2s_server *s, const char *by, int role, const char *line, char *out, size_t cap);

/* ---- The item spawner (docs/server-admin.md "Dropping an item") --------------------------
 *
 * Drop an item at the feet of the player in `session`, made by their game's own drop code. The
 * player must be in a party's mission. The game's answer (dropped, or why not) comes a moment
 * later: in the log, the audit log (action "drop") and a P2S_EV_ADMIN event; for a command typed
 * in the game, on that admin's screen too. 0 when asked, -1 when not (`out` says why). */
int p2s_drop(p2s_server *s, const char *by, uint32_t session, uint32_t item_code, char *out, size_t cap);
/* An item code: 8 hex digits, the item's 4 bytes in order ("0x" allowed). 0, or -1. */
int p2s_item_code_parse(const char *text, uint32_t *code);
void p2s_item_code_text(uint32_t code, char out[9]);
/* The item names, from items.txt in the data folder (made from the game's disc: docs/server-admin.md
 * "The game's data"); none without it. */
typedef struct {
    uint32_t code;
    int visiphone;               /* a Visiphone password item */
    char category[16];           /* Weapon, Item, Technique, ... */
    char name[48];               /* the game's English name */
} p2s_item;
/* The items whose name, category or code contains `filter` (any case; "visiphone" too; NULL or "":
 * all), by code; returns how many match (up to `max` written). */
int p2s_items(p2s_server *s, const char *filter, p2s_item *out, int max);
const char *p2s_item_name(p2s_server *s, uint32_t code);   /* NULL: not known */

/* ---- Drop tables (docs/server-admin.md "Drop tables") ------------------------------------
 *
 * The game's own tables, from the owner's disc (droptables_game.bin in the data folder); changes
 * are live for every player at once and kept only when saved (droptables.txt). */
typedef struct {
    int index;                   /* the table's number (the game's file number) */
    char label[200];             /* "Seabed Plant / Il Cabo Base (Endrum Remnants, Seabed Echoes), levels 1-99, Hunter" */
    char area[160];              /* the area part ("Area set 4" without areas.txt) */
    char slot[48];               /* the rest: "levels 1-99, Hunter" */
    char missions[600];          /* every mission of the area's set ("": not known) */
    int enemies, area_items, objects;   /* rows of each kind */
    int changed;                 /* rows changed (live) */
} p2s_droptable;
/* All tables (up to `max` written); returns how many there are (0: no droptables_game.bin). */
int p2s_droptables(p2s_server *s, p2s_droptable *out, int max);
void p2s_droptable_label(p2s_server *s, int index, char *out, size_t cap);
enum { P2S_DT_OWN = 1, P2S_DT_ENEMY, P2S_DT_AREA, P2S_DT_OBJECT };
typedef struct {
    int row;                     /* an enemy's type, or the place in the list */
    int changed;                 /* differs from the game's (live) */
    char name[32];               /* the enemy's name ("" for area and object rows) */
    char what[400];              /* in words, every item by name */
    char line[600];              /* the row as /droptable set ... row <values> and droptables.txt take it */
} p2s_droprow;
/* The rows of one kind (P2S_DT_*) of a table, live; returns how many (-1: no such table). */
int p2s_droptable_rows(p2s_server *s, int table, int kind, p2s_droprow *out, int max);
/* Change rows: the words of /droptable set ("12 enemy 146 kinds 5000 5000 13000"). Live at once. */
int p2s_droptable_set(p2s_server *s, const char *by, const char *spec, char *out, size_t cap);
int p2s_droptable_reset(p2s_server *s, const char *by, const char *tables, char *out, size_t cap);
int p2s_droptables_save(p2s_server *s, const char *by, char *out, size_t cap);
int p2s_droptables_revert(p2s_server *s, const char *by, char *out, size_t cap);

/* The web panel's address when it listens ("http://127.0.0.1:29080/"; on every address: this PC's
 * own), 0; -1 when it is off or could not listen (the log says why). */
int p2s_web_url(p2s_server *s, char *out, size_t cap);

/* ---- Make game data from disc (docs/server-admin.md "The game's data") ----------------------
 * items.txt, droptables_game.bin, enemies.txt and areas.txt in the data folder, made from the
 * game's disc image (p2s_config.disc), then read again: the Item spawner and Drop tables have
 * them at once. droptables.txt (the saved changes) and the live changes are never touched.
 * p2s_gamedata_have: how many of the four are there (0-4). p2s_gamedata_make: 1 started (a worker
 * thread reads the disc; the server moves the files in and reads them when it is done, and logs
 * "Game data: done"), 2 some are
 * there and overwrite is 0 (out asks), -1 not started (out says why); one audit entry when done.
 * p2s_gamedata_state: 1 while a make runs; *seq counts finished makes, out the last result. */
int p2s_gamedata_have(p2s_server *s);
int p2s_gamedata_make(p2s_server *s, const char *by, int overwrite, char *out, size_t cap);
int p2s_gamedata_state(p2s_server *s, uint32_t *seq, char *out, size_t cap);

/* Milliseconds since 1970 (the server's clock). */
uint64_t p2s_now_ms(void);

#ifdef __cplusplus
}
#endif

#endif
