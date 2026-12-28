/* The server's core: settings, the ENet host, connections, the handshake, the dispatch, health.
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif

uint64_t p2s_now_ms(void) {
#ifdef _WIN32
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const uint64_t t = ((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) / 10000u;
    return t - 11644473600000ull;
#else
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
#endif
}

/* The process's CPU time (seconds) and memory (bytes). */
static void proc_usage(double *cpu_s, uint64_t *mem) {
    *cpu_s = 0;
    *mem = 0;
#ifdef _WIN32
    FILETIME c, e, k, u;
    if (GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) {
        const uint64_t kt = (uint64_t)k.dwHighDateTime << 32 | k.dwLowDateTime;
        const uint64_t ut = (uint64_t)u.dwHighDateTime << 32 | u.dwLowDateTime;
        *cpu_s = (double)(kt + ut) / 1e7;
    }
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) *mem = (uint64_t)pmc.WorkingSetSize;
#else
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0)
        *cpu_s = (double)ru.ru_utime.tv_sec + (double)ru.ru_utime.tv_usec / 1e6 + (double)ru.ru_stime.tv_sec +
                 (double)ru.ru_stime.tv_usec / 1e6;
    FILE *f = fopen("/proc/self/statm", "r");
    if (f) {
        unsigned long size = 0, resident = 0;
        if (fscanf(f, "%lu %lu", &size, &resident) == 2) *mem = (uint64_t)resident * (uint64_t)sysconf(_SC_PAGESIZE);
        fclose(f);
    }
#endif
}

/* ---- Settings ---------------------------------------------------------------------------- */

