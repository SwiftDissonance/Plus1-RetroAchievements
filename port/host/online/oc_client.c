/* The game's connection to the PSP2i server (see oc_client.h, docs/protocol.md).
 * MIT License (see LICENSE at the repository root). */
#include "oc_client.h"
#include "proto.h"
#include "crypto.h"

#include <enet/enet.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ini_rename.h"
#include "../private_file.h"

#ifdef _WIN32
#include <ws2tcpip.h>   /* SIO_GET_INTERFACE_LIST, INTERFACE_INFO (LAN discovery) */
#include <windows.h>
#include <bcrypt.h>
typedef CRITICAL_SECTION oc_lock;
static void lock_init(oc_lock *l) { InitializeCriticalSection(l); }
static void lock(oc_lock *l) { EnterCriticalSection(l); }
static int  try_lock(oc_lock *l) { return TryEnterCriticalSection(l) != 0; }
static void unlock(oc_lock *l) { LeaveCriticalSection(l); }
static void sleep_ms(int ms) { Sleep((DWORD)ms); }
static void random_bytes(uint8_t *b, size_t n) { BCryptGenRandom(NULL, b, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG); }
#else
#include <pthread.h>
#include <time.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
typedef pthread_mutex_t oc_lock;
static void lock_init(oc_lock *l) { pthread_mutex_init(l, NULL); }
static void lock(oc_lock *l) { pthread_mutex_lock(l); }
static int  try_lock(oc_lock *l) { return pthread_mutex_trylock(l) == 0; }
static void unlock(oc_lock *l) { pthread_mutex_unlock(l); }
static void sleep_ms(int ms) { struct timespec t = { ms / 1000, (long)(ms % 1000) * 1000000L }; nanosleep(&t, NULL); }
static void random_bytes(uint8_t *b, size_t n) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(b, 1, n, f) != n) for (size_t i = 0; i < n; i++) b[i] = (uint8_t)rand();
    if (f) fclose(f);
}
#endif

/* ---- Settings ---------------------------------------------------------------------------- */

static char g_dir[600];
static char g_host[256] = "127.0.0.1";
static int g_port = PO_DEFAULT_PORT;
static int g_auto;                     /* server=auto: look for a server on this network (LAN party) */
static int g_disc_port = PO_DISC_PORT;  /* where (server=auto:<port>) */
static char g_target[256];             /* the connection's server: g_host, or the one found (network thread) */
static int g_target_port;
static char g_name[33] = "Player";
static uint8_t g_install[PO_INSTALL_ID];
static uint8_t g_local[4] = { 0, 0, 0, 0 };
static int g_bind_local; /* bind the client socket to g_local (several copies on one PC) */
/* saved_server=<address>[|<name>] lines: servers used before, newest first, each with an optional name */
static oc_saved_entry g_saved[OC_SAVED_SERVERS];
static void remember(const char *v);
static int g_ini_due;    /* write Plus1_online.ini at the first connection (not before: a game
                          * that never goes online writes nothing) */
static void (*g_log)(const char *fmt, ...);
static void (*volatile g_notice)(const char *text, unsigned ms, uint32_t rgb); /* the overlay (server-admin) */

void oc_set_notice(void (*fn)(const char *text, unsigned ms, uint32_t rgb)) { g_notice = fn; }
static int (*volatile g_plugins)(oc_plugin *out, int max);   /* the game's plugins, for HELLO */
void oc_set_plugins(int (*fn)(oc_plugin *out, int max)) { g_plugins = fn; }

/* The server's rates (RATES, docs/protocol.md 4.7), thousandths; 1000 (the game as made) when not
 * connected or the server sent none. Written by the network thread, read by the game's hooks. */
static volatile uint32_t g_rates[OC_RATES] = { 1000, 1000, 1000, 1000, 1000 };

/* The server's most movement updates a second (MOVEMENT, docs/protocol.md 4.11); 0: none sent. */
static volatile uint32_t g_move_rate;
uint32_t oc_move_rate(void) { return g_move_rate; }

/* The round trip to the server ENet measures, ms (0: not connected). */
static volatile uint32_t g_rtt_ms;
uint32_t oc_rtt_ms(void) { return g_rtt_ms; }

static void tables_reset(void);

static void rates_reset(void) {
    int changed = 0;
    for (int i = 0; i < OC_RATES; i++) { if (g_rates[i] != 1000) changed = 1; g_rates[i] = 1000; }
    if (changed) oc_log("rates: back to the game's own (not connected)");
    tables_reset();
    g_move_rate = 0;
    g_rtt_ms = 0;
}

uint32_t oc_rate(int which) { return which >= 0 && which < OC_RATES ? g_rates[which] : 1000; }

/* An admin's drop (DROP, docs/protocol.md 4.12): written by the network thread, taken by the
 * game's hook. One at a time; a newer one replaces one not yet taken (that one gets no answer and
 * the server times it out). g_drop_req is written last and read first. */
static volatile uint32_t g_drop_code, g_drop_req;

int oc_drop_take(uint32_t *req, uint32_t *code) {
    const uint32_t r = g_drop_req;
    if (!r) return 0;
    *code = g_drop_code;
    *req = r;
    g_drop_req = 0;
    return 1;
}

int oc_drop_answer(uint32_t req, int result, const char *detail) {
    uint8_t b[PO_TEXT_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_DROP_RESULT);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint8_t)result);
    po_w_str(&w, detail ? detail : "", PO_TEXT_MAX);
    if (w.err) return -1;
    return oc_send(PO_CH_CONTROL, w.p, w.len);
}

void oc_log(const char *fmt, ...) {
    char line[700];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    fprintf(stderr, "online: %s\n", line);
    if (g_log) g_log("[online] %s", line);
}

static void parse_server(const char *v) {
    if (oc_server_is_auto(v, &g_disc_port)) { g_auto = 1; return; }
    g_auto = 0;
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s", v);
    char *colon = strrchr(tmp, ':');
    if (colon && !strchr(colon + 1, ']') && strchr(tmp, ':') == colon) {
        *colon = '\0';
        const int p = atoi(colon + 1);
        if (p > 0 && p < 65536) g_port = p;
    }
    if (tmp[0]) snprintf(g_host, sizeof g_host, "%s", tmp);
}

