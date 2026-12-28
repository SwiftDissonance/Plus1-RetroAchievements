/* The server behind "InfinityPlus1 Server.exe": server_iface.h on the server library
 * (server/include/psp2i_server.h).
 *
 * The library is single-threaded: everything that touches the server runs on the window's server
 * thread, in srvw_run(). After each p2s_service() call that thread copies the status and the player
 * list into a snapshot under a lock (srvw_status, srvw_players read it), and it carries out what
 * the window asked for meanwhile: a command line, a kick, a ban, an unban, an announcement, the
 * bans or the audit log, handed over under the same lock (the window's thread waits for the
 * answer, at most a few service rounds).
 *
 * Folders: the window's own is server\ next to the exe (its settings); the server's data folder
 * is server\data inside it (the server's data_dir): the player texts (terms.txt, notices.txt,
 * checked by the server every second), bans.txt and audit.log. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "psp2i_server.h"
#include "psp2i_gamedata.h"
#include "server_iface.h"

#define MAX_SNAP 4000

static CRITICAL_SECTION g_lock;
static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_lock(PINIT_ONCE o, PVOID p, PVOID *c) {
    (void)o; (void)p; (void)c;
    InitializeCriticalSection(&g_lock);
    return TRUE;
}
static void lock(void) { InitOnceExecuteOnce(&g_once, init_lock, NULL, NULL); EnterCriticalSection(&g_lock); }
static void unlock(void) { LeaveCriticalSection(&g_lock); }

/* the snapshot (server thread -> window) */
static int g_running;
static srvw_status_t g_st;
static p2s_player *g_pl;
static int g_npl;
static volatile LONG g_admin_changes;
static p2s_rates g_live, g_saved;             /* the rates, as of the last service round */
static p2s_protect g_prot;                    /* the protection limits, as of the last service round */
static p2s_account_settings g_acct;           /* the accounts settings, as of the last service round */

/* a request (window -> server thread) and its answer */
enum { RQ_NONE, RQ_CMD, RQ_KICK, RQ_BAN_PLAYER, RQ_BAN, RQ_UNBAN, RQ_ANNOUNCE, RQ_BANS, RQ_AUDIT, RQ_RATES_SET,
       RQ_RATES_SAVE, RQ_RATES_REVERT, RQ_PROT_SET, RQ_ACCOUNTS, RQ_ACCT_OP, RQ_ACCT_SET, RQ_ITEMS, RQ_DT_LIST, RQ_DT_ROWS };
static struct {
    int kind, done, rc;
    char line[512];               /* the command, a reason, the text, the audit filter */
    char target[64];              /* RQ_BAN: a device id or an address */
    uint32_t session, id, seconds, rgb;
    int ban_kind;
    p2s_rates rates;              /* RQ_RATES_SET */
    p2s_protect prot;             /* RQ_PROT_SET */
    p2s_account_settings acct;    /* RQ_ACCT_SET */
    int op, role, total;          /* RQ_ACCT_OP; RQ_ACCOUNTS: how many match */
    char out[8192];
    int n;                        /* RQ_BANS, RQ_AUDIT: how many in g_list */
} g_rq;
static uint64_t g_rq_seq;
static void *g_list;              /* RQ_BANS: p2s_ban_entry[SRVW_BANS_MAX]; RQ_AUDIT: p2s_audit_entry[SRVW_AUDIT_MAX] */

static const srvw_config *g_cfg;

/* ---- folders ---- */

const wchar_t *srvw_backend(void) { return L"the PSP2i server (server/include/psp2i_server.h)"; }

int srvw_has(int feature) {
    return feature == SRVW_KICK || feature == SRVW_TEXTS || feature == SRVW_BANS || feature == SRVW_ANNOUNCE ||
           feature == SRVW_AUDIT || feature == SRVW_SCREENS || feature == SRVW_RATES || feature == SRVW_PROTECT || feature == SRVW_ACCOUNTS ||
           feature == SRVW_SPAWN || feature == SRVW_DROPS || feature == SRVW_LAN;
}

void srvw_defaults(srvw_defaults_t *out) {
    p2s_config c;
    p2s_config_defaults(&c);
    out->game_port = c.port;
    out->discovery_port = c.port - 1;          /* LAN party: games looking for a server ask here (docs/protocol.md 7) */
    out->player_limit = c.max_players;
    out->player_limit_max = 4000;
    out->packet_limit = 200;                   /* not used by this server */
}

int srvw_data_dir(wchar_t *out, size_t cap) {
    wchar_t exe[MAX_PATH];
    const DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return -1;
    wchar_t *slash = wcsrchr(exe, L'\\');
    if (slash) *slash = 0;
    if (_snwprintf_s(out, cap, _TRUNCATE, L"%ls\\server", exe) < 0) return -1;
    CreateDirectoryW(out, NULL);
    return 0;
}

/* Earlier windows gave the server server\texts as its data folder: its files move to server\data
 * once (only those the new folder does not have yet), and server\texts goes when that empties it. */
static void move_old_files(const wchar_t *win, const wchar_t *data) {
    static const wchar_t *const FILES[] = { L"notices.txt", L"terms.txt", L"bans.txt", L"audit.log", L"audit.old.log" };
    wchar_t old_dir[MAX_PATH + 16];
    if (_snwprintf_s(old_dir, MAX_PATH + 16, _TRUNCATE, L"%ls\\texts", win) < 0) return;
    if (GetFileAttributesW(old_dir) == INVALID_FILE_ATTRIBUTES) return;
    for (size_t i = 0; i < sizeof FILES / sizeof *FILES; i++) {
        wchar_t from[MAX_PATH + 40], to[MAX_PATH + 40];
        _snwprintf_s(from, MAX_PATH + 40, _TRUNCATE, L"%ls\\%ls", old_dir, FILES[i]);
        _snwprintf_s(to, MAX_PATH + 40, _TRUNCATE, L"%ls\\%ls", data, FILES[i]);
        if (GetFileAttributesW(from) != INVALID_FILE_ATTRIBUTES && GetFileAttributesW(to) == INVALID_FILE_ATTRIBUTES)
            MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH);
    }
    RemoveDirectoryW(old_dir);                 /* only when empty */
}