void p2s_config_defaults(p2s_config *c) {
    memset(c, 0, sizeof *c);
    c->port = PO_DEFAULT_PORT;
    snprintf(c->server_name, sizeof c->server_name, "InfinityPlus1 Server");   /* ASCII: the game font */
    c->max_players = 100;
    c->spare_slots = 16;
    c->lobby_rooms_max = 32;
    c->lobby_room_size = 12;
    c->party_rooms_max = 0;
    c->party_room_size = 4;
    c->other_rooms_max = 16;
    c->handshake_ms = 10000;
    c->timeout_ms = 15000;
    c->health_s = 60;
    c->web_panel = 0;
    snprintf(c->web_bind, sizeof c->web_bind, "127.0.0.1");
    c->web_port = 29080;
    c->lan = 0;
    c->discovery_port = 0;
    c->ip_max_sessions = 4;
    c->ip_connects_per_min = 20;
    c->msg_rate = 50;
    c->msg_burst = 200;
    c->relay_rate = 2000;
    c->relay_burst = 4000;
    c->flood_drops = 100;
    c->cooldown_s = 60;
    c->chat_lines = 5;
    c->chat_seconds = 5;
    c->exempt_loopback = 1;
    c->movement_max_rate = 10;
    c->accounts = P2S_ACCOUNTS_OFF;
    c->signups = 1;
    c->login_fails_ip = 10;
    c->login_fails_account = 5;
    c->login_wait_min = 15;
    c->signups_per_hour = 3;
    c->login_iterations = 100000;
    snprintf(c->data_dir, sizeof c->data_dir, "server_data");
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

void p2s_config_check(p2s_config *c) {
    c->max_players = clampi(c->max_players, 1, P2S_PLAYERS_MAX);
    c->spare_slots = clampi(c->spare_slots, 1, P2S_SPARE_MAX);
    if (c->max_players + c->spare_slots > P2S_PEERS_MAX) c->spare_slots = P2S_PEERS_MAX - c->max_players;
    c->lobby_rooms_max = clampi(c->lobby_rooms_max, 0, P2S_LOBBY_MAX);
    c->lobby_room_size = clampi(c->lobby_room_size, 2, PO_MEMBERS_MAX);
    c->party_rooms_max = clampi(c->party_rooms_max, 0, P2S_PLAYERS_MAX);
    c->party_room_size = clampi(c->party_room_size, 2, PO_MEMBERS_MAX);
    c->other_rooms_max = clampi(c->other_rooms_max, 0, P2S_PLAYERS_MAX);
    c->handshake_ms = clampi(c->handshake_ms, 500, 120000);
    c->timeout_ms = clampi(c->timeout_ms, 1000, 120000);
    c->health_s = clampi(c->health_s, 0, 86400);
    c->ip_max_sessions = clampi(c->ip_max_sessions, 0, P2S_PEERS_MAX);
    c->ip_connects_per_min = clampi(c->ip_connects_per_min, 0, 100000);
    c->msg_rate = clampi(c->msg_rate, 0, 100000);
    c->msg_burst = clampi(c->msg_burst, c->msg_rate ? 1 : 0, 1000000);
    c->relay_rate = clampi(c->relay_rate, 0, 1000000);
    c->relay_burst = clampi(c->relay_burst, c->relay_rate ? 1 : 0, 10000000);
    c->flood_drops = clampi(c->flood_drops, 0, 1000000);
    c->cooldown_s = clampi(c->cooldown_s, 0, 86400);
    c->chat_lines = clampi(c->chat_lines, 0, 1000);
    c->chat_seconds = clampi(c->chat_seconds, 1, 3600);
    c->exempt_loopback = c->exempt_loopback ? 1 : 0;
    c->movement_max_rate = c->movement_max_rate <= 0 ? 0 : clampi(c->movement_max_rate, 2, 30);
    c->accounts = clampi(c->accounts, P2S_ACCOUNTS_OFF, P2S_ACCOUNTS_REQUIRED);
    c->plugins = clampi(c->plugins, P2S_PLUGINS_ALLOW, P2S_PLUGINS_WHITELIST);
    c->signups = c->signups ? 1 : 0;
    c->login_fails_ip = clampi(c->login_fails_ip, 0, 100000);
    c->login_fails_account = clampi(c->login_fails_account, 0, 100000);
    c->login_wait_min = clampi(c->login_wait_min, 1, 1440);
    c->signups_per_hour = clampi(c->signups_per_hour, 0, 100000);
    c->login_iterations = clampi(c->login_iterations, (int)PO_ITER_MIN, (int)PO_ITER_MAX);
    c->web_panel = c->web_panel != 0;
    c->lan = c->lan != 0;
    if (!c->discovery_port) c->discovery_port = (uint16_t)(c->port > 1 ? c->port - 1 : 2);
    c->web_port = clampi(c->web_port, 1, 65535);
    if (!c->web_bind[0]) snprintf(c->web_bind, sizeof c->web_bind, "127.0.0.1");
    c->server_name[sizeof c->server_name - 1] = '\0';
    c->bind_addr[sizeof c->bind_addr - 1] = '\0';
}

int p2s_config_write_default(const char *path) {
    FILE *f = fopen(path, "rb");
    if (f) { fclose(f); return 1; }
    if (!(f = fopen(path, "wb"))) return -1;
    p2s_config d;
    p2s_config_defaults(&d);
    fprintf(f,
        "# The InfinityPlus1 console server's settings (docs/server-admin.md, docs/operator-guide.md).\n"
        "# Every line starts with # here, so the server uses its defaults (the values shown).\n"
        "# To change one, remove the # in front of it and set the value; the next start uses it.\n"
        "# Options given on the command line (--port, --max-players ...) win over this file.\n"
        "\n"
        "# ---- The server\n"
        "# port = %u              # UDP port players connect to (open or forward it)\n"
        "# bind =                    # the address to listen on; empty: every address\n"
        "# name = %s  # the name players see (ASCII)\n"
        "# max_players = %d          # 1-4000\n"
        "# spare_slots = %d           # 1-256: room for reconnects and \"server full\" replies\n"
        "# lobby_rooms = %d           # 0-2000 lobby rooms\n"
        "# lobby_room_size = %d       # players in a lobby room (12 is the game's own limit)\n"
        "# party_rooms = %d            # Internet party rooms; 0: as many as max_players\n"
        "# party_room_size = %d        # players in a party room\n"
        "# other_rooms = %d           # rooms of neither kind\n"
        "# handshake_ms = %d       # a connection that has not logged in within this is dropped\n"
        "# timeout_ms = %d         # a silent connection is dropped after this\n"
        "# health_s = %d              # a health line in the log every this many seconds; 0: none\n"
        "# data = %s         # the folder with the server's files (texts, bans, accounts ...)\n"
        "# disc =                    # the game's disc image, for making the game data (empty: looked for)\n"
        "\n"
        "# ---- Protection (docs/server-admin.md \"Protection\"; 0 turns a limit off)\n"
        "# ip_sessions = %d            # connections open at once from one address\n"
        "# ip_connects_per_minute = %d # new connections from one address in a minute\n"
        "# msg_rate = %d              # messages a second per player\n"
        "# msg_burst = %d            # the burst of messages allowed at once\n"
        "# relay_rate = %d          # the room's traffic a second per player\n"
        "# relay_burst = %d         # its burst\n"
        "# flood_drops = %d          # over the limits by this many in 10 s: disconnected\n"
        "# cooldown_s = %d            # then their address is refused this many seconds\n"
        "# chat_lines = %d             # chat lines per player: a burst of chat_lines ...\n"
        "# chat_seconds = %d           # ... then one more every chat_seconds / chat_lines s\n"
        "# exempt_loopback = %d        # 1: this PC's own copies (127.x) skip the address limits\n"
        "# movement_max_rate = %d     # most movement updates a second per player; 0: the players' own\n"
        "\n"
        "# ---- Accounts (docs/server-admin.md \"Accounts\")\n"
        "# accounts = off            # off, optional or required\n"
        "# signups = %d                # 1: a login with a new name makes the account; 0: only you make them\n"
        "# login_fails_per_address = %d # wrong passwords from one address, then it waits (0: no limit)\n"
        "# login_fails_per_account = %d  # wrong passwords for one account, then it waits (0: no limit)\n"
        "# login_wait_minutes = %d    # that wait, and the window they are counted in\n"
        "# signups_per_hour = %d       # sign-ups from one address in an hour (0: no limit)\n"
        "# login_iterations = %d # PBKDF2 iterations of new passwords (10000-10000000)\n"
        "\n"
        "# ---- Plugins (docs/server-admin.md \"Plugins\")\n"
        "# plugins = allow           # allow, refuse (games without plugins only) or whitelist\n"
        "\n"
        "# ---- Web panel (docs/server-admin.md \"Web panel\"; plain HTTP)\n"
        "# web_panel = off           # on: the admin pages in a browser\n"
        "# web_bind = %s       # this PC only; a LAN address opens it to your home network\n"
        "# web_port = %d          # TCP\n"
        "\n"
        "# ---- LAN party (docs/server-admin.md \"LAN party\")\n"
        "# lan = off                 # on: games on the home network with server = auto find this server\n"
        "# discovery_port = 0        # UDP; 0: the game port - 1\n",
        d.port, d.server_name, d.max_players, d.spare_slots, d.lobby_rooms_max, d.lobby_room_size,
        d.party_rooms_max, d.party_room_size, d.other_rooms_max, d.handshake_ms, d.timeout_ms, d.health_s,
        d.data_dir, d.ip_max_sessions, d.ip_connects_per_min, d.msg_rate, d.msg_burst, d.relay_rate,
        d.relay_burst, d.flood_drops, d.cooldown_s, d.chat_lines, d.chat_seconds, d.exempt_loopback,
        d.movement_max_rate, d.signups, d.login_fails_ip, d.login_fails_account, d.login_wait_min,
        d.signups_per_hour, d.login_iterations, d.web_bind, d.web_port);
    return fclose(f) == 0 ? 0 : -1;
}

int p2s_config_rename_old(const char *old_path, const char *new_path, char *msg, size_t cap) {
    if (msg && cap) msg[0] = 0;
    FILE *f = fopen(old_path, "rb");
    if (!f) return 0;
    fclose(f);
    if ((f = fopen(new_path, "rb")) != NULL) {
        fclose(f);
        if (msg) snprintf(msg, cap, "settings: %s is used; the old %s beside it was left as it is (delete it when you like)", new_path, old_path);
        return 2;
    }
#ifdef _WIN32
    const int ok = MoveFileExA(old_path, new_path, MOVEFILE_WRITE_THROUGH) != 0;
#else
    const int ok = rename(old_path, new_path) == 0;
#endif
    if (msg) {
        if (ok) snprintf(msg, cap, "settings: renamed %s to %s (the new name; every setting kept)", old_path, new_path);
        else snprintf(msg, cap, "settings: could not rename %s to %s: rename it by hand (until then the defaults are used)", old_path, new_path);
    }
    return ok ? 1 : -1;
}

static char *trim(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = '\0';
    return s;
}

int p2s_config_load(p2s_config *c, const char *path, char *err, size_t errcap) {
    if (err && errcap) err[0] = '\0';
    FILE *f = fopen(path, "rb");
    if (!f) {
        if (err) snprintf(err, errcap, "cannot open %s", path);
        return -1;
    }
    char line[1024];
    int ln = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *l = line;
        if (ln == 1 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) l += 3;
        char *hash = strchr(l, '#');
        if (hash) *hash = '\0';
        char *eq = strchr(l, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim(l), *v = trim(eq + 1);
        if (!*k) continue;
        const long n = strtol(v, NULL, 10);
        if (!strcmp(k, "port")) c->port = (uint16_t)clampi((int)n, 1, 65535);
        else if (!strcmp(k, "bind")) snprintf(c->bind_addr, sizeof c->bind_addr, "%s", v);
        else if (!strcmp(k, "name")) snprintf(c->server_name, sizeof c->server_name, "%s", v);
        else if (!strcmp(k, "max_players")) c->max_players = (int)n;
        else if (!strcmp(k, "spare_slots")) c->spare_slots = (int)n;
        else if (!strcmp(k, "lobby_rooms")) c->lobby_rooms_max = (int)n;
        else if (!strcmp(k, "lobby_room_size")) c->lobby_room_size = (int)n;
        else if (!strcmp(k, "party_rooms")) c->party_rooms_max = (int)n;
        else if (!strcmp(k, "party_room_size")) c->party_room_size = (int)n;
        else if (!strcmp(k, "other_rooms")) c->other_rooms_max = (int)n;
        else if (!strcmp(k, "adhoc_parties")) { }   /* retired with the Multi Mode relay: ignored quietly */
        else if (!strcmp(k, "handshake_ms")) c->handshake_ms = (int)n;
        else if (!strcmp(k, "timeout_ms")) c->timeout_ms = (int)n;
        else if (!strcmp(k, "health_s")) c->health_s = (int)n;
        else if (!strcmp(k, "ip_sessions")) c->ip_max_sessions = (int)n;
        else if (!strcmp(k, "ip_connects_per_minute")) c->ip_connects_per_min = (int)n;
        else if (!strcmp(k, "msg_rate")) c->msg_rate = (int)n;
        else if (!strcmp(k, "msg_burst")) c->msg_burst = (int)n;
        else if (!strcmp(k, "relay_rate")) c->relay_rate = (int)n;
        else if (!strcmp(k, "relay_burst")) c->relay_burst = (int)n;
        else if (!strcmp(k, "flood_drops")) c->flood_drops = (int)n;
        else if (!strcmp(k, "cooldown_s")) c->cooldown_s = (int)n;
        else if (!strcmp(k, "chat_lines")) c->chat_lines = (int)n;
        else if (!strcmp(k, "chat_seconds")) c->chat_seconds = (int)n;
        else if (!strcmp(k, "exempt_loopback")) c->exempt_loopback = (int)n;
        else if (!strcmp(k, "movement_max_rate")) c->movement_max_rate = (int)n;
        else if (!strcmp(k, "accounts")) c->accounts = !strcmp(v, "required") ? P2S_ACCOUNTS_REQUIRED : !strcmp(v, "optional") ? P2S_ACCOUNTS_OPTIONAL
                                                     : !strcmp(v, "off") || !strcmp(v, "0") ? P2S_ACCOUNTS_OFF : (int)n;
        else if (!strcmp(k, "signups")) c->signups = !strcmp(v, "on") || !strcmp(v, "yes") || (int)n != 0;
        else if (!strcmp(k, "login_fails_per_address")) c->login_fails_ip = (int)n;
        else if (!strcmp(k, "login_fails_per_account")) c->login_fails_account = (int)n;
        else if (!strcmp(k, "login_wait_minutes")) c->login_wait_min = (int)n;
        else if (!strcmp(k, "signups_per_hour")) c->signups_per_hour = (int)n;
        else if (!strcmp(k, "login_iterations")) c->login_iterations = (int)n;
        else if (!strcmp(k, "web_panel")) c->web_panel = !strcmp(v, "on") || !strcmp(v, "yes") || (int)n != 0;
        else if (!strcmp(k, "lan")) c->lan = !strcmp(v, "on") || !strcmp(v, "yes") || (int)n != 0;
        else if (!strcmp(k, "discovery_port")) c->discovery_port = (uint16_t)clampi((int)n, 1, 65535);
        else if (!strcmp(k, "web_bind")) snprintf(c->web_bind, sizeof c->web_bind, "%s", v);
        else if (!strcmp(k, "web_port")) c->web_port = (int)n;
        else if (!strcmp(k, "disc")) snprintf(c->disc, sizeof c->disc, "%s", v);
        else if (!strcmp(k, "plugins")) {
            const int m = p2s_plugins_mode_parse(v);
            if (m >= 0) c->plugins = m;
            else if (err && !err[0]) snprintf(err, errcap, "%s line %d: plugins = %s: not allow, refuse or whitelist (ignored)", path, ln, v);
        }
        else if (!strcmp(k, "data")) snprintf(c->data_dir, sizeof c->data_dir, "%s", v);
        else if (err && !err[0]) snprintf(err, errcap, "%s line %d: unknown setting \"%s\" (ignored)", path, ln, k);
    }
    fclose(f);
    p2s_config_check(c);
    return 0;
}

/* ---- Logging and events ------------------------------------------------------------------ */

static void log_stderr(void *ctx, int level, const char *line) {
    (void)ctx;
    (void)level;
    fprintf(stderr, "%s\n", line);
}

void slog(p2s_server *s, int level, const char *fmt, ...) {
    if (!s->log || level > s->log_level) return;
    char line[600];
    const uint64_t now = p2s_now_ms();
    const time_t t = (time_t)(now / 1000u);
    struct tm tmv;
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    int n = snprintf(line, sizeof line, "%02d:%02d:%02d ", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line + n, sizeof line - (size_t)n, fmt, ap);
    va_end(ap);
    s->log(s->log_ctx, level, line);
}

void sevent(p2s_server *s, int type, const session *x, uint32_t room_id, int code, const char *text) {
    if (!s->ev) return;
    p2s_event e;
    memset(&e, 0, sizeof e);
    e.type = type;
    e.session = x ? x->sid : 0;
    e.user = x ? x->user : 0;
    e.room = room_id;
    e.code = code;
    e.text = text ? text : "";
    s->ev(s->ev_ctx, &e);
}

const char *who(const session *x) {
    static char ring[8][64];
    static int k;
    char *b = ring[k++ & 7];
    if (!x) snprintf(b, 64, "(nobody)");
    else if (x->state == S_READY) snprintf(b, 64, "%s (user %u)", x->online_id, x->user);
    else snprintf(b, 64, "connection %u", x->sid);
    return b;
}

void p2s_set_log(p2s_server *s, p2s_log_fn fn, void *ctx, int max_level) {
    s->log = fn;
    s->log_ctx = ctx;
    s->log_level = max_level;
}

void p2s_set_event(p2s_server *s, p2s_event_fn fn, void *ctx) {
    s->ev = fn;
    s->ev_ctx = ctx;
}

/* ---- Sending ----------------------------------------------------------------------------- */

static enet_uint32 channel_flags(int channel) {
    return channel == PO_CH_ROOM ? (ENET_PACKET_FLAG_UNSEQUENCED | ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT)
                                 : ENET_PACKET_FLAG_RELIABLE;
}

int send_msg(p2s_server *s, session *to, int channel, const uint8_t *data, size_t len) {
    if (!to || !to->peer || len > PO_PACKET_MAX) return -1;
    ENetPacket *p = enet_packet_create(data, len, channel_flags(channel));
    if (!p) return -1;
    if (enet_peer_send(to->peer, (enet_uint8)channel, p) != 0) {
        enet_packet_destroy(p);
        return -1;
    }
    s->st.msgs_out++;
    return 0;
}

void send_many(p2s_server *s, session **to, int n, int channel, const uint8_t *data, size_t len) {
    if (n <= 0 || len > PO_PACKET_MAX) return;
    if (n == 1) { send_msg(s, to[0], channel, data, len); return; }
    ENetPacket *p = enet_packet_create(data, len, channel_flags(channel));
    if (!p) return;
    for (int i = 0; i < n; i++)
        if (to[i] && to[i]->peer && enet_peer_send(to[i]->peer, (enet_uint8)channel, p) == 0) s->st.msgs_out++;
    if (p->referenceCount == 0) enet_packet_destroy(p);
}

int send_w(p2s_server *s, session *to, int channel, const po_w *w) {
    if (w->err) {
        slog(s, 1, "internal: a message to %s did not fit (%zu bytes): not sent", who(to), w->len);
        return -1;
    }
    return send_msg(s, to, channel, w->p, w->len);
}

void send_result(p2s_server *s, session *to, uint32_t req, int type, int code) {
    uint8_t b[16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_RESULT);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)type);
    po_w_u16(&w, (uint32_t)code);
    send_w(s, to, PO_CH_CONTROL, &w);
}

