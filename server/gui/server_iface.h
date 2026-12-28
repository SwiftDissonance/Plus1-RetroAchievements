/* The server behind "InfinityPlus1 Server.exe": what the window needs from a server, and nothing else.
 *
 * server_psp2i.c answers them with the PSP2i server (server/include/psp2i_server.h); what that
 * server cannot do yet, srvw_has() says, and the window says "not yet". Strings are UTF-8 unless they are paths (wide, for Windows).
 *
 * Threads: srvw_run() runs on the window's server thread and returns when *quit becomes
 * nonzero. Every other function may be called from the window's own thread while it runs (the
 * server side makes that safe), and must answer quickly. */
#ifndef PSP2I_SERVER_IFACE_H
#define PSP2I_SERVER_IFACE_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

#define SRVW_NAME_CHARS 32        /* the server's name, characters, as the window lets you type it */
#define SRVW_TEXT_MAX   16384     /* a player text (Notices, Terms of Use), bytes: the game shows this much */

/* what this server can do; srvw_has() says which */
enum {
    SRVW_KICK,                    /* Players: Kick */
    SRVW_TEXTS,                   /* Player texts (srvw_text_file) */
    SRVW_SCREENS,                 /* the lobby screens' folder (srvw_screens_dir) */
    SRVW_BANS,                    /* bans by device and address */
    SRVW_RATES,                   /* experience, drop, rare drop, meseta and type point rates */
    SRVW_ANNOUNCE,                /* messages to every player */
    SRVW_SPAWN,                   /* the item spawner */
    SRVW_DROPS,                   /* drop tables */
    SRVW_ACCOUNTS,                /* accounts */
    SRVW_AUDIT,                   /* the audit log */
    SRVW_LAN,                     /* LAN party mode: games on the home network find the server */
    SRVW_PACKET_LIMIT,            /* a per-player packet rate limit online */
    SRVW_PROTECT,                 /* flood and spam protection limits, live */
    SRVW_FEATURES
};

/* how the window starts the server */
typedef struct {
    int online;                   /* 0: LAN party (games on the home network find it), 1: online */
    char name[SRVW_NAME_CHARS * 4 + 1];
    int game_port, discovery_port;
    int player_limit;
    int packet_limit;             /* online: packets per second per player */
    char bind_addr[256];          /* "" = every address of this PC */
    struct srvw_protect_s *protect;   /* the protection limits to start with, or NULL: the defaults */
    struct srvw_acct_settings_s *accounts;  /* the accounts settings to start with, or NULL: the defaults (off) */
    int plugins;                  /* the plugin setting: 0 allow, 1 refuse, 2 whitelist (docs/server-admin.md "Plugins") */
    int web_panel;                /* 1: the web panel on (docs/server-admin.md "Web panel") */
    char web_bind[64];            /* its address ("": 127.0.0.1) */
    int web_port;                 /* TCP */
    void (*log)(const char *line);    /* one log line, no newline; called from any thread */
    void (*up)(void);                 /* called once, on the server thread, when it is up */
} srvw_config;

/* the defaults and limits of this server, for a new window's settings */
typedef struct {
    int game_port, discovery_port;
    int player_limit, player_limit_max;
    int packet_limit;
} srvw_defaults_t;

typedef struct {
    int online;
    char name[SRVW_NAME_CHARS * 4 + 1];
    int players, player_limit;
    uint64_t up_seconds;
    double tick_rate, cpu_percent, memory_mb;   /* 0: not known */
    uint64_t refused_limit, limited, flood_kicks;  /* protection counters (connections refused, messages over a limit, flooders dropped) */
    uint64_t cooldowns, chat_dropped;   /* addresses paused after a flood, chat lines dropped (limited counts only messages) */
    char web_url[96];             /* the web panel's address while it listens, else "" */
    int gamedata_busy;            /* Make game data from disc: 1 while it runs */
    uint32_t gamedata_seq;        /* makes finished; gamedata_msg the last one's result */
    char gamedata_msg[600];
} srvw_status_t;

