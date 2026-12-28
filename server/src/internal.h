/* The server's own structures, shared by its source files. Not an API.
 *
 * Scale: every table is sized from the settings at start (nothing tied to a small fixed number),
 * and every per-packet path costs O(room or group size): rooms, MACs, user numbers and online ids
 * are found through hash indexes, and an ad hoc group keeps its own member list.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef P2S_INTERNAL_H
#define P2S_INTERNAL_H

#include "psp2i_server.h"
#include "../../net/proto.h"
#include "../../net/crypto.h"

#include <enet/enet.h>

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define P2S_PLAYERS_MAX 4000  /* max_players */
#define P2S_SPARE_MAX   256   /* spare_slots */
#define P2S_PEERS_MAX   4095  /* ENet's peer ids: players + spare slots */
#define P2S_LOBBY_MAX   2000  /* lobby_rooms */

/* ---- A hash index: u64 key -> pointer, open addressing, linear probing, backward-shift
 * deletion. Sized once for a known number of entries (never more than half full). A key may
 * appear more than once (idx_next walks them); callers that need unique keys check first. ---- */
typedef struct {
    uint64_t key;
    void *val; /* NULL: empty */
} idx_slot;

typedef struct {
    idx_slot *slot;
    uint32_t mask;
    uint32_t n;
} idx;

int   idx_init(idx *m, uint32_t entries);
void  idx_free(idx *m);
int   idx_put(idx *m, uint64_t key, void *val);   /* -1 when full (a sizing bug) */
void  idx_del(idx *m, uint64_t key, const void *val);
void *idx_get(const idx *m, uint64_t key);
/* The values stored under `key`, one per call; *it starts at 0. NULL when there are no more. */
void *idx_next(const idx *m, uint64_t key, uint32_t *it);

typedef struct session session;
typedef struct room room;

/* S_AUTH: HELLO named an account and the server sent CHALLENGE; waiting for AUTH (accounts.c). */
enum { S_FREE = 0, S_NEW, S_READY, S_AUTH };

struct session {
    int state;
    ENetPeer *peer;
    uint32_t sid;
    uint64_t connected_ms, ready_ms;
    uint8_t install[PO_INSTALL_ID];
    char name[33];
    char online_id[PO_NAME_MAX + 1];
    uint32_t user;
    uint8_t mac[6];
    uint32_t login_key;
    uint8_t local_ip[4];
    char build[PO_LABEL_MAX + 1];
    /* accounts.c: the account logged in ("" a guest), its role (P2S_ROLE_*), and while S_AUTH the
     * challenge sent: 1 log in, 2 sign up; its salt, iterations and nonce. */
    char account[PO_ACCOUNT_MAX + 1];
    int role;
    uint64_t muted_until;         /* admin.c: chat and Simple Mail dropped until then (UINT64_MAX: until unmuted); 0 not muted */
    int chal_kind;
    uint8_t chal_salt[PO_SALT], chal_nonce[PO_NONCE];
    uint32_t chal_iter;
    /* Mail: sent in the current minute (mail.c). */
    uint64_t mail_window_ms;
    int mail_sent;
    uint64_t card_window_ms;
    int cards_sent;
    /* guard.c: token buckets (thousandths of a message; chat: millionths of a line), the
     * over-limit count in the current window, the address it counts against. */
    int64_t tokens, relay_tokens, chat_tokens;
    uint64_t bucket_ms, flood_win_ms;
    uint64_t chat_notice_ms;      /* the last chat-limit notice to this player (0: none yet) */
    int flood_over;
    int ip_tracked;
    uint32_t ip;
    /* Rooms: one at a time. */
    room *room;
    uint16_t member_id;
};

/* Room member ids start at 16 (0x10); the game's own arithmetic needs it, so PSN's ids must
 * have started there too. A lobby room owner answers a member's "Chara Info Req" (and sends its
 * lobby packet) only within 60 s x (its own member id / 16) of the request [traced: 0x08A68454
 * queues the request with network tick + that window, 0x08A68548 sends only while the tick is
 * before it; the id is the room's "Me" member id, read as 16 bits at +2224]. With ids from 1 the
 * window is 0 and the owner never answers (online-timing, 2026-12-17). The window is worked out
 * in 32-bit signed arithmetic (id / 16 x 1,000,000 x 60 us): from id 576 it wraps and can go
 * negative, which would stop the answers again. So a joiner gets the lowest free id, and ids
 * stay in 16 .. 15 + the room's size (at most 79, a 4-minute window, with PO_MEMBERS_MAX 64). */