/* A REFUSE straight to a connection that has no session. */
static void refuse_peer(ENetPeer *peer, int code, const char *text) {
    uint8_t b[300];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_REFUSE);
    po_w_u16(&w, (uint32_t)code);
    po_w_u16(&w, PO_VERSION);
    po_w_str(&w, text, PO_TEXT_MAX);
    if (w.err) return;
    ENetPacket *p = enet_packet_create(w.p, w.len, ENET_PACKET_FLAG_RELIABLE);
    if (p && enet_peer_send(peer, PO_CH_CONTROL, p) != 0) enet_packet_destroy(p);
}

static void send_refuse(p2s_server *s, session *to, int code, const char *text) {
    uint8_t b[300];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_REFUSE);
    po_w_u16(&w, (uint32_t)code);
    po_w_u16(&w, PO_VERSION);
    po_w_str(&w, text, PO_TEXT_MAX);
    send_w(s, to, PO_CH_CONTROL, &w);
}

void send_notice(p2s_server *s, session *to, int kind, const char *text) {
    uint8_t b[300];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_NOTICE);
    po_w_u8(&w, (uint32_t)kind);
    po_w_str(&w, text, PO_TEXT_MAX);
    send_w(s, to, PO_CH_CONTROL, &w);
}

/* ---- Indexes of the players online ------------------------------------------------------- */