typedef struct {
    uint64_t session;             /* the server's number for this connection (Kick uses it) */
    char name[64];                /* the character's name */
    char addr[64], local_addr[64];    /* as the server sees it; the player's own (LAN), or "" */
    int ping;                     /* ms; -1: not known */
    uint64_t connected_seconds;         /* how long connected */
    char where[64];               /* lobby, party or mission, or "" */
    char account[17];             /* the account logged in, "" a guest (or accounts are off) */
    int role;                     /* 0 player, 1 moderator, 2 admin */
    int muted;                    /* 1: muted (chat and Simple Mail dropped; /mute, the Mute button) */
} srvw_player_t;

const wchar_t *srvw_backend(void);                  /* what is behind the window, for its title line */
int  srvw_has(int feature);                         /* 1 if this server offers it */
void srvw_defaults(srvw_defaults_t *out);
/* the window's folder (its settings, a crash report): made if missing. 0, or -1 */
int  srvw_data_dir(wchar_t *out, size_t cap);
/* the server's own data folder (the player texts, bans, the audit log), inside the window's:
 * made if missing. 0, or -1 */
int  srvw_server_dir(wchar_t *out, size_t cap);

/* runs the server until *quit or a /shutdown from outside the window: 0 when it stopped as asked, nonzero when it could not start
 * (srvw_config.log has said why) */
int  srvw_run(const srvw_config *c, volatile int *quit);

/* while it runs: 0, or -1 (not running) */
int  srvw_status(srvw_status_t *out);
int  srvw_players(srvw_player_t *out, int max);     /* how many, at most max */
/* the console's command line; the answer (lines) in out. 0, or nonzero for an error */
int  srvw_command(const char *line, char *out, size_t cap);
/* disconnect a player; they may come back. 0, or nonzero with why in out */
int  srvw_kick(uint64_t session, const char *reason, char *out, size_t cap);

/* ---- administration (srvw_has: SRVW_BANS, SRVW_ANNOUNCE, SRVW_AUDIT); while it runs ---- */

/* a number that changes after every admin operation (a ban, an unban, a ban that ended, an
 * announcement, a reload, ...): the window reads the bans and the audit log again when it does */
uint32_t srvw_admin_changes(void);

enum { SRVW_BAN_DEVICE = 1, SRVW_BAN_IP = 2, SRVW_BAN_ACCOUNT = 3 };
typedef struct {
    uint32_t id;                  /* unban uses it */
    int kind;                     /* SRVW_BAN_* */
    char target[64];              /* device: its id (32 hex digits); IP: a.b.c.d or a.b.c.d/bits */
    char name[33];                /* the player's name when banned from the player list, or "" */
    uint64_t created_ms, expires_ms;  /* ms since 1970; expires 0: permanent */
    char by[32];
    char reason[128];
} srvw_ban_t;
#define SRVW_BANS_MAX 2000        /* the most srvw_bans() lists */
/* the bans in force, oldest first: how many (at most max), or -1 when the server is not running */
int  srvw_bans(srvw_ban_t *out, int max);
/* ban the player in a session (SRVW_BAN_DEVICE: their PC, SRVW_BAN_IP: their address), or a
 * device id or address typed in; seconds 0: for good. They are disconnected at once. 0, or
 * nonzero; out says what was done or why not */
int  srvw_ban_player(uint64_t session, int kind, uint32_t seconds, const char *reason, char *out, size_t cap);
int  srvw_ban(int kind, const char *target, uint32_t seconds, const char *reason, char *out, size_t cap);
int  srvw_unban(uint32_t id, char *out, size_t cap);

#define SRVW_ANNOUNCE_MAX 127     /* bytes, as players see it */
#define SRVW_ANNOUNCE_COLOUR 0xFFD040u    /* the default (yellow) */
/* exactly what players will see (any thread, running or not): the game's ASCII, one line;
 * returns its length in bytes (over SRVW_ANNOUNCE_MAX: too long), *ms the time on screen */
