/* The PSP2i online protocol: constants, limits and a bounds-checked codec.
 *
 * Shared by the server (server/), its tests and the game's client layer. Portable C99.
 * The protocol itself is documented in docs/protocol.md; this file follows it.
 *
 * MIT License (see LICENSE at the repository root).
 */
#ifndef PSP2I_NET_PROTO_H
#define PSP2I_NET_PROTO_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define PO_MAGIC        "P2IO"
#define PO_VERSION      3   /* 3: HELLO reports the game's plugins (docs/protocol.md 4.1); 2: accounts; 1: the first */
#define PO_DEFAULT_PORT 29001

/* ENet channels. */
enum {
    PO_CH_CONTROL = 0, /* reliable, ordered: handshake, rooms, events, directory */
    PO_CH_ROOM    = 1, /* unreliable, unsequenced: the room's datagrams */
    PO_CH_RETIRED = 2, /* retired (was Multi Mode's relay): never used again, the numbering stays */
    PO_CH_BULK    = 3, /* reliable, ordered: content (texts, pictures) */
    PO_CH_STREAM  = 4, /* reliable, ordered: the room's streams (ROOM_STREAM) */
    PO_CHANNELS   = 5
};

/* Limits. Every field is checked against these before anything is copied. */
#define PO_PACKET_MAX       (24 * 1024) /* the largest message of any type */
#define PO_PART_MAX         1200        /* target size of one part of a list */
#define PO_NAME_MAX         16          /* online id (NP rules: 3-16 of A-Z a-z 0-9 - _) */
#define PO_ACCOUNT_MAX      16          /* account name: 3-16 of A-Z a-z 0-9 - _ (crypto.h) */
#define PO_COMMAND_MAX      255         /* a command line typed in the game's chat (COMMAND) */
#define PO_LABEL_MAX        63          /* server name, client build */
#define PO_TEXT_MAX         255         /* refusal and notice texts */
#define PO_PLUGINS_MAX      32          /* plugins one HELLO reports (more: refused as malformed) */
#define PO_PLUGIN_NAME_MAX  31
#define PO_PLUGIN_VER_MAX   15
#define PO_ANNOUNCE_MAX     127         /* announcement text, ASCII */
#define PO_INSTALL_ID       16          /* bytes */
#define PO_INT_ATTRS        8           /* searchable u32 attributes per room */
#define PO_ROOM_BINS_MAX    8           /* binary attributes per room */
#define PO_BIN_MAX          256         /* bytes in one binary attribute */
#define PO_MEMBER_BINS_MAX  2           /* binary attributes per member */
#define PO_MEMBERS_MAX      64          /* members in one room */
#define PO_ROOM_MSG_MAX     2048        /* one room message */
#define PO_DGRAM_MAX        4096        /* one relayed room datagram */
#define PO_SEARCH_MAX       20          /* rooms per search */
#define PO_FETCH_MAX        20          /* rooms fetched by id */
#define PO_CONDS_MAX        16          /* search conditions */
#define PO_WANT_MAX         8           /* binary attribute ids asked for in a search */
#define PO_OPT_MAX          16          /* option bytes of a leave or kick */
#define PO_PASSWORD         8           /* room password bytes */
#define PO_CONTENT_PART     1024
#define PO_CONTENT_MAX      (8u * 1024u * 1024u)
#define PO_MAIL_MAX         512         /* one mail's bytes (the game's Simple Mail record is 344) */
#define PO_MAIL_TO_MAX      3           /* recipients of one mail */
#define PO_CARD_MAX         512         /* a partner card (the game's is at most 356) */
#define PO_CARD_NOTE_MAX    256         /* the comment sent with it (the game's is at most 180) */

/* Message types (the first byte of every message). */
enum {
    PO_HELLO          = 0x01, /* C->S */
    PO_WELCOME        = 0x02, /* S->C */
    PO_REFUSE         = 0x03, /* S->C, then the server disconnects */
    PO_NOTICE         = 0x05, /* S->C: a line for the player (kicked, banned, replaced, shutdown) */
    PO_CHALLENGE      = 0x06, /* S->C: log in to (or sign up for) the account HELLO named (protocol 4.1) */
    PO_AUTH           = 0x07, /* C->S: the answer to CHALLENGE */
    PO_INFO_GET       = 0x08, /* C->S */
    PO_INFO           = 0x09, /* S->C */
    PO_COMMAND        = 0x0A, /* C->S: a /command typed in the game's chat (protocol 4.10) */
    PO_COMMAND_REPLY  = 0x0B, /* S->C: its answer, for the sender only */

    PO_RESULT         = 0x10, /* S->C: the answer to a request with nothing else to return */

