/* The game's connection to the PSP2i server: one network thread owns it (ENet is not thread-safe);
 * the game thread queues messages and takes what arrived. See docs/protocol.md.
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_OC_CLIENT_H
#define PSP2I_OC_CLIENT_H

#include <stddef.h>
#include <stdint.h>

enum { OC_IDLE = 0, OC_CONNECTING, OC_READY, OC_FAILED };

typedef struct {
    uint32_t session, user, login_key;
    uint8_t mac[6];
    char online_id[17];
    char server_name[64];
    int players, max_players, lobby_size, party_size;
    uint8_t local_ip[4];
    char account[17];            /* the account logged in ("" a guest, or accounts are off) */
    int role;                    /* 0 player, 1 moderator, 2 admin */
} oc_identity;

/* Settings (Plus1_online.ini in the profile folder, environment overrides) and the install id. The
 * profile folder is the game folder, or PSP2I_PROFILE's (local players), whose first file is made
 * from the game folder's (oc_ini_seed); owner: 1 for player 1, the PC's owner. */
void oc_setup(const char *profile_dir, const char *game_dir, int owner, void (*log)(const char *fmt, ...));
void oc_log(const char *fmt, ...);

/* Connect (asynchronously; nothing happens if already connecting or connected) and disconnect. */
void oc_start(void);
void oc_stop(void);

/* OC_*; on OC_FAILED, `why` gets a line for the player and *code the refusal code (0: no server). */
int oc_state(char *why, size_t cap, int *code);
int oc_identity_get(oc_identity *out);

/* A text from the server (PO_CONTENT_TERMS, PO_CONTENT_NOTICES), or the lobby screens' GIM
 * (PO_CONTENT_FRAME; length 0: the server has no pictures): a malloc'd copy, or NULL. */
uint8_t *oc_text(int kind, uint32_t *len);

/* Queue a message for the server. 0, or -1 when not connected. */
int oc_send(int channel, const void *data, size_t len);

/* The next message of a queue: 0 none, else its length (cut to `cap`; the rest is lost). The
 * control queue carries the rooms' answers and events, the room queue ROOM_DGRAM, the ad hoc
 * queue ADHOC_MSG and the ad hoc group's messages. try = 1: never wait on the lock (0 if busy). */
enum { OC_Q_CONTROL = 0, OC_Q_ROOM, OC_Q_MAIL, OC_QUEUES }; /* OC_Q_MAIL: EV_MAIL and EV_CARD (protocol 4.8, 4.9) */
size_t oc_recv(int queue, void *buf, size_t cap, int try_only);

/* Lines for the player from the server (announcements, kicks, refusals): the port's overlay shows
 * them (notice_post_rgb). Called on the network thread. */
void oc_set_notice(void (*fn)(const char *text, unsigned ms, uint32_t rgb));
/* The game's loaded plugins for HELLO (protocol 3, docs/protocol.md 4.1): fills at most max, returns how many. */
typedef struct oc_plugin { char name[32]; char version[16]; uint8_t sha256[32]; } oc_plugin;   /* name, version: NUL-terminated */
void oc_set_plugins(int (*fn)(oc_plugin *out, int max));

/* The server's rates (docs/protocol.md 4.7): thousandths, 1000 = the game as made, which is also
 * the answer when not connected. Any thread. */
enum { OC_RATE_EXP, OC_RATE_DROP, OC_RATE_RARE, OC_RATE_MESETA, OC_RATE_TYPE, OC_RATES };
uint32_t oc_rate(int which);
uint32_t oc_move_rate(void);
uint32_t oc_rtt_ms(void);      /* the round trip to the server, ms; 0 = unknown */   /* the server's most movement updates a second, 0 = no limit */

/* Request ids for the protocol's requests. */
uint32_t oc_next_req(void);

/* SETTINGS > NETWORK: the server ("host:port", "[v6]:port"), saved in
 * Plus1_online.ini at once and used from the next connection; up to OC_SAVED_SERVERS servers used
 * before (saved_server=<address>|<name>), newest first, each with an optional name. */