static int parse_ip(const char *v, uint8_t out[4]) {
    unsigned a, b, c, d;
    if (sscanf(v, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 || a > 255 || b > 255 || c > 255 || d > 255) return -1;
    out[0] = (uint8_t)a; out[1] = (uint8_t)b; out[2] = (uint8_t)c; out[3] = (uint8_t)d;
    return 0;
}

static void ini_path(char *out, size_t cap) { snprintf(out, cap, "%s/" OC_INI, g_dir); }

static void save_ini(void) {
    char p[700];
    oc_ini o;
    memset(&o, 0, sizeof o);
    ini_path(p, sizeof p);
    if (g_auto) oc_server_auto_text(g_disc_port, o.server, sizeof o.server);   /* "auto" stays "auto" (the address found is never saved) */
    else snprintf(o.server, sizeof o.server, "%s:%d", g_host, g_port);
    memcpy(o.saved, g_saved, sizeof o.saved);
    snprintf(o.name, sizeof o.name, "%s", g_name);
    memcpy(o.install, g_install, sizeof o.install);
    (void)oc_ini_write(p, &o);
}

void oc_setup(const char *profile_dir, const char *game_dir, int owner, void (*log)(const char *fmt, ...)) {
    g_log = log;
    snprintf(g_dir, sizeof g_dir, "%s", profile_dir ? profile_dir : ".");
    /* The passwords in it: a file others can read is tightened (Linux), the old name's too (it stays
     * when both are there). */
    static const char *const INIS[] = { OC_INI_OLD, OC_INI };
    for (int i = 0; i < 2; i++) {
        char q[700];
        snprintf(q, sizeof q, "%s/%s", g_dir, INIS[i]);
        const int t = private_tighten(q);
        if (t) oc_log(t > 0 ? "%s: now readable by you only"
                            : "%s: other users of this PC may be able to read it (its permissions could not be changed)", INIS[i]);
    }
    {   /* ini_rename.h: psp2i_online.ini -> Plus1_online.ini */
        char note[400];
        ini_rename_old(g_dir, OC_INI_OLD, OC_INI, note, sizeof note);
        if (note[0]) { fprintf(stderr, "online: %s\n", note); if (g_log) g_log("[online] %s", note); }
    }
    if (game_dir && strcmp(game_dir, g_dir)) {   /* a local player's profile without the file: made from the game folder's */
        uint8_t id[PO_INSTALL_ID];
        random_bytes(id, sizeof id);
        const int s = oc_ini_seed(g_dir, game_dir, owner, id);
        if (s > 0) oc_log("%s made for this profile from the game folder's: %s", OC_INI,
                          owner ? "player 1, the same player on servers (accounts too)" : "a new player on servers, no account");
        else if (s < 0) oc_log("%s could not be made in this profile (%s)", OC_INI, g_dir);
    }
    char p[700];
    ini_path(p, sizeof p);
    oc_ini in;
    oc_ini_read(p, &in);   /* no file: everything empty */
    if (in.server[0]) parse_server(in.server);
    memcpy(g_saved, in.saved, sizeof g_saved);
    if (in.name[0]) snprintf(g_name, sizeof g_name, "%s", in.name);
    if (in.have_install) memcpy(g_install, in.install, sizeof g_install);
    else {
        random_bytes(g_install, sizeof g_install);
        g_ini_due = 1;
    }
    /* Test overrides: several copies on one PC, each with its own identity and local address. */
    const char *e;
    if ((e = getenv("PSP2I_ONLINE_SERVER")) && *e) parse_server(e);
    if ((e = getenv("PSP2I_ONLINE_NAME")) && *e) snprintf(g_name, sizeof g_name, "%s", e);
    if ((e = getenv("PSP2I_ONLINE_INSTALL")) && *e) {
        const uint64_t a = po_fnv1a64(e, strlen(e)), b = po_fnv1a64(&a, sizeof a);
        for (int i = 0; i < 8; i++) { g_install[i] = (uint8_t)(a >> (8 * i)); g_install[8 + i] = (uint8_t)(b >> (8 * i)); }
    }
    if ((e = getenv("PSP2I_ONLINE_LOCAL")) && *e && parse_ip(e, g_local) == 0) g_bind_local = 1;
    if (!g_saved[0].addr[0]) {   /* SETTINGS > NETWORK: the list starts with the server in use */
        char now[300];
        oc_server(now, sizeof now);
        remember(now);
    }
    char sv[300];
    oc_server(sv, sizeof sv);
    oc_log("server %s%s, name \"%s\"%s%s", sv, g_auto ? " (looks for a server on this network)" : "", g_name,
           g_bind_local ? ", local address " : "", g_bind_local ? e : "");
}


/* SETTINGS > NETWORK (adhoc-readdress): the server, saved at once in
 * Plus1_online.ini; the next connection uses them. */
void oc_server(char *out, size_t cap) {
    if (g_auto) { oc_server_auto_text(g_disc_port, out, cap); return; }
    if (strchr(g_host, ':')) snprintf(out, cap, "[%s]:%d", g_host, g_port);
    else snprintf(out, cap, "%s:%d", g_host, g_port);
}

static int saved_find(const char *addr) {
    for (int i = 0; i < OC_SAVED_SERVERS; i++) if (g_saved[i].addr[0] && !strcmp(g_saved[i].addr, addr)) return i;
    return -1;
}

/* To the front, keeping its name; the oldest falls off a full list. */
static void remember(const char *v) {
    const int at = saved_find(v);
    oc_saved_entry keep;                       /* its name, account and password come along */
    memset(&keep, 0, sizeof keep);
    if (at >= 0) keep = g_saved[at];
    const int from = at >= 0 ? at : OC_SAVED_SERVERS - 1;
    memmove(&g_saved[1], &g_saved[0], sizeof g_saved[0] * (size_t)from);
    g_saved[0] = keep;
    snprintf(g_saved[0].addr, sizeof g_saved[0].addr, "%s", v);
}

void oc_set_server(const char *v) {
    if (!v || !v[0]) return;
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s", v);
    /* [v6]:port as typed or shown: parse_server takes the brackets off the host part */
    char *b = tmp[0] == '[' ? strchr(tmp, ']') : NULL;
    if (b) {
        const int p = b[1] == ':' ? atoi(b + 2) : 0;
        *b = '\0';
        snprintf(g_host, sizeof g_host, "%s", tmp + 1);
        g_auto = 0;
        if (p > 0 && p < 65536) g_port = p;
    } else parse_server(tmp);
    char now[300];
    oc_server(now, sizeof now);
    remember(now);
    save_ini();
    oc_log("server set to %s (SETTINGS > NETWORK): used from the next connection", now);
}

const char *oc_saved_server(int i) { return i >= 0 && i < OC_SAVED_SERVERS && g_saved[i].addr[0] ? g_saved[i].addr : NULL; }
const char *oc_saved_name(int i) { return i >= 0 && i < OC_SAVED_SERVERS && g_saved[i].addr[0] ? g_saved[i].name : NULL; }

void oc_forget_server(const char *addr) {
    const int at = addr ? saved_find(addr) : -1;
    if (at < 0) return;
    memmove(&g_saved[at], &g_saved[at + 1], sizeof g_saved[0] * (size_t)(OC_SAVED_SERVERS - 1 - at));
    memset(&g_saved[OC_SAVED_SERVERS - 1], 0, sizeof g_saved[0]);
    save_ini();
    oc_log("saved server %s removed (SETTINGS > NETWORK)", addr);
}

void oc_name_server(const char *addr, const char *name) {
    const int at = addr ? saved_find(addr) : -1;
    if (at < 0) return;
    snprintf(g_saved[at].name, sizeof g_saved[at].name, "%s", name ? name : "");
    for (char *c = g_saved[at].name; *c; c++) if (*c == '|' || *c < ' ') *c = ' ';
    save_ini();
    oc_log("saved server %s named \"%s\" (SETTINGS > NETWORK)", addr, g_saved[at].name);
}

const char *oc_name(void) { return g_name; }

const char *oc_saved_account(int i) { return i >= 0 && i < OC_SAVED_SERVERS && g_saved[i].addr[0] ? g_saved[i].account : NULL; }
const char *oc_saved_password(int i) { return i >= 0 && i < OC_SAVED_SERVERS && g_saved[i].addr[0] ? g_saved[i].password : NULL; }

void oc_set_account(const char *addr, const char *account, const char *password) {
    if (!addr || !addr[0]) return;
    int at = saved_find(addr);
    if (at < 0) { remember(addr); at = 0; }   /* the server in use but not in the list yet (a test copy's) */
    snprintf(g_saved[at].account, sizeof g_saved[at].account, "%s", account ? account : "");
    snprintf(g_saved[at].password, sizeof g_saved[at].password, "%s", password ? password : "");
    save_ini();
    oc_log("saved server %s: account %s%s (SETTINGS > NETWORK)", addr, g_saved[at].account[0] ? g_saved[at].account : "(none)",
           g_saved[at].password[0] ? ", with a password" : "");
}

/* The account for the server connected to (the saved entry of the current address). Test copies
 * may set PSP2I_ONLINE_ACCOUNT and PSP2I_ONLINE_PASSWORD instead. */
static void current_account(char *account, size_t acap, char *password, size_t pcap) {
    char now[300];
    oc_server(now, sizeof now);
    const int at = saved_find(now);
    snprintf(account, acap, "%s", at >= 0 ? g_saved[at].account : "");
    snprintf(password, pcap, "%s", at >= 0 ? g_saved[at].password : "");
    const char *e;
    if ((e = getenv("PSP2I_ONLINE_ACCOUNT")) && *e) snprintf(account, acap, "%s", e);
    if ((e = getenv("PSP2I_ONLINE_PASSWORD")) && *e) snprintf(password, pcap, "%s", e);
}

/* ---- The connection ---------------------------------------------------------------------- */

typedef struct qmsg { struct qmsg *next; int channel; size_t len; uint8_t data[]; } qmsg;
typedef struct { qmsg *head, *tail; int n; } queue;

static oc_lock g_lock;
static int g_ready_lock;
static volatile int g_want;          /* 1: be connected */
static volatile int g_state = OC_IDLE;
static char g_why[256];
static int g_code;
static oc_identity g_id;
static queue g_out, g_in[OC_QUEUES];
static uint32_t g_req = 1;
#ifdef _WIN32
static HANDLE g_thread;
#else
static pthread_t g_thread;
static int g_thread_on;
#endif

typedef struct { uint8_t *data; uint32_t len, have, version; int complete; uint32_t req; } text;
static text g_text[5];   /* by PO_CONTENT_*: the two texts, and [PO_CONTENT_FRAME] the lobby screens' GIM */

static void q_push(queue *q, int channel, const void *data, size_t len) {
    qmsg *m = (qmsg *)malloc(sizeof *m + len);
    if (!m) return;
    m->next = NULL;
    m->channel = channel;
    m->len = len;
    memcpy(m->data, data, len);
    if (q->tail) q->tail->next = m; else q->head = m;
    q->tail = m;
    q->n++;
}

static qmsg *q_pop(queue *q) {
    qmsg *m = q->head;
    if (!m) return NULL;
    q->head = m->next;
    if (!q->head) q->tail = NULL;
    q->n--;
    return m;
}

static void q_clear(queue *q) {
    qmsg *m;
    while ((m = q_pop(q)) != NULL) free(m);
}

static void ensure_lock(void) {
    if (!g_ready_lock) { lock_init(&g_lock); g_ready_lock = 1; }
}

/* The server's drop table changes (TABLES, docs/protocol.md 4.13): the network thread collects
 * them (a message with flag 1 starts over) and publishes the whole set with a new version number;
 * the game takes a copy when the number changes. Under g_lock, which the game only tries. */
static uint8_t *g_tab, *g_tab_build;
static size_t g_tab_len, g_tab_build_len;
static volatile uint32_t g_tab_version;

uint32_t oc_tables_version(void) { return g_tab_version; }

int oc_tables_copy(uint8_t **out, size_t *len, uint32_t *version) {
    ensure_lock();
    if (!try_lock(&g_lock)) return 0;
    *out = NULL;
    *len = g_tab_len;
    *version = g_tab_version;
    if (g_tab_len && (*out = malloc(g_tab_len)) != NULL) memcpy(*out, g_tab, g_tab_len);
    unlock(&g_lock);
    return 1;
}

static void tables_got(const uint8_t *d, size_t n) {
    po_r r;
    po_r_init(&r, d, n);
    po_r_u8(&r);
    const int first = po_r_u8(&r) & 1;
    const uint32_t count = po_r_u16(&r);
    if (r.err || n < 4) return;
    const size_t body = n - 4;   /* the patches, as they come: u16 table, u8 kind, u16 row, bytes */
    if (first) { free(g_tab_build); g_tab_build = NULL; g_tab_build_len = 0; }
    uint8_t *nb = realloc(g_tab_build, g_tab_build_len + body + 1);
    if (!nb) return;
    g_tab_build = nb;
    memcpy(g_tab_build + g_tab_build_len, d + 4, body);
    g_tab_build_len += body;
    ensure_lock();
    lock(&g_lock);
    free(g_tab);
    g_tab = g_tab_build_len ? malloc(g_tab_build_len) : NULL;
    g_tab_len = g_tab ? g_tab_build_len : 0;
    if (g_tab) memcpy(g_tab, g_tab_build, g_tab_len);
    g_tab_version++;
    unlock(&g_lock);
    oc_log("drop tables: %u changed rows from the server%s", count, first ? "" : " (more)");
}

static void tables_reset(void) {
    if (!g_tab_len && !g_tab_build_len) return;
    ensure_lock();
    lock(&g_lock);
    free(g_tab); g_tab = NULL; g_tab_len = 0;
    free(g_tab_build); g_tab_build = NULL; g_tab_build_len = 0;
    g_tab_version++;
    unlock(&g_lock);
    oc_log("drop tables: the game's own (not connected)");
}


uint32_t oc_next_req(void) {
    ensure_lock();
    lock(&g_lock);
    const uint32_t r = g_req++;
    if (!g_req) g_req = 1;
    unlock(&g_lock);
    return r;
}

static void set_failed(const char *why, int code) {
    lock(&g_lock);
    snprintf(g_why, sizeof g_why, "%s", why);
    g_code = code;
    g_state = OC_FAILED;
    unlock(&g_lock);
    oc_log("%s", why);
}

/* This connection's account and password (from the saved server, at HELLO). */
static char g_conn_account[PO_ACCOUNT_MAX + 1], g_conn_password[OC_PASSWORD], g_conn_host[300];
static volatile int g_reconnect;   /* oc_start: the server or the account changed since this connection logged in */

/* The protocol version this game sends: PO_VERSION, or PSP2I_TEST_PROTOCOL for a test of the
 * "update your game" message (docs/protocol.md 5). */
static int my_version(void) {
    static int v;
    if (!v) {
        const char *t = getenv("PSP2I_TEST_PROTOCOL");
        const int n = t ? atoi(t) : 0;
        v = n > 0 && n < 65536 ? n : PO_VERSION;
        if (v != PO_VERSION) oc_log("PSP2I_TEST_PROTOCOL: this game claims protocol %d (its own is %d)", v, PO_VERSION);
    }
    return v;
}

static void send_now(ENetPeer *peer, int channel, const uint8_t *data, size_t len) {
    const enet_uint32 flags = channel == PO_CH_ROOM ? (ENET_PACKET_FLAG_UNSEQUENCED | ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT)
                                                    : ENET_PACKET_FLAG_RELIABLE;
    ENetPacket *p = enet_packet_create(data, len, flags);
    if (p && enet_peer_send(peer, (enet_uint8)channel, p) != 0) enet_packet_destroy(p);
}

static void hello(ENetPeer *peer) {
    uint8_t b[256 + PO_PLUGINS_MAX * (PO_PLUGIN_NAME_MAX + PO_PLUGIN_VER_MAX + 2 + 32)];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_HELLO);
    po_w_bytes(&w, PO_MAGIC, 4);
    po_w_u16(&w, (uint32_t)my_version());
    po_w_bytes(&w, g_install, PO_INSTALL_ID);
    po_w_str(&w, g_name, 32);
    po_w_bytes(&w, g_local, 4);
    po_w_str(&w, "psp2i " __DATE__, PO_LABEL_MAX);
    po_w_u32(&w, 0);
    {
        char acc[PO_ACCOUNT_MAX + 1], pw[OC_PASSWORD];
        current_account(acc, sizeof acc, pw, sizeof pw);
        lock(&g_lock);
        snprintf(g_conn_account, sizeof g_conn_account, "%s", acc);
        snprintf(g_conn_password, sizeof g_conn_password, "%s", pw);
        oc_server(g_conn_host, sizeof g_conn_host);   /* the setting ("auto" stays "auto"), compared in oc_start */
        unlock(&g_lock);
    }
    po_w_str(&w, g_conn_account, PO_ACCOUNT_MAX);   /* protocol 2: "" none; a server with accounts off ignores it */
    {   /* protocol 3: the loaded plugins, name, version and SHA-256 of each file (docs/protocol.md 4.1) */
        oc_plugin pl[PO_PLUGINS_MAX];
        int n = g_plugins ? g_plugins(pl, PO_PLUGINS_MAX) : 0;
        if (n < 0) n = 0;
        if (n > PO_PLUGINS_MAX) n = PO_PLUGINS_MAX;
        po_w_u8(&w, (uint32_t)n);
        for (int i = 0; i < n; i++) {
            pl[i].name[sizeof pl[i].name - 1] = pl[i].version[sizeof pl[i].version - 1] = '\0';
            po_w_str(&w, pl[i].name, PO_PLUGIN_NAME_MAX);
            po_w_str(&w, pl[i].version, PO_PLUGIN_VER_MAX);
            po_w_bytes(&w, pl[i].sha256, 32);
        }
        if (n) oc_log("hello reports %d plugin(s), %s first", n, pl[0].name);
    }
    send_now(peer, PO_CH_CONTROL, w.p, w.len);
    if (g_conn_account[0]) oc_log("hello with the account %s", g_conn_account);
}