uint64_t mac_key(const uint8_t mac[6]) {
    uint64_t k = 0;
    for (int i = 0; i < 6; i++) k = k << 8 | mac[i];
    return k;
}

static uint64_t install_key(const uint8_t id[PO_INSTALL_ID]) { return po_fnv1a64(id, PO_INSTALL_ID); }

/* Online ids compare without case, as NP's do. */
static uint64_t name_key(const char *id) {
    char low[PO_NAME_MAX + 1];
    size_t n = 0;
    for (; id[n] && n < PO_NAME_MAX; n++) low[n] = (char)tolower((unsigned char)id[n]);
    return po_fnv1a64(low, n);
}

static int same_name(const char *a, const char *b) {
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return !*a && !*b;
}

session *session_by_mac(p2s_server *s, const uint8_t mac[6]) { return (session *)idx_get(&s->by_mac, mac_key(mac)); }

static int name_taken(p2s_server *s, const char *id) {
    uint32_t it = 0;
    for (session *o; (o = (session *)idx_next(&s->by_name, name_key(id), &it)) != NULL;)
        if (same_name(o->online_id, id)) return 1;
    return 0;
}

static void index_add(p2s_server *s, session *x) {
    idx_put(&s->by_mac, mac_key(x->mac), x);
    idx_put(&s->by_user, x->user, x);
    idx_put(&s->by_name, name_key(x->online_id), x);
    idx_put(&s->by_install, install_key(x->install), x);
}

static void index_del(p2s_server *s, session *x) {
    idx_del(&s->by_mac, mac_key(x->mac), x);
    idx_del(&s->by_user, x->user, x);
    idx_del(&s->by_name, name_key(x->online_id), x);
    idx_del(&s->by_install, install_key(x->install), x);
}

/* ---- Sessions ---------------------------------------------------------------------------- */

static void ip_text(const ENetPeer *p, char *out, size_t cap) {
    char host[64];
    if (!p || enet_address_get_host_ip(&p->address, host, sizeof host) != 0) snprintf(host, sizeof host, "?");
    snprintf(out, cap, "%s:%u", host, p ? p->address.port : 0);
}

/* Take a session out of everything (rooms, the indexes) and free it. The peer is left to
 * the caller. */
static void session_close(p2s_server *s, session *x, int cause, const char *why) {
    if (x->state == S_FREE) return;
    if (x->state == S_READY) {
        rooms_leave(s, x, cause, NULL, 0);
        index_del(s, x);
        accounts_logout(s, x);
        s->nready--;
        const uint64_t on = p2s_now_ms() - x->ready_ms;
        slog(s, 0, "%s left (%s) after %llu s; %d player(s) online", who(x), why,
             (unsigned long long)(on / 1000u), s->nready);
        sevent(s, P2S_EV_LEAVE, x, 0, cause, why);
    }
    s->nconn--;
    guard_detach(s, x);
    if (x->peer) x->peer->data = NULL;
    memset(x, 0, sizeof *x);
}

void session_drop(p2s_server *s, session *x, int kind, const char *text, int cause, const char *why) {
    if (x->state == S_FREE) return;
    ENetPeer *p = x->peer;
    if (x->state == S_READY && text) send_notice(s, x, kind, text);
    session_close(s, x, cause, why);
    if (p) enet_peer_disconnect_later(p, (enet_uint32)kind);
}