int srvw_server_dir(wchar_t *out, size_t cap) {
    static int moved;
    wchar_t win[MAX_PATH];
    if (srvw_data_dir(win, MAX_PATH) != 0) return -1;
    if (_snwprintf_s(out, cap, _TRUNCATE, L"%ls\\data", win) < 0) return -1;
    CreateDirectoryW(out, NULL);
    if (!moved) { moved = 1; move_old_files(win, out); }
    return 0;
}

int srvw_text_file(int which, wchar_t *out, size_t cap) {
    wchar_t dir[MAX_PATH + 16];
    if (which < 0 || which > 1 || srvw_server_dir(dir, MAX_PATH + 16) != 0) return -1;
    return _snwprintf_s(out, cap, _TRUNCATE, L"%ls\\%ls", dir, which ? L"terms.txt" : L"notices.txt") < 0 ? -1 : 0;
}

int srvw_screens_dir(wchar_t *out, size_t cap) {          /* the server reads <data>\lobby_screens */
    wchar_t dir[MAX_PATH + 16];
    if (srvw_server_dir(dir, MAX_PATH + 16) != 0) return -1;
    return _snwprintf_s(out, cap, _TRUNCATE, L"%ls\\lobby_screens", dir) < 0 ? -1 : 0;
}

/* ---- the snapshot ---- */

int srvw_status(srvw_status_t *out) {
    lock();
    const int run = g_running;
    if (run) *out = g_st; else memset(out, 0, sizeof *out);
    unlock();
    return run ? 0 : -1;
}

static void where_of(const p2s_player *p, char *out, size_t cap) {
    if (p->room) snprintf(out, cap, "room %u", p->room);
    else snprintf(out, cap, "-");
}

int srvw_players(srvw_player_t *out, int max) {
    lock();
    int n = g_running ? g_npl : 0;
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        const p2s_player *p = &g_pl[i];
        srvw_player_t *o = &out[i];
        memset(o, 0, sizeof *o);
        o->session = p->session;
        snprintf(o->name, sizeof o->name, "%s", p->name[0] ? p->name : p->online_id);
        snprintf(o->addr, sizeof o->addr, "%s", p->ip);
        if (strcmp(p->local_ip, "0.0.0.0")) snprintf(o->local_addr, sizeof o->local_addr, "%s", p->local_ip);   /* else not reported */
        o->ping = (int)p->ping_ms;
        o->connected_seconds = p->online_ms / 1000;
        where_of(p, o->where, sizeof o->where);
        snprintf(o->account, sizeof o->account, "%s", p->account);
        o->role = p->role;
        o->muted = p->muted;
    }
    unlock();
    return n;
}

uint32_t srvw_admin_changes(void) { return (uint32_t)InterlockedCompareExchange(&g_admin_changes, 0, 0); }

/* ---- requests ---- */

/* Hand a request (filled in by `fill`, under the lock) to the server thread and wait for its
 * answer (it runs every service round). `copy`, when given, takes a list answer under the lock. */
typedef void (*rq_fill)(void *arg);
typedef void (*rq_copy)(void *arg, int n);
static int request(int kind, rq_fill fill, void *fill_arg, rq_copy copy, void *copy_arg, char *out, size_t cap) {
    char dummy[8];
    if (!out || !cap) { out = dummy; cap = sizeof dummy; }
    lock();
    if (!g_running) { unlock(); snprintf(out, cap, "The server is not running."); return -1; }
    if (g_rq.kind != RQ_NONE) { unlock(); snprintf(out, cap, "The server is busy with the last request; try again."); return 1; }
    memset(&g_rq, 0, sizeof g_rq);
    g_rq.kind = kind;
    if (fill) fill(fill_arg);
    const uint64_t seq = ++g_rq_seq;
    unlock();
    for (int waited = 0; waited < 3000; waited += 5) {
        Sleep(5);
        lock();
        if (g_rq_seq == seq && g_rq.done) {
            snprintf(out, cap, "%s", g_rq.out);
            const int rc = g_rq.rc;
            if (copy) copy(copy_arg, g_rq.n);
            g_rq.kind = RQ_NONE;
            unlock();
            return rc;
        }
        if (!g_running) { g_rq.kind = RQ_NONE; unlock(); snprintf(out, cap, "The server stopped."); return 1; }
        unlock();
    }
    lock();
    if (g_rq_seq == seq) g_rq.kind = RQ_NONE;
    unlock();
    snprintf(out, cap, "No answer from the server in 3 s.");
    return 1;
}

typedef struct { const char *line, *target; uint32_t session, id, seconds, rgb; int ban_kind; } rq_args;
static void fill_args(void *arg) {
    const rq_args *a = (const rq_args *)arg;
    snprintf(g_rq.line, sizeof g_rq.line, "%s", a->line ? a->line : "");
    snprintf(g_rq.target, sizeof g_rq.target, "%s", a->target ? a->target : "");
    g_rq.session = a->session;
    g_rq.id = a->id;
    g_rq.seconds = a->seconds;
    g_rq.rgb = a->rgb;
    g_rq.ban_kind = a->ban_kind;
}