#define OC_SAVED_SERVERS 8
#define OC_SERVER_NAME   24   /* a saved server's name, NUL included */
void oc_server(char *out, size_t cap);
void oc_set_server(const char *v);
const char *oc_saved_server(int i);
const char *oc_saved_name(int i);           /* "" when not named */
void oc_forget_server(const char *addr);
void oc_name_server(const char *addr, const char *name);
const char *oc_name(void);

/* Accounts (docs/protocol.md 4.1): an account name and password per saved server, sent when
 * connecting to that server (the current one is always saved). Kept in Plus1_online.ini. */
#define OC_ACCOUNT  17   /* an account name, NUL included (3-16 of A-Z a-z 0-9 - _) */
#define OC_PASSWORD 64   /* a password, NUL included (6-63 printable characters) */
typedef struct {
    char addr[300];
    char name[OC_SERVER_NAME];
    char account[OC_ACCOUNT];
    char password[OC_PASSWORD];
} oc_saved_entry;
/* saved_server=<address>|<name>|<account>|<password as hex> (oc_saved.c; older lines: fewer fields) */
void oc_saved_parse(const char *value, oc_saved_entry *e);
void oc_saved_format(const oc_saved_entry *e, char *out, size_t cap);
/* The whole file (oc_ini.c). server: the setting's text, "" none; name: "" none. */
#define OC_INI     "Plus1_online.ini"
#define OC_INI_OLD "psp2i_online.ini"   /* its name before the project's (ini_rename.h) */
typedef struct {
    char server[300];
    oc_saved_entry saved[OC_SAVED_SERVERS];
    char name[33];
    uint8_t install[16];
    int have_install;
} oc_ini;
int oc_ini_read(const char *path, oc_ini *o);          /* 0, or -1: no such file */
int oc_ini_write(const char *path, const oc_ini *o);   /* 0, or -1: not written */
/* A profile without the file gets one from the game folder's, which is only read: the server and
 * the saved servers. owner (player 1) is the same player on servers: the install id, name, accounts
 * and passwords too. Anyone else is a new player: new_install, and none of those (a server lets one
 * install, and one account, be online once). 1 made; 0 nothing to do (the profile has one, or the
 * game folder has none); -1 it could not be written. */
int oc_ini_seed(const char *profile, const char *game, int owner, const uint8_t new_install[16]);
/* "auto" (any case) or "auto:<discovery port>": the game looks for a server on this network when it
   connects (LAN party, docs/protocol.md 7). Returns 1 with the discovery port in *disc_port
   (PO_DISC_PORT when none is given), 0 for an address. */
int oc_server_is_auto(const char *v, int *disc_port);
/* The setting's text again: "auto", or "auto:<port>" for another discovery port. */
void oc_server_auto_text(int disc_port, char *out, size_t cap);
const char *oc_saved_account(int i);        /* "" none */
const char *oc_saved_password(int i);       /* "" none */
/* Set the account and password of a saved server (saved at once). */
void oc_set_account(const char *addr, const char *account, const char *password);

/* An admin's drop (docs/protocol.md 4.12): take it (game thread) and answer it (PO_DROP_*). */
int oc_drop_take(uint32_t *req, uint32_t *code);
int oc_drop_answer(uint32_t req, int result, const char *detail);
/* The server's drop table changes (docs/protocol.md 4.13): a version that changes with them, and a
 * malloc'd copy of the rows ({u16 table, u8 kind, u16 row, bytes}...). 0 when the lock was busy. */
uint32_t oc_tables_version(void);
int oc_tables_copy(uint8_t **out, size_t *len, uint32_t *version);
/* A /command typed in the game's chat, to the server (docs/protocol.md 4.10): 0 sent, -1 not
 * connected. The answer comes to the overlay (oc_set_notice). */
int oc_command(const char *line);

#endif