uint32_t session_ipv4(const session *x) {
    if (!x->peer) return 0;
    const uint8_t *b = (const uint8_t *)&x->peer->address.host; /* network order: a first */
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

void session_ip_text(const session *x, char *out, size_t cap) { ip_text(x->peer, out, cap); }

static session *session_new(p2s_server *s, ENetPeer *peer) {
    /* ENet has at most nsessions peers, so a free slot exists; the scan only runs at connect. */
    for (int i = 0; i < s->nsessions; i++) {
        session *x = &s->sessions[i];
        if (x->state != S_FREE) continue;
        memset(x, 0, sizeof *x);
        x->state = S_NEW;
        x->peer = peer;
        x->sid = s->next_sid++;
        if (!s->next_sid) s->next_sid = 1;
        x->connected_ms = p2s_now_ms();
        peer->data = x;
        s->nconn++;
        guard_attach(s, x);
        return x;
    }
    return NULL;
}

static void unique_identity(p2s_server *s, session *x) {
    /* User number and MAC: from the account when there is one (the same player on any PC), else
     * from the install id; the same each time, unique among those online. */
    char low[PO_ACCOUNT_MAX + 1];
    size_t ln = 0;
    for (; x->account[ln] && ln < PO_ACCOUNT_MAX; ln++) low[ln] = (char)tolower((unsigned char)x->account[ln]);
    low[ln] = '\0';
    uint8_t id[PO_INSTALL_ID];
    if (ln) {
        const uint64_t a = po_fnv1a64("account:", 8) ^ po_fnv1a64(low, ln), b = po_fnv1a64(&a, sizeof a);
        for (int i = 0; i < 8; i++) { id[i] = (uint8_t)(a >> (8 * i)); id[8 + i] = (uint8_t)(b >> (8 * i)); }
    } else memcpy(id, x->install, PO_INSTALL_ID);
    uint32_t user = po_fnv1a32(id, PO_INSTALL_ID) & 0x7FFFFFFFu;
    if (!user) user = 1;
    while (idx_get(&s->by_user, user)) user = user == 0x7FFFFFFFu ? 1 : user + 1;
    x->user = user;
    uint64_t h = po_fnv1a64(id, PO_INSTALL_ID);
    for (;;) {
        const uint8_t m[6] = { 0x02, (uint8_t)(h >> 8), (uint8_t)(h >> 16), (uint8_t)(h >> 24), (uint8_t)(h >> 32), (uint8_t)(h >> 40) };
        if (!session_by_mac(s, m)) { memcpy(x->mac, m, 6); break; }
        h += 0x100;
    }
    /* Online id: the account's name; a guest's the name asked for, made valid and unique, and
     * never a registered account's name. */
    char base[PO_NAME_MAX + 1];
    if (ln) snprintf(base, sizeof base, "%s", x->account);
    else po_online_id(x->name, base);
    snprintf(x->online_id, sizeof x->online_id, "%s", base);
    for (int n = 2; name_taken(s, x->online_id) || (!ln && accounts_exists(s, x->online_id)); n++) {
        char suffix[12];
        snprintf(suffix, sizeof suffix, "%d", n);
        const size_t keep = PO_NAME_MAX - strlen(suffix);
        snprintf(x->online_id, sizeof x->online_id, "%.*s%s", (int)keep, base, suffix);
    }
}

/* A refusal during the handshake: REFUSE, the log, the event, then the connection closes. */
static void refuse_hello(p2s_server *s, session *x, int code, const char *text, const char *why_log) {
    char peer_ip[80];
    ip_text(x->peer, peer_ip, sizeof peer_ip);
    s->st.refused++;
    slog(s, 0, "refused %s (\"%s\"%s%s): %s", peer_ip, x->name, x->account[0] ? ", account " : "", x->account, why_log);
    send_refuse(s, x, code, text);
    sevent(s, P2S_EV_REFUSED, x, 0, code, peer_ip);
    enet_peer_disconnect_later(x->peer, (enet_uint32)code);
    session_close(s, x, PO_CAUSE_SERVER, why_log);
}

/* The handshake's end, after HELLO (and AUTH when an account logged in): the same player's old
 * connection goes, the capacity, the identity, WELCOME. */
static void finish_login(p2s_server *s, session *x) {
    char peer_ip[80];
    ip_text(x->peer, peer_ip, sizeof peer_ip);
    /* The same install connected again: its old connection goes (it is likely timing out). The
     * same account logged in again (on any PC): its old session goes too (docs/protocol.md 4.1). */
    {
        uint32_t it = 0;
        session *o;
        while ((o = (session *)idx_next(&s->by_install, install_key(x->install), &it)) != NULL) {
            if (o == x || memcmp(o->install, x->install, PO_INSTALL_ID)) continue;
            slog(s, 0, "%s connected again from %s: the old connection is closed", who(o), peer_ip);
            ENetPeer *old = o->peer;
            send_notice(s, o, PO_E_REPLACED, "You connected again from another place.");
            session_close(s, o, PO_CAUSE_DISCONNECT, "replaced by a new connection");
            if (old) enet_peer_disconnect_later(old, PO_E_REPLACED);
            it = 0; /* the index changed: look again from the start */
        }
        if (x->account[0])
            for (int i = 0; i < s->nsessions; i++) {
                session *o2 = &s->sessions[i];
                if (o2 == x || o2->state != S_READY || !same_name(o2->account, x->account)) continue;
                slog(s, 0, "%s logged in again from %s: the old session is closed", who(o2), peer_ip);
                ENetPeer *old = o2->peer;
                send_notice(s, o2, PO_E_REPLACED, "Your account logged in again from another place.");
                session_close(s, o2, PO_CAUSE_DISCONNECT, "replaced by a new login");
                if (old) enet_peer_disconnect_later(old, PO_E_REPLACED);
            }
    }
    if (s->nready >= s->cfg.max_players) {
        char text[120];
        snprintf(text, sizeof text, "The server is full (%d of %d players). Try again later.", s->nready, s->cfg.max_players);
        refuse_hello(s, x, PO_E_FULL, text, "server full");
        return;
    }
    unique_identity(s, x);
    {
        uint64_t k = po_fnv1a64(x->install, PO_INSTALL_ID) ^ (p2s_now_ms() * 0x9E3779B97F4A7C15ull) ^ x->sid;
        k ^= k >> 29;
        x->login_key = (uint32_t)(k ^ (k >> 32));
        if (!x->login_key) x->login_key = 1;
    }
    x->state = S_READY;
    x->ready_ms = p2s_now_ms();
    s->nready++;
    index_add(s, x);
    if (x->account[0]) accounts_login_done(s, x);
    uint8_t b[256];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_WELCOME);
    po_w_u16(&w, PO_VERSION);
    po_w_u32(&w, x->sid);
    po_w_u32(&w, x->user);
    po_w_bytes(&w, x->mac, 6);
    po_w_str(&w, x->online_id, PO_NAME_MAX);
    po_w_u32(&w, x->login_key);
    po_w_str(&w, s->cfg.server_name, PO_LABEL_MAX);
    po_w_u16(&w, (uint32_t)s->nready);
    po_w_u16(&w, (uint32_t)s->cfg.max_players);
    po_w_u8(&w, (uint32_t)s->cfg.lobby_room_size);
    po_w_u8(&w, (uint32_t)s->cfg.party_room_size);
    po_w_u64(&w, p2s_now_ms());
    po_w_str(&w, x->account, PO_ACCOUNT_MAX);   /* "" a guest */
    po_w_u8(&w, (uint32_t)x->role);
    send_w(s, x, PO_CH_CONTROL, &w);
    rates_welcome(s, x);
    droptables_welcome(s, x);
    {   /* MOVEMENT (docs/protocol.md 4.11): an old client ignores it */
        uint8_t mb[4];
        po_w mw;
        po_w_init(&mw, mb, sizeof mb);
        po_w_u8(&mw, PO_MOVEMENT);
        po_w_u8(&mw, 0);   /* flags */
        po_w_u8(&mw, (uint32_t)s->cfg.movement_max_rate);
        send_w(s, x, PO_CH_CONTROL, &mw);
    }
    mail_welcome(s, x);
    admin_mute_login(s, x);   /* muted: they are told again (docs/server-admin.md "Mutes") */
    slog(s, 0, "%s joined from %s (local %u.%u.%u.%u, %s)%s%s%s%s; %d player(s) online", who(x), peer_ip,
         x->local_ip[0], x->local_ip[1], x->local_ip[2], x->local_ip[3], x->build[0] ? x->build : "?",
         x->account[0] ? ", account " : s->cfg.accounts ? ", a guest" : "", x->account, x->role ? " as " : "",
         x->role ? p2s_role_name(x->role) : "", s->nready);
    sevent(s, P2S_EV_JOIN, x, 0, 0, x->online_id);
}