#define P2S_FIRST_MEMBER 16

typedef struct {
    session *s; /* NULL: a free slot */
    uint16_t id;
    uint8_t team;
    uint64_t joined_ms;
    uint8_t nbin;
    po_bin bin[PO_MEMBER_BINS_MAX];
} member;

struct room {
    uint32_t id;
    uint8_t cls, max;
    int cls_slot;              /* its place in the server's list of rooms of its class */
    uint32_t flags, app_flags;
    uint8_t password[PO_PASSWORD];
    uint32_t ints[PO_INT_ATTRS];
    uint8_t nbin;
    po_bin bin[PO_ROOM_BINS_MAX];
    int nm;
    uint16_t owner;
    uint64_t created_ms;
    member m[];                /* `max` slots */
};

typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t version;
    long long mtime;
    long long size;
    int present;
} content_item;

struct p2s_server {
    p2s_config cfg;
    ENetHost *host;
    session *sessions;          /* max_players + spare_slots */
    int nsessions;
    int nready, nconn;          /* players past the handshake; connections */
    uint32_t next_sid;
    idx by_mac, by_user, by_name, by_install; /* ready sessions */
    /* Rooms, by class and by id. */
    int cls_cap[PO_CLASSES];
    room **cls_rooms[PO_CLASSES];
    int ncls[PO_CLASSES];
    idx rooms_by_id;
    room **scratch;             /* search results: room cap entries */
    uint32_t next_room;
    p2s_log_fn log;
    void *log_ctx;
    int log_level;
    p2s_event_fn ev;
    void *ev_ctx;
    p2s_status st;
    uint64_t next_content_check, next_housekeeping, next_health;
    /* The last health line's counters, for rates. */
    uint64_t h_ms, h_msgs_in, h_msgs_out, h_bytes_in, h_bytes_out;
    double h_cpu;
    content_item terms, notices;
    content_item screens;          /* the lobby screens' GIM (screens.c); empty: none */
    uint32_t screens_sig;          /* the pictures folder's names, sizes and times */
    int screens_loaded;
    /* admin.c: the bans in force (oldest first), the stop request. */
    p2s_ban_entry *bans;
    int nbans, bans_cap;
    uint32_t next_ban;
    uint64_t next_ban_check;
    int stop_requested;
    /* admin.c: the mutes in force (mutes.txt), like the bans. */
    struct mute *mutes;
    int nmutes, mutes_cap;
    uint32_t next_mute;
    uint64_t next_mute_check;
    /* rates.c: thousandths (1000: the game as made), live and as saved in rates.txt. */
    uint32_t rates_live[P2S_RATES], rates_saved[P2S_RATES];
    /* mail.c: mail for players who are not online, oldest first. */
    struct held_mail *mail_held, *mail_tail;
    int nmail_held;
    int mail_dirty;              /* mail.txt is behind: written at mail_save_due */
    uint64_t mail_save_due;
    /* plugins.c: the live setting, the whitelist (plugins_whitelist.txt) and the plugins seen at logins. */
    int plugins_mode;
    struct plugin_ent *pl_white, *pl_seen;
    int pl_nwhite, pl_capwhite, pl_nseen;
    /* guard.c: the addresses with connections or a recent connection (a fixed pool). */
    struct ipent *ips;
    int nip, ip_hand;
    idx by_ip;
    uint64_t next_ip_sweep;
    /* accounts.c: the accounts (accounts.txt), their index, the inbox's next look. */
    struct web *web;              /* web.c: the web panel, NULL when off */
    ENetSocket lan_sock;          /* lan.c: the LAN party discovery socket, ENET_SOCKET_NULL when off */
    uint64_t lan_window_ms;       /* lan.c: the answers in this second, at most LAN_PER_SECOND */
    int lan_in_window;
    struct gd_job *gd;            /* makedata.c: a make of the game data running, or NULL */
    uint32_t gd_seq;              /* makes finished */
    char gd_msg[600];             /* the last one's result */
    int gd_ok;
    struct account **acct;
    int nacct, acct_cap;
    idx acct_by_name;
    uint32_t acct_idx_cap;
    int acct_dirty;               /* last seen / address changed: saved within a minute */
    uint64_t acct_save_due, next_inbox;
    /* spawn.c: drops asked of players' games, waiting for DROP_RESULT; the session that typed
     * the command now running (0: the console, window or a program). */
#define P2S_DROPS_PENDING 32
    struct pending_drop {
        uint32_t req, sid, code, admin_sid;
        uint64_t sent_ms;
        char by[32], player[PO_NAME_MAX + 1];
    } drops[P2S_DROPS_PENDING];
    uint32_t next_drop, cmd_sid;
    /* spawn.c: the item names (items.txt in the data folder, made from the game's disc), by code */
    struct p2s_item_row { uint32_t code; uint8_t visiphone; char category[16]; char name[48]; } *items;
    int nitems;
    /* droptables.c: the game's tables (droptables_game.bin), the live and saved row changes, the
     * enemies' names (enemies.txt) */
    struct dt_table *dt;
    int dt_n;
    struct dt_patch *dt_live, *dt_saved;
    int dt_live_n, dt_live_cap, dt_saved_n, dt_saved_cap;
    char (*dt_enemies)[32];
    struct dt_area { char fields[136]; char missions[600]; } *dt_areas;   /* areas.txt: 34 sets */
    int dt_enemy_n;
    uint8_t buf[PO_PACKET_MAX + 64];
};