int srvw_command(const char *line, char *out, size_t cap) {
    rq_args a = { line };
    const int rc = request(RQ_CMD, fill_args, &a, NULL, NULL, out, cap) != 0;
    return rc;
}

int srvw_kick(uint64_t session, const char *reason, char *out, size_t cap) {
    rq_args a = { reason };
    a.session = (uint32_t)session;
    return request(RQ_KICK, fill_args, &a, NULL, NULL, out, cap) != 0;
}

int srvw_ban_player(uint64_t session, int kind, uint32_t seconds, const char *reason, char *out, size_t cap) {
    rq_args a = { reason };
    a.session = (uint32_t)session;
    a.ban_kind = kind == SRVW_BAN_IP ? P2S_BAN_IP : kind == SRVW_BAN_ACCOUNT ? P2S_BAN_ACCOUNT : P2S_BAN_DEVICE;
    a.seconds = seconds;
    return request(RQ_BAN_PLAYER, fill_args, &a, NULL, NULL, out, cap) != 0;
}

int srvw_ban(int kind, const char *target, uint32_t seconds, const char *reason, char *out, size_t cap) {
    rq_args a = { reason, target };
    a.ban_kind = kind == SRVW_BAN_IP ? P2S_BAN_IP : kind == SRVW_BAN_ACCOUNT ? P2S_BAN_ACCOUNT : P2S_BAN_DEVICE;
    a.seconds = seconds;
    return request(RQ_BAN, fill_args, &a, NULL, NULL, out, cap) != 0;
}

int srvw_unban(uint32_t id, char *out, size_t cap) {
    rq_args a = { 0 };
    a.id = id;
    return request(RQ_UNBAN, fill_args, &a, NULL, NULL, out, cap) != 0;
}

int srvw_announce_preview(const char *text, char *ascii, size_t cap, uint32_t *ms) {
    return p2s_announce_preview(text, ascii, cap, ms);   /* no server state: any thread */
}

int srvw_colour(const char *text, uint32_t *rgb) { return p2s_colour(text, rgb); }

int srvw_announce(const char *text, uint32_t rgb, char *out, size_t cap) {
    rq_args a = { text };
    a.rgb = rgb;
    return request(RQ_ANNOUNCE, fill_args, &a, NULL, NULL, out, cap) != 0;
}

const char *srvw_rate_label(int which) { return p2s_rate_label(which); }
int srvw_rate_parse(const char *text, double *out) { return p2s_rate_parse(text, out); }

int srvw_rates(srvw_rates_t *live, srvw_rates_t *saved) {
    lock();
    const int run = g_running;
    for (int i = 0; i < SRVW_RATE_COUNT && i < P2S_RATES; i++) {
        if (live) live->v[i] = run ? g_live.v[i] : 1.0;
        if (saved) saved->v[i] = run ? g_saved.v[i] : 1.0;
    }
    unlock();
    return run ? 0 : -1;
}

static void fill_rates(void *arg) {
    const srvw_rates_t *r = (const srvw_rates_t *)arg;
    for (int i = 0; i < P2S_RATES; i++) g_rq.rates.v[i] = i < SRVW_RATE_COUNT ? r->v[i] : 1.0;
}
static void after_rates(void) {   /* the window shows the new ones at once */
    InterlockedIncrement(&g_admin_changes);
}
int srvw_rates_set(const srvw_rates_t *r, char *out, size_t cap) {
    const int rc = request(RQ_RATES_SET, fill_rates, (void *)r, NULL, NULL, out, cap) != 0;
    after_rates();
    return rc;
}
int srvw_rates_save(char *out, size_t cap) {
    const int rc = request(RQ_RATES_SAVE, NULL, NULL, NULL, NULL, out, cap) != 0;
    after_rates();
    return rc;
}
int srvw_rates_revert(char *out, size_t cap) {
    const int rc = request(RQ_RATES_REVERT, NULL, NULL, NULL, NULL, out, cap) != 0;
    after_rates();
    return rc;
}

/* ---- protection ---- */

static const char *const PROT_KEYS[SRVW_PROT_COUNT] = { "ip_sessions", "ip_connects_per_minute", "msg_rate", "msg_burst",
    "relay_rate", "relay_burst", "flood_drops", "cooldown_s", "chat_lines", "chat_seconds", "exempt_loopback" };