static void on_hello(p2s_server *s, session *x, const uint8_t *data, size_t len) {
    char peer_ip[80];
    ip_text(x->peer, peer_ip, sizeof peer_ip);
    po_r r;
    po_r_init(&r, data, len);
    po_r_u8(&r);
    char magic[4];
    po_r_bytes(&r, magic, 4);
    const uint32_t version = po_r_u16(&r);
    if (r.err || memcmp(magic, PO_MAGIC, 4)) {
        refuse_hello(s, x, PO_E_BAD_HELLO, "This is an InfinityPlus1 server; the handshake was not understood.", "not a PSP2i client (bad handshake)");
        return;
    }
    if (version != PO_VERSION) {
        /* The version check stays the first thing both sides exchange, whatever later versions
           change (docs/protocol.md 5): HELLO's type, magic and version, and REFUSE's layout. */
        char text[PO_TEXT_MAX + 1], why[80];
        po_version_text(text, sizeof text, PO_VERSION, version);
        snprintf(why, sizeof why, "protocol %u, the server's is %u", version, PO_VERSION);
        refuse_hello(s, x, PO_E_VERSION, text, why);
        return;
    }
    char account[PO_ACCOUNT_MAX + 1];
    po_r_bytes(&r, x->install, PO_INSTALL_ID);
    po_r_str(&r, x->name, 32);
    po_r_bytes(&r, x->local_ip, 4);
    po_r_str(&r, x->build, PO_LABEL_MAX);
    po_r_u32(&r); /* capabilities: none yet */
    po_r_str(&r, account, PO_ACCOUNT_MAX);   /* version 2: the account ("" none) */
    plugin_report plug[PO_PLUGINS_MAX];   /* version 3: the game's plugins */
    const uint32_t nplug = po_r_u8(&r);
    for (uint32_t i = 0; i < nplug && i < PO_PLUGINS_MAX; i++) {
        po_r_str(&r, plug[i].name, PO_PLUGIN_NAME_MAX);
        po_r_str(&r, plug[i].version, PO_PLUGIN_VER_MAX);
        po_r_bytes(&r, plug[i].sha256, 32);
    }
    if (nplug > PO_PLUGINS_MAX) r.err = 1;
    if (!po_r_done(&r)) {
        refuse_hello(s, x, PO_E_BAD_HELLO, "The handshake was malformed.", "a malformed handshake");
        return;
    }
    {
        char text[PO_TEXT_MAX + 1];
        if (admin_banned(s, x, text, sizeof text)) { refuse_hello(s, x, PO_E_BANNED, text, "banned"); return; }
    }
    {
        char text[PO_TEXT_MAX + 1];
        if (plugins_check(s, x, plug, (int)nplug, text, sizeof text)) { refuse_hello(s, x, PO_E_PLUGIN, text, "a plugin not allowed"); return; }
    }
    {
        char text[PO_TEXT_MAX + 1];
        int code = 0;
        const int a = accounts_hello(s, x, account, &code, text, sizeof text);
        if (a < 0) { refuse_hello(s, x, code, text, po_error_name(code)); return; }
        if (a > 0) { x->state = S_AUTH; return; }   /* CHALLENGE sent: AUTH next (accounts.c) */
    }
    finish_login(s, x);
}

static void on_auth(p2s_server *s, session *x, const uint8_t *data, size_t len) {
    char text[PO_TEXT_MAX + 1];
    int code = 0;
    if (accounts_auth(s, x, data, len, &code, text, sizeof text) != 0) { refuse_hello(s, x, code, text, po_error_name(code)); return; }
    finish_login(s, x);
}

static void on_info(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    uint8_t b[128];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_INFO);
    po_w_u32(&w, req);
    po_w_u16(&w, (uint32_t)s->nready);
    po_w_u16(&w, (uint32_t)s->cfg.max_players);
    /* Counts above 255 show as 255 (the field is a byte). */
    const int lobby = rooms_count(s, PO_CLASS_LOBBY), lobby_max = rooms_cap(s, PO_CLASS_LOBBY);
    const int party = rooms_count(s, PO_CLASS_PARTY);
    po_w_u8(&w, (uint32_t)(lobby > 255 ? 255 : lobby));
    po_w_u8(&w, (uint32_t)(lobby_max > 255 ? 255 : lobby_max));
    po_w_u8(&w, (uint32_t)(party > 255 ? 255 : party));
    po_w_u8(&w, 0);   /* Multi Mode parties: retired with the relay, always 0 */
    po_w_str(&w, s->cfg.server_name, PO_LABEL_MAX);
    send_w(s, x, PO_CH_CONTROL, &w);
}

static void on_receive(p2s_server *s, session *x, int channel, const uint8_t *data, size_t len) {
    (void)channel;
    s->st.msgs_in++;
    if (guard_message(s, x, data, len)) return;
    if (!len || len > PO_PACKET_MAX) { s->st.dropped_bad++; return; }
    const int type = data[0];
    if (x->state == S_NEW) {
        if (type == PO_HELLO) on_hello(s, x, data, len);
        else s->st.dropped_early++;
        return;
    }
    if (x->state == S_AUTH) {
        if (type == PO_AUTH) on_auth(s, x, data, len);
        else s->st.dropped_early++;
        return;
    }
    po_r r;
    po_r_init(&r, data, len);
    po_r_u8(&r);
    switch (type) {
    case PO_INFO_GET: on_info(s, x, &r); break;
    case PO_ROOM_CREATE: case PO_ROOM_JOIN: case PO_ROOM_LEAVE: case PO_ROOM_SEARCH: case PO_ROOM_FETCH:
    case PO_ROOM_SET: case PO_MEMBER_SET: case PO_ROOM_MSG: case PO_ROOM_GRANT: case PO_ROOM_KICK:
        if (type == PO_ROOM_MSG && admin_muted_chat(s, x, data, len)) break;   /* a muted player's lobby chat line */
        rooms_handle(s, x, type, &r, len);
        break;
    case PO_ROOM_DGRAM: case PO_ROOM_STREAM:
        if (type == PO_ROOM_STREAM && admin_muted_chat(s, x, data, len)) break;   /* a muted player's chat line */
        rooms_dgram(s, x, data, len);
        break;
    case PO_CONTENT_GET: content_handle(s, x, &r); break;
    case PO_MAIL_SEND: mail_handle(s, x, &r); break;
    case PO_CARD_SET: card_handle(s, x, &r); break;
    case PO_COMMAND: accounts_chat_command(s, x, &r); break;
    case PO_DROP_RESULT: spawn_result(s, x, &r); break;
    default: s->st.dropped_bad++; break;
    }
}