/* CHALLENGE (docs/protocol.md 4.1): log in, or sign up, with this connection's password. The
 * slow key derivation runs here, on the network thread. 0 answered, -1 failed (said why). */
static int answer_challenge(ENetPeer *peer, const uint8_t *d, size_t n) {
    po_r r;
    po_r_init(&r, d, n);
    po_r_u8(&r);
    const uint32_t kind = po_r_u8(&r);
    char account[PO_ACCOUNT_MAX + 1];
    po_r_str(&r, account, PO_ACCOUNT_MAX);
    uint8_t salt[PO_SALT], nonce[PO_NONCE], ck[PO_KEY], sk[PO_KEY], cn[PO_NONCE], v[PO_KEY];
    po_r_bytes(&r, salt, PO_SALT);
    const uint32_t iter = po_r_u32(&r);
    po_r_bytes(&r, nonce, PO_NONCE);
    if (!po_r_done(&r) || (kind != 1 && kind != 2) || iter < PO_ITER_MIN || iter > PO_ITER_MAX) {
        set_failed("The server's login was not understood.", PO_E_BAD_HELLO);
        return -1;
    }
    if (!po_password_ok(g_conn_password)) {
        const char *t = !g_conn_password[0] ? "Set a password for your account on Settings > NETWORK (6 or more characters)."
                                            : "Your password must be 6 to 63 characters: change it on Settings > NETWORK.";
        set_failed(t, PO_E_ACCOUNT_BAD);
        if (g_notice) g_notice(t, 20000, 0xFF8060u);
        return -1;
    }
    const uint32_t t0 = enet_time_get();
    po_login_keys(g_conn_password, salt, iter, ck, sk);
    if (po_random(cn, sizeof cn) != 0) { set_failed("No random bytes for the login.", PO_E_BAD_HELLO); return -1; }
    if (kind == 1) po_login_proof(ck, sk, account, nonce, cn, salt, iter, v);
    else memcpy(v, sk, PO_KEY);   /* sign-up: the stored key, never the password (docs/protocol.md 4.1) */
    uint8_t b[128];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_AUTH);
    po_w_u8(&w, kind);
    po_w_bytes(&w, cn, PO_NONCE);
    po_w_bytes(&w, v, PO_KEY);
    send_now(peer, PO_CH_CONTROL, w.p, w.len);
    memset(ck, 0, sizeof ck);
    oc_log("%s the account %s (%u iterations, %u ms)", kind == 1 ? "logging in to" : "signing up for", account, iter,
           (unsigned)(enet_time_get() - t0));
    return 0;
}