const char *srvw_protect_key(int which) { return which >= 0 && which < SRVW_PROT_COUNT ? PROT_KEYS[which] : ""; }
static void prot_from(srvw_protect_t *o, const p2s_protect *p) {
    o->v[0] = p->ip_max_sessions; o->v[1] = p->ip_connects_per_min; o->v[2] = p->msg_rate; o->v[3] = p->msg_burst;
    o->v[4] = p->relay_rate; o->v[5] = p->relay_burst; o->v[6] = p->flood_drops; o->v[7] = p->cooldown_s;
    o->v[8] = p->chat_lines; o->v[9] = p->chat_seconds; o->v[10] = p->exempt_loopback;
}
static void prot_to(p2s_protect *o, const srvw_protect_t *p) {
    o->ip_max_sessions = p->v[0]; o->ip_connects_per_min = p->v[1]; o->msg_rate = p->v[2]; o->msg_burst = p->v[3];
    o->relay_rate = p->v[4]; o->relay_burst = p->v[5]; o->flood_drops = p->v[6]; o->cooldown_s = p->v[7];
    o->chat_lines = p->v[8]; o->chat_seconds = p->v[9]; o->exempt_loopback = p->v[10];
}
void srvw_protect_defaults(srvw_protect_t *out) {
    p2s_config c;
    p2s_config_defaults(&c);
    p2s_protect p;
    p2s_config *cc = &c;
    p.ip_max_sessions = cc->ip_max_sessions; p.ip_connects_per_min = cc->ip_connects_per_min; p.msg_rate = cc->msg_rate;
    p.msg_burst = cc->msg_burst; p.relay_rate = cc->relay_rate; p.relay_burst = cc->relay_burst; p.flood_drops = cc->flood_drops;
    p.cooldown_s = cc->cooldown_s; p.chat_lines = cc->chat_lines; p.chat_seconds = cc->chat_seconds; p.exempt_loopback = cc->exempt_loopback;
    prot_from(out, &p);
}
void srvw_protect_clamp(srvw_protect_t *p) {
    p2s_config c;
    p2s_config_defaults(&c);
    p2s_protect q;
    prot_to(&q, p);
    c.ip_max_sessions = q.ip_max_sessions; c.ip_connects_per_min = q.ip_connects_per_min; c.msg_rate = q.msg_rate;
    c.msg_burst = q.msg_burst; c.relay_rate = q.relay_rate; c.relay_burst = q.relay_burst; c.flood_drops = q.flood_drops;
    c.cooldown_s = q.cooldown_s; c.chat_lines = q.chat_lines; c.chat_seconds = q.chat_seconds; c.exempt_loopback = q.exempt_loopback;
    p2s_config_check(&c);
    q.ip_max_sessions = c.ip_max_sessions; q.ip_connects_per_min = c.ip_connects_per_min; q.msg_rate = c.msg_rate;
    q.msg_burst = c.msg_burst; q.relay_rate = c.relay_rate; q.relay_burst = c.relay_burst; q.flood_drops = c.flood_drops;
    q.cooldown_s = c.cooldown_s; q.chat_lines = c.chat_lines; q.chat_seconds = c.chat_seconds; q.exempt_loopback = c.exempt_loopback;
    prot_from(p, &q);
}
int srvw_protect(srvw_protect_t *live) {
    lock();
    const int run = g_running;
    if (live) { if (run) prot_from(live, &g_prot); else srvw_protect_defaults(live); }
    unlock();
    return run ? 0 : -1;
}
static void fill_prot(void *arg) { prot_to(&g_rq.prot, (const srvw_protect_t *)arg); }
int srvw_protect_set(const srvw_protect_t *p, char *out, size_t cap) {
    const int rc = request(RQ_PROT_SET, fill_prot, (void *)p, NULL, NULL, out, cap) != 0;
    InterlockedIncrement(&g_admin_changes);
    return rc;
}

typedef struct { void *out; int max, n; } list_args;
static void copy_bans(void *arg, int n) {
    list_args *l = (list_args *)arg;
    const p2s_ban_entry *b = (const p2s_ban_entry *)g_list;
    if (n > l->max) n = l->max;
    srvw_ban_t *o = (srvw_ban_t *)l->out;
    for (int i = 0; i < n && b; i++) {
        memset(&o[i], 0, sizeof o[i]);
        o[i].id = b[i].id;
        o[i].kind = b[i].kind == P2S_BAN_IP ? SRVW_BAN_IP : b[i].kind == P2S_BAN_ACCOUNT ? SRVW_BAN_ACCOUNT : SRVW_BAN_DEVICE;
        snprintf(o[i].target, sizeof o[i].target, "%s", b[i].target);
        snprintf(o[i].name, sizeof o[i].name, "%s", b[i].name);
        o[i].created_ms = b[i].created_ms;
        o[i].expires_ms = b[i].expires_ms;
        snprintf(o[i].by, sizeof o[i].by, "%s", b[i].by);
        snprintf(o[i].reason, sizeof o[i].reason, "%s", b[i].reason);
    }
    l->n = b ? n : 0;
}
int srvw_bans(srvw_ban_t *out, int max) {
    list_args l = { out, max, 0 };
    char msg[200];
    const int rc = request(RQ_BANS, NULL, NULL, copy_bans, &l, msg, sizeof msg);
    return rc ? -1 : l.n;
}

static void copy_audit(void *arg, int n) {
    list_args *l = (list_args *)arg;
    const p2s_audit_entry *e = (const p2s_audit_entry *)g_list;
    if (n > l->max) n = l->max;
    srvw_audit_t *o = (srvw_audit_t *)l->out;
    for (int i = 0; i < n && e; i++) {
        memset(&o[i], 0, sizeof o[i]);
        o[i].ms = e[i].ms;
        snprintf(o[i].by, sizeof o[i].by, "%s", e[i].by);
        snprintf(o[i].action, sizeof o[i].action, "%s", e[i].action);
        snprintf(o[i].target, sizeof o[i].target, "%s", e[i].target);
        o[i].ok = e[i].ok;
        snprintf(o[i].detail, sizeof o[i].detail, "%s", e[i].detail);
    }
    l->n = e ? n : 0;
}
typedef struct { srvw_item_t *out; int max, n, total; } item_list;
static void copy_items(void *arg, int n) {
    item_list *l = (item_list *)arg;
    const p2s_item *e = (const p2s_item *)g_list;
    if (n > l->max) n = l->max;
    srvw_item_t *o = l->out;
    for (int i = 0; i < n && e; i++) {
        o[i].code = e[i].code;
        o[i].visiphone = e[i].visiphone;
        snprintf(o[i].category, sizeof o[i].category, "%s", e[i].category);
        snprintf(o[i].name, sizeof o[i].name, "%s", e[i].name);
    }
    l->n = e ? n : 0;
    l->total = g_rq.total;
}
int srvw_items(const char *filter, srvw_item_t *out, int max, int *total) {
    rq_args a = { filter };
    item_list l = { out, max, 0, 0 };
    char msg[200];
    const int rc = request(RQ_ITEMS, fill_args, &a, copy_items, &l, msg, sizeof msg);
    if (total) *total = rc ? 0 : l.total;
    return rc ? -1 : l.n;
}