/* server.c */
void slog(p2s_server *s, int level, const char *fmt, ...);
void sevent(p2s_server *s, int type, const session *who, uint32_t room, int code, const char *text);
int  send_msg(p2s_server *s, session *to, int channel, const uint8_t *data, size_t len);
int  send_w(p2s_server *s, session *to, int channel, const po_w *w);
/* One packet to several players: ENet shares it, nothing is copied per player. */
void send_many(p2s_server *s, session **to, int n, int channel, const uint8_t *data, size_t len);
void send_result(p2s_server *s, session *to, uint32_t req, int type, int code);
session *session_by_mac(p2s_server *s, const uint8_t mac[6]);
uint64_t mac_key(const uint8_t mac[6]);
const char *who(const session *x); /* "Name (user N)" for logs, in a static buffer ring */
void send_notice(p2s_server *s, session *to, int kind, const char *text);
/* Disconnect a player now: a NOTICE of `kind` with `text` (when past the handshake), out of
 * every room and group, then the connection closes. */
void session_drop(p2s_server *s, session *x, int kind, const char *text, int cause, const char *why);
/* The player's IPv4 address as a.b.c.d in one number (a in the top byte); 0: unknown. */
uint32_t session_ipv4(const session *x);
void session_ip_text(const session *x, char *out, size_t cap); /* "a.b.c.d:port" */

/* rooms.c */
int  rooms_init(p2s_server *s);
void rooms_handle(p2s_server *s, session *x, int type, po_r *r, size_t len);
void rooms_dgram(p2s_server *s, session *x, const uint8_t *data, size_t len);
void rooms_leave(p2s_server *s, session *x, int cause, const uint8_t *opt, size_t optlen);
int  rooms_count(p2s_server *s, int cls);
int  rooms_cap(p2s_server *s, int cls);
void rooms_free_all(p2s_server *s);

/* spawn.c */
void spawn_result(p2s_server *s, session *x, po_r *r);
void spawn_housekeeping(p2s_server *s, uint64_t now);
void spawn_load_items(p2s_server *s);       /* items.txt, at the start and on /reload */
void spawn_free(p2s_server *s);
int  spawn_items_command(p2s_server *s, int brief, const char *rest, char *out, size_t cap);
int  spawn_command(p2s_server *s, const char *by, session *target, const char *code_text, char *out, size_t cap);

/* droptables.c */
void droptables_init(p2s_server *s);       /* droptables_game.bin, enemies.txt, droptables.txt; never fails */
void droptables_free(p2s_server *s);
void droptables_reload_game(p2s_server *s);  /* the game's tables only (made again from the disc) */
void gamedata_poll(p2s_server *s);         /* makedata.c: a finished make moved into place (server thread) */
void gamedata_free(p2s_server *s);
void droptables_welcome(p2s_server *s, session *x);   /* the live changes to a new player */
int  droptables_command(p2s_server *s, const char *by, int brief, const char *rest, char *out, size_t cap);