    PO_ROOM_CREATE    = 0x20, /* C->S */
    PO_ROOM_JOIN      = 0x21, /* C->S */
    PO_ROOM_LEAVE     = 0x22, /* C->S */
    PO_ROOM_SEARCH    = 0x23, /* C->S */
    PO_ROOM_FETCH     = 0x24, /* C->S */
    PO_ROOM_SET       = 0x25, /* C->S */
    PO_MEMBER_SET     = 0x26, /* C->S */
    PO_ROOM_MSG       = 0x27, /* C->S */
    PO_ROOM_GRANT     = 0x28, /* C->S */
    PO_ROOM_KICK      = 0x29, /* C->S */

    PO_ROOM_ENTER     = 0x30, /* S->C: you are in a room (create or join answer) */
    PO_EV_MEMBER_IN   = 0x31, /* S->C */
    PO_EV_MEMBER_OUT  = 0x32, /* S->C */
    PO_EV_OWNER       = 0x33, /* S->C */
    PO_EV_ROOM_GONE   = 0x34, /* S->C: you are out of the room (closed, kicked) */
    PO_EV_ROOM_DATA   = 0x35, /* S->C */
    PO_EV_MEMBER_DATA = 0x36, /* S->C */
    PO_EV_ROOM_MSG    = 0x37, /* S->C */
    PO_ROOM_READY     = 0x38, /* S->C: the end of a ROOM_ENTER's state */
    PO_SEARCH_PART    = 0x39, /* S->C */

    PO_ROOM_DGRAM     = 0x40, /* both ways, channel PO_CH_ROOM */
    PO_ROOM_STREAM    = 0x41, /* both ways, channel PO_CH_STREAM: ROOM_DGRAM's layout, reliable */

    PO_MAIL_SEND      = 0x48, /* C->S: a mail to up to 3 players by user number (docs/protocol.md 4.8) */
    PO_EV_MAIL        = 0x49, /* S->C: a mail for you */
    PO_CARD_SET       = 0x4A, /* C->S: my partner card, for the others in my room (docs/protocol.md 4.9) */
    PO_EV_CARD        = 0x4B, /* S->C: a partner card from someone in your room */

    /* 0x50-0x54 and 0x58-0x5C: retired (Multi Mode's relay and party directory, removed
       2026-12-17: Multi Mode connects players directly). Never reuse them. */

    PO_CONTENT_GET    = 0x60, /* C->S */
    PO_CONTENT_PART_M = 0x61, /* S->C, channel PO_CH_BULK */
    PO_CONTENT_CHANGED= 0x62, /* S->C */

    /* 0x70-0x7F: the server's extras (administration). */
    PO_ANNOUNCE       = 0x70, /* S->C: a line for every player, in a colour (docs/protocol.md 4.6) */
    PO_RATES          = 0x71, /* S->C: the server's rates, thousandths (docs/protocol.md 4.7) */
    PO_MOVEMENT       = 0x72, /* S->C: the most movement updates a second a player sends (docs/protocol.md 4.11) */
    PO_DROP           = 0x73, /* S->C: drop an item at your feet (an admin's spawner, docs/protocol.md 4.12) */
    PO_DROP_RESULT    = 0x74, /* C->S: what the game did with it */
    PO_TABLES         = 0x75  /* S->C: the server's drop table changes (docs/protocol.md 4.13) */
};

/* Result codes (PO_RESULT, PO_REFUSE). */
enum {
    PO_OK = 0,
    PO_E_BAD_REQUEST  = 1,
    PO_E_NOT_FOUND    = 2,
    PO_E_ROOM_FULL    = 3,
    PO_E_ROOM_LIMIT   = 4,  /* no more rooms of that class */
    PO_E_PASSWORD     = 5,
    PO_E_NOT_IN_ROOM  = 6,
    PO_E_NOT_OWNER    = 7,
    PO_E_PARTY_LIMIT  = 8,
    PO_E_NOT_IN_GROUP = 9,
    PO_E_CLOSED       = 10,
    PO_E_TOO_MANY     = 11, /* a sender over the mail limit */
    PO_E_VERSION      = 20, /* refusals */
    PO_E_FULL         = 21,
    PO_E_BANNED       = 22,
    PO_E_BAD_HELLO    = 23,
    PO_E_REPLACED     = 24, /* the same player connected again */
    PO_E_KICKED       = 25,
    PO_E_SHUTDOWN     = 26,
    PO_E_LIMIT        = 27, /* too many connections from one address, or its cool-down; too many wrong passwords */
    PO_E_NEED_ACCOUNT = 30, /* accounts are required: set one on Settings > NETWORK */
    PO_E_LOGIN        = 31, /* wrong account name or password (or, signing up, the name is taken) */
    PO_E_SIGNUPS_OFF  = 32, /* no such account and sign-ups are closed */
    PO_E_ACCOUNT_BAD  = 33, /* the account name or password is not valid (3-16 A-Z a-z 0-9 - _; 6+ characters) */
    PO_E_PLUGIN       = 34, /* a plugin the server does not allow (plugins = refuse | whitelist) */
    PO_E_MUTED        = 28  /* NOTICE only: you are muted (chat and Simple Mail dropped), or no longer (docs/protocol.md 4.1) */
};