/* ---- The server -------------------------------------------------------------------------- */

static int g_enet_users;

static void free_server(p2s_server *s) {
    gamedata_free(s);
    lan_stop(s);
    web_stop(s);
    if (s->host) enet_host_destroy(s->host);
    rooms_free_all(s);
    content_free(s);
    admin_free(s);
    accounts_free(s);
    mail_free(s);
    plugins_free(s);
    spawn_free(s);
    droptables_free(s);
    guard_free(s);
    idx_free(&s->by_mac);
    idx_free(&s->by_user);
    idx_free(&s->by_name);
    idx_free(&s->by_install);
    free(s->sessions);
    free(s);
    if (!--g_enet_users) enet_deinitialize();
}

p2s_server *p2s_start(const p2s_config *c, char *err, size_t errcap) {
    if (err && errcap) err[0] = '\0';
    if (!g_enet_users && enet_initialize() != 0) {
        if (err) snprintf(err, errcap, "the network library did not start");
        return NULL;
    }
    g_enet_users++;
    p2s_server *s = (p2s_server *)calloc(1, sizeof *s);
    if (!s) {
        if (err) snprintf(err, errcap, "out of memory");
        if (!--g_enet_users) enet_deinitialize();
        return NULL;
    }
    s->cfg = *c;
    p2s_config_check(&s->cfg);
    s->nsessions = s->cfg.max_players + s->cfg.spare_slots;
    s->next_sid = 1;
    s->next_room = 1;
    s->log = log_stderr;
    s->log_level = 1;
    s->lan_sock = ENET_SOCKET_NULL;
    s->sessions = (session *)calloc((size_t)s->nsessions, sizeof *s->sessions);
    const uint32_t n = (uint32_t)s->nsessions;
    if (!s->sessions || idx_init(&s->by_mac, n) || idx_init(&s->by_user, n) || idx_init(&s->by_name, n) ||
        idx_init(&s->by_install, n) || rooms_init(s) || (spawn_load_items(s), 0) || admin_init(s) || guard_init(s) || accounts_init(s)) {
        if (err) snprintf(err, errcap, "out of memory");
        free_server(s);
        return NULL;
    }
    rates_init(s);
    droptables_init(s);
    mail_init(s);
    plugins_init(s);
    ENetAddress a;
    memset(&a, 0, sizeof a);
    a.host = ENET_HOST_ANY;
    a.port = s->cfg.port;
    if (s->cfg.bind_addr[0] && enet_address_set_host_ip(&a, s->cfg.bind_addr) != 0 &&
        enet_address_set_host(&a, s->cfg.bind_addr) != 0) {
        if (err) snprintf(err, errcap, "the bind address \"%s\" is not valid", s->cfg.bind_addr);
        free_server(s);
        return NULL;
    }
    s->host = enet_host_create(&a, (size_t)s->nsessions, PO_CHANNELS, 0, 0);
    if (!s->host) {
        if (err) snprintf(err, errcap, "cannot use UDP port %u (is another server running?)", s->cfg.port);
        free_server(s);
        return NULL;
    }
    s->host->maximumPacketSize = PO_PACKET_MAX;
    /* Room for bursts: a few hundred players' traffic arrives between two services. */
    enet_socket_set_option(s->host->socket, ENET_SOCKOPT_RCVBUF, 4 * 1024 * 1024);
    enet_socket_set_option(s->host->socket, ENET_SOCKOPT_SNDBUF, 4 * 1024 * 1024);
    s->st.started_ms = p2s_now_ms();
    s->h_ms = s->st.started_ms;
    proc_usage(&s->h_cpu, &s->st.mem_bytes);
    s->next_health = s->cfg.health_s ? s->st.started_ms + (uint64_t)s->cfg.health_s * 1000u : 0;
    content_check(s, 1);
    if (s->cfg.web_panel) web_start(s);   /* a panel that cannot listen says so in the log; the game server runs on */
    if (s->cfg.lan) lan_start(s);     /* the same: a LAN socket that cannot open is logged, the game server runs on */
    return s;
}

static void health(p2s_server *s, uint64_t now) {
    double cpu;
    uint64_t mem;
    proc_usage(&cpu, &mem);
    const double secs = now > s->h_ms ? (double)(now - s->h_ms) / 1000.0 : 1.0;
    const p2s_status *t = &s->st;
    slog(s, 0, "health: %d player(s) of %d, %d connection(s); rooms %d lobby (max %d), %d party, %d other; "
               "in %.0f msg/s %.1f KB/s, out %.0f msg/s %.1f KB/s; CPU %.1f%%; memory %.1f MB; "
               "dropped %llu malformed, %llu early, %llu out of scope, %llu spoofed; refused %llu; "
               "protection: %llu connections refused, %llu messages over the limit, %llu flooders dropped, "
               "%llu cool-downs, %llu chat lines dropped",
         s->nready, s->cfg.max_players, s->nconn, rooms_count(s, PO_CLASS_LOBBY), rooms_cap(s, PO_CLASS_LOBBY),
         rooms_count(s, PO_CLASS_PARTY), rooms_count(s, PO_CLASS_OTHER),
         (double)(t->msgs_in - s->h_msgs_in) / secs, (double)(t->bytes_in - s->h_bytes_in) / 1024.0 / secs,
         (double)(t->msgs_out - s->h_msgs_out) / secs, (double)(t->bytes_out - s->h_bytes_out) / 1024.0 / secs,
         100.0 * (cpu - s->h_cpu) / secs, (double)mem / (1024.0 * 1024.0),
         (unsigned long long)t->dropped_bad, (unsigned long long)t->dropped_early, (unsigned long long)t->dropped_scope,
         (unsigned long long)t->dropped_spoof, (unsigned long long)t->refused,
         (unsigned long long)t->refused_limit, (unsigned long long)t->limited, (unsigned long long)t->flood_kicks,
         (unsigned long long)t->cooldowns, (unsigned long long)t->chat_dropped);
    s->h_ms = now;
    s->h_msgs_in = t->msgs_in;
    s->h_msgs_out = t->msgs_out;
    s->h_bytes_in = t->bytes_in;
    s->h_bytes_out = t->bytes_out;
    s->h_cpu = cpu;
}