int  srvw_announce_preview(const char *text, char *ascii, size_t cap, uint32_t *ms);
/* a colour's name (white yellow orange red pink purple blue cyan green grey) or #RRGGBB: 0, or -1 */
int  srvw_colour(const char *text, uint32_t *rgb);
/* send an announcement to every player online. 0, or nonzero; out says what was sent or why not */
int  srvw_announce(const char *text, uint32_t rgb, char *out, size_t cap);

typedef struct {
    uint64_t ms;                  /* when (ms since 1970) */
    char by[32];                  /* console, window, server (a ban that ended) */
    char action[16];              /* kick, ban, unban, announce, reload, shutdown, ban ended, ... */
    char target[96];
    int ok;
    char detail[200];             /* the reason, the text, or why it failed */
} srvw_audit_t;
#define SRVW_AUDIT_MAX 1000       /* the most srvw_audit() lists */
/* the latest audit entries, newest first, whose line contains filter (any case; "" all): how
 * many (at most max), or -1 when the server is not running */
int  srvw_audit(const char *filter, srvw_audit_t *out, int max);

/* ---- the item names (srvw_has: SRVW_SPAWN; items.txt in the server's data folder) ---- */
typedef struct {
    uint32_t code;
    int visiphone;
    char category[16];
    char name[48];
} srvw_item_t;
#define SRVW_ITEMS_MAX 4000
/* the items whose name, category or code contains filter: how many match (at most max written),
 * or -1 when the server is not running */
int  srvw_items(const char *filter, srvw_item_t *out, int max, int *total);

/* ---- drop tables (srvw_has: SRVW_DROPS; droptables_game.bin in the server's data folder) ---- */
typedef struct {
    int index, changed;
    char label[200];      /* area, slot */
    char area[160];       /* "Seabed Plant / Il Cabo Base (Endrum Remnants, Seabed Echoes)" */
    char slot[48];        /* "levels 1-99, Hunter" */
    char missions[600];   /* every mission of the area ("": not known) */
} srvw_table_t;
typedef struct { int row, changed; char name[32]; char what[400]; char line[600]; } srvw_droprow_t;
#define SRVW_TABLES_MAX 1024
#define SRVW_DROPROWS_MAX 512
int  srvw_droptables(srvw_table_t *out, int max);                         /* how many, -1: not running */
int  srvw_droptable_rows(int table, int kind, srvw_droprow_t *out, int max);   /* kind 1 own, 2 enemy, 3 area, 4 object */

/* ---- rates (srvw_has: SRVW_RATES) ---- */

/* experience, drop rate, rare drops, meseta, type points; 1 is the game as made, 0-100 */
#define SRVW_RATE_COUNT 5
#define SRVW_RATE_MAX 100.0
typedef struct { double v[SRVW_RATE_COUNT]; } srvw_rates_t;
const char *srvw_rate_label(int which);             /* "experience", "drop rate", ... */
/* "2", "1.5", "x2", "150%": 0, or -1 when not a rate (any thread, running or not) */
int  srvw_rate_parse(const char *text, double *out);
/* the live rates and the saved ones (rates.txt): 0, or -1 when the server is not running */
int  srvw_rates(srvw_rates_t *live, srvw_rates_t *saved);
/* make them live for every player (not saved) / save the live ones / back to the saved ones.
 * 0, or nonzero; out says what was done or why not */
int  srvw_rates_set(const srvw_rates_t *r, char *out, size_t cap);
int  srvw_rates_save(char *out, size_t cap);
int  srvw_rates_revert(char *out, size_t cap);

/* ---- protection (srvw_has: SRVW_PROTECT) ---- */

/* the limits, in the settings file's order and names (the console server's Plus1_server.ini keys); 0 = off */
enum { SRVW_PROT_IP_SESSIONS, SRVW_PROT_IP_CONNECTS, SRVW_PROT_MSG_RATE, SRVW_PROT_MSG_BURST, SRVW_PROT_RELAY_RATE,
       SRVW_PROT_RELAY_BURST, SRVW_PROT_FLOOD_DROPS, SRVW_PROT_COOLDOWN, SRVW_PROT_CHAT_LINES, SRVW_PROT_CHAT_SECONDS,
       SRVW_PROT_NUMS,               /* the limits above are numbers; this is a yes/no: */
       SRVW_PROT_LOOPBACK = SRVW_PROT_NUMS,   /* 1: this PC's own copies (127.x) skip the address limits */
       SRVW_PROT_COUNT };