/* Room classes. Lobby and party rooms are counted apart. */
/* DROP_RESULT codes (docs/protocol.md 4.12). */
enum { PO_DROP_DONE = 0, PO_DROP_NOT_FIELD = 1, PO_DROP_BAD_ITEM = 2, PO_DROP_FAILED = 3 };
enum { PO_CLASS_LOBBY = 0, PO_CLASS_PARTY = 1, PO_CLASS_OTHER = 2, PO_CLASSES = 3, PO_CLASS_ANY = 0xFF };

/* Room flags (ours; the game's own flags travel apart, opaque, as app_flags). */
enum {
    PO_RF_PASSWORD   = 1u << 0,
    PO_RF_HIDDEN     = 1u << 1, /* never in search results */
    PO_RF_CLOSED     = 1u << 2, /* nobody may join */
    PO_RF_AUTO_GRANT = 1u << 3  /* the owner leaving passes ownership on; else the room closes */
};
#define PO_RF_ALL 0x0Fu

/* Member flags. */
enum { PO_MF_OWNER = 1u << 0, PO_MF_ME = 1u << 1, PO_MF_INITIAL = 1u << 2 };

/* Why a member left or a room closed. */
enum {
    PO_CAUSE_LEAVE        = 1,
    PO_CAUSE_KICK         = 2,
    PO_CAUSE_GRANT        = 3,
    PO_CAUSE_DISCONNECT   = 4,
    PO_CAUSE_OWNER_LEFT   = 5,
    PO_CAUSE_SERVER       = 6,
    PO_CAUSE_OTHER_ROOM   = 7  /* the player went into another room */
};

/* Search operators. */
enum { PO_OP_EQ = 1, PO_OP_NE = 2, PO_OP_LT = 3, PO_OP_LE = 4, PO_OP_GT = 5, PO_OP_GE = 6 };

/* Search flags. */
enum { PO_SF_FREE_ONLY = 1u << 0 };

/* Content kinds. */
enum { PO_CONTENT_TERMS = 1, PO_CONTENT_NOTICES = 2, PO_CONTENT_SCREENS = 3, PO_CONTENT_FRAME = 4 };


/* ---- The codec. -------------------------------------------------------------------------- */

typedef struct {
    uint8_t *p;
    size_t cap, len;
    int err; /* set once anything did not fit; later writes do nothing */
} po_w;

void po_w_init(po_w *w, uint8_t *buf, size_t cap);
void po_w_u8(po_w *w, uint32_t v);
void po_w_u16(po_w *w, uint32_t v);
void po_w_u32(po_w *w, uint32_t v);
void po_w_u64(po_w *w, uint64_t v);
void po_w_bytes(po_w *w, const void *p, size_t n);
/* A string: u8 length, then the bytes (no terminator). At most `max` bytes are written. */
void po_w_str(po_w *w, const char *s, size_t max);
/* A blob: u16 length, then the bytes. */
void po_w_blob(po_w *w, const void *p, size_t n);

typedef struct {
    const uint8_t *p;
    size_t len, pos;
    int err; /* set once anything was missing or out of range; later reads return 0 */
} po_r;

void     po_r_init(po_r *r, const void *buf, size_t len);
uint32_t po_r_u8(po_r *r);
uint32_t po_r_u16(po_r *r);
uint32_t po_r_u32(po_r *r);
uint64_t po_r_u64(po_r *r);
void     po_r_bytes(po_r *r, void *out, size_t n);
/* A string of at most `max` bytes into out[max + 1], terminated. Longer: error. */
void     po_r_str(po_r *r, char *out, size_t max);
/* A blob of at most `max` bytes; returns its length. Longer: error. */
size_t   po_r_blob(po_r *r, void *out, size_t max);
/* The bytes left, as a pointer into the message (no copy); `n` gets their count. */
const uint8_t *po_r_rest(po_r *r, size_t *n);
/* 1 when every byte was read and nothing failed. */
int      po_r_done(const po_r *r);