static void fetch_text(ENetPeer *peer, int kind) {
    uint8_t b[16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_CONTENT_GET);
    lock(&g_lock);
    const uint32_t req = g_req++;
    g_text[kind].req = req;
    g_text[kind].complete = 0;
    unlock(&g_lock);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)kind);
    po_w_u32(&w, 0);
    send_now(peer, PO_CH_CONTROL, w.p, w.len);
}

static int texts_ready(void) { return g_text[PO_CONTENT_TERMS].complete && g_text[PO_CONTENT_NOTICES].complete; }

static void on_content(const uint8_t *d, size_t n) {
    po_r r;
    po_r_init(&r, d, n);
    po_r_u8(&r);
    const uint32_t req = po_r_u32(&r);
    const uint32_t kind = po_r_u8(&r);
    po_r_u32(&r);
    const uint32_t version = po_r_u32(&r), total = po_r_u32(&r), off = po_r_u32(&r);
    static uint8_t part[PO_CONTENT_PART];
    const size_t len = po_r_blob(&r, part, sizeof part);
    if (!po_r_done(&r) || (kind != PO_CONTENT_TERMS && kind != PO_CONTENT_NOTICES && kind != PO_CONTENT_FRAME) ||
        total > (kind == PO_CONTENT_FRAME ? 262144u : 65536u)) return;
    lock(&g_lock);
    text *t = &g_text[kind];
    if (req == t->req) {
        if (off == 0) {
            free(t->data);
            t->data = (uint8_t *)malloc(total ? total : 1);
            t->len = t->data ? total : 0;
            t->have = 0;
            t->version = version;
        }
        if (t->data && off == t->have && off + len <= t->len) {
            memcpy(t->data + off, part, len);
            t->have += (uint32_t)len;
            if (t->have >= t->len) t->complete = 1;
        }
    }
    unlock(&g_lock);
}