static void housekeeping(p2s_server *s) {
    const uint64_t now = p2s_now_ms();
    if (now < s->next_housekeeping) return;
    s->next_housekeeping = now + 200;
    if (s->nconn > s->nready)
        for (int i = 0; i < s->nsessions; i++) {
            session *x = &s->sessions[i];
            if ((x->state == S_NEW || x->state == S_AUTH) && now - x->connected_ms > (uint64_t)s->cfg.handshake_ms) {
                char ip[80];
                ip_text(x->peer, ip, sizeof ip);
                slog(s, 1, "dropped %s: no handshake within %d ms", ip, s->cfg.handshake_ms);
                ENetPeer *p = x->peer;
                session_close(s, x, PO_CAUSE_SERVER, "no handshake");
                if (p) enet_peer_disconnect_now(p, PO_E_BAD_HELLO);
            }
        }
    if (now >= s->next_content_check) {
        s->next_content_check = now + 1000;
        content_check(s, 0);
    }
    admin_housekeeping(s, now);
    gamedata_poll(s);
    spawn_housekeeping(s, now);
    accounts_housekeeping(s, now);
    mail_housekeeping(s, now);
    guard_housekeeping(s, now);
    if (s->next_health && now >= s->next_health) {
        s->next_health = now + (uint64_t)s->cfg.health_s * 1000u;
        health(s, now);
    }
}

static void count_bytes(p2s_server *s) {
    s->st.bytes_in += s->host->totalReceivedData;
    s->st.bytes_out += s->host->totalSentData;
    s->host->totalReceivedData = 0;
    s->host->totalSentData = 0;
}

int p2s_service(p2s_server *s, int timeout_ms) {
    int handled = 0;
    ENetEvent e;
    int rc = enet_host_service(s->host, &e, timeout_ms < 0 ? 0 : (enet_uint32)timeout_ms);
    while (rc > 0) {
        handled++;
        switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            enet_peer_timeout(e.peer, 0, (enet_uint32)(s->cfg.timeout_ms < 5000 ? s->cfg.timeout_ms : 5000),
                              (enet_uint32)s->cfg.timeout_ms);
            e.peer->data = NULL;
            char why[200];
            const uint8_t *hb = (const uint8_t *)&e.peer->address.host; /* network order: a first */
            const uint32_t ip = (uint32_t)hb[0] << 24 | (uint32_t)hb[1] << 16 | (uint32_t)hb[2] << 8 | hb[3];
            if (guard_admit(s, ip, why, sizeof why)) {
                /* Refused before any session: one REFUSE, then the connection closes. */
                refuse_peer(e.peer, PO_E_LIMIT, why);
                enet_peer_disconnect_later(e.peer, PO_E_LIMIT);
                break;
            }
            if (!session_new(s, e.peer)) {
                char ip[80];
                ip_text(e.peer, ip, sizeof ip);
                slog(s, 1, "no free connection slot for %s", ip);
                enet_peer_disconnect_now(e.peer, PO_E_FULL);
            }
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE: {
            session *x = (session *)e.peer->data;
            if (x && x->state != S_FREE) on_receive(s, x, e.channelID, e.packet->data, e.packet->dataLength);
            enet_packet_destroy(e.packet);
            break;
        }
        case ENET_EVENT_TYPE_DISCONNECT: {
            session *x = (session *)e.peer->data;
            if (x && x->state != S_FREE) {
                x->peer = NULL;
                session_close(s, x, PO_CAUSE_DISCONNECT, e.data ? "disconnected" : "connection lost or closed");
            }
            e.peer->data = NULL;
            break;
        }
        default: break;
        }
        rc = enet_host_check_events(s->host, &e);
    }
    housekeeping(s);
    if (s->web) web_service(s);
    if (s->lan_sock != ENET_SOCKET_NULL) lan_service(s);
    enet_host_flush(s->host);
    count_bytes(s);
    return rc < 0 ? -1 : handled;
}

void p2s_stop(p2s_server *s) {
    if (!s) return;
    for (int i = 0; i < s->nsessions; i++) {
        session *x = &s->sessions[i];
        if (x->state == S_FREE) continue;
        ENetPeer *p = x->peer;
        if (x->state == S_READY) send_notice(s, x, PO_E_SHUTDOWN, "The server is shutting down.");
        session_close(s, x, PO_CAUSE_SERVER, "server shut down");
        if (p) enet_peer_disconnect_later(p, PO_E_SHUTDOWN);
    }
    /* Give the goodbyes a moment to go out. */
    const uint64_t until = p2s_now_ms() + 300;
    ENetEvent e;
    while (p2s_now_ms() < until && enet_host_service(s->host, &e, 20) >= 0)
        if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
    free_server(s);
}

void p2s_get_status(p2s_server *s, p2s_status *out) {
    *out = s->st;
    out->players = s->nready;
    out->max_players = s->cfg.max_players;
    out->connections = s->nconn;
    for (int c = 0; c < PO_CLASSES; c++) out->rooms[c] = rooms_count(s, c);
    out->now_ms = p2s_now_ms();
    proc_usage(&out->cpu_s, &out->mem_bytes);
}

int p2s_players(p2s_server *s, p2s_player *out, int max) {
    int n = 0;
    const uint64_t now = p2s_now_ms();
    for (int i = 0; i < s->nsessions; i++) {
        const session *x = &s->sessions[i];
        if (x->state != S_READY) continue;
        if (out && n < max) {
            p2s_player *p = &out[n];
            memset(p, 0, sizeof *p);
            p->session = x->sid;
            p->user = x->user;
            snprintf(p->online_id, sizeof p->online_id, "%s", x->online_id);
            snprintf(p->name, sizeof p->name, "%s", x->name);
            memcpy(p->mac, x->mac, 6);
            memcpy(p->device, x->install, 16);
            ip_text(x->peer, p->ip, sizeof p->ip);
            snprintf(p->local_ip, sizeof p->local_ip, "%u.%u.%u.%u", x->local_ip[0], x->local_ip[1], x->local_ip[2], x->local_ip[3]);
            p->ping_ms = x->peer ? x->peer->roundTripTime : 0;
            p->online_ms = now - x->ready_ms;
            p->room = x->room ? x->room->id : 0;
            p->room_class = x->room ? x->room->cls : -1;
            for (int k = 0; k < 16; k++) snprintf(p->device_hex + 2 * k, 3, "%02x", x->install[k]);
            snprintf(p->account, sizeof p->account, "%s", x->account);
            p->role = x->role;
            p->muted = x->muted_until && (x->muted_until == UINT64_MAX || x->muted_until > now);
            p->muted_until_ms = p->muted && x->muted_until != UINT64_MAX ? x->muted_until : 0;
        }
        n++;
    }
    return n;
}

void p2s_reload_content(p2s_server *s) { content_check(s, 1); }