/* admin.c */
int  admin_init(p2s_server *s);           /* loads bans.txt */
void admin_free(p2s_server *s);
void admin_housekeeping(p2s_server *s, uint64_t now);
/* A handshake from a banned device or address: 1 with the text for the player, else 0. */
int  admin_banned(p2s_server *s, const session *x, char *text, size_t cap);
/* One audit entry (audit.log) and its P2S_EV_ADMIN event. */
void admin_audit(p2s_server *s, const char *by, const char *action, const char *target, int ok, const char *detail);
void admin_make_data_dir(const p2s_server *s);
/* An account named in a handshake that a ban covers: 1 with the text for the player, else 0. */
int  admin_account_banned(p2s_server *s, const char *account, char *text, size_t cap);
/* A ban in force on an account: 1 with its number and end (0: permanent). */
int  admin_account_ban_of(p2s_server *s, const char *account, uint32_t *id, uint64_t *expires);
/* Ban an account (its name; any case) by name, for `seconds` (0: for good). */
int  admin_ban_account(p2s_server *s, const char *by, const char *account, uint32_t seconds, const char *reason, char *out, size_t cap);
/* The bans on one account: their numbers go, and the file is saved (an account removed). */
void admin_unban_account(p2s_server *s, const char *by, const char *account);
/* A command line with a role's rights (P2S_ROLE_*); brief: short answers for the game's screen. */
int  admin_command_role(p2s_server *s, const char *by, int role, int brief, const char *line, char *out, size_t cap);
/* Mutes (docs/server-admin.md "Mutes"): a session that logged in gets its mute (and is told);
 * a muted player's room chat (ROOM_STREAM, direct or wrapped) and Simple Mail are dropped. */
void admin_mute_login(p2s_server *s, session *x);
int  admin_muted_chat(p2s_server *s, session *x, const uint8_t *data, size_t len);   /* 1: drop it */
int  admin_muted(p2s_server *s, session *x);                                          /* 1: muted now */
/* "a.b.c.d" (the address without its port) of a session */
void admin_ip_only(const session *x, char *out, size_t cap);
/* "2 d 3 h", "1 h 5 min", ... (span of ms) */
void admin_span(uint64_t ms, char *out, size_t cap);

/* accounts.c (docs/server-admin.md "Accounts", docs/protocol.md 4.1) */
int  accounts_init(p2s_server *s);         /* loads accounts.txt */
void accounts_free(p2s_server *s);         /* saves what changed */
void accounts_housekeeping(p2s_server *s, uint64_t now);   /* the save of last-seen times; the inbox */
/* HELLO named `account` (maybe ""): 0 go on as a guest (or accounts are off), 1 CHALLENGE sent
 * (wait for AUTH), -1 refused (*code and why for the player). */
int  accounts_hello(p2s_server *s, session *x, const char *account, int *code, char *why, size_t cap);
/* AUTH arrived: 0 logged in (x->account, x->role set), -1 refused (*code, why). */
int  accounts_auth(p2s_server *s, session *x, const uint8_t *data, size_t len, int *code, char *why, size_t cap);
void accounts_login_done(p2s_server *s, session *x);   /* the handshake ended well: last seen, address */
void accounts_logout(p2s_server *s, session *x);       /* last seen */
int  accounts_exists(p2s_server *s, const char *name); /* a registered name (any case) */
int  accounts_role(p2s_server *s, const char *name);   /* its role, P2S_ROLE_PLAYER when none */
/* /account ... (the console's word "account"/"accounts"): `role` the one asking (P2S_ROLE_*). */
int  accounts_command(p2s_server *s, const char *by, int role, int brief, const char *args, char *out, size_t cap);
/* COMMAND from a player (docs/protocol.md 4.10) */
void accounts_chat_command(p2s_server *s, session *x, po_r *r);

/* rates.c */
void rates_init(p2s_server *s);                    /* reads rates.txt; never fails */
void rates_welcome(p2s_server *s, session *x);     /* the live rates to a new player */
int  rates_command(p2s_server *s, const char *by, const char *args, char *out, size_t cap);

/* mail.c (docs/protocol.md 4.8) */
#define P2S_MAIL_PER_USER   8   /* held for one recipient (the game keeps 8) */
#define P2S_MAIL_PER_MINUTE 10  /* sent by one player */
void mail_handle(p2s_server *s, session *x, po_r *r);
void mail_welcome(p2s_server *s, session *x);  /* the mail held for a player who just joined */
/* plugins.c */
typedef struct { char name[PO_PLUGIN_NAME_MAX + 1], version[PO_PLUGIN_VER_MAX + 1]; uint8_t sha256[32]; } plugin_report;
void plugins_init(p2s_server *s);
void plugins_free(p2s_server *s);
void plugins_reload(p2s_server *s);
/* A login's plugins against the setting: 0 in, -1 refused (text: what the player reads). */
int  plugins_check(p2s_server *s, const session *x, const plugin_report *p, int n, char *text, size_t cap);
int  plugins_command(p2s_server *s, const char *by, int brief, const char *args, char *out, size_t cap);
void mail_init(p2s_server *s);  /* the held mail kept in mail.txt */
void mail_housekeeping(p2s_server *s, uint64_t now);  /* mail.txt written a moment after a change */
void mail_free(p2s_server *s);
#define P2S_CARDS_PER_MINUTE 20  /* partner cards sent by one player */
void card_handle(p2s_server *s, session *x, po_r *r);