static void on_message(ENetPeer *peer, int channel, const uint8_t *d, size_t n) {
    if (!n) return;
    switch (d[0]) {
    case PO_WELCOME: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        oc_identity id;
        memset(&id, 0, sizeof id);
        po_r_u16(&r);
        id.session = po_r_u32(&r);
        id.user = po_r_u32(&r);
        po_r_bytes(&r, id.mac, 6);
        po_r_str(&r, id.online_id, PO_NAME_MAX);
        id.login_key = po_r_u32(&r);
        po_r_str(&r, id.server_name, PO_LABEL_MAX);
        id.players = (int)po_r_u16(&r);
        id.max_players = (int)po_r_u16(&r);
        id.lobby_size = (int)po_r_u8(&r);
        id.party_size = (int)po_r_u8(&r);
        po_r_u64(&r);
        po_r_str(&r, id.account, PO_ACCOUNT_MAX);   /* protocol 2 */
        id.role = (int)po_r_u8(&r);
        if (!po_r_done(&r)) { set_failed("The server's answer was not understood.", PO_E_BAD_HELLO); return; }
        memcpy(id.local_ip, g_local, 4);
        lock(&g_lock);
        g_id = id;
        unlock(&g_lock);
        if (id.account[0]) oc_log("logged in: account %s (%s)", id.account, id.role == 2 ? "admin" : id.role == 1 ? "moderator" : "player");
        oc_log("on \"%s\" as %s (user %u, MAC %02X:%02X:%02X:%02X:%02X:%02X); %d of %d players", id.server_name,
               id.online_id, id.user, id.mac[0], id.mac[1], id.mac[2], id.mac[3], id.mac[4], id.mac[5], id.players, id.max_players);
        fetch_text(peer, PO_CONTENT_TERMS);
        fetch_text(peer, PO_CONTENT_NOTICES);
        fetch_text(peer, PO_CONTENT_FRAME);     /* the lobby screens' picture (id 0) */
        return;
    }
    case PO_REFUSE: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        const int code = (int)po_r_u16(&r);
        const unsigned server_version = po_r_u16(&r);
        char text[PO_TEXT_MAX + 1];
        po_r_str(&r, text, PO_TEXT_MAX);
        /* A version refusal is worded here, from the server's version: it reads right on any
           server, old or new (docs/protocol.md 5). */
        if (code == PO_E_VERSION && server_version && server_version != (unsigned)my_version())
            po_version_text(text, sizeof text, server_version, (unsigned)my_version());
        char why[300];
        snprintf(why, sizeof why, "the server refused: %s", text);
        set_failed(why, code ? code : PO_E_BAD_HELLO);
        /* The player reads why on screen (banned, full, version), not only in the log. */
        if (g_notice && text[0]) g_notice(text, 20000, 0xFF8060u);
        return;
    }
    case PO_NOTICE: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        po_r_u8(&r);
        char text[PO_TEXT_MAX + 1];
        po_r_str(&r, text, PO_TEXT_MAX);
        oc_log("the server says: %s", text);
        if (g_notice && text[0]) g_notice(text, 20000, 0xFF8060u);
        return;
    }
    case PO_ANNOUNCE: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        po_r_u8(&r); /* flags */
        const uint32_t rgb = po_r_u32(&r) & 0xFFFFFFu;
        uint32_t ms = po_r_u16(&r);
        char text[PO_ANNOUNCE_MAX + 1];
        po_r_str(&r, text, PO_ANNOUNCE_MAX);
        if (!po_r_done(&r) || !text[0]) return;
        if (ms < 3000) ms = 3000;
        if (ms > 30000) ms = 30000;
        oc_log("announcement (#%06X, %u ms): %s", rgb, ms, text);
        if (g_notice) g_notice(text, ms, rgb);
        return;
    }
    case PO_RATES: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        po_r_u8(&r); /* flags */
        const uint32_t count = po_r_u8(&r);
        uint32_t v[OC_RATES];
        for (int i = 0; i < OC_RATES; i++) v[i] = 1000;
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t x = po_r_u32(&r);
            if (i < OC_RATES) v[i] = x > 100000u ? 100000u : x;
        }
        if (!po_r_done(&r)) return;
        for (int i = 0; i < OC_RATES; i++) g_rates[i] = v[i];
        oc_log("rates: experience x%.3g, drops x%.3g, rare drops x%.3g, meseta x%.3g, type points x%.3g", v[0] / 1000.0,
               v[1] / 1000.0, v[2] / 1000.0, v[3] / 1000.0, v[4] / 1000.0);
        return;
    }
    case PO_TABLES:
        tables_got(d, n);
        return;
    case PO_DROP: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        const uint32_t req = po_r_u32(&r);
        po_r_u8(&r); /* flags */
        const uint32_t code = po_r_u32(&r);
        if (r.err || !req) return;
        g_drop_code = code;
        g_drop_req = req;
        oc_log("drop: the server asks for item %08X at our feet (#%u)", code, req);
        return;
    }
    case PO_MOVEMENT: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        po_r_u8(&r); /* flags */
        const uint32_t v = po_r_u8(&r);
        if (r.err) return;
        g_move_rate = v;
        oc_log("movement: the server allows %u updates a second%s", v, v ? "" : " (no limit: ours)");
        return;
    }
    case PO_CHALLENGE:
        if (answer_challenge(peer, d, n) != 0) enet_peer_disconnect(peer, 0);
        return;
    case PO_COMMAND_REPLY: {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        po_r_u32(&r);
        const uint32_t ok = po_r_u8(&r);
        char text[PO_TEXT_MAX + 1];
        po_r_str(&r, text, PO_TEXT_MAX);
        if (!po_r_done(&r)) return;
        oc_log("command answer (%s): %s", ok ? "done" : "not done", text);
        if (g_notice && text[0]) g_notice(text, 12000, ok ? 0x80FFA0u : 0xFFB060u);
        return;
    }
    case PO_CONTENT_PART_M: on_content(d, n); return;
    case PO_CONTENT_CHANGED:
        if (n >= 2 && (d[1] == PO_CONTENT_TERMS || d[1] == PO_CONTENT_NOTICES || d[1] == PO_CONTENT_FRAME)) fetch_text(peer, d[1]);
        return;
    case PO_EV_MAIL: case PO_EV_CARD:
        lock(&g_lock);
        if (g_in[OC_Q_MAIL].n < 64) q_push(&g_in[OC_Q_MAIL], channel, d, n);
        unlock(&g_lock);
        return;
    case PO_ROOM_DGRAM: case PO_ROOM_STREAM:
        lock(&g_lock);
        if (g_in[OC_Q_ROOM].n < 4096) q_push(&g_in[OC_Q_ROOM], channel, d, n);
        unlock(&g_lock);
        return;
    default:
        lock(&g_lock);
        q_push(&g_in[OC_Q_CONTROL], channel, d, n);
        unlock(&g_lock);
        return;
    }
}