typedef struct { void *out; int max, n; } dt_list;
static void copy_tables(void *arg, int n) {
    dt_list *l = (dt_list *)arg;
    const p2s_droptable *e = (const p2s_droptable *)g_list;
    srvw_table_t *o = (srvw_table_t *)l->out;
    if (n > l->max) n = l->max;
    for (int i = 0; i < n && e; i++) {
        o[i].index = e[i].index; o[i].changed = e[i].changed;
        snprintf(o[i].label, sizeof o[i].label, "%s", e[i].label);
        snprintf(o[i].area, sizeof o[i].area, "%s", e[i].area);
        snprintf(o[i].slot, sizeof o[i].slot, "%s", e[i].slot);
        snprintf(o[i].missions, sizeof o[i].missions, "%s", e[i].missions);
    }
    l->n = e ? n : 0;
}
int srvw_droptables(srvw_table_t *out, int max) {
    dt_list l = { out, max, 0 };
    char msg[200];
    const int rc = request(RQ_DT_LIST, NULL, NULL, copy_tables, &l, msg, sizeof msg);
    return rc ? -1 : l.n;
}
static void copy_rows(void *arg, int n) {
    dt_list *l = (dt_list *)arg;
    const p2s_droprow *e = (const p2s_droprow *)g_list;
    srvw_droprow_t *o = (srvw_droprow_t *)l->out;
    if (n > l->max) n = l->max;
    for (int i = 0; i < n && e; i++) {
        o[i].row = e[i].row; o[i].changed = e[i].changed;
        snprintf(o[i].name, sizeof o[i].name, "%s", e[i].name);
        snprintf(o[i].what, sizeof o[i].what, "%s", e[i].what);
        snprintf(o[i].line, sizeof o[i].line, "%s", e[i].line);
    }
    l->n = e ? n : 0;
}
static void fill_dt(void *arg) { const int *v = (const int *)arg; g_rq.id = (uint32_t)v[0]; g_rq.session = (uint32_t)v[1]; }
int srvw_droptable_rows(int table, int kind, srvw_droprow_t *out, int max) {
    dt_list l = { out, max, 0 };
    char msg[200];
    int v[2] = { table, kind };
    const int rc = request(RQ_DT_ROWS, fill_dt, v, copy_rows, &l, msg, sizeof msg);
    return rc ? -1 : l.n;
}

int srvw_audit(const char *filter, srvw_audit_t *out, int max) {
    rq_args a = { filter };
    a.id = (uint32_t)(max < SRVW_AUDIT_MAX ? max : SRVW_AUDIT_MAX);
    list_args l = { out, max, 0 };
    char msg[200];
    const int rc = request(RQ_AUDIT, fill_args, &a, copy_audit, &l, msg, sizeof msg);
    return rc ? -1 : l.n;
}


/* ---- accounts ---- */

void srvw_acct_defaults(srvw_acct_settings_t *o) {
    p2s_config c;
    p2s_config_defaults(&c);
    o->mode = c.accounts; o->signups = c.signups; o->fails_ip = c.login_fails_ip; o->fails_account = c.login_fails_account;
    o->wait_min = c.login_wait_min; o->signups_hour = c.signups_per_hour;
}
void srvw_acct_clamp(srvw_acct_settings_t *o) {
    p2s_config c;
    p2s_config_defaults(&c);
    c.accounts = o->mode; c.signups = o->signups; c.login_fails_ip = o->fails_ip; c.login_fails_account = o->fails_account;
    c.login_wait_min = o->wait_min; c.signups_per_hour = o->signups_hour;
    p2s_config_check(&c);
    o->mode = c.accounts; o->signups = c.signups; o->fails_ip = c.login_fails_ip; o->fails_account = c.login_fails_account;
    o->wait_min = c.login_wait_min; o->signups_hour = c.signups_per_hour;
}
int srvw_acct_settings(srvw_acct_settings_t *o) {
    lock();
    const int run = g_running;
    if (run) {
        o->mode = g_acct.mode; o->signups = g_acct.signups; o->fails_ip = g_acct.login_fails_ip;
        o->fails_account = g_acct.login_fails_account; o->wait_min = g_acct.login_wait_min; o->signups_hour = g_acct.signups_per_hour;
    }
    unlock();
    return run ? 0 : -1;
}
static void fill_acct(void *arg) {
    const srvw_acct_settings_t *a = (const srvw_acct_settings_t *)arg;
    g_rq.acct.mode = a->mode; g_rq.acct.signups = a->signups; g_rq.acct.login_fails_ip = a->fails_ip;
    g_rq.acct.login_fails_account = a->fails_account; g_rq.acct.login_wait_min = a->wait_min; g_rq.acct.signups_per_hour = a->signups_hour;
}
int srvw_acct_configure(const srvw_acct_settings_t *a, char *out, size_t cap) {
    return request(RQ_ACCT_SET, fill_acct, (void *)a, NULL, NULL, out, cap) != 0;
}