/* ---- Compound fields. -------------------------------------------------------------------- */

typedef struct {
    uint16_t id;
    uint16_t len;
    uint8_t data[PO_BIN_MAX];
} po_bin;

typedef struct {
    uint32_t id;
    uint8_t cls, max_members, members;
    uint16_t owner;            /* member id */
    uint32_t owner_user;       /* the owner's user number */
    char owner_id[PO_NAME_MAX + 1]; /* the owner's online id */
    uint32_t flags, app_flags;
    uint32_t ints[PO_INT_ATTRS];
    uint8_t nbin;
    po_bin bin[PO_ROOM_BINS_MAX];
} po_room;

typedef struct {
    uint16_t id;               /* member id in its room, from 1 */
    uint32_t user;             /* user number */
    uint32_t session;          /* the player's session (WELCOME): its address in the relay */
    char online_id[PO_NAME_MAX + 1];
    uint8_t flags;             /* PO_MF_* */
    uint8_t team;
    uint64_t joined_ms;        /* server time of the join (ms since 1970) */
    uint8_t nbin;
    po_bin bin[PO_MEMBER_BINS_MAX];
} po_member;

/* u8 count, then per attribute: u16 id, u16 length, bytes. */
void po_w_bins(po_w *w, const po_bin *b, int n);
int  po_r_bins(po_r *r, po_bin *b, int max); /* returns the count, -1 on error */

void po_w_room(po_w *w, const po_room *room);
int  po_r_room(po_r *r, po_room *room);
void po_w_member(po_w *w, const po_member *m);
int  po_r_member(po_r *r, po_member *m);

/* Encoded sizes, for splitting lists into parts. */
size_t po_room_size(const po_room *room);
size_t po_member_size(const po_member *m);

/* ---- Helpers. ---------------------------------------------------------------------------- */

uint32_t po_fnv1a32(const void *p, size_t n);
uint64_t po_fnv1a64(const void *p, size_t n);

/* Make a valid online id (3-16 of A-Z a-z 0-9 - _) out of any text. out has PO_NAME_MAX + 1 bytes. */
void po_online_id(const char *in, char *out);

/* The name of a message type, for logs. */
const char *po_type_name(int type);
const char *po_error_name(int code);

/* The text a player reads when the server refuses their game's protocol version (PO_E_VERSION):
 * both sides build it, the client from REFUSE's version field, so it stays right whatever later
 * versions change. Says which side is newer. */
void po_version_text(char *out, size_t cap, unsigned server_version, unsigned game_version);

/* ---- LAN discovery (docs/protocol.md 7): plain UDP, not ENet. -------------------------------
 * A game whose server is "auto" broadcasts a REQUEST to the discovery port (default: the game
 * port - 1); a server in LAN party mode answers with an ANSWER. A request is padded so that an
 * answer is never larger than the request that asked for it. */
#define PO_DISC_MAGIC     "P2ID"
#define PO_DISC_PORT      (PO_DEFAULT_PORT - 1)
#define PO_DISC_REQ_LEN   96          /* a request is exactly this long */
#define PO_DISC_ANS_MAX   (4 + 1 + 2 + 4 + 2 + 2 + 2 + 1 + PO_LABEL_MAX)
enum { PO_DISC_REQUEST = 1, PO_DISC_ANSWER = 2 };

typedef struct {
    uint16_t version;             /* the server's protocol version */
    uint32_t nonce;               /* the request's, echoed */
    uint16_t port;                /* the server's game port (UDP, ENet) */
    uint16_t players, max_players;
    char name[PO_LABEL_MAX + 1];
} po_disc_answer;

/* A request into out[PO_DISC_REQ_LEN]; returns PO_DISC_REQ_LEN. */
size_t po_disc_request(uint8_t *out, uint16_t version, uint32_t nonce);
/* 0 when buf is a valid request (its version and nonce out), else -1. */
int    po_disc_read_request(const void *buf, size_t len, uint16_t *version, uint32_t *nonce);
/* An answer into out (cap at least PO_DISC_ANS_MAX); returns its length, 0 when it did not fit. */
size_t po_disc_write_answer(uint8_t *out, size_t cap, const po_disc_answer *a);
/* 0 when buf is a valid answer, else -1. */
int    po_disc_read_answer(const void *buf, size_t len, po_disc_answer *a);
/* 1 for an address of a home network (10/8, 172.16/12, 192.168/16, 169.254/16, 127/8), given as
 * its bytes a.b.c.d: discovery answers, and takes answers, only from these. */
int    po_disc_local_addr(const uint8_t ip[4]);

#ifdef __cplusplus
}
#endif

#endif