/* ---- LAN party: server=auto (docs/protocol.md 7) ----------------------------------------- */

#define LAN_ADDRS 16
/* This PC's IPv4 addresses and their networks' broadcast addresses (network order), loopback left
 * out. Returns how many of each (up to LAN_ADDRS). */
static int lan_interfaces(ENetSocket k, enet_uint32 *mine, enet_uint32 *bcast) {
    int n = 0;
#ifdef _WIN32
    INTERFACE_INFO list[LAN_ADDRS];
    DWORD bytes = 0;
    if (WSAIoctl(k, SIO_GET_INTERFACE_LIST, NULL, 0, list, sizeof list, &bytes, NULL, NULL) != 0) return 0;
    const int count = (int)(bytes / sizeof list[0]);
    for (int i = 0; i < count && n < LAN_ADDRS; i++) {
        const u_long fl = list[i].iiFlags;
        if (!(fl & IFF_UP) || (fl & IFF_LOOPBACK) || list[i].iiAddress.AddressIn.sin_family != AF_INET) continue;
        const enet_uint32 a = list[i].iiAddress.AddressIn.sin_addr.s_addr, m = list[i].iiNetmask.AddressIn.sin_addr.s_addr;
        mine[n] = a;
        bcast[n] = (fl & IFF_BROADCAST) ? (a & m) | ~m : 0;
        n++;
    }
#else   /* (Linux: not built or run yet) */
    (void)k;
    struct ifaddrs *all = NULL;
    if (getifaddrs(&all) != 0) return 0;
    for (struct ifaddrs *i = all; i && n < LAN_ADDRS; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !(i->ifa_flags & IFF_UP) || (i->ifa_flags & IFF_LOOPBACK)) continue;
        mine[n] = ((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr;
        bcast[n] = (i->ifa_flags & IFF_BROADCAST) && i->ifa_broadaddr ? ((struct sockaddr_in *)i->ifa_broadaddr)->sin_addr.s_addr : 0;
        n++;
    }
    freeifaddrs(all);
#endif
    return n;
}

/* Ask the home network for a server: a request to 127.0.0.1 (a server on this PC), to
 * 255.255.255.255 and to each network's broadcast address, sent three times within the wait (a
 * lost datagram), then up to LAN_WAIT_MS for answers. The first answer with this game's protocol
 * wins; without one, the first answer of another protocol (the server's refusal then tells the
 * player which side to update). A server on this PC is reached through 127.0.0.1. 0 and
 * g_target / g_target_port set, or -1. PSP2I_LAN_NO_LOOPBACK=1 (tests): no request to 127.0.0.1,
 * so a server on this PC must answer the broadcast. */
#define LAN_WAIT_MS 1000
static int lan_find(char *name, size_t ncap) {
    ENetSocket k = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (k == ENET_SOCKET_NULL) { oc_log("LAN: no UDP socket"); return -1; }
    ENetAddress any;
    memset(&any, 0, sizeof any);
    any.host = ENET_HOST_ANY;
    if (enet_socket_bind(k, &any) != 0 || enet_socket_set_option(k, ENET_SOCKOPT_NONBLOCK, 1) != 0 ||
        enet_socket_set_option(k, ENET_SOCKOPT_BROADCAST, 1) != 0) {
        enet_socket_destroy(k);
        oc_log("LAN: the UDP socket would not open for broadcasts");
        return -1;
    }
    enet_uint32 mine[LAN_ADDRS], bc[LAN_ADDRS];
    const int nif = lan_interfaces(k, mine, bc);
    enet_uint32 to[LAN_ADDRS + 2];
    int nto = 0;
    const char *e = getenv("PSP2I_LAN_NO_LOOPBACK");
    if (!(e && *e == '1')) to[nto++] = ENET_HOST_TO_NET_32(0x7F000001u);
    to[nto++] = ENET_HOST_BROADCAST;
    for (int i = 0; i < nif; i++) {
        int dup = !bc[i];
        for (int j = 0; j < nto && !dup; j++) dup = to[j] == bc[i];
        if (!dup) to[nto++] = bc[i];
    }
    uint32_t nonce;
    random_bytes((uint8_t *)&nonce, sizeof nonce);
    uint8_t req[PO_DISC_REQ_LEN];
    po_disc_request(req, (uint16_t)my_version(), nonce);
    oc_log("LAN: looking for a server on UDP port %d (%d address(es) asked)", g_disc_port, nto);
    po_disc_answer best, other;
    enet_uint32 best_ip = 0, other_ip = 0;
    int have = 0, have_other = 0, sends = 0, answers = 0;
    const enet_uint32 t0 = enet_time_get();
    while (!have && g_want && enet_time_get() - t0 < LAN_WAIT_MS) {
        if (sends < 3 && enet_time_get() - t0 >= (enet_uint32)sends * 300u) {
            for (int i = 0; i < nto; i++) {
                ENetAddress a;
                a.host = to[i];
                a.port = (enet_uint16)g_disc_port;
                ENetBuffer b;
                b.data = req;
                b.dataLength = sizeof req;
                enet_socket_send(k, &a, &b, 1);   /* a network that refuses a broadcast just gets none */
            }
            sends++;
        }
        enet_uint32 wait = ENET_SOCKET_WAIT_RECEIVE;
        if (enet_socket_wait(k, &wait, 20) != 0 || !(wait & ENET_SOCKET_WAIT_RECEIVE)) continue;
        for (;;) {
            uint8_t in[PO_DISC_ANS_MAX + 1];
            ENetAddress from;
            ENetBuffer b;
            b.data = in;
            b.dataLength = sizeof in;
            const int n = enet_socket_receive(k, &from, &b, 1);
            if (n == 0 || n == -1) break;
            po_disc_answer an;
            const uint8_t *ip = (const uint8_t *)&from.host;
            if (n < 0 || po_disc_read_answer(in, (size_t)n, &an) != 0 || an.nonce != nonce || !po_disc_local_addr(ip)) continue;
            if (answers++ < 8)
                oc_log("LAN: %u.%u.%u.%u answered: \"%s\", game port %u, %u of %u players, protocol %u", ip[0], ip[1], ip[2], ip[3],
                       an.name, an.port, an.players, an.max_players, an.version);
            if (an.version == (uint16_t)my_version()) { best = an; best_ip = from.host; have = 1; break; }
            if (!have_other) { other = an; other_ip = from.host; have_other = 1; }
        }
    }
    enet_socket_destroy(k);
    if (!have && have_other) { best = other; best_ip = other_ip; have = 1; }
    if (!have) return -1;
    int on_this_pc = (ENET_NET_TO_HOST_32(best_ip) >> 24) == 127;
    for (int i = 0; i < nif && !on_this_pc; i++) on_this_pc = mine[i] == best_ip;
    const uint8_t *ip = (const uint8_t *)&best_ip;
    if (on_this_pc) snprintf(g_target, sizeof g_target, "127.0.0.1");
    else snprintf(g_target, sizeof g_target, "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
    g_target_port = best.port;
    snprintf(name, ncap, "%s", best.name);
    oc_log("LAN: using \"%s\" at %u.%u.%u.%u%s", best.name, ip[0], ip[1], ip[2], ip[3], on_this_pc ? " (this PC: through 127.0.0.1)" : "");
    return 0;
}

#ifdef _WIN32
static DWORD WINAPI net_thread(LPVOID arg)
#else
static void *net_thread(void *arg)
#endif
{
    (void)arg;
    ENetHost *host = NULL;
    ENetPeer *peer = NULL;
    uint32_t t_connect = 0;
    int welcomed = 0;
    for (;;) {
        if (!g_want || g_reconnect) {
            g_reconnect = 0;   /* a new login asked for (oc_start): this connection goes, the next loop connects again */
            if (host) {
                if (peer) {
                    enet_peer_disconnect(peer, 0);
                    ENetEvent e;
                    const uint32_t t0 = enet_time_get();
                    while (enet_time_get() - t0 < 300 && enet_host_service(host, &e, 20) >= 0)
                        if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
                        else if (e.type == ENET_EVENT_TYPE_DISCONNECT) break;
                }
                enet_host_destroy(host);
                host = NULL;
                peer = NULL;
                lock(&g_lock);
                if (g_state != OC_FAILED) g_state = OC_IDLE;
                q_clear(&g_out);
                unlock(&g_lock);
                oc_log("disconnected");
                rates_reset();
            }
            sleep_ms(20);
            continue;
        }
        if (!host) {
            lock(&g_lock);
            const int st = g_state;
            unlock(&g_lock);
            if (st == OC_FAILED) { sleep_ms(20); continue; } /* until oc_stop() and oc_start() again */
            snprintf(g_target, sizeof g_target, "%s", g_host);
            g_target_port = g_port;
            if (g_auto) {
                char found[PO_LABEL_MAX + 1];
                if (lan_find(found, sizeof found) != 0) {
                    if (!g_want) continue;
                    static const char NONE[] = "No server answered on this network (LAN party). Ask the server's owner for "
                                               "its address and type it in F1 > SETTINGS > NETWORK > INTERNET SERVER.";
                    set_failed(NONE, 0);
                    if (g_notice) g_notice(NONE, 20000, 0xFF8060u);
                    continue;
                }
                if (g_notice) {
                    char t[PO_LABEL_MAX + 64];
                    snprintf(t, sizeof t, "Found %s on this network.", found);
                    g_notice(t, 6000, 0x80FFA0u);
                }
            }
            ENetAddress local, *lp = NULL;
            if (g_bind_local) {
                memset(&local, 0, sizeof local);
                local.host = (enet_uint32)g_local[0] | (enet_uint32)g_local[1] << 8 | (enet_uint32)g_local[2] << 16 | (enet_uint32)g_local[3] << 24;
                local.port = 0;
                lp = &local;
            }
            host = enet_host_create(lp, 1, PO_CHANNELS, 0, 0);
            ENetAddress a;
            memset(&a, 0, sizeof a);
            if (!host || enet_address_set_host(&a, g_target) != 0) {
                if (host) enet_host_destroy(host);
                host = NULL;
                set_failed("The server's address could not be found.", 0);
                continue;
            }
            host->maximumPacketSize = PO_PACKET_MAX;
            a.port = (enet_uint16)g_target_port;
            peer = enet_host_connect(host, &a, PO_CHANNELS, (enet_uint32)my_version());
            if (!peer) {
                enet_host_destroy(host);
                host = NULL;
                set_failed("Could not start a connection.", 0);
                continue;
            }
            enet_peer_timeout(peer, 0, 5000, 15000);
            t_connect = enet_time_get();
            welcomed = 0;
            lock(&g_lock);
            for (int i = 0; i < 5; i++) { free(g_text[i].data); memset(&g_text[i], 0, sizeof g_text[i]); }
            for (int i = 0; i < OC_QUEUES; i++) q_clear(&g_in[i]);
            g_state = OC_CONNECTING;
            unlock(&g_lock);
            oc_log("connecting to %s:%d", g_target, g_target_port);
        }
        /* Out. */
        lock(&g_lock);
        qmsg *list = g_out.head;
        g_out.head = g_out.tail = NULL;
        g_out.n = 0;
        unlock(&g_lock);
        while (list) {
            qmsg *next = list->next;
            if (peer && welcomed) send_now(peer, list->channel, list->data, list->len);
            free(list);
            list = next;
        }
        /* In. */
        ENetEvent e;
        int rc = enet_host_service(host, &e, 5);
        while (rc > 0) {
            if (e.type == ENET_EVENT_TYPE_CONNECT) {
                oc_log("connected; saying hello");
                hello(peer);
            } else if (e.type == ENET_EVENT_TYPE_RECEIVE) {
                on_message(peer, e.channelID, e.packet->data, e.packet->dataLength);
                if (peer) g_rtt_ms = peer->roundTripTime;
                if (e.packet->dataLength && e.packet->data[0] == PO_WELCOME) welcomed = 1;
                enet_packet_destroy(e.packet);
            } else if (e.type == ENET_EVENT_TYPE_DISCONNECT) {
                lock(&g_lock);
                const int st = g_state;
                unlock(&g_lock);
                if (st == OC_CONNECTING && !welcomed) set_failed("No server answered.", 0);
                else if (st != OC_FAILED) set_failed("The connection to the server was lost.", 0);
                rates_reset();
                enet_host_destroy(host);
                host = NULL;
                peer = NULL;
                break;
            }
            rc = enet_host_check_events(host, &e);
        }
        if (!host) continue;
        lock(&g_lock);
        if (g_state == OC_CONNECTING && welcomed && texts_ready()) {
            g_state = OC_READY;
            unlock(&g_lock);
            oc_log("ready (texts: %u and %u bytes)", g_text[PO_CONTENT_TERMS].len, g_text[PO_CONTENT_NOTICES].len);
        } else unlock(&g_lock);
        if (!welcomed && enet_time_get() - t_connect > 6000) {
            lock(&g_lock);
            const int st = g_state;
            unlock(&g_lock);
            if (st == OC_CONNECTING) {
                set_failed("No server answered.", 0);
                enet_peer_reset(peer);
                enet_host_destroy(host);
                host = NULL;
                peer = NULL;
            }
        }
    }
#ifdef _WIN32
    return 0;
#else
    return NULL;
#endif
}

void oc_start(void) {
    if (g_ini_due) {
        g_ini_due = 0;
        char p[700];
        ini_path(p, sizeof p);
        save_ini();
        oc_log("a new install id was made and saved (%s)", p);
    }
    ensure_lock();
    lock(&g_lock);
    if (g_state == OC_FAILED) { g_state = OC_IDLE; g_why[0] = '\0'; g_code = 0; }
    /* Connected already (the game keeps the connection after backing out to the title): if the
     * server, the account or its password changed on Settings > NETWORK since this connection
     * logged in, log in again, so the new ones are what the server checks. */
    if (g_state == OC_READY || g_state == OC_CONNECTING) {
        char acc[PO_ACCOUNT_MAX + 1], pw[OC_PASSWORD], hp[300];
        current_account(acc, sizeof acc, pw, sizeof pw);
        oc_server(hp, sizeof hp);
        if (g_conn_host[0] && (strcmp(acc, g_conn_account) || strcmp(pw, g_conn_password) || strcmp(hp, g_conn_host))) {
            g_reconnect = 1;
            g_state = OC_CONNECTING;   /* not READY: the network dialog waits for the new login */
            unlock(&g_lock);
            oc_log("the server or the account changed since this connection logged in: connecting again");
            lock(&g_lock);
        }
    }
    unlock(&g_lock);
    g_want = 1;
#ifdef _WIN32
    if (!g_thread) {
        static int enet_up;
        if (!enet_up) enet_up = enet_initialize() == 0;
        g_thread = CreateThread(NULL, 0, net_thread, NULL, 0, NULL);
    }
#else
    if (!g_thread_on) {
        static int enet_up;
        if (!enet_up) enet_up = enet_initialize() == 0;
        g_thread_on = pthread_create(&g_thread, NULL, net_thread, NULL) == 0;
    }
#endif
}

void oc_stop(void) { g_want = 0; }

int oc_state(char *why, size_t cap, int *code) {
    ensure_lock();
    lock(&g_lock);
    const int st = g_state;
    if (why && cap) snprintf(why, cap, "%s", g_why);
    if (code) *code = g_code;
    unlock(&g_lock);
    return st;
}

int oc_identity_get(oc_identity *out) {
    ensure_lock();
    lock(&g_lock);
    *out = g_id;
    const int ok = g_state == OC_READY || g_state == OC_CONNECTING;
    unlock(&g_lock);
    return ok && out->user ? 0 : -1;
}

uint8_t *oc_text(int kind, uint32_t *len) {
    if (kind < 0 || kind > PO_CONTENT_FRAME || kind == PO_CONTENT_SCREENS) return NULL;
    ensure_lock();
    lock(&g_lock);
    uint8_t *copy = NULL;
    text *t = &g_text[kind];
    if (t->complete) {
        copy = (uint8_t *)malloc(t->len + 1);
        if (copy) { memcpy(copy, t->data, t->len); copy[t->len] = 0; *len = t->len; }
    }
    unlock(&g_lock);
    return copy;
}

int oc_send(int channel, const void *data, size_t len) {
    if (len > PO_PACKET_MAX) return -1;
    ensure_lock();
    lock(&g_lock);
    const int ok = g_state == OC_READY || g_state == OC_CONNECTING;
    if (ok) q_push(&g_out, channel, data, len);
    unlock(&g_lock);
    return ok ? 0 : -1;
}

size_t oc_recv(int q, void *buf, size_t cap, int try_only) {
    if (q < 0 || q >= OC_QUEUES) return 0;
    ensure_lock();
    if (try_only) { if (!try_lock(&g_lock)) return 0; }
    else lock(&g_lock);
    qmsg *m = q_pop(&g_in[q]);
    unlock(&g_lock);
    if (!m) return 0;
    const size_t n = m->len < cap ? m->len : cap;
    memcpy(buf, m->data, n);
    free(m);
    return n;
}

int oc_command(const char *line) {
    uint8_t b[PO_COMMAND_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_COMMAND);
    po_w_u32(&w, oc_next_req());
    po_w_str(&w, line, PO_COMMAND_MAX);
    if (w.err) return -1;
    return oc_send(PO_CH_CONTROL, w.p, w.len);
}