typedef struct { const char *name, *arg; int op, role; uint32_t seconds; } acct_args;
static void fill_acct_op(void *arg) {
    const acct_args *a = (const acct_args *)arg;
    snprintf(g_rq.target, sizeof g_rq.target, "%s", a->name ? a->name : "");
    snprintf(g_rq.line, sizeof g_rq.line, "%s", a->arg ? a->arg : "");
    g_rq.op = a->op;
    g_rq.role = a->role;
    g_rq.seconds = a->seconds;
}
int srvw_account_op(int op, const char *name, const char *arg, int role, uint32_t seconds, char *out, size_t cap) {
    acct_args a = { name, arg, op, role, seconds };
    const int rc = request(RQ_ACCT_OP, fill_acct_op, &a, NULL, NULL, out, cap) != 0;
    lock();
    memset(g_rq.line, 0, sizeof g_rq.line);   /* a password does not stay in memory longer than needed */
    unlock();
    return rc;
}

typedef struct { srvw_account_t *out; int max, n, total; } acct_list;
static void copy_accounts(void *arg, int n) {
    acct_list *l = (acct_list *)arg;
    const p2s_account *a = (const p2s_account *)g_list;
    if (n > l->max) n = l->max;
    for (int i = 0; i < n && a; i++) {
        srvw_account_t *o = &l->out[i];
        memset(o, 0, sizeof *o);
        snprintf(o->name, sizeof o->name, "%s", a[i].name);
        o->role = a[i].role;
        o->created_ms = a[i].created_ms;
        o->seen_ms = a[i].seen_ms;
        snprintf(o->last_ip, sizeof o->last_ip, "%s", a[i].last_ip);
        o->online = a[i].online;
        o->ban_id = a[i].ban_id;
        o->ban_expires_ms = a[i].ban_expires_ms;
    }
    l->n = a ? n : 0;
    l->total = g_rq.total;
}
int srvw_accounts(const char *filter, srvw_account_t *out, int max, int *total) {
    rq_args a = { filter };
    acct_list l = { out, max, 0, 0 };
    char msg[200];
    const int rc = request(RQ_ACCOUNTS, fill_args, &a, copy_accounts, &l, msg, sizeof msg);
    if (total) *total = rc ? 0 : l.total;
    return rc ? -1 : l.n;
}

/* ---- the server thread ---- */

static void log_line(void *ctx, int level, const char *line) {
    (void)ctx;
    if (!g_cfg || !g_cfg->log) return;
    if (strlen(line) > 9 && line[2] == ':' && line[5] == ':' && line[8] == ' ') line += 9;   /* the window stamps lines itself */
    if (level == 1) {
        char b[1100];
        snprintf(b, sizeof b, "warning: %s", line);
        g_cfg->log(b);
    } else g_cfg->log(line);
}

static void on_event(void *ctx, const p2s_event *ev) {
    (void)ctx;
    if (ev->type == P2S_EV_ADMIN) InterlockedIncrement(&g_admin_changes);
}

static void snapshot(p2s_server *s, const char *name, int limit, ULONGLONG started, double *cpu0, ULONGLONG *t0) {
    p2s_status st;
    p2s_get_status(s, &st);
    const ULONGLONG now = GetTickCount64();
    double cpu = 0;
    if (now - *t0 >= 1000) {                                  /* CPU % over the last second or more */
        cpu = (st.cpu_s - *cpu0) * 100000.0 / (double)(now - *t0);
        *cpu0 = st.cpu_s; *t0 = now;
    }
    lock();
    p2s_rates_get(s, &g_live, &g_saved);
    p2s_protect_get(s, &g_prot);
    p2s_accounts_settings(s, &g_acct);
    const int n = p2s_players(s, g_pl, MAX_SNAP);
    g_npl = n < 0 ? 0 : n;
    g_st.online = g_cfg ? g_cfg->online : 1;
    snprintf(g_st.name, sizeof g_st.name, "%s", name);
    g_st.players = st.players;
    g_st.player_limit = limit;
    g_st.up_seconds = (now - started) / 1000;
    if (cpu > 0) g_st.cpu_percent = cpu;
    g_st.memory_mb = (double)st.mem_bytes / 1048576.0;
    g_st.refused_limit = st.refused_limit;
    g_st.limited = st.limited;
    g_st.cooldowns = st.cooldowns;
    g_st.chat_dropped = st.chat_dropped;
    p2s_web_url(s, g_st.web_url, sizeof g_st.web_url);
    g_st.gamedata_busy = p2s_gamedata_state(s, &g_st.gamedata_seq, g_st.gamedata_msg, sizeof g_st.gamedata_msg);
    g_st.flood_kicks = st.flood_kicks;
    unlock();
}