/* guard.c (docs/server-admin.md "Protection") */
int  guard_init(p2s_server *s);
void guard_free(p2s_server *s);
void guard_housekeeping(p2s_server *s, uint64_t now);
/* A new connection from `ip` (a.b.c.d in one number): 0 let in, else refused (`why` for the
 * player). Costs no session. */
int  guard_admit(p2s_server *s, uint32_t ip, char *why, size_t cap);
void guard_attach(p2s_server *s, session *x);  /* a session opened: its buckets, its address */
void guard_detach(p2s_server *s, session *x);  /* a session closed */
/* Every message: 0 handle it, 1 drop it, 2 the session was dropped (x is free now). */
int  guard_message(p2s_server *s, session *x, const uint8_t *data, size_t len);
/* A chat line (guard.c): 1 a lobby room message (*req its request), 2 a party stream segment, 0 not. */
int  guard_chat_kind(const uint8_t *data, size_t len, uint32_t *req);
/* Logins from an address (accounts): wrong passwords and sign-ups, counted per address.
 * guard_login_wait: ms until it may try again (0: now). */
uint64_t guard_login_wait(p2s_server *s, uint32_t ip, int signup);
void guard_login_count(p2s_server *s, uint32_t ip, int signup);

/* accounts.c: the web panel's login: 0 with the account's name (as registered) and role, or -1
 * with why (wrong password, or a limit). Counts against the game logins' limits. */
int  accounts_web_login(p2s_server *s, uint32_t ip, const char *name, const char *password, char *who, size_t whocap,
                        int *role, char *why, size_t cap);

/* admin.c: the role a command (its first word, no slash) needs; P2S_ROLE_OPERATOR when unknown */
int  admin_command_need(const char *cmd);

/* lan.c: LAN party discovery (docs/protocol.md 7) */
int  lan_start(p2s_server *s);           /* open the discovery socket (cfg.lan): 0, or -1 (logged) */
void lan_service(p2s_server *s);         /* answer what is waiting: never blocks */
void lan_stop(p2s_server *s);

/* web.c: the web panel (docs/server-admin.md "Web panel") */
int  web_start(p2s_server *s);           /* listen (cfg.web_*): 0, or -1 (logged) */
void web_service(p2s_server *s);         /* every service round: never blocks */
void web_stop(p2s_server *s);
/* How long the request at the start of buf is: 0 not whole yet, > 0 its bytes, or -(HTTP status)
 * when it can never be answered (too large, malformed framing). */
long web_request_len(const char *buf, size_t n);
/* Answer one whole request from `ip` (a.b.c.d in one number): the response in a new buffer
 * (free() it), *out_len its bytes. The socket code and the tests both use it. */
char *web_handle(p2s_server *s, uint32_t ip, const char *req, size_t len, size_t *out_len);

/* content.c */
void content_check(p2s_server *s, int force);
void content_handle(p2s_server *s, session *x, po_r *r);
void content_free(p2s_server *s);
void screens_announce(p2s_server *s);

/* screens.c: the lobby screens' pictures (docs/server-admin.md) */
#define SCREENS_W 256              /* one screen's frame */
#define SCREENS_H 128
void screens_check(p2s_server *s, int force);
uint32_t screens_signature(const char *dir);
/* The GIM for the pictures in dir (256 x 256, the right screen's frame on top), or NULL when
 * there are none; note says which files; warn is told of each file skipped. */
uint8_t *screens_gim(const char *dir, uint32_t *len, char *note, size_t note_cap,
                     void (*warn)(void *ctx, const char *msg), void *ctx);
/* One picture fitted to a SCREENS_W x SCREENS_H RGBA frame: 0, or -1 with why. */
int screens_frame(const char *path, uint8_t *out, char *why, size_t cap);
void screens_quantize(const uint8_t *frame, uint8_t *idx, uint32_t *pal, int base);
uint8_t *gim_index8(const uint8_t *idx, int w, int h, const uint32_t pal[256], int swizzle, uint32_t *len);

#endif