typedef struct srvw_protect_s { int v[SRVW_PROT_COUNT]; } srvw_protect_t;
const char *srvw_protect_key(int which);            /* "ip_sessions", ... (any thread, running or not) */
void srvw_protect_defaults(srvw_protect_t *out);    /* the server's own defaults */
void srvw_protect_clamp(srvw_protect_t *p);         /* into the ranges the server keeps */
/* the live limits: 0, or -1 when the server is not running */
int  srvw_protect(srvw_protect_t *live);
/* make them live (clamped) for every player; not saved. 0, or nonzero; out says what was done or why */
int  srvw_protect_set(const srvw_protect_t *p, char *out, size_t cap);


/* ---- accounts (srvw_has: SRVW_ACCOUNTS; docs/server-admin.md "Accounts") ---- */

enum { SRVW_ROLE_PLAYER, SRVW_ROLE_MODERATOR, SRVW_ROLE_ADMIN };
enum { SRVW_ACCOUNTS_OFF, SRVW_ACCOUNTS_OPTIONAL, SRVW_ACCOUNTS_REQUIRED };
typedef struct srvw_acct_settings_s {
    int mode;                     /* SRVW_ACCOUNTS_* */
    int signups;                  /* 1: a login with a new name makes the account */
    int fails_ip, fails_account;  /* wrong passwords before a wait, per address and per account (0: no limit) */
    int wait_min;                 /* that wait, minutes */
    int signups_hour;             /* sign-ups per address an hour (0: no limit) */
} srvw_acct_settings_t;
void srvw_acct_defaults(srvw_acct_settings_t *out);
void srvw_acct_clamp(srvw_acct_settings_t *s);
/* the live settings: 0, or -1 when the server is not running */
int  srvw_acct_settings(srvw_acct_settings_t *live);
/* make them live for the next logins (not saved). 0, or nonzero; out says what was done or why not */
int  srvw_acct_configure(const srvw_acct_settings_t *s, char *out, size_t cap);

typedef struct {
    char name[17];
    int role;                     /* SRVW_ROLE_* */
    uint64_t created_ms, seen_ms; /* seen 0: never */
    char last_ip[48];
    int online;
    uint32_t ban_id;              /* a ban in force, 0 none */
    uint64_t ban_expires_ms;      /* 0: permanent */
} srvw_account_t;
#define SRVW_ACCOUNTS_MAX 5000    /* the most srvw_accounts() lists */
/* the accounts whose name contains filter, by name: how many match (at most max written), or -1
 * when the server is not running */
int  srvw_accounts(const char *filter, srvw_account_t *out, int max, int *total);
enum { SRVW_ACCT_CREATE, SRVW_ACCT_REMOVE, SRVW_ACCT_PASSWORD, SRVW_ACCT_ROLE, SRVW_ACCT_BAN, SRVW_ACCT_RENAME };
/* one account operation: create (arg the password, role), remove, password (arg), role (role),
 * ban (seconds, arg the reason), rename (arg the new name). 0, or nonzero; out says what or why */
int  srvw_account_op(int op, const char *name, const char *arg, int role, uint32_t seconds, char *out, size_t cap);

/* the file of a player text the server sends (0: Notices, 1: Terms of Use): the window edits it
 * and the server reads it. 0, or -1 when this server has none */
int  srvw_text_file(int which, wchar_t *out, size_t cap);
/* the lobby screens' pictures folder (left\ and right\ inside: one screen's pictures each).
 * 0, or -1 */
int  srvw_screens_dir(wchar_t *out, size_t cap);

#endif /* PSP2I_SERVER_IFACE_H */