/* carry out a request (s is valid here); the answer goes back only if it is still the one asked */
static void serve_request(p2s_server *s) {
    lock();
    if (g_rq.kind == RQ_NONE || g_rq.done) { unlock(); return; }
    const uint64_t seq = g_rq_seq;
    const int kind = g_rq.kind, ban_kind = g_rq.ban_kind;
    char line[512], target[64];
    snprintf(line, sizeof line, "%s", g_rq.line);
    snprintf(target, sizeof target, "%s", g_rq.target);
    const uint32_t session = g_rq.session, id = g_rq.id, seconds = g_rq.seconds, rgb = g_rq.rgb;
    const p2s_rates rates = g_rq.rates;
    const p2s_protect prot = g_rq.prot;
    const p2s_account_settings acct = g_rq.acct;
    const int op = g_rq.op, role = g_rq.role;
    int total = 0;
    unlock();

    char out[8192];
    out[0] = 0;
    int r = 0, n = 0;
    void *list = NULL;
    switch (kind) {
    case RQ_KICK: r = p2s_kick(s, "window", session, line[0] ? line : "Kicked by the server's admin.", out, sizeof out) != 0; break;
    case RQ_BAN_PLAYER: r = p2s_ban_player(s, "window", session, ban_kind, seconds, line, out, sizeof out) != 0; break;
    case RQ_BAN: r = p2s_ban(s, "window", ban_kind, target, seconds, line, out, sizeof out) != 0; break;
    case RQ_UNBAN: r = p2s_unban(s, "window", id, out, sizeof out) != 0; break;
    case RQ_ANNOUNCE: r = p2s_announce(s, "window", line, rgb, out, sizeof out) != 0; break;
    case RQ_RATES_SET: r = p2s_rates_set(s, "window", &rates, out, sizeof out) != 0; break;
    case RQ_RATES_SAVE: r = p2s_rates_save(s, "window", out, sizeof out) != 0; break;
    case RQ_RATES_REVERT: r = p2s_rates_revert(s, "window", out, sizeof out) != 0; break;
    case RQ_PROT_SET: r = p2s_protect_set(s, "window", &prot, out, sizeof out) != 0; break;
    case RQ_ACCT_SET: r = p2s_accounts_configure(s, "window", &acct, out, sizeof out) != 0; break;
    case RQ_ACCT_OP:
        r = (op == SRVW_ACCT_CREATE ? p2s_account_create(s, "window", target, line, role, out, sizeof out)
           : op == SRVW_ACCT_REMOVE ? p2s_account_remove(s, "window", target, out, sizeof out)
           : op == SRVW_ACCT_PASSWORD ? p2s_account_password(s, "window", target, line, out, sizeof out)
           : op == SRVW_ACCT_ROLE ? p2s_account_role(s, "window", target, role, out, sizeof out)
           : op == SRVW_ACCT_BAN ? p2s_ban_account(s, "window", target, seconds, line, out, sizeof out)
           : op == SRVW_ACCT_RENAME ? p2s_account_rename(s, "window", target, line, out, sizeof out) : -1) != 0;
        break;
    case RQ_ACCOUNTS:
        list = calloc(SRVW_ACCOUNTS_MAX, sizeof(p2s_account));
        total = list ? p2s_accounts(s, line, (p2s_account *)list, SRVW_ACCOUNTS_MAX) : 0;
        n = total > SRVW_ACCOUNTS_MAX ? SRVW_ACCOUNTS_MAX : total;
        r = !list;
        break;
    case RQ_BANS:
        list = calloc(SRVW_BANS_MAX, sizeof(p2s_ban_entry));
        n = list ? p2s_bans(s, (p2s_ban_entry *)list, SRVW_BANS_MAX) : 0;
        if (n > SRVW_BANS_MAX) n = SRVW_BANS_MAX;
        r = !list;
        break;
    case RQ_DT_LIST:
        list = calloc(SRVW_TABLES_MAX, sizeof(p2s_droptable));
        total = list ? p2s_droptables(s, (p2s_droptable *)list, SRVW_TABLES_MAX) : 0;
        n = total > SRVW_TABLES_MAX ? SRVW_TABLES_MAX : total;
        r = !list;
        break;
    case RQ_DT_ROWS:
        list = calloc(SRVW_DROPROWS_MAX, sizeof(p2s_droprow));
        total = list ? p2s_droptable_rows(s, (int)id, (int)session, (p2s_droprow *)list, SRVW_DROPROWS_MAX) : -1;
        n = total < 0 ? 0 : total > SRVW_DROPROWS_MAX ? SRVW_DROPROWS_MAX : total;
        r = !list || total < 0;
        break;
    case RQ_ITEMS:
        list = calloc(SRVW_ITEMS_MAX, sizeof(p2s_item));
        total = list ? p2s_items(s, line, (p2s_item *)list, SRVW_ITEMS_MAX) : 0;
        n = total > SRVW_ITEMS_MAX ? SRVW_ITEMS_MAX : total;
        r = !list;
        break;
    case RQ_AUDIT:
        list = calloc(SRVW_AUDIT_MAX, sizeof(p2s_audit_entry));
        n = list ? p2s_audit(s, line, (p2s_audit_entry *)list, id > 0 && id <= SRVW_AUDIT_MAX ? (int)id : SRVW_AUDIT_MAX) : 0;
        r = !list;
        break;
    default:   /* the window's command line: the library's own (server/src/admin.c), so the console and
                * the window take the same commands; "shutdown" is the window's own word
                * (server_window.c stops the server before it gets here; if it gets here, srvw_run ends) */
        r = p2s_command(s, "window", line, out, sizeof out);
        break;
    }
    p2s_protect pnow;
    p2s_protect_get(s, &pnow);
    p2s_rates live, saved;
    p2s_rates_get(s, &live, &saved);
    lock();
    g_prot = pnow;
    g_live = live;              /* the window reads the rates as they are after this request */
    g_saved = saved;
    if (g_rq_seq == seq && g_rq.kind == kind && !g_rq.done) {
        snprintf(g_rq.out, sizeof g_rq.out, "%s", out);
        g_rq.rc = r;
        g_rq.n = n;
        g_rq.total = total;
        free(g_list);
        g_list = list;
        list = NULL;
        g_rq.done = 1;
    }
    unlock();
    free(list);
}

int srvw_run(const srvw_config *c, volatile int *quit) {
    g_cfg = c;
    p2s_config cfg;
    p2s_config_defaults(&cfg);
    cfg.port = (uint16_t)c->game_port;
    if (c->protect) {
        p2s_protect pp;
        prot_to(&pp, c->protect);
        cfg.ip_max_sessions = pp.ip_max_sessions; cfg.ip_connects_per_min = pp.ip_connects_per_min; cfg.msg_rate = pp.msg_rate;
        cfg.msg_burst = pp.msg_burst; cfg.relay_rate = pp.relay_rate; cfg.relay_burst = pp.relay_burst;
        cfg.flood_drops = pp.flood_drops; cfg.cooldown_s = pp.cooldown_s; cfg.chat_lines = pp.chat_lines; cfg.chat_seconds = pp.chat_seconds; cfg.exempt_loopback = pp.exempt_loopback;
    }
    if (c->accounts) {
        cfg.accounts = c->accounts->mode; cfg.signups = c->accounts->signups; cfg.login_fails_ip = c->accounts->fails_ip;
        cfg.login_fails_account = c->accounts->fails_account; cfg.login_wait_min = c->accounts->wait_min;
        cfg.signups_per_hour = c->accounts->signups_hour;
    }
    cfg.plugins = c->plugins;
    cfg.web_panel = c->web_panel != 0;
    cfg.lan = !c->online;
    if (c->discovery_port > 0 && c->discovery_port < 65536) cfg.discovery_port = (uint16_t)c->discovery_port;
    if (c->web_bind[0]) snprintf(cfg.web_bind, sizeof cfg.web_bind, "%s", c->web_bind);
    if (c->web_port > 0) cfg.web_port = c->web_port;
    snprintf(cfg.bind_addr, sizeof cfg.bind_addr, "%s", c->bind_addr);
    {   /* the game's disc, for Make game data from disc: as the game finds its own (this folder, the one above) */
        char dir[MAX_PATH * 3] = ".", up[MAX_PATH * 3 + 8];
        wchar_t wexe[MAX_PATH];
        if (GetModuleFileNameW(NULL, wexe, MAX_PATH)) {
            wchar_t *sl = wcsrchr(wexe, L'\\');
            if (sl) *sl = 0;
            WideCharToMultiByte(CP_ACP, 0, wexe, -1, dir, (int)sizeof dir, NULL, NULL);
        }
        snprintf(up, sizeof up, "%s\\..", dir);
        if (p2g_find_disc(dir, cfg.disc, sizeof cfg.disc)) p2g_find_disc(up, cfg.disc, sizeof cfg.disc);
    }
    snprintf(cfg.server_name, sizeof cfg.server_name, "%s", c->name[0] ? c->name : "PSP2i server");
    cfg.max_players = c->player_limit;
    wchar_t wdir[MAX_PATH + 16];
    if (srvw_server_dir(wdir, MAX_PATH + 16) == 0)
        WideCharToMultiByte(CP_UTF8, 0, wdir, -1, cfg.data_dir, (int)sizeof cfg.data_dir, NULL, NULL);
    p2s_config_check(&cfg);
    char err[300] = "";
    if (!g_pl) g_pl = (p2s_player *)calloc(MAX_SNAP, sizeof *g_pl);
    p2s_server *s = g_pl ? p2s_start(&cfg, err, sizeof err) : NULL;
    if (!s) {
        char b[400];
        snprintf(b, sizeof b, "the server did not start: %s", g_pl ? err : "out of memory");
        log_line(NULL, 1, b);
        return 1;
    }
    p2s_set_log(s, log_line, NULL, 1);
    p2s_set_event(s, on_event, NULL);
    if (cfg.disc[0]) { char b[P2S_PATH_MAX + 80]; snprintf(b, sizeof b, "game disc: %s (Drop tables: Make game data from disc)", cfg.disc); log_line(NULL, 0, b); }
    if (cfg.lan) {   /* (the same) */
        p2s_status st;
        p2s_get_status(s, &st);
        char b[300];
        if (st.lan_port) snprintf(b, sizeof b, "LAN party: games on this network that look for a server (server=auto) find this one (UDP port %d)", st.lan_port);
        else snprintf(b, sizeof b, "LAN party: cannot use UDP port %u for discovery (is another server running?): games must type this PC's address", cfg.discovery_port);
        log_line(NULL, st.lan_port ? 0 : 1, b);
    }
    if (cfg.web_panel) {   /* (the library said it before this log was set: say it here too) */
        char url[96], b[300];
        if (p2s_web_url(s, url, sizeof url) == 0) snprintf(b, sizeof b, "web panel: %s (log in with a moderator or admin account)", url);
        else snprintf(b, sizeof b, "web panel: cannot use TCP port %d on %s (is another program using it?): the panel is off", cfg.web_port, cfg.web_bind);
        log_line(NULL, 0, b);
    }
    {
        char b[700];
        snprintf(b, sizeof b, "PSP2i server \"%s\" on UDP port %u%s%s: up to %d players; data folder %s", cfg.server_name,
                 cfg.port, cfg.bind_addr[0] ? ", address " : "", cfg.bind_addr, cfg.max_players, cfg.data_dir);
        log_line(NULL, 0, b);
    }
    const ULONGLONG started = GetTickCount64();
    double cpu0 = 0;
    ULONGLONG t0 = started;
    lock();
    memset(&g_st, 0, sizeof g_st);
    g_npl = 0;
    g_running = 1;
    unlock();
    InterlockedIncrement(&g_admin_changes);   /* the bans and the audit log are there to read now */
    snapshot(s, cfg.server_name, cfg.max_players, started, &cpu0, &t0);
    if (c->up) c->up();
    int rc = 0;
    /* /shutdown from the admin_inbox folder does not come through the window: the server is asked, as the console does */
    while (!*quit && !p2s_stop_requested(s)) {
        if (p2s_service(s, 20) < 0) { log_line(NULL, 1, "network error: the server stops"); rc = 1; break; }
        snapshot(s, cfg.server_name, cfg.max_players, started, &cpu0, &t0);
        serve_request(s);
    }
    lock();
    g_running = 0;
    g_npl = 0;
    free(g_list);
    g_list = NULL;
    unlock();
    InterlockedIncrement(&g_admin_changes);
    p2s_stop(s);
    log_line(NULL, 0, "the server stopped");
    return rc;
}
