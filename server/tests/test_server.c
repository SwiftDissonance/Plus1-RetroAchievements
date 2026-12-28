/* The server's automated tests, with simulated players.
 *
 *   server_tests [--port N] [--only NAME]
 *
 * Each test starts its own server in this process on 127.0.0.1 and connects real ENet clients.
 * Exit code 0 when every check passed. The server's log goes to server_tests.log.
 *
 * MIT License (see LICENSE at the repository root).
 */
#include "sim.h"
#include "psp2i_gamedata.h"
#include "../src/internal.h" /* the hash index, tested directly */

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include "../gui/server_iface.h"
#define mkdir_p(d) _mkdir(d)
#else
#include <sys/stat.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#define mkdir_p(d) mkdir(d, 0755)
#endif

static int g_checks, g_failed;
static FILE *g_log;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_failed++;                                                        \
            printf("  FAIL (line %d): ", __LINE__);                            \
            printf(__VA_ARGS__);                                               \
            printf("\n");                                                      \
            fflush(stdout);                                                    \
        }                                                                      \
    } while (0)

static void note(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    printf("  ");
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
    fflush(stdout);
}

static void log_to_file(void *ctx, int level, const char *line) {
    (void)ctx;
    if (g_log) fprintf(g_log, "%s%s\n", level == 1 ? "warning: " : "", line);
}

static void server_up(p2s_config *cfg) {
    char err[300];
    cfg->port = (uint16_t)g_port;
    g_srv = p2s_start(cfg, err, sizeof err);
    if (!g_srv) { printf("the server did not start: %s\n", err); exit(2); }
    p2s_set_log(g_srv, log_to_file, NULL, 2);
    if (g_log) fprintf(g_log, "---- server started ----\n");
}

static int g_limits_expected;      /* the protection test's own servers: their limits are meant to trip */
static uint64_t g_limit_hits;      /* every other test's: must stay 0 */

static void server_down(void) {
    if (!g_limits_expected) {
        p2s_status st;
        p2s_get_status(g_srv, &st);
        g_limit_hits += st.limited + st.chat_dropped + st.flood_kicks + st.refused_limit;
        if (st.limited + st.chat_dropped + st.flood_kicks + st.refused_limit)
            printf("  (limits hit: %llu over the rate, %llu chat, %llu kicked, %llu refused)\n", (unsigned long long)st.limited,
                   (unsigned long long)st.chat_dropped, (unsigned long long)st.flood_kicks, (unsigned long long)st.refused_limit);
    }
    p2s_stop(g_srv);
    g_srv = NULL;
    if (g_log) fflush(g_log);
}

/* Takes x's first NOTICE (the chat-limit notice) and reads its kind and text: 1, or 0 when
 * there is none or it does not parse. */
static int chat_notice_text(sim *x, uint32_t *kind, char text[PO_TEXT_MAX + 1]) {
    text[0] = '\0';
    simmsg *m = sim_take(x, PO_NOTICE);
    if (!m) return 0;
    po_r r;
    po_r_init(&r, m->data, m->len);
    po_r_u8(&r);
    *kind = po_r_u8(&r);
    po_r_str(&r, text, PO_TEXT_MAX);
    const int ok = po_r_done(&r);
    free(m);
    return ok;
}

static void test_config(p2s_config *c) {
    p2s_config_defaults(c);
    c->timeout_ms = 2000;
    c->handshake_ms = 1500;
    snprintf(c->data_dir, sizeof c->data_dir, "test_data_missing");
}

static p2s_status status(void) {
    p2s_status st;
    p2s_get_status(g_srv, &st);
    return st;
}

/* Connect `n` players at once (seed base `seed`), all named from `names`. */
static int join_all(sim **p, int n, int seed, const char *const *names, int nnames) {
    for (int i = 0; i < n; i++) {
        p[i] = sim_new(names[i % nnames], seed + i);
        sim_connect(p[i]);
    }
    const uint64_t until = now_ms() + 15000;
    int connected = 0;
    while (now_ms() < until) {
        connected = 0;
        for (int i = 0; i < n; i++) connected += p[i]->connected;
        if (connected == n) break;
        pump(2);
    }
    for (int i = 0; i < n; i++) sim_hello(p[i]);
    int welcomed = 0;
    while (now_ms() < until) {
        welcomed = 0;
        for (int i = 0; i < n; i++) welcomed += p[i]->welcomed;
        if (welcomed == n) break;
        pump(2);
    }
    return welcomed;
}

static void free_all(sim **p, int n) {
    for (int i = 0; i < n; i++) { sim_free(p[i]); p[i] = NULL; }
}

/* ---- Message helpers --------------------------------------------------------------------- */

static uint32_t at_u32(const simmsg *m, size_t off) {
    if (m->len < off + 4) return 0;
    return (uint32_t)m->data[off] | (uint32_t)m->data[off + 1] << 8 | (uint32_t)m->data[off + 2] << 16 |
           (uint32_t)m->data[off + 3] << 24;
}

/* The first message of `type` whose u32 at offset 1 (a request id or a room id) is `v`. */
static simmsg *take_u32(sim *x, int type, uint32_t v) {
    simmsg *prev = NULL;
    for (simmsg *m = x->head; m; prev = m, m = m->next) {
        if (!m->len || m->data[0] != type || at_u32(m, 1) != v) continue;
        if (prev) prev->next = m->next; else x->head = m->next;
        if (x->tail == m) x->tail = prev;
        x->nmsg--;
        m->next = NULL;
        return m;
    }
    return NULL;
}

static simmsg *wait_u32(sim *x, int type, uint32_t v, int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    for (;;) {
        simmsg *m = take_u32(x, type, v);
        if (m || now_ms() >= until) return m;
        pump(1);
    }
}

static int count_u32(sim *x, int type, uint32_t v) {
    int n = 0;
    for (simmsg *m = x->head; m; m = m->next) n += m->len && m->data[0] == type && at_u32(m, 1) == v;
    return n;
}

static void fill_bin(po_bin *b, uint16_t id, int len, int seed) {
    b->id = id;
    b->len = (uint16_t)len;
    for (int i = 0; i < len; i++) b->data[i] = (uint8_t)(seed * 31 + i * 7 + id);
}

static int bin_ok(const po_bin *b, uint16_t id, int len, int seed) {
    if (b->id != id || b->len != len) return 0;
    for (int i = 0; i < len; i++)
        if (b->data[i] != (uint8_t)(seed * 31 + i * 7 + id)) return 0;
    return 1;
}

static uint8_t g_out[PO_PACKET_MAX + 4096];

static uint32_t send_create(sim *x, int cls, int max, uint32_t flags, const uint32_t *ints, const po_bin *rb, int nrb,
                            const po_bin *mb, int nmb, const uint8_t *pass) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_CREATE);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)cls);
    po_w_u8(&w, (uint32_t)max);
    po_w_u32(&w, flags);
    po_w_u32(&w, 0x12345678u);
    static const uint8_t none[PO_PASSWORD];
    po_w_bytes(&w, pass ? pass : none, PO_PASSWORD);
    for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, ints ? ints[i] : 0);
    po_w_bins(&w, rb, nrb);
    po_w_bins(&w, mb, nmb);
    po_w_u8(&w, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static uint32_t send_join(sim *x, uint32_t room, const po_bin *mb, int nmb, const uint8_t *pass) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_JOIN);
    po_w_u32(&w, req);
    po_w_u32(&w, room);
    static const uint8_t none[PO_PASSWORD];
    po_w_bytes(&w, pass ? pass : none, PO_PASSWORD);
    po_w_bins(&w, mb, nmb);
    po_w_u8(&w, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static uint32_t send_leave(sim *x, uint32_t room) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_LEAVE);
    po_w_u32(&w, req);
    po_w_u32(&w, room);
    po_w_blob(&w, "bye", 3);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

typedef struct {
    po_room info;
    uint16_t me;
    int members;
    po_member m[PO_MEMBERS_MAX];
} entered;

static entered g_ent;

/* After a create or join: 0 and the room in `out`, a result code, or -1 on timeout. */
static int wait_enter(sim *x, uint32_t req, entered *out, int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    simmsg *enter = NULL;
    while (!enter) {
        const int rc = sim_wait_result(x, req, 0);
        if (rc >= 0) return rc;
        enter = take_u32(x, PO_ROOM_ENTER, req);
        if (enter) break;
        if (now_ms() >= until) return -1;
        pump(1);
    }
    po_r r;
    po_r_init(&r, enter->data, enter->len);
    po_r_u8(&r);
    po_r_u32(&r);
    memset(out, 0, sizeof *out);
    po_r_room(&r, &out->info);
    out->me = (uint16_t)po_r_u16(&r);
    const int ok = po_r_done(&r);
    free(enter);
    if (!ok) return -2;
    simmsg *ready = wait_u32(x, PO_ROOM_READY, req, ms);
    if (!ready) return -1;
    free(ready);
    /* Every member came before ROOM_READY (one ordered channel). */
    for (;;) {
        simmsg *m = take_u32(x, PO_EV_MEMBER_IN, out->info.id);
        if (!m) break;
        po_member pm;
        po_r_init(&r, m->data, m->len);
        po_r_u8(&r);
        po_r_u32(&r);
        const int good = po_r_member(&r, &pm) == 0 && po_r_done(&r);
        if (good && (pm.flags & PO_MF_INITIAL) && out->members < PO_MEMBERS_MAX) out->m[out->members++] = pm;
        else if (good) { /* a later join: put it back at the end */
            m->next = NULL;
            if (x->tail) x->tail->next = m; else x->head = m;
            x->tail = m;
            x->nmsg++;
            continue;
        }
        free(m);
    }
    x->room_id = out->info.id;
    x->member_id = out->me;
    return 0;
}

typedef struct {
    uint32_t total, start;
    int parts, n, bad;
    po_room rooms[64];
} searched;

static searched g_sr, g_sr2;

static int wait_rooms(sim *x, uint32_t req, searched *out, int ms) {
    memset(out, 0, sizeof *out);
    for (;;) {
        simmsg *m = wait_u32(x, PO_SEARCH_PART, req, ms);
        if (!m) return -1;
        po_r r;
        po_r_init(&r, m->data, m->len);
        po_r_u8(&r);
        po_r_u32(&r);
        out->total = po_r_u32(&r);
        out->start = po_r_u32(&r);
        const int part = (int)po_r_u8(&r);
        const int last = (int)po_r_u8(&r);
        const int n = (int)po_r_u8(&r);
        if (part != out->parts) out->bad++;
        for (int i = 0; i < n && out->n < 64; i++)
            if (po_r_room(&r, &out->rooms[out->n++]) != 0) out->bad++;
        if (!po_r_done(&r)) out->bad++;
        if (m->len > PO_PART_MAX + 16 && n > 1) out->bad++; /* parts stay small */
        free(m);
        out->parts++;
        if (last) return 0;
    }
}

typedef struct { uint8_t attr, op; uint32_t value; } tcond;

static uint32_t send_search(sim *x, int cls, uint32_t start, int max, int flags, const tcond *c, int nc,
                            const uint16_t *want, int nwant) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_SEARCH);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)cls);
    po_w_u32(&w, start);
    po_w_u8(&w, (uint32_t)max);
    po_w_u8(&w, (uint32_t)flags);
    po_w_u32(&w, 0);
    po_w_u32(&w, 0);
    po_w_u8(&w, (uint32_t)nc);
    for (int i = 0; i < nc; i++) { po_w_u8(&w, c[i].attr); po_w_u8(&w, c[i].op); po_w_u32(&w, c[i].value); }
    po_w_u8(&w, (uint32_t)nwant);
    for (int i = 0; i < nwant; i++) po_w_u16(&w, want[i]);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static uint32_t send_fetch(sim *x, const uint32_t *ids, int n) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_FETCH);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)n);
    for (int i = 0; i < n; i++) po_w_u32(&w, ids[i]);
    po_w_u8(&w, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static void send_dgram(sim *x, uint32_t room, uint16_t from, uint16_t to, const void *payload, size_t n) {
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_DGRAM);
    po_w_u32(&w, room);
    po_w_u16(&w, from);
    po_w_u16(&w, to);
    po_w_u16(&w, 3658);
    po_w_u16(&w, 3658);
    po_w_bytes(&w, payload, n);
    sim_send_w(x, PO_CH_ROOM, &w);
}

static uint32_t g_rng = 0x2545F491u;
static uint32_t rnd(void) {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

/* ---- 1. Capacity: 64 players, the 65th refused, reconnects, timeouts ---------------------- */

static void test_capacity(void) {
    printf("capacity: 100 players, the 101st refused, a reconnect through a spare slot, timeouts\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    static const char *const NAMES[] = { "Tester", "Hunter Two", "x", "TESTER" };
    enum { N = 100 };
    CHECK(cfg.max_players == N, "the default player limit is %d (%d)", N, cfg.max_players);
    sim *p[N];
    const int welcomed = join_all(p, N, 1000, NAMES, 4);
    CHECK(welcomed == N, "%d players welcomed (got %d)", N, welcomed);
    CHECK(status().players == N, "the server counts %d players (%d)", N, status().players);
    int dup_user = 0, dup_mac = 0, dup_id = 0, bad_id = 0;
    for (int i = 0; i < N; i++) {
        const size_t n = strlen(p[i]->online_id);
        if (n < 3 || n > PO_NAME_MAX) bad_id++;
        for (size_t k = 0; k < n; k++) {
            const char c = p[i]->online_id[k];
            if (!(isalnum((unsigned char)c) || c == '-' || c == '_')) bad_id++;
        }
        if (p[i]->mac[0] != 0x02) dup_mac++;
        for (int j = 0; j < i; j++) {
            dup_user += p[i]->user == p[j]->user;
            dup_mac += !memcmp(p[i]->mac, p[j]->mac, 6);
            int same = 1;
            for (const char *a = p[i]->online_id, *b = p[j]->online_id;; a++, b++) {
                if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) { same = 0; break; }
                if (!*a) break;
            }
            dup_id += same;
        }
    }
    CHECK(!dup_user && !dup_mac && !dup_id && !bad_id,
          "identities unique and valid (user clashes %d, MAC %d, online id %d, invalid ids %d)", dup_user, dup_mac, dup_id, bad_id);
    note("%d players in; online ids e.g. \"%s\", \"%s\", \"%s\", \"%s\"", N, p[0]->online_id, p[4]->online_id, p[2]->online_id, p[3]->online_id);

    sim *late = sim_new("Late", 5000);
    sim_join(late, 5000);
    CHECK(late->refused && late->refuse_code == PO_E_FULL, "the 101st is refused as full (refused %d, code %d)", late->refused, late->refuse_code);
    CHECK(strstr(late->refuse_text, "full") != NULL, "the refusal says why: \"%s\"", late->refuse_text);
    pump_until(&late->disconnected, 3000);
    CHECK(late->disconnected, "the 101st is disconnected after the refusal");
    note("101st: \"%s\"", late->refuse_text);
    sim_free(late);

    sim *old = sim_new("Old", 5001);
    old->version = PO_VERSION + 1;
    sim_join(old, 5000);
    CHECK(old->refused && old->refuse_code == PO_E_VERSION && strstr(old->refuse_text, "older version of InfinityPlus1"),
          "a newer game is refused: the server is older (code %d: \"%s\")", old->refuse_code, old->refuse_text);
    note("version: \"%s\"", old->refuse_text);
    sim_free(old);
    old = sim_new("Older", 5003);
    old->version = PO_VERSION - 1;
    sim_join(old, 5000);
    CHECK(old->refused && old->refuse_code == PO_E_VERSION && strstr(old->refuse_text, "Update your game.") &&
          strstr(old->refuse_text, "newer version of InfinityPlus1"),
          "an older game is refused with \"update your game\" (code %d: \"%s\")", old->refuse_code, old->refuse_text);
    {   /* the client words it from REFUSE's version field (any server's text) */
        char t[PO_TEXT_MAX + 1];
        po_version_text(t, sizeof t, PO_VERSION, PO_VERSION - 1);
        CHECK(!strcmp(t, old->refuse_text), "the client's own wording matches the server's (\"%s\")", t);
        CHECK(old->refuse_version == PO_VERSION, "REFUSE carries the server's version (%u)", old->refuse_version);
        CHECK(strlen(t) < 200, "the text fits a notice (%zu bytes)", strlen(t));
    }
    sim_free(old);

    sim *bad = sim_new("Bad", 5002);
    sim_connect(bad);
    pump_until(&bad->connected, 3000);
    {
        const uint8_t junk[] = { PO_HELLO, 'X', 'Y', 'Z', 'W', 1, 0 };
        sim_send(bad, PO_CH_CONTROL, junk, sizeof junk);
    }
    pump_until(&bad->refused, 3000);
    CHECK(bad->refused && bad->refuse_code == PO_E_BAD_HELLO, "a foreign handshake is refused (code %d)", bad->refuse_code);
    sim_free(bad);

    /* Nothing before the handshake; no handshake: dropped. */
    sim *mute = sim_new("Mute", 5003);
    sim_connect(mute);
    pump_until(&mute->connected, 3000);
    const uint64_t early = status().dropped_early;
    send_search(mute, PO_CLASS_LOBBY, 1, 20, 0, NULL, 0, NULL, 0);
    pump(200);
    CHECK(status().dropped_early == early + 1 && sim_count(mute, PO_SEARCH_PART) == 0, "a request before the handshake is dropped");
    pump_until(&mute->disconnected, 4000);
    CHECK(mute->disconnected, "a connection with no handshake is closed after %d ms", cfg.handshake_ms);
    sim_free(mute);

    /* p[10] vanishes without a word; it comes back (same install) while its old connection lingers. */
    const uint32_t user10 = p[10]->user;
    uint8_t mac10[6];
    memcpy(mac10, p[10]->mac, 6);
    sim_drop(p[10]);
    sim *back = sim_new(p[10]->name, 1000 + 10);
    const int ok = sim_join(back, 5000);
    CHECK(ok && back->user == user10 && !memcmp(back->mac, mac10, 6),
          "a reconnect (same install, old connection still open) is welcomed with the same user number and MAC (welcomed %d, user %u/%u)",
          ok, back->user, user10);
    CHECK(status().players == N, "still %d players after the reconnect (%d)", N, status().players);
    sim_free(p[10]);
    p[10] = back;

    /* p[11] vanishes; it times out and its place frees. */
    sim_drop(p[11]);
    const uint64_t t0 = now_ms();
    while (status().players != N - 1 && now_ms() - t0 < 10000) pump(5);
    CHECK(status().players == N - 1, "a silent player times out (players %d after %llu ms)", status().players,
          (unsigned long long)(now_ms() - t0));
    note("the silent player timed out after %llu ms (timeout setting %d ms)", (unsigned long long)(now_ms() - t0), cfg.timeout_ms);
    sim *next = sim_new("Next", 6000);
    CHECK(sim_join(next, 5000), "a new player takes the freed place");
    sim_free(next);
    free_all(p, N);
    server_down();
}

/* ---- 2. Rooms, events, search ------------------------------------------------------------ */

typedef struct { uint32_t id; int cls, members, max; uint32_t ints[PO_INT_ATTRS]; int hidden; } model_room;
static model_room g_model[256];
static int g_nmodel;

static model_room *model(uint32_t id) {
    for (int i = 0; i < g_nmodel; i++)
        if (g_model[i].id == id) return &g_model[i];
    return NULL;
}

static void model_add(uint32_t id, int cls, int max, const uint32_t *ints) {
    model_room *m = &g_model[g_nmodel++];
    memset(m, 0, sizeof *m);
    m->id = id;
    m->cls = cls;
    m->members = 1;
    m->max = max;
    memcpy(m->ints, ints, sizeof m->ints);
}

static void model_del(uint32_t id) {
    for (int i = 0; i < g_nmodel; i++)
        if (g_model[i].id == id) { g_model[i] = g_model[--g_nmodel]; return; }
}

static int cond_holds(const uint32_t *ints, const tcond *c) {
    const uint32_t a = ints[c->attr], v = c->value;
    switch (c->op) {
    case PO_OP_EQ: return a == v;
    case PO_OP_NE: return a != v;
    case PO_OP_LT: return a < v;
    case PO_OP_LE: return a <= v;
    case PO_OP_GT: return a > v;
    case PO_OP_GE: return a >= v;
    }
    return 0;
}

static int model_count(int cls, int free_only, const tcond *c, int nc) {
    int n = 0;
    for (int i = 0; i < g_nmodel; i++) {
        const model_room *m = &g_model[i];
        if (m->hidden || (cls != PO_CLASS_ANY && m->cls != cls) || (free_only && m->members >= m->max)) continue;
        int ok = 1;
        for (int k = 0; k < nc && ok; k++) ok = cond_holds(m->ints, &c[k]);
        n += ok;
    }
    return n;
}

static int search_ok(const searched *s, int cls, int free_only, const tcond *c, int nc) {
    for (int i = 0; i < s->n; i++) {
        const po_room *r = &s->rooms[i];
        if (cls != PO_CLASS_ANY && r->cls != cls) return 0;
        if (free_only && r->members >= r->max_members) return 0;
        for (int k = 0; k < nc; k++)
            if (!cond_holds(r->ints, &c[k])) return 0;
        const model_room *m = model(r->id);
        if (!m || m->members != r->members) return 0;
        /* Fullest first among rooms with free places; full rooms after them. */
        if (i) {
            const po_room *q = &s->rooms[i - 1];
            const int qf = q->members >= q->max_members, rf = r->members >= r->max_members;
            if (qf > rf || (qf == rf && q->members < r->members)) return 0;
        }
    }
    return 1;
}

static void test_rooms(void) {
    printf("rooms: 32 lobby rooms of 12 and party rooms side by side, events, search\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    g_nmodel = 0;
    static const char *const NAMES[] = { "Roomer" };
    sim *p[64];
    CHECK(join_all(p, 64, 2000, NAMES, 1) == 64, "64 players in");

    static po_bin rb[2], mb[2];
    uint32_t lobby[32];
    for (int i = 0; i < 32; i++) {
        const uint32_t ints[PO_INT_ATTRS] = { 66, (uint32_t)(i + 1), (uint32_t)(i % 2), 0, 0, 0, 0, (uint32_t)i };
        fill_bin(&rb[0], 1, 250, i);
        fill_bin(&rb[1], 2, 250, i + 100);
        fill_bin(&mb[0], 0x59, 256, i);
        fill_bin(&mb[1], 0x5A, 256, i + 50);
        const uint32_t req = send_create(p[i], PO_CLASS_LOBBY, 12, 0, ints, rb, 2, mb, 2, NULL);
        const int rc = wait_enter(p[i], req, &g_ent, 5000);
        CHECK(rc == 0 && g_ent.members == 1 && g_ent.me == P2S_FIRST_MEMBER && g_ent.info.owner == P2S_FIRST_MEMBER && g_ent.info.max_members == 12,
              "lobby room %d opened (rc %d, members %d, me %u)", i, rc, g_ent.members, g_ent.me);
        lobby[i] = g_ent.info.id;
        model_add(lobby[i], PO_CLASS_LOBBY, 12, ints);
    }
    CHECK(status().rooms[PO_CLASS_LOBBY] == 32, "32 lobby rooms (%d)", status().rooms[PO_CLASS_LOBBY]);
    {
        const uint32_t ints[PO_INT_ATTRS] = { 66 };
        const uint32_t req = send_create(p[32], PO_CLASS_LOBBY, 12, 0, ints, NULL, 0, NULL, 0, NULL);
        const int rc = wait_enter(p[32], req, &g_ent, 5000);
        CHECK(rc == PO_E_ROOM_LIMIT, "a 33rd lobby room is refused (rc %d)", rc);
    }
    uint32_t party1;
    {
        const uint32_t ints[PO_INT_ATTRS] = { 1 };
        const uint32_t req = send_create(p[32], PO_CLASS_PARTY, 4, PO_RF_AUTO_GRANT, ints, NULL, 0, NULL, 0, NULL);
        const int rc = wait_enter(p[32], req, &g_ent, 5000);
        CHECK(rc == 0 && g_ent.info.cls == PO_CLASS_PARTY && g_ent.info.max_members == 4,
              "a party room opens while all 32 lobby rooms are in use (rc %d)", rc);
        party1 = g_ent.info.id;
        model_add(party1, PO_CLASS_PARTY, 4, ints);
        p2s_status st = status();
        CHECK(st.rooms[PO_CLASS_LOBBY] == 32 && st.rooms[PO_CLASS_PARTY] == 1, "counted apart: %d lobby, %d party",
              st.rooms[PO_CLASS_LOBBY], st.rooms[PO_CLASS_PARTY]);
    }

    /* Eleven players join lobby room 0; the last one joins a room of 11. */
    for (int k = 33; k <= 43; k++) {
        fill_bin(&mb[0], 0x59, 256, k);
        fill_bin(&mb[1], 0x5A, 256, k + 50);
        const uint32_t req = send_join(p[k], lobby[0], mb, 2, NULL);
        const int rc = wait_enter(p[k], req, &g_ent, 5000);
        const int expect = k - 33 + 2;
        CHECK(rc == 0 && g_ent.members == expect, "player %d joins lobby room 0 (rc %d, %d members, want %d)", k, rc,
              g_ent.members, expect);
        model(lobby[0])->members = expect;
        if (k == 43) {
            int intact = 0, owner = 0, me = 0;
            for (int i = 0; i < g_ent.members; i++) {
                const po_member *m = &g_ent.m[i];
                const int seed = m->id == P2S_FIRST_MEMBER ? 0 : 33 + (m->id - P2S_FIRST_MEMBER - 1);
                intact += m->nbin == 2 && bin_ok(&m->bin[0], 0x59, 256, seed) && bin_ok(&m->bin[1], 0x5A, 256, seed + 50);
                owner += (m->flags & PO_MF_OWNER) != 0;
                me += (m->flags & PO_MF_ME) != 0;
            }
            CHECK(intact == 12 && owner == 1 && me == 1,
                  "the joiner of a room of 11 gets all 12 members with their data (intact %d, owner %d, me %d)", intact, owner, me);
            note("joining a room of 11: 1 room state + 12 members + ready, all with 512 bytes of member data each");
        }
    }
    {
        /* Each member got one event per later joiner. */
        int wrong = 0;
        for (int k = 0; k <= 43; k++) {
            if (k > 0 && k < 33) continue;
            const int later = k == 0 ? 11 : 43 - k;
            const int got = count_u32(p[k], PO_EV_MEMBER_IN, lobby[0]);
            if (got != later) { wrong++; note("player %d: %d join events, want %d", k, got, later); }
        }
        CHECK(!wrong, "every member got every join notification");
        for (int k = 0; k <= 43; k++) { while (take_u32(p[k], PO_EV_MEMBER_IN, lobby[0])) {} }
    }
    {
        const uint32_t req = send_join(p[44], lobby[0], NULL, 0, NULL);
        CHECK(wait_enter(p[44], req, &g_ent, 5000) == PO_E_ROOM_FULL, "a 13th player cannot join a room of 12");
    }
    /* One room at a time. */
    {
        uint32_t req = send_join(p[44], lobby[1], NULL, 0, NULL);
        CHECK(wait_enter(p[44], req, &g_ent, 5000) == 0, "player 44 joins lobby room 1");
        model(lobby[1])->members = 2;
        const uint16_t mid = g_ent.me;
        req = send_join(p[44], lobby[2], NULL, 0, NULL);
        CHECK(wait_enter(p[44], req, &g_ent, 5000) == 0, "player 44 joins lobby room 2");
        model(lobby[1])->members = 1;
        model(lobby[2])->members = 2;
        simmsg *out = wait_u32(p[1], PO_EV_MEMBER_OUT, lobby[1], 3000);
        int cause = -1, who_left = -1;
        if (out) {
            po_r r;
            po_r_init(&r, out->data, out->len);
            po_r_u8(&r);
            po_r_u32(&r);
            who_left = (int)po_r_u16(&r);
            cause = (int)po_r_u8(&r);
            free(out);
        }
        CHECK(who_left == mid && cause == PO_CAUSE_OTHER_ROOM, "moving to another room leaves the first (member %d, cause %d)", who_left, cause);
        p2s_player list[64];
        const int n = p2s_players(g_srv, list, 64);
        int in_rooms = 0, p44_room = 0;
        for (int i = 0; i < n; i++) {
            in_rooms += list[i].room != 0;
            if (list[i].session == p[44]->sid) p44_room = (int)list[i].room;
        }
        CHECK(p44_room == (int)lobby[2] && in_rooms == 45, "one room per player (player 44 in room %d; %d players in rooms)", p44_room, in_rooms);
    }
    /* Owner leaves a room that empties; owner of an auto-grant party room leaves. */
    {
        uint32_t req = send_join(p[1], party1, NULL, 0, NULL);
        CHECK(wait_enter(p[1], req, &g_ent, 5000) == 0, "lobby room 1's owner joins the party room");
        model_del(lobby[1]);
        model(party1)->members = 2;
        CHECK(status().rooms[PO_CLASS_LOBBY] == 31, "lobby room 1 closed when its last member left (%d)", status().rooms[PO_CLASS_LOBBY]);
        const uint16_t p1_id = g_ent.me;
        const uint32_t ints[PO_INT_ATTRS] = { 66, 99, 1 };
        req = send_create(p[32], PO_CLASS_LOBBY, 12, 0, ints, NULL, 0, NULL, 0, NULL);
        CHECK(wait_enter(p[32], req, &g_ent, 5000) == 0, "the party room's owner opens a lobby room (a place is free again)");
        model_add(g_ent.info.id, PO_CLASS_LOBBY, 12, ints);
        model(party1)->members = 1;
        simmsg *ev = wait_u32(p[1], PO_EV_OWNER, party1, 3000);
        int new_owner = -1;
        if (ev) {
            po_r r;
            po_r_init(&r, ev->data, ev->len);
            po_r_u8(&r);
            po_r_u32(&r);
            new_owner = (int)po_r_u16(&r);
            free(ev);
        }
        CHECK(new_owner == p1_id, "auto-grant: the remaining member owns the party room (owner %d, want %u)", new_owner, p1_id);
    }
    {
        const uint32_t ints[PO_INT_ATTRS] = { 1 };
        uint32_t req = send_create(p[45], PO_CLASS_PARTY, 4, 0, ints, NULL, 0, NULL, 0, NULL);
        CHECK(wait_enter(p[45], req, &g_ent, 5000) == 0, "player 45 opens a party room (no auto-grant)");
        const uint32_t party2 = g_ent.info.id;
        req = send_join(p[46], party2, NULL, 0, NULL);
        CHECK(wait_enter(p[46], req, &g_ent, 5000) == 0, "player 46 joins it");
        req = send_leave(p[45], party2);
        CHECK(sim_wait_result(p[45], req, 3000) == PO_OK, "its owner leaves");
        simmsg *gone = wait_u32(p[46], PO_EV_ROOM_GONE, party2, 3000);
        const int cause = gone && gone->len >= 6 ? gone->data[5] : -1;
        free(gone);
        CHECK(cause == PO_CAUSE_OWNER_LEFT, "without auto-grant the room closes with its owner (cause %d)", cause);
        CHECK(status().rooms[PO_CLASS_PARTY] == 1, "party rooms: 1 (%d)", status().rooms[PO_CLASS_PARTY]);
    }

    /* Search. */
    {
        const uint16_t want[2] = { 1, 2 };
        uint32_t req = send_search(p[60], PO_CLASS_LOBBY, 1, 20, PO_SF_FREE_ONLY, NULL, 0, want, 2);
        CHECK(wait_rooms(p[60], req, &g_sr, 5000) == 0, "a lobby search answers");
        const int want_total = model_count(PO_CLASS_LOBBY, 1, NULL, 0);
        CHECK((int)g_sr.total == want_total && g_sr.n == 20 && !g_sr.bad && g_sr.parts > 1,
              "first page: total %u (want %d), %d rooms, %d parts, %d bad", g_sr.total, want_total, g_sr.n, g_sr.parts, g_sr.bad);
        CHECK(search_ok(&g_sr, PO_CLASS_LOBBY, 1, NULL, 0), "lobby rooms only, with free places, fullest first");
        int bins_ok = 0;
        for (int i = 0; i < g_sr.n; i++) {
            const po_room *r = &g_sr.rooms[i];
            /* Player 32's lobby room has no attributes; every other has ids 1 and 2. */
            bins_ok += r->ints[1] == 99 ? r->nbin == 0
                                        : r->nbin == 2 && r->bin[0].id == 1 && r->bin[0].len == 250 && r->bin[1].id == 2;
        }
        CHECK(bins_ok == g_sr.n, "the attributes asked for come with the rooms (%d of %d)", bins_ok, g_sr.n);
        note("lobby search: %u rooms with free places, 20 returned in %d parts", g_sr.total, g_sr.parts);
        req = send_search(p[60], PO_CLASS_LOBBY, 21, 20, PO_SF_FREE_ONLY, NULL, 0, want, 2);
        CHECK(wait_rooms(p[60], req, &g_sr2, 5000) == 0 && (int)g_sr2.start == 21 && g_sr2.n == want_total - 20,
              "second page from 21: %d rooms (want %d)", g_sr2.n, want_total - 20);
        int dups = 0, full = 0;
        for (int i = 0; i < g_sr.n; i++)
            for (int k = 0; k < g_sr2.n; k++) dups += g_sr.rooms[i].id == g_sr2.rooms[k].id;
        for (int k = 0; k < g_sr2.n; k++) full += g_sr2.rooms[k].id == lobby[0];
        CHECK(!dups && !full, "the pages do not overlap and leave the full room out");
        req = send_search(p[60], PO_CLASS_LOBBY, 1, 20, 0, NULL, 0, NULL, 0);
        wait_rooms(p[60], req, &g_sr, 5000);
        CHECK((int)g_sr.total == model_count(PO_CLASS_LOBBY, 0, NULL, 0) && search_ok(&g_sr, PO_CLASS_LOBBY, 0, NULL, 0),
              "without the free-places condition the full room counts too (total %u)", g_sr.total);
        const tcond odd[1] = { { 2, PO_OP_EQ, 1 } };
        req = send_search(p[60], PO_CLASS_LOBBY, 1, 20, PO_SF_FREE_ONLY, odd, 1, NULL, 0);
        wait_rooms(p[60], req, &g_sr, 5000);
        CHECK((int)g_sr.total == model_count(PO_CLASS_LOBBY, 1, odd, 1) && search_ok(&g_sr, PO_CLASS_LOBBY, 1, odd, 1),
              "condition attr2 == 1: total %u (want %d)", g_sr.total, model_count(PO_CLASS_LOBBY, 1, odd, 1));
        const tcond range[2] = { { 1, PO_OP_GE, 10 }, { 1, PO_OP_LT, 20 } };
        req = send_search(p[60], PO_CLASS_LOBBY, 1, 20, PO_SF_FREE_ONLY, range, 2, NULL, 0);
        wait_rooms(p[60], req, &g_sr, 5000);
        CHECK((int)g_sr.total == model_count(PO_CLASS_LOBBY, 1, range, 2) && search_ok(&g_sr, PO_CLASS_LOBBY, 1, range, 2),
              "conditions 10 <= attr1 < 20: total %u (want %d)", g_sr.total, model_count(PO_CLASS_LOBBY, 1, range, 2));
        req = send_search(p[60], PO_CLASS_PARTY, 1, 20, PO_SF_FREE_ONLY, NULL, 0, NULL, 0);
        wait_rooms(p[60], req, &g_sr, 5000);
        CHECK((int)g_sr.total == model_count(PO_CLASS_PARTY, 1, NULL, 0) && search_ok(&g_sr, PO_CLASS_PARTY, 1, NULL, 0),
              "a party search finds party rooms only (total %u)", g_sr.total);
        req = send_search(p[60], PO_CLASS_ANY, 1, 20, 0, NULL, 0, NULL, 0);
        wait_rooms(p[60], req, &g_sr, 5000);
        CHECK((int)g_sr.total == model_count(PO_CLASS_ANY, 0, NULL, 0), "an any-kind search counts both (total %u)", g_sr.total);
        req = send_search(p[60], PO_CLASS_LOBBY, 1, 21, 0, NULL, 0, NULL, 0);
        CHECK(sim_wait_result(p[60], req, 3000) == PO_E_BAD_REQUEST, "more than 20 results per search is refused");
        const uint32_t ids[4] = { lobby[0], lobby[5], party1, 999999 };
        req = send_fetch(p[60], ids, 4);
        wait_rooms(p[60], req, &g_sr, 5000);
        CHECK(g_sr.n == 3 && g_sr.rooms[0].id == lobby[0] && g_sr.rooms[0].members == 12 && g_sr.rooms[2].id == party1,
              "fetch by id: 3 of 4 found (%d)", g_sr.n);
    }
    /* Room data, room messages. */
    {
        static po_bin big[PO_ROOM_BINS_MAX];
        for (int i = 0; i < PO_ROOM_BINS_MAX; i++) fill_bin(&big[i], (uint16_t)(10 + i), 256, i);
        const uint32_t req = p[0]->next_req++;
        po_w w;
        po_w_init(&w, g_out, sizeof g_out);
        po_w_u8(&w, PO_ROOM_SET);
        po_w_u32(&w, req);
        po_w_u32(&w, lobby[0]);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_bytes(&w, "\0\0\0\0\0\0\0\0", 8);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_u8(&w, 1u << 3);
        for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, 777);
        /* 2 bins replaced (ids 1, 2 removed), 8 new: more than 8 in all is refused. */
        po_w_bins(&w, big, PO_ROOM_BINS_MAX);
        sim_send_w(p[0], PO_CH_CONTROL, &w);
        CHECK(sim_wait_result(p[0], req, 3000) == PO_E_BAD_REQUEST, "more than 8 room attributes are refused");
        /* Remove 1 and 2, then add 8. */
        const uint32_t req2 = p[0]->next_req++;
        po_w_init(&w, g_out, sizeof g_out);
        po_w_u8(&w, PO_ROOM_SET);
        po_w_u32(&w, req2);
        po_w_u32(&w, lobby[0]);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_bytes(&w, "\0\0\0\0\0\0\0\0", 8);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_u8(&w, 1u << 3);
        for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, 777);
        po_w_u8(&w, 2);
        po_w_u16(&w, 1); po_w_u16(&w, 0);
        po_w_u16(&w, 2); po_w_u16(&w, 0);
        sim_send_w(p[0], PO_CH_CONTROL, &w);
        CHECK(sim_wait_result(p[0], req2, 3000) == PO_OK, "room attributes removed");
        const uint32_t req3 = p[0]->next_req++;
        po_w_init(&w, g_out, sizeof g_out);
        po_w_u8(&w, PO_ROOM_SET);
        po_w_u32(&w, req3);
        po_w_u32(&w, lobby[0]);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_bytes(&w, "\0\0\0\0\0\0\0\0", 8);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_u8(&w, 0);
        for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, 0);
        po_w_bins(&w, big, PO_ROOM_BINS_MAX);
        sim_send_w(p[0], PO_CH_CONTROL, &w);
        CHECK(sim_wait_result(p[0], req3, 3000) == PO_OK, "8 room attributes of 256 bytes set");
        int got = 0;
        for (int k = 0; k <= 43; k++) {
            if (k > 0 && k < 33) continue;
            for (int round = 0; round < 2; round++) {
                simmsg *m = wait_u32(p[k], PO_EV_ROOM_DATA, lobby[0], 3000);
                if (!m) break;
                po_r r;
                po_r_init(&r, m->data, m->len);
                po_r_u8(&r);
                po_r_u32(&r);
                po_r_u16(&r);
                static po_room pr;
                const int good = po_r_room(&r, &pr) == 0 && po_r_done(&r);
                free(m);
                if (round == 1) {
                    int all = good && pr.nbin == 8 && pr.ints[3] == 777;
                    for (int i = 0; i < 8 && all; i++) all = bin_ok(&pr.bin[i], (uint16_t)(10 + i), 256, i);
                    got += all;
                }
            }
        }
        CHECK(got == 12, "all 12 members get the room's new data, 2 KB of attributes (%d)", got);
        /* A room message to everyone in lobby room 0, and one to one member. */
        const char text[] = "Lobby Packet";
        po_w_init(&w, g_out, sizeof g_out);
        po_w_u8(&w, PO_ROOM_MSG);
        po_w_u32(&w, 0);
        po_w_u32(&w, lobby[0]);
        po_w_u8(&w, 0);
        po_w_u8(&w, 0);
        po_w_blob(&w, text, sizeof text);
        sim_send_w(p[33], PO_CH_CONTROL, &w);
        pump(300);
        int in_room = 0, elsewhere = 0;
        for (int k = 0; k < 64; k++) {
            if (k == 0 || (k >= 34 && k <= 43)) in_room += count_u32(p[k], PO_EV_ROOM_MSG, lobby[0]) == 1;
            else elsewhere += sim_count(p[k], PO_EV_ROOM_MSG);
        }
        CHECK(in_room == 11 && elsewhere == 0, "a room message reaches the 11 others and nobody else (%d, elsewhere %d)", in_room, elsewhere);
        for (int k = 0; k < 64; k++) { simmsg *m; while ((m = sim_take(p[k], PO_EV_ROOM_MSG)) != NULL) free(m); }
        po_w_init(&w, g_out, sizeof g_out);
        po_w_u8(&w, PO_ROOM_MSG);
        po_w_u32(&w, 0);
        po_w_u32(&w, lobby[0]);
        po_w_u8(&w, 1);
        po_w_u8(&w, 1);
        po_w_u16(&w, P2S_FIRST_MEMBER); /* the owner */
        po_w_blob(&w, text, sizeof text);
        sim_send_w(p[33], PO_CH_CONTROL, &w);
        pump(300);
        int to_owner = sim_count(p[0], PO_EV_ROOM_MSG), others = 0;
        for (int k = 1; k < 64; k++) others += sim_count(p[k], PO_EV_ROOM_MSG);
        CHECK(to_owner == 1 && others == 0, "a room message to one member reaches only that member");
    }
    free_all(p, 64);
    server_down();

    /* A small lobby room maximum, and party rooms "as many as players" (the default 0). */
    test_config(&cfg);
    cfg.lobby_rooms_max = 3;
    server_up(&cfg);
    sim *q[12];
    CHECK(join_all(q, 12, 2100, NAMES, 1) == 12, "12 players in (lobby rooms limited to 3)");
    int lobby_ok = 0, party_ok = 0, refused = 0;
    for (int k = 0; k < 4; k++) {
        const uint32_t req = send_create(q[k], PO_CLASS_LOBBY, 12, 0, NULL, NULL, 0, NULL, 0, NULL);
        const int rc = wait_enter(q[k], req, &g_ent, 5000);
        lobby_ok += rc == 0;
        refused += rc == PO_E_ROOM_LIMIT;
    }
    for (int k = 4; k < 12; k++) {
        const uint32_t req = send_create(q[k], PO_CLASS_PARTY, 4, 0, NULL, NULL, 0, NULL, 0, NULL);
        party_ok += wait_enter(q[k], req, &g_ent, 5000) == 0;
    }
    CHECK(lobby_ok == 3 && refused == 1 && party_ok == 8 && status().rooms[PO_CLASS_LOBBY] == 3 &&
              status().rooms[PO_CLASS_PARTY] == 8,
          "lobby_rooms = 3 holds (%d opened, %d refused) while 8 party rooms open apart (%d)", lobby_ok, refused, party_ok);
    {
        /* A lobby place frees when a room closes. */
        const uint32_t r2 = send_leave(q[0], q[0]->room_id);
        CHECK(sim_wait_result(q[0], r2, 3000) == PO_OK, "the first lobby room's owner leaves");
        const uint32_t r3 = send_create(q[3], PO_CLASS_LOBBY, 12, 0, NULL, NULL, 0, NULL, 0, NULL);
        CHECK(wait_enter(q[3], r3, &g_ent, 5000) == 0 && status().rooms[PO_CLASS_LOBBY] == 3,
              "then the fourth player opens one (lobby rooms %d)", status().rooms[PO_CLASS_LOBBY]);
    }
    free_all(q, 12);
    server_down();
}

/* ---- 3. The relay: scope, spoofing, garbage ---------------------------------------------- */

static void test_relay(void) {
    printf("relay: rooms and ad hoc groups stay apart; spoofed, short, oversized and random packets are dropped\n");
    p2s_config cfg;
    test_config(&cfg);
    /* The fuzz below sends 20,000 packets at once on purpose: a flood the rate limits would stop
     * (they have their own test, protection). Off here, so the fuzz reaches the parsers. */
    cfg.msg_rate = 0;
    cfg.relay_rate = 0;
    server_up(&cfg);
    static const char *const NAMES[] = { "Relay" };
    sim *p[16];
    CHECK(join_all(p, 16, 3000, NAMES, 1) == 16, "16 players in");
    const uint8_t pass_b[PO_PASSWORD] = { 'g', 'u', 'a', 'r', 'd', '!', 7, 9 };
    uint32_t room_a, room_b;
    uint32_t req = send_create(p[0], PO_CLASS_LOBBY, 12, 0, NULL, NULL, 0, NULL, 0, NULL);
    wait_enter(p[0], req, &g_ent, 5000);
    room_a = g_ent.info.id;
    req = send_create(p[4], PO_CLASS_LOBBY, 12, PO_RF_PASSWORD, NULL, NULL, 0, NULL, 0, pass_b);
    wait_enter(p[4], req, &g_ent, 5000);
    room_b = g_ent.info.id;
    for (int k = 1; k < 8; k++) {
        if (k == 4) continue;
        req = send_join(p[k], k < 4 ? room_a : room_b, NULL, 0, k < 4 ? NULL : pass_b);
        CHECK(wait_enter(p[k], req, &g_ent, 5000) == 0, "player %d in room %s", k, k < 4 ? "A" : "B");
    }
    req = send_join(p[8], room_b, NULL, 0, NULL);
    CHECK(wait_enter(p[8], req, &g_ent, 5000) == PO_E_PASSWORD, "a wrong room password is refused");
    for (int k = 0; k < 8; k++) sim_clear(p[k]);

    const char hello[] = "datagram for one";
    send_dgram(p[0], room_a, p[0]->member_id, p[2]->member_id, hello, sizeof hello);
    pump(200);
    simmsg *got = sim_take(p[2], PO_ROOM_DGRAM);
    int intact = 0;
    if (got) {
        po_r r;
        po_r_init(&r, got->data, got->len);
        po_r_u8(&r);
        const uint32_t rid = po_r_u32(&r);
        const uint16_t from = (uint16_t)po_r_u16(&r), to = (uint16_t)po_r_u16(&r);
        po_r_u16(&r);
        po_r_u16(&r);
        size_t n;
        const uint8_t *d = po_r_rest(&r, &n);
        intact = rid == room_a && from == p[0]->member_id && to == p[2]->member_id && n == sizeof hello && !memcmp(d, hello, n);
        free(got);
    }
    int others = 0;
    for (int k = 0; k < 16; k++) others += sim_count(p[k], PO_ROOM_DGRAM);
    CHECK(intact && others == 0, "a datagram to one member reaches only that member, intact (intact %d, others %d)", intact, others);

    send_dgram(p[1], room_a, p[1]->member_id, 0, hello, sizeof hello);
    pump(200);
    int a = 0, b = 0;
    for (int k = 0; k < 8; k++) { if (k < 4) a += sim_count(p[k], PO_ROOM_DGRAM); else b += sim_count(p[k], PO_ROOM_DGRAM); }
    CHECK(a == 3 && b == 0 && sim_count(p[1], PO_ROOM_DGRAM) == 0, "a datagram to the room reaches its 3 others only (A %d, B %d)", a, b);
    for (int k = 0; k < 16; k++) sim_clear(p[k]);

    p2s_status st0 = status();
    send_dgram(p[0], room_b, p[0]->member_id, p[5]->member_id, hello, sizeof hello);   /* another room */
    send_dgram(p[0], room_a, p[0]->member_id, 999, hello, sizeof hello);               /* nobody */
    send_dgram(p[0], room_a, p[1]->member_id, p[2]->member_id, hello, sizeof hello);   /* claims to be p1 */
    send_dgram(p[0], room_a, p[0]->member_id, p[0]->member_id, hello, sizeof hello);   /* itself */
    pump(300);
    p2s_status st1 = status();
    int leaked = 0;
    for (int k = 0; k < 16; k++) leaked += sim_count(p[k], PO_ROOM_DGRAM);
    CHECK(!leaked && st1.dropped_scope - st0.dropped_scope == 3 && st1.dropped_spoof - st0.dropped_spoof == 1,
          "out-of-room and spoofed datagrams are dropped (leaked %d, scope +%llu, spoof +%llu)", leaked,
          (unsigned long long)(st1.dropped_scope - st0.dropped_scope), (unsigned long long)(st1.dropped_spoof - st0.dropped_spoof));

    /* Stream segments: the same rules, delivered reliably on their own channel. */
    {
        uint8_t seg[64];
        po_w w;
        for (int i = 0; i < 3; i++) {
            po_w_init(&w, seg, sizeof seg);
            po_w_u8(&w, PO_ROOM_STREAM);
            po_w_u32(&w, i == 2 ? room_b : room_a);
            po_w_u16(&w, p[0]->member_id);
            po_w_u16(&w, p[i == 2 ? 5 : 3]->member_id);
            po_w_u16(&w, 40000);
            po_w_u16(&w, 3658);
            po_w_u8(&w, 3);
            po_w_bytes(&w, hello, sizeof hello);
            sim_send_w(p[0], PO_CH_STREAM, &w);
        }
        pump(300);
        int on_stream = 0, elsewhere = 0;
        for (simmsg *m = p[3]->head; m; m = m->next) on_stream += m->data[0] == PO_ROOM_STREAM && m->channel == PO_CH_STREAM;
        for (int k = 0; k < 16; k++) if (k != 3) elsewhere += sim_count(p[k], PO_ROOM_STREAM);
        CHECK(on_stream == 2 && elsewhere == 0, "stream segments reach their member in order on the stream channel, and no other room (%d, elsewhere %d)",
              on_stream, elsewhere);
        for (int k = 0; k < 16; k++) sim_clear(p[k]);
    }

    /* The retired Multi Mode relay (0x50-0x54, 0x58-0x5C): dropped as unknown, nothing relayed. */
    for (int k = 0; k < 16; k++) sim_clear(p[k]);
    st0 = status();
    {
        static const uint8_t RETIRED[] = { 0x50, 0x51, 0x52, 0x53, 0x54, 0x58, 0x59, 0x5A, 0x5B, 0x5C };
        for (size_t i = 0; i < sizeof RETIRED; i++) {
            uint8_t b[64];
            memset(b, 0, sizeof b);
            b[0] = RETIRED[i];
            sim_send(p[8], i % 2 ? PO_CH_CONTROL : PO_CH_RETIRED, b, sizeof b);
        }
    }
    pump(300);
    st1 = status();
    {
        int got = 0;
        for (int k = 0; k < 16; k++) got += sim_count(p[k], 0x54) + sim_count(p[k], 0x52) + sim_count(p[k], 0x5C);
        CHECK(st1.dropped_bad - st0.dropped_bad == 10 && got == 0, "the retired Multi Mode ids are dropped, never answered (%llu, %d)",
              (unsigned long long)(st1.dropped_bad - st0.dropped_bad), got);
    }

    /* Garbage. */
    for (int k = 0; k < 16; k++) sim_clear(p[k]);
    sim *stranger = sim_new("Stranger", 3999);
    sim_connect(stranger);
    pump_until(&stranger->connected, 3000);
    /* ENet never acknowledges a packet over the server's limit, so the sender's reliable channel
     * stalls and its connection ends: oversized packets come from a connection of their own. */
    sim *giant = sim_new("Giant", 3998);
    sim_connect(giant);
    pump_until(&giant->connected, 3000);
    int giant_sent = 0;
    st0 = status();
    static uint8_t pkt[PO_PACKET_MAX + 4096];
    static const uint8_t TYPES[] = { PO_HELLO, PO_INFO_GET, PO_ROOM_CREATE, PO_ROOM_JOIN, PO_ROOM_LEAVE, PO_ROOM_SEARCH,
                                     PO_ROOM_FETCH, PO_ROOM_SET, PO_MEMBER_SET, PO_ROOM_MSG, PO_ROOM_GRANT, PO_ROOM_KICK,
                                     PO_ROOM_DGRAM, 0x50, 0x51, 0x54, 0x58,   /* retired ids too */
                                     0x59, 0x5A, 0x5B, PO_CONTENT_GET, 0x00, 0x7F, 0xFF };
    const int N = 20000;
    int sent_big = 0;
    for (int i = 0; i < N; i++) {
        sim *from = (i % 3 == 0) ? p[0] : (i % 3 == 1) ? p[8] : stranger;
        size_t n;
        const uint32_t kind = rnd() % 10;
        if (kind < 4) {
            n = rnd() % 300;
            for (size_t k = 0; k < n; k++) pkt[k] = (uint8_t)rnd();
            if (n) pkt[0] = TYPES[rnd() % sizeof TYPES];
        } else if (kind < 6) {
            /* A real request, cut short or with a byte changed. */
            po_w w;
            po_w_init(&w, pkt, sizeof pkt);
            po_w_u8(&w, PO_ROOM_SEARCH);
            po_w_u32(&w, rnd());
            po_w_u8(&w, rnd() % 4);
            po_w_u32(&w, rnd() % 40);
            po_w_u8(&w, rnd() % 25);
            po_w_u8(&w, rnd() % 2);
            po_w_u32(&w, rnd());
            po_w_u32(&w, rnd());
            const uint32_t nc = rnd() % 20;
            po_w_u8(&w, nc);
            for (uint32_t c = 0; c < nc; c++) { po_w_u8(&w, rnd() % 10); po_w_u8(&w, rnd() % 8); po_w_u32(&w, rnd()); }
            po_w_u8(&w, rnd() % 10);
            n = w.len;
            if (rnd() % 2) n = rnd() % (n + 1);
            else if (n) pkt[rnd() % n] ^= (uint8_t)(1u << (rnd() % 8));
        } else if (kind < 8) {
            const int dg = rnd() % 2;
            n = (dg ? PO_DGRAM_MAX : 16448) + 13 - 3 + rnd() % 6;
            for (size_t k = 0; k < n; k++) pkt[k] = (uint8_t)rnd();
            pkt[0] = dg ? PO_ROOM_DGRAM : 0x54;   /* 0x54: the retired ad hoc message */
        } else if (kind < 9) {
            n = PO_PACKET_MAX + 1 + rnd() % 3000;
            memset(pkt, 0xA5, n);
            pkt[0] = TYPES[rnd() % sizeof TYPES];
            sent_big++;
            if (giant_sent++ >= 20 || giant->disconnected) {
                sim_free(giant);
                giant = sim_new("Giant", 3998 + i);
                sim_connect(giant);
                pump_until(&giant->connected, 3000);
                giant_sent = 0;
            }
            from = giant;
        } else {
            n = rnd() % 2;
            pkt[0] = TYPES[rnd() % sizeof TYPES];
        }
        sim_send(from, (int)(rnd() % PO_CHANNELS), pkt, n);
        if (i % 200 == 199) pump(2);
        if (!stranger->peer || stranger->disconnected) {
            sim_free(stranger);
            stranger = sim_new("Stranger", 3999 + i);
            sim_connect(stranger);
            pump_until(&stranger->connected, 3000);
        }
    }
    pump(1500);
    st1 = status();
    note("fuzz: %d packets (%d oversized); dropped: malformed %llu, before the handshake %llu, out of scope %llu, spoofed %llu",
         N, sent_big, (unsigned long long)(st1.dropped_bad - st0.dropped_bad), (unsigned long long)(st1.dropped_early - st0.dropped_early),
         (unsigned long long)(st1.dropped_scope - st0.dropped_scope), (unsigned long long)(st1.dropped_spoof - st0.dropped_spoof));
    CHECK(st1.dropped_bad > st0.dropped_bad && st1.dropped_early > st0.dropped_early, "garbage is counted as dropped");
    int leak = 0;
    for (int k = 4; k < 8; k++) leak += sim_count(p[k], PO_ROOM_DGRAM) + sim_count(p[k], PO_EV_ROOM_MSG);
    for (int k = 0; k < 16; k++) leak += sim_count(p[k], 0x54);
    CHECK(!leak, "nothing reached room B, and no retired ad hoc message reached anyone, during the fuzz (%d)", leak);
    /* Still alive and answering. */
    req = send_search(p[5], PO_CLASS_ANY, 1, 20, 0, NULL, 0, NULL, 0);
    CHECK(wait_rooms(p[5], req, &g_sr, 5000) == 0, "the server still answers after the fuzz");
    sim_clear(p[6]);
    send_dgram(p[5], room_b, p[5]->member_id, p[6]->member_id, hello, sizeof hello);
    CHECK(sim_wait(p[6], PO_ROOM_DGRAM, 3000) != NULL, "and still relays");
    sim_free(stranger);
    sim_free(giant);
    free_all(p, 16);
    server_down();
}

/* ---- 4b. Internet parties, as the game makes them ------------------------------------------ */

/* The game's own requests [traced 2026-12-16, online-party, game log]: a lobby room is created with
 * up to 12, app flags 0x84000000 (auto-grant and 0x04000000), mission category 66 in int 0; a
 * party room (Lobby Counter > Form Party) up to 4, app flags 0x04000000 (no auto-grant), category 1.
 * The lobby search asks for app flag 0x04000000 set, free places only, [int 0 == 66]; the client
 * sends class "any". */
static uint32_t send_create_app(sim *x, int cls, int max, uint32_t flags, uint32_t app, uint32_t category) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_CREATE);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)cls);
    po_w_u8(&w, (uint32_t)max);
    po_w_u32(&w, flags);
    po_w_u32(&w, app);
    static const uint8_t none[PO_PASSWORD];
    po_w_bytes(&w, none, PO_PASSWORD);
    for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, i == 0 ? category : 0);
    po_w_bins(&w, NULL, 0);
    po_w_bins(&w, NULL, 0);
    po_w_u8(&w, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static uint32_t send_game_search(sim *x, uint32_t category) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_SEARCH);
    po_w_u32(&w, req);
    po_w_u8(&w, PO_CLASS_ANY);
    po_w_u32(&w, 1);
    po_w_u8(&w, 20);
    po_w_u8(&w, PO_SF_FREE_ONLY);
    po_w_u32(&w, 0x04000000u);
    po_w_u32(&w, 0x04000000u);
    po_w_u8(&w, 1);
    po_w_u8(&w, 0);
    po_w_u8(&w, PO_OP_EQ);
    po_w_u32(&w, category);
    po_w_u8(&w, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static void test_internet_party(void) {
    printf("internet party: lobby and party rooms as the game makes them; form, find, join, full, owner leaves\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    static const char *const NAMES[] = { "Partier" };
    sim *p[7];
    CHECK(join_all(p, 7, 5000, NAMES, 1) == 7, "7 players in");
    /* Everyone in one lobby room. */
    uint32_t req = send_create_app(p[0], PO_CLASS_LOBBY, 12, PO_RF_AUTO_GRANT, 0x84000000u, 66);
    CHECK(wait_enter(p[0], req, &g_ent, 5000) == 0 && g_ent.info.cls == PO_CLASS_LOBBY, "a lobby room opens");
    const uint32_t lobby = g_ent.info.id;
    for (int i = 1; i < 7; i++) {
        req = send_join(p[i], lobby, NULL, 0, NULL);
        CHECK(wait_enter(p[i], req, &g_ent, 5000) == 0, "player %d joins the lobby room", i);
    }
    /* Form Party: player 1 leaves the lobby room for a new party room. */
    req = send_create_app(p[1], PO_CLASS_PARTY, 4, 0, 0x04000000u, 1);
    CHECK(wait_enter(p[1], req, &g_ent, 5000) == 0 && g_ent.info.cls == PO_CLASS_PARTY && g_ent.info.max_members == 4 &&
              !(g_ent.info.flags & PO_RF_AUTO_GRANT),
          "Form Party: a party room of 4 without auto-grant");
    const uint32_t party = g_ent.info.id;
    simmsg *out = wait_u32(p[0], PO_EV_MEMBER_OUT, lobby, 3000);
    CHECK(out && out->len > 7 && out->data[7] == PO_CAUSE_OTHER_ROOM, "the lobby room sees the leader go (cause 7)");
    free(out);
    p2s_status st = status();
    CHECK(st.rooms[PO_CLASS_LOBBY] == 1 && st.rooms[PO_CLASS_PARTY] == 1, "counted apart: %d lobby, %d party",
          st.rooms[PO_CLASS_LOBBY], st.rooms[PO_CLASS_PARTY]);
    /* A lobby search (the game's own) finds the lobby room, never the party room. */
    req = send_game_search(p[6], 66);
    CHECK(wait_rooms(p[6], req, &g_sr, 3000) == 0 && g_sr.total == 1 && g_sr.n == 1 && g_sr.rooms[0].id == lobby,
          "the lobby search returns the lobby room only (%u found)", g_sr.total);
    /* Find Party: a search for category 1 finds the party room only. */
    req = send_game_search(p[2], 1);
    CHECK(wait_rooms(p[2], req, &g_sr, 3000) == 0 && g_sr.total == 1 && g_sr.n == 1 && g_sr.rooms[0].id == party &&
              g_sr.rooms[0].members == 1 && g_sr.rooms[0].max_members == 4,
          "Find Party returns the party room only, 1 of 4 (%u found)", g_sr.total);
    /* Three join it; the fifth is refused; a full party no longer shows to a free-places search. */
    for (int i = 2; i <= 4; i++) {
        req = send_join(p[i], party, NULL, 0, NULL);
        CHECK(wait_enter(p[i], req, &g_ent, 5000) == 0 && g_ent.members == i, "player %d joins the party (%d members)", i,
              g_ent.members);
    }
    req = send_join(p[5], party, NULL, 0, NULL);
    CHECK(wait_enter(p[5], req, &g_ent, 3000) == PO_E_ROOM_FULL, "a fifth is refused: room full");
    req = send_game_search(p[5], 1);
    CHECK(wait_rooms(p[5], req, &g_sr, 3000) == 0 && g_sr.total == 0, "a full party is not offered (%u found)", g_sr.total);
    /* The party's own traffic stays in the party: a datagram from the leader reaches members only. */
    send_dgram(p[1], party, p[1]->member_id, 0, "party", 5);
    pump(200);
    CHECK(count_u32(p[2], PO_ROOM_DGRAM, party) == 1 && count_u32(p[0], PO_ROOM_DGRAM, party) == 0 &&
              count_u32(p[6], PO_ROOM_DGRAM, lobby) == 0,
          "a party datagram reaches the party, not the lobby");
    /* The leader leaves: without auto-grant the party closes for everyone in it. */
    req = send_leave(p[1], party);
    CHECK(sim_wait_result(p[1], req, 3000) == PO_OK, "the leader leaves");
    int gone = 0;
    for (int i = 2; i <= 4; i++) {
        simmsg *g = wait_u32(p[i], PO_EV_ROOM_GONE, party, 3000);
        gone += g && g->len > 5 && g->data[5] == PO_CAUSE_OWNER_LEFT;
        free(g);
    }
    CHECK(gone == 3, "the members get 'room gone, the owner left' (%d of 3)", gone);
    pump(100);
    st = status();
    CHECK(st.rooms[PO_CLASS_PARTY] == 0 && st.rooms[PO_CLASS_LOBBY] == 1, "the party room is closed (%d party rooms)",
          st.rooms[PO_CLASS_PARTY]);
    free_all(p, 7);
    server_down();
}

/* Member ids (P2S_FIRST_MEMBER): the game works out its answer window from its own id, in 32-bit
 * arithmetic that wraps from id 576. Ids must stay in 16 .. 15 + the room's size, through any
 * number of joins and leaves, the owner's leaving included. */
static int ids_ok(sim **p, int n, int lo, int hi) {
    uint8_t used[0x10000 / 8] = { 0 };
    for (int i = 0; i < n; i++) {
        if (!p[i]->room_id) continue;
        const uint16_t id = p[i]->member_id;
        if (id < lo || id > hi || (used[id / 8] & (1 << (id % 8)))) return 0;
        used[id / 8] |= (uint8_t)(1 << (id % 8));
    }
    return 1;
}

static void test_member_ids(void) {
    printf("member ids: from 16, the lowest free, in 16 .. 15 + the room's size through joins and leaves\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    static const char *const NAMES[] = { "Idder" };
    enum { N = 16 };
    sim *p[N];
    CHECK(join_all(p, N, 5000, NAMES, 1) == N, "%d players in", N);
    for (int kind = 0; kind < 2; kind++) {
        const int size = kind == 0 ? 12 : 4, cls = kind == 0 ? PO_CLASS_LOBBY : PO_CLASS_PARTY;
        const int lo = P2S_FIRST_MEMBER, hi = P2S_FIRST_MEMBER + size - 1;
        uint32_t req = send_create_app(p[0], cls, size, kind == 0 ? PO_RF_AUTO_GRANT : 0, 0x84000000u, kind == 0 ? 66 : 1);
        CHECK(wait_enter(p[0], req, &g_ent, 5000) == 0 && g_ent.me == lo, "%s room: the owner is member %u", kind ? "party" : "lobby",
              g_ent.me);
        const uint32_t room = g_ent.info.id;
        int fill_ok = 1;
        for (int i = 1; i < size; i++) {
            req = send_join(p[i], room, NULL, 0, NULL);
            fill_ok &= wait_enter(p[i], req, &g_ent, 5000) == 0 && g_ent.me == lo + i;
        }
        CHECK(fill_ok && ids_ok(p, N, lo, hi), "filled to %d: ids %d .. %d, each once", size, lo, hi);
        /* 150 rounds: a member leaves (the owner too, now and then, in the lobby), another player joins. */
        uint32_t rng = 12345;
        int rounds_ok = 1, max_seen = 0, owner_left = 0;
        for (int round = 0; round < 150 && rounds_ok; round++) {
            rng = rng * 1103515245u + 12345u;
            int in[N], nin = 0, out[N], nout = 0;
            for (int i = 0; i < N; i++) { if (p[i]->room_id == room) in[nin++] = i; else out[nout++] = i; }
            int who = in[(rng >> 16) % (unsigned)nin];
            if (kind == 1 && p[who]->member_id == lo) who = in[(((rng >> 16) % (unsigned)nin) + 1) % (unsigned)nin]; /* a party closes without its owner */
            owner_left += p[who]->member_id == lo;
            req = send_leave(p[who], room);
            rounds_ok &= sim_wait_result(p[who], req, 3000) == PO_OK;
            p[who]->room_id = 0;
            pump(20);
            const int j = out[(rng >> 8) % (unsigned)nout];
            req = send_join(p[j], room, NULL, 0, NULL);
            rounds_ok &= wait_enter(p[j], req, &g_ent, 5000) == 0;
            rounds_ok &= ids_ok(p, N, lo, hi);
            if (g_ent.me > max_seen) max_seen = g_ent.me;
            for (int i = 0; i < N; i++) { simmsg *m; while ((m = sim_take(p[i], PO_EV_MEMBER_IN)) != NULL) free(m);
                                          while ((m = sim_take(p[i], PO_EV_MEMBER_OUT)) != NULL) free(m);
                                          while ((m = sim_take(p[i], PO_EV_OWNER)) != NULL) free(m); }
        }
        CHECK(rounds_ok && max_seen <= hi, "150 leaves and joins%s: ids stay in %d .. %d, each once (highest %d)",
              owner_left ? ", the owner's too" : "", lo, hi, max_seen);
        for (int i = 0; i < N; i++)
            if (p[i]->room_id == room) { req = send_leave(p[i], room); sim_wait_result(p[i], req, 3000); p[i]->room_id = 0; }
        pump(100);
    }
    free_all(p, N);
    server_down();
}

/* A party in its mission: the leader's game sets the room's closed flag at the mission start and
 * clears it on the return (the client turns the game's 0x40000000 into PO_RF_CLOSED). Find Party
 * must not offer it, and a join must get a clean refusal, never a kick or a drop. */
static uint32_t send_closed(sim *x, uint32_t room, int closed) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_SET);
    po_w_u32(&w, req);
    po_w_u32(&w, room);
    po_w_u32(&w, closed ? PO_RF_CLOSED : 0);
    po_w_u32(&w, closed ? 0 : PO_RF_CLOSED);
    po_w_bytes(&w, "\0\0\0\0\0\0\0\0", 8);
    po_w_u32(&w, 0);
    po_w_u32(&w, 0);
    po_w_u8(&w, 0);
    for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, 0);
    po_w_bins(&w, NULL, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    return req;
}

static void test_party_in_mission(void) {
    printf("party in a mission: closed, not offered by Find Party, joins refused cleanly; open again after\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    static const char *const NAMES[] = { "Missioner" };
    sim *p[3];
    CHECK(join_all(p, 3, 5000, NAMES, 1) == 3, "3 players in");
    uint32_t req = send_create_app(p[0], PO_CLASS_PARTY, 4, 0, 0x04000000u, 1);
    CHECK(wait_enter(p[0], req, &g_ent, 5000) == 0, "the leader forms a party");
    const uint32_t party = g_ent.info.id;
    req = send_join(p[1], party, NULL, 0, NULL);
    CHECK(wait_enter(p[1], req, &g_ent, 5000) == 0, "a member joins before the mission");
    req = send_closed(p[0], party, 1);
    CHECK(sim_wait_result(p[0], req, 3000) == PO_OK, "the mission starts: the leader closes the room");
    req = send_game_search(p[2], 1);
    CHECK(wait_rooms(p[2], req, &g_sr, 3000) == 0 && g_sr.total == 0, "Find Party doesn't offer a party in its mission (%u found)",
          g_sr.total);
    req = send_join(p[2], party, NULL, 0, NULL);
    CHECK(wait_enter(p[2], req, &g_ent, 3000) == PO_E_CLOSED, "a join (an old search result) is refused: closed");
    pump(200);
    CHECK(p[2]->room_id == 0 && sim_count(p[2], PO_EV_ROOM_GONE) == 0 && status().players == 3,
          "the refused player stays connected, in no room, and isn't kicked");
    CHECK(p[1]->room_id == party && sim_count(p[1], PO_EV_ROOM_GONE) == 0, "the member in the mission stays in the party");
    req = send_closed(p[0], party, 0);
    CHECK(sim_wait_result(p[0], req, 3000) == PO_OK, "the return: the leader opens the room again");
    req = send_game_search(p[2], 1);
    CHECK(wait_rooms(p[2], req, &g_sr, 3000) == 0 && g_sr.total == 1, "Find Party offers it again (%u found)", g_sr.total);
    req = send_join(p[2], party, NULL, 0, NULL);
    CHECK(wait_enter(p[2], req, &g_ent, 5000) == 0 && g_ent.members == 3, "and the player joins (%d members)", g_ent.members);
    /* The leader kicks that player (the party menu): it gets one "room gone, kicked" for the room,
     * stays connected and can go on (the client gives the game "kicked out" alone). */
    {
        const uint32_t kreq = p[0]->next_req++;
        po_w w;
        po_w_init(&w, g_out, sizeof g_out);
        po_w_u8(&w, PO_ROOM_KICK);
        po_w_u32(&w, kreq);
        po_w_u32(&w, party);
        po_w_u16(&w, p[2]->member_id);
        po_w_blob(&w, "", 0);
        sim_send_w(p[0], PO_CH_CONTROL, &w);
        CHECK(sim_wait_result(p[0], kreq, 3000) == PO_OK, "the leader kicks the third player");
        pump(200);
        int gone = 0, kicked = 0;
        simmsg *g;
        while ((g = sim_take(p[2], PO_EV_ROOM_GONE)) != NULL) { gone++; kicked += g->len > 5 && g->data[5] == PO_CAUSE_KICK; free(g); }
        CHECK(gone == 1 && kicked == 1, "the kicked player gets one 'room gone: kicked' (%d, kicked %d)", gone, kicked);
        p[2]->room_id = 0;
        req = send_create_app(p[2], PO_CLASS_LOBBY, 12, PO_RF_AUTO_GRANT, 0x84000000u, 66);
        CHECK(wait_enter(p[2], req, &g_ent, 5000) == 0 && status().players == 3,
              "and stays online: it opens a lobby room (%d players)", status().players);
        CHECK(p[1]->room_id == party && sim_count(p[1], PO_EV_ROOM_GONE) == 0, "the other member stays in the party");
    }
    free_all(p, 3);
    server_down();
}

/* A party with a password (Form Party's password): a wrong or missing password is refused at the
 * join (the client gives the game the PSP's "wrong password", 0x80550D17), the player stays online
 * and in no room; the right one joins. */
static void test_party_password(void) {
    printf("party password: wrong and missing refused cleanly, right joins\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    static const char *const NAMES[] = { "Guest" };
    sim *p[2];
    CHECK(join_all(p, 2, 5000, NAMES, 1) == 2, "2 players in");
    const uint8_t pw[PO_PASSWORD] = { '1', '2', '3', '4', 0, 0, 0, 0 }, bad[PO_PASSWORD] = { '1', '2', '3', '5', 0, 0, 0, 0 };
    uint32_t req = send_create(p[0], PO_CLASS_PARTY, 4, PO_RF_PASSWORD, NULL, NULL, 0, NULL, 0, pw);
    CHECK(wait_enter(p[0], req, &g_ent, 5000) == 0 && (g_ent.info.flags & PO_RF_PASSWORD), "a party with a password");
    const uint32_t party = g_ent.info.id;
    req = send_join(p[1], party, NULL, 0, bad);
    CHECK(wait_enter(p[1], req, &g_ent, 3000) == PO_E_PASSWORD, "a wrong password is refused at the join");
    req = send_join(p[1], party, NULL, 0, NULL);
    CHECK(wait_enter(p[1], req, &g_ent, 3000) == PO_E_PASSWORD, "no password is refused too");
    pump(200);
    CHECK(p[1]->room_id == 0 && sim_count(p[1], PO_EV_ROOM_GONE) == 0 && sim_count(p[0], PO_EV_MEMBER_IN) == 0 &&
              status().players == 2,
          "the refused player never entered, isn't kicked and stays online");
    req = send_join(p[1], party, NULL, 0, pw);
    CHECK(wait_enter(p[1], req, &g_ent, 5000) == 0 && g_ent.members == 2, "the right password joins (%d members)", g_ent.members);
    free_all(p, 2);
    server_down();
}

/* ---- 5. Texts ---------------------------------------------------------------------------- */

static int fetch_text(sim *x, int kind, char *out, size_t cap, int *parts) {
    const uint32_t req = x->next_req++;
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_CONTENT_GET);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)kind);
    po_w_u32(&w, 0);
    sim_send_w(x, PO_CH_CONTROL, &w);
    size_t have = 0;
    *parts = 0;
    for (;;) {
        simmsg *m = wait_u32(x, PO_CONTENT_PART_M, req, 3000);
        if (!m) return -1;
        po_r r;
        po_r_init(&r, m->data, m->len);
        po_r_u8(&r);
        po_r_u32(&r);
        po_r_u8(&r);
        po_r_u32(&r);
        po_r_u32(&r);
        const uint32_t total = po_r_u32(&r), off = po_r_u32(&r);
        uint8_t data[PO_CONTENT_PART];
        const size_t n = po_r_blob(&r, data, sizeof data);
        const int good = po_r_done(&r) && off == have && total < cap;
        free(m);
        if (!good) return -1;
        memcpy(out + have, data, n);
        have += n;
        (*parts)++;
        if (have >= total) { out[have] = '\0'; return (int)have; }
    }
}

static void write_file(const char *path, const char *text, size_t n) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(text, 1, n, f);
    fclose(f);
}

static void test_texts(void) {
    printf("texts: the Terms and Notices reach players, and a change reaches those connected\n");
    mkdir_p("test_data");
    remove("test_data/terms.txt");
    remove("test_data/notices.txt");
    write_file("test_data/terms.txt", "Terms, version one.", 19);
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_data");
    snprintf(cfg.server_name, sizeof cfg.server_name, "Test Ship");
    server_up(&cfg);
    static const char *const NAMES[] = { "Reader" };
    sim *p[1];
    join_all(p, 1, 5000, NAMES, 1);
    static char text[40000];
    int parts;
    CHECK(fetch_text(p[0], PO_CONTENT_TERMS, text, sizeof text, &parts) == 19 && !strcmp(text, "Terms, version one."),
          "the Terms come from the server's file (\"%s\")", text);
    CHECK(fetch_text(p[0], PO_CONTENT_NOTICES, text, sizeof text, &parts) > 0 && strstr(text, "Test Ship"),
          "with no Notices file, a default text names the server");
    sleep_ms(1100);
    write_file("test_data/terms.txt", "Terms, version two!", 19);
    write_file("test_data/terms.txt", "Terms, version two, longer.", 27);
    simmsg *ch = sim_wait(p[0], PO_CONTENT_CHANGED, 3000);
    CHECK(ch && ch->data[1] == PO_CONTENT_TERMS, "a changed text is announced to the players online");
    free(ch);
    CHECK(fetch_text(p[0], PO_CONTENT_TERMS, text, sizeof text, &parts) == 27 && !strcmp(text, "Terms, version two, longer."),
          "and the new text is served (\"%s\")", text);
    static char big[20000];
    for (size_t i = 0; i < sizeof big; i++) big[i] = (char)('a' + i % 26);
    write_file("test_data/terms.txt", big, sizeof big);
    p2s_reload_content(g_srv);
    const int n = fetch_text(p[0], PO_CONTENT_TERMS, text, sizeof text, &parts);
    CHECK(n == 16384 && parts == 16, "a text over 16384 bytes is cut to 16384, sent in %d parts (%d bytes)", parts, n);
    free_all(p, 1);
    server_down();
    remove("test_data/terms.txt");
}

/* ---- 5b. The lobby screens' pictures ------------------------------------------------------ */

/* A PNG of w x h RGBA pixels (stored deflate blocks: no compressor needed). */
static uint32_t crc32_of(uint32_t c, const uint8_t *p, size_t n) {
    c = ~c;
    for (size_t i = 0; i < n; i++) {
        c ^= p[i];
        for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
    }
    return ~c;
}

static void be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }

static void png_chunk(FILE *f, const char *type, const uint8_t *d, uint32_t n) {
    uint8_t h[8];
    be32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n) fwrite(d, 1, n, f);
    uint32_t c = crc32_of(0, (const uint8_t *)type, 4);
    c = crc32_of(c, d, n);
    be32(h, c);
    fwrite(h, 1, 4, f);
}

static void write_png(const char *path, int w, int h, const uint8_t *rgba) {
    const size_t row = (size_t)w * 4 + 1, raw_n = row * (size_t)h;
    uint8_t *raw = (uint8_t *)malloc(raw_n);
    for (int y = 0; y < h; y++) { raw[row * y] = 0; memcpy(raw + row * y + 1, rgba + (size_t)y * w * 4, (size_t)w * 4); }
    const size_t blocks = (raw_n + 65534) / 65535;
    uint8_t *z = (uint8_t *)malloc(raw_n + blocks * 5 + 6);
    size_t zn = 0;
    z[zn++] = 0x78; z[zn++] = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw_n;) {
        const size_t n = raw_n - off < 65535 ? raw_n - off : 65535;
        z[zn++] = off + n >= raw_n ? 1 : 0;
        z[zn++] = (uint8_t)n; z[zn++] = (uint8_t)(n >> 8); z[zn++] = (uint8_t)~n; z[zn++] = (uint8_t)(~n >> 8);
        memcpy(z + zn, raw + off, n);
        for (size_t i = 0; i < n; i++) { a = (a + raw[off + i]) % 65521; b = (b + a) % 65521; }
        zn += n;
        off += n;
    }
    be32(z + zn, b << 16 | a);
    zn += 4;
    FILE *f = fopen(path, "wb");
    if (f) {
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
        fwrite(sig, 1, 8, f);
        uint8_t ihdr[13];
        be32(ihdr, (uint32_t)w);
        be32(ihdr + 4, (uint32_t)h);
        ihdr[8] = 8; ihdr[9] = 6; ihdr[10] = ihdr[11] = ihdr[12] = 0;
        png_chunk(f, "IHDR", ihdr, 13);
        png_chunk(f, "IDAT", z, (uint32_t)zn);
        png_chunk(f, "IEND", NULL, 0);
        fclose(f);
    }
    free(raw);
    free(z);
}

/* A w x h picture of one colour (alpha a). */
static void write_solid_png(const char *path, int w, int h, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    uint8_t *p = (uint8_t *)malloc((size_t)w * h * 4);
    for (int i = 0; i < w * h; i++) { p[4 * i] = r; p[4 * i + 1] = g; p[4 * i + 2] = b; p[4 * i + 3] = a; }
    write_png(path, w, h, p);
    free(p);
}

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

/* The colour (0xAABBGGRR) at x, y of our 256 x 256 swizzled 8-bit GIM. */
static uint32_t gim_pixel(const uint8_t *g, int x, int y) {
    const uint8_t *pix = g + 0x80;
    const size_t at = ((size_t)(y / 8) * (256 / 16) + (size_t)(x / 16)) * 128 + (size_t)(y % 8) * 16 + (size_t)(x % 16);
    const uint32_t img = le32(g + 0x34);
    return le32(g + 0x30 + img + 0x50 + 4 * pix[at]);
}

static int g_warned;
static void count_warn(void *ctx, const char *msg) { (void)ctx; (void)msg; g_warned++; }

static void test_screens(void) {
    printf("screens: the server owner's pictures made into the lobby screens' GIM\n");
    mkdir_p("test_screens");
    mkdir_p("test_screens/lobby_screens");
    mkdir_p("test_screens/lobby_screens/left");
    mkdir_p("test_screens/lobby_screens/right");
    static const char *const FILES[] = { "test_screens/lobby_screens/a.png", "test_screens/lobby_screens/right/b.png",
                                         "test_screens/lobby_screens/left/0bad.png", "test_screens/lobby_screens/left/1cut.png",
                                         "test_screens/lobby_screens/left/2glass.png" };
    for (size_t i = 0; i < sizeof FILES / sizeof FILES[0]; i++) remove(FILES[i]);
    const char *dir = "test_screens/lobby_screens";
    uint32_t len = 0;
    char note[700];

    /* 1. No pictures: nothing (the client sends the game its transparent picture). */
    uint8_t *g = screens_gim(dir, &len, note, sizeof note, count_warn, NULL);
    CHECK(!g && len == 0, "no pictures: no GIM");
    free(g);
    g = screens_gim("test_screens/no_such_folder", &len, note, sizeof note, count_warn, NULL);
    CHECK(!g, "no folder at all: no GIM, no crash");
    free(g);

    /* 2. One picture in the folder: both screens show it. */
    write_solid_png(FILES[0], 512, 256, 200, 30, 40, 255);
    g = screens_gim(dir, &len, note, sizeof note, count_warn, NULL);
    CHECK(g && len == 66768, "a 2:1 picture: a GIM of 66,768 bytes (%u)", len);
    if (g) {
        CHECK(!memcmp(g, "MIG.00.1PSP", 12), "the GIM magic");
        CHECK(le16(g + 0x10) == 2 && le16(g + 0x20) == 3 && le16(g + 0x30) == 4 && le32(g + 0x14) == len - 0x10,
              "the blocks: file, picture, pixels");
        CHECK(le16(g + 0x44) == 5 && le16(g + 0x46) == 1 && le16(g + 0x48) == 256 && le16(g + 0x4A) == 256 && le16(g + 0x4C) == 8,
              "the pixels: 8-bit indexed, swizzled, 256 x 256 (format %u, order %u, %u x %u, %u bits)",
              le16(g + 0x44), le16(g + 0x46), le16(g + 0x48), le16(g + 0x4A), le16(g + 0x4C));
        const uint32_t img = le32(g + 0x34);
        CHECK(img == 16 + 0x40 + 65536 && le16(g + 0x30 + img) == 5 && le16(g + 0x30 + img + 0x14) == 3 &&
              le16(g + 0x30 + img + 0x18) == 256, "the palette: 256 colours, 32 bits each");
        CHECK(gim_pixel(g, 128, 64) == 0xFF281EC8u && gim_pixel(g, 0, 0) == 0xFF281EC8u && gim_pixel(g, 255, 127) == 0xFF281EC8u,
              "the right screen (top half) shows it edge to edge (0x%08X)", gim_pixel(g, 128, 64));
        CHECK(gim_pixel(g, 128, 192) == 0xFF281EC8u, "and the left screen (bottom half) too: it has none of its own");
        int top_ok = 1, bottom_ok = 1;
        const uint8_t *pix = g + 0x80;
        for (int i = 0; i < 32768; i++) if (pix[i] >= 128) top_ok = 0;
        for (int i = 32768; i < 65536; i++) if (pix[i] < 128) bottom_ok = 0;
        CHECK(top_ok && bottom_ok, "each half uses its own half of the palette");
    }
    free(g);

    /* 3. A square picture of the right screen's own: fitted with black bars; the left keeps the folder's. */
    write_solid_png(FILES[1], 100, 100, 10, 20, 250, 255);
    g = screens_gim(dir, &len, note, sizeof note, count_warn, NULL);
    if (g) {
        CHECK(gim_pixel(g, 128, 64) == 0xFFFA140Au, "the right screen shows its own picture (0x%08X)", gim_pixel(g, 128, 64));
        CHECK(gim_pixel(g, 10, 64) == 0xFF000000u && gim_pixel(g, 250, 64) == 0xFF000000u,
              "a square picture gets black bars at the sides (0x%08X)", gim_pixel(g, 10, 64));
        CHECK(gim_pixel(g, 128, 192) == 0xFF281EC8u, "the left screen still shows the folder's picture");
        CHECK(strstr(note, "right/b.png") && strstr(note, "a.png"), "the note says which files (%s)", note);
    } else CHECK(0, "a GIM with a right screen picture");
    free(g);

    /* 4. Broken files are skipped and reported, never a crash; a transparent picture shows the board. */
    write_file(FILES[2], "this is not a picture at all", 28);
    {
        uint8_t *p = (uint8_t *)malloc(64 * 32 * 4);
        memset(p, 90, 64 * 32 * 4);
        write_png("test_screens/whole.png", 64, 32, p);
        free(p);
        FILE *f = fopen("test_screens/whole.png", "rb");
        static uint8_t buf[16384];
        const size_t n = f ? fread(buf, 1, sizeof buf, f) : 0;
        if (f) fclose(f);
        write_file(FILES[3], (const char *)buf, n / 2);   /* cut in the middle */
        remove("test_screens/whole.png");
    }
    g_warned = 0;
    g = screens_gim(dir, &len, note, sizeof note, count_warn, NULL);
    CHECK(g && g_warned == 2, "a broken and a cut picture are skipped, each reported (%d reports)", g_warned);
    if (g) CHECK(gim_pixel(g, 128, 192) == 0xFF281EC8u, "and the left screen falls back to the folder's picture");
    free(g);
    write_solid_png(FILES[4], 256, 128, 255, 255, 255, 0);
    remove(FILES[2]);
    remove(FILES[3]);
    g = screens_gim(dir, &len, note, sizeof note, count_warn, NULL);
    if (g) CHECK(gim_pixel(g, 128, 192) == 0 && gim_pixel(g, 128, 64) == 0xFFFA140Au,
                 "a fully transparent picture: palette entry 0, fully transparent (0x%08X)", gim_pixel(g, 128, 192));
    free(g);
    remove(FILES[4]);

    /* 5. Through the server: empty before, announced and served after a picture is added. */
    remove(FILES[0]);
    remove(FILES[1]);
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_screens");
    server_up(&cfg);
    static const char *const NAMES[] = { "Viewer" };
    sim *p[1];
    join_all(p, 1, 6000, NAMES, 1);
    static char data[80000];
    int parts = 0;
    CHECK(fetch_text(p[0], PO_CONTENT_FRAME, data, sizeof data, &parts) == 0, "no pictures: the server sends an empty picture");
    sleep_ms(1100);
    write_solid_png(FILES[0], 300, 150, 0, 200, 0, 255);
    simmsg *ch = sim_wait(p[0], PO_CONTENT_CHANGED, 3000);
    CHECK(ch && ch->data[1] == PO_CONTENT_FRAME, "an added picture is announced to the players online");
    free(ch);
    const int n = fetch_text(p[0], PO_CONTENT_FRAME, data, sizeof data, &parts);
    CHECK(n == 66768 && parts == 66 && !memcmp(data, "MIG.00.1PSP", 12), "and the GIM is served (%d bytes, %d parts)", n, parts);
    if (n == 66768) CHECK(gim_pixel((const uint8_t *)data, 128, 64) == 0xFF00C800u, "with the new picture on it");
    free_all(p, 1);
    server_down();
    remove(FILES[0]);
}

/* ---- 0. The server's hash index: random puts and deletes against a plain list ------------ */

static void test_index(void) {
    printf("index: the server's hash index under random puts and deletes\n");
    enum { CAP = 3000, ROUNDS = 100000 };
    static uint64_t keys[CAP];
    static int vals[CAP], live[CAP];
    idx m;
    CHECK(idx_init(&m, CAP) == 0, "an index for %d entries", CAP);
    int n = 0, wrong = 0, dupes_ok = 1;
    for (int r = 0; r < ROUNDS; r++) {
        const uint32_t op = rnd() % 3;
        if (op < 2 && n < CAP) {
            /* Few distinct keys, so the same key repeats and runs collide. */
            int slot = -1;
            for (int i = 0; i < CAP && slot < 0; i++)
                if (!live[i]) slot = i;
            keys[slot] = rnd() % (CAP / 2);
            vals[slot] = slot + 1;
            live[slot] = 1;
            if (idx_put(&m, keys[slot], &vals[slot]) != 0) wrong++;
            n++;
        } else if (n) {
            int slot = (int)(rnd() % CAP);
            while (!live[slot]) slot = (slot + 1) % CAP;
            idx_del(&m, keys[slot], &vals[slot]);
            live[slot] = 0;
            n--;
        }
        if (r % 2003 == 0) {
            /* Every live (key, value) is found; nothing else is. */
            int found = 0;
            for (int i = 0; i < CAP; i++) {
                if (!live[i]) continue;
                uint32_t it = 0;
                int hit = 0, count = 0;
                for (int *v; (v = (int *)idx_next(&m, keys[i], &it)) != NULL;) {
                    hit |= v == &vals[i];
                    count++;
                    if (count > CAP) break;
                }
                int want = 0;
                for (int k = 0; k < CAP; k++) want += live[k] && keys[k] == keys[i];
                if (count != want) dupes_ok = 0;
                found += hit;
            }
            if (found != n || (int)m.n != n) wrong++;
        }
    }
    CHECK(!wrong && dupes_ok, "%d rounds: every entry found, none extra (errors %d)", ROUNDS, wrong);
    idx_free(&m);
}

/* ---- 8. Administration: bans, kicks, announcements, the audit log, the command line ------- */

static void hex16(const uint8_t *b, char *out) {
    for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02x", b[i]);
}

/* A new connection with the install of `seed`: 1 welcomed, 0 refused or nothing. */
static sim *try_join(const char *name, int seed) {
    sim *x = sim_new(name, seed);
    sim_join(x, 5000);
    return x;
}

static int audit_has(const char *action, const char *target_part, int ok) {
    p2s_audit_entry e[64];
    const int n = p2s_audit(g_srv, NULL, e, 64);
    for (int i = 0; i < n; i++)
        if (!strcmp(e[i].action, action) && strstr(e[i].target, target_part) && e[i].ok == ok) return 1;
    return 0;
}

static void test_admin(void) {
    printf("admin: bans by device and address, expiry, unban, refusals, kicks, announcements, the audit log\n");
    static char out[64 * 1024];
    mkdir_p("test_admin_data");
    remove("test_admin_data/bans.txt");
    remove("test_admin_data/audit.log");
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_admin_data");
    server_up(&cfg);
    CHECK(p2s_bans(g_srv, NULL, 0) == 0, "no bans at the start");

    /* The command line: /help names every command. */
    p2s_command(g_srv, "test", "/help", out, sizeof out);
    {
        static const char *const CMDS[] = { "/status", "/players", "/kick", "/ban", "/unban", "/bans", "/announce",
                                            "/reload", "/audit", "/shutdown", "/help" };
        int missing = 0;
        for (size_t i = 0; i < sizeof CMDS / sizeof CMDS[0]; i++) if (!strstr(out, CMDS[i])) missing++;
        CHECK(!missing, "/help lists every command (%d missing)", missing);
    }
    CHECK(p2s_command(g_srv, "test", "frobnicate", out, sizeof out) == 1 && strstr(out, "help"),
          "an unknown command says so and points to /help (\"%s\")", out);

    sim *a = try_join("Alice", 7001), *b = try_join("Bob", 7002), *c = try_join("Carol", 7003);
    CHECK(a->welcomed && b->welcomed && c->welcomed, "three players in");
    char dev_a[33], dev_d[33];
    hex16(a->install, dev_a);
    CHECK(p2s_command(g_srv, "test", "players", out, sizeof out) == 0 && strstr(out, "Alice") && strstr(out, dev_a) &&
              strstr(out, "127.0.0.1"),
          "/players shows names, device ids and addresses");

    /* Kick: the player sees the reason. */
    snprintf(out, sizeof out, "kick %u Too loud", c->sid);
    char cmd[200];
    snprintf(cmd, sizeof cmd, "%s", out);
    CHECK(p2s_command(g_srv, "test", cmd, out, sizeof out) == 0, "/kick works (\"%s\")", out);
    {
        simmsg *m = sim_wait(c, PO_NOTICE, 3000);
        char text[PO_TEXT_MAX + 1] = "";
        if (m) { po_r r; po_r_init(&r, m->data, m->len); po_r_u8(&r); po_r_u8(&r); po_r_str(&r, text, PO_TEXT_MAX); }
        CHECK(m && m->data[1] == PO_E_KICKED && strstr(text, "Too loud"), "the kicked player is told why (\"%s\")", text);
        free(m);
        pump_until(&c->disconnected, 3000);
        CHECK(c->disconnected, "and disconnected");
    }
    CHECK(p2s_kick(g_srv, "test", 999999, "x", out, sizeof out) == -1, "kicking a session that is not there fails (\"%s\")", out);

    /* A device ban from the player list: Alice is disconnected with the reason. */
    CHECK(p2s_ban_player(g_srv, "test", a->sid, P2S_BAN_DEVICE, 0, "Cheating", out, sizeof out) == 0,
          "ban Alice's device (\"%s\")", out);
    {
        simmsg *m = sim_wait(a, PO_NOTICE, 3000);
        char text[PO_TEXT_MAX + 1] = "";
        if (m) { po_r r; po_r_init(&r, m->data, m->len); po_r_u8(&r); po_r_u8(&r); po_r_str(&r, text, PO_TEXT_MAX); }
        CHECK(m && m->data[1] == PO_E_BANNED && strstr(text, "banned") && strstr(text, "Cheating"),
              "a player banned while online is told (\"%s\")", text);
        free(m);
        pump_until(&a->disconnected, 3000);
        CHECK(a->disconnected, "and disconnected");
    }
    sim *a2 = try_join("Alice", 7001);
    CHECK(!a2->welcomed && a2->refused && a2->refuse_code == PO_E_BANNED && strstr(a2->refuse_text, "banned") &&
              strstr(a2->refuse_text, "Cheating"),
          "the banned device is refused at the handshake with the reason (code %d: \"%s\")", a2->refuse_code, a2->refuse_text);
    note("device ban: \"%s\"", a2->refuse_text);
    pump_until(&a2->disconnected, 3000);
    CHECK(a2->disconnected, "and disconnected after the refusal (no hang)");
    sim *a3 = try_join("Alice", 7001);
    CHECK(a3->refused && !strstr(a3->refuse_text, "Alicia"), "a new name does not help: still refused");
    sim *d = try_join("Dave", 7004);
    CHECK(d->welcomed, "another device from the same address is welcome");
    hex16(d->install, dev_d);
    sim_free(a2); sim_free(a3);

    /* Ban a device by its id, for a time; the list; bad targets. */
    snprintf(cmd, sizeof cmd, "ban device %s 30m Spam", dev_d);
    CHECK(p2s_command(g_srv, "test", cmd, out, sizeof out) == 0 && strstr(out, "30 min"), "/ban device <id> 30m (\"%s\")", out);
    pump_until(&d->disconnected, 3000);
    CHECK(d->disconnected, "Dave, online, is disconnected by the ban");
    sim *d2 = try_join("Dave", 7004);
    CHECK(d2->refused && strstr(d2->refuse_text, "for another") && strstr(d2->refuse_text, "Spam"),
          "a timed ban says how long is left (\"%s\")", d2->refuse_text);
    note("timed ban: \"%s\"", d2->refuse_text);
    sim_free(d2);
    CHECK(p2s_ban(g_srv, "test", P2S_BAN_DEVICE, "12345", 0, "", out, sizeof out) == -1, "a malformed device id is refused (\"%s\")", out);
    CHECK(p2s_ban(g_srv, "test", P2S_BAN_IP, "300.1.1.1", 0, "", out, sizeof out) == -1, "a malformed address is refused");
    CHECK(p2s_ban(g_srv, "test", P2S_BAN_IP, "10.0.0.0/0", 0, "", out, sizeof out) == -1, "a ban of every address (/0) is refused");
    CHECK(p2s_bans(g_srv, NULL, 0) == 2, "two bans in force (%d)", p2s_bans(g_srv, NULL, 0));
    CHECK(p2s_command(g_srv, "test", "bans", out, sizeof out) == 0 && strstr(out, dev_a) && strstr(out, "Alice") &&
              strstr(out, "permanent") && strstr(out, "left"),
          "/bans lists them, permanent and timed");

    /* An IP ban of another address leaves 127.0.0.1 alone; one of a network covering it does not. */
    CHECK(p2s_ban(g_srv, "test", P2S_BAN_IP, "127.0.0.2", 0, "Elsewhere", out, sizeof out) == 0, "ban 127.0.0.2");
    sim *e = try_join("Eve", 7005);
    CHECK(e->welcomed, "127.0.0.1 is not 127.0.0.2: welcome");
    CHECK(b->connected && !b->disconnected, "Bob is still online");
    /* The console's times: a number is minutes; h, d; perm. "2s" is no time: it starts the reason. */
    {
        static const struct { const char *cmd; uint64_t ms; } T[] = {
            { "ban ip 127.0.0.3 90 x", 90ull * 60000 }, { "ban ip 127.0.0.4 2h x", 2ull * 3600000 },
            { "ban ip 127.0.0.5 7d x", 7ull * 86400000 }, { "ban ip 127.0.0.6 perm x", 0 }, { "ban ip 127.0.0.7 2s x", 0 } };
        int good = 0;
        for (size_t i = 0; i < sizeof T / sizeof T[0]; i++) {
            p2s_command(g_srv, "test", T[i].cmd, out, sizeof out);
            p2s_ban_entry l[16];
            const int nl = p2s_bans(g_srv, l, 16);
            const p2s_ban_entry *last = nl ? &l[nl - 1] : NULL;
            const uint64_t len = last && last->expires_ms ? last->expires_ms - last->created_ms : 0;
            if (last && len == T[i].ms && (i < 4 ? !strcmp(last->reason, "x") : !strcmp(last->reason, "2s x"))) good++;
            else note("\"%s\": %llu ms, reason \"%s\"", T[i].cmd, (unsigned long long)len, last ? last->reason : "");
            if (last) p2s_unban(g_srv, "test", last->id, out, sizeof out);
        }
        CHECK(good == 5, "/ban times: 90 (minutes), 2h, 7d, perm; \"2s\" is part of the reason (%d of 5)", good);
    }
    /* An IP ban for 2 seconds through the API: everyone on 127.0.0.1 goes, and comes back after. */
    CHECK(p2s_ban(g_srv, "test", P2S_BAN_IP, "127.0.0.0/8", 2, "Cooling off", out, sizeof out) == 0, "ban 127.0.0.0/8 for 2 s");
    pump_until(&b->disconnected, 3000);
    pump_until(&e->disconnected, 3000);
    CHECK(b->disconnected && e->disconnected, "everyone on the network is disconnected");
    sim *f = try_join("Frank", 7006);
    CHECK(f->refused && f->refuse_code == PO_E_BANNED && strstr(f->refuse_text, "Cooling off"),
          "a new player from the network is refused (\"%s\")", f->refuse_text);
    sim_free(f);
    pump(2600);
    CHECK(audit_has("ban ended", "127.0.0.0/8", 1), "the ban ends by itself, and the audit log says so");
    sim *f2 = try_join("Frank", 7006);
    CHECK(f2->welcomed, "after the ban ends, the network is welcome again");

    /* Unban. */
    p2s_ban_entry list[8];
    int n = p2s_bans(g_srv, list, 8);
    uint32_t ban_a = 0, ban_ip2 = 0;
    for (int i = 0; i < n; i++) {
        if (!strcmp(list[i].target, dev_a)) ban_a = list[i].id;
        if (!strcmp(list[i].target, "127.0.0.2")) ban_ip2 = list[i].id;
    }
    CHECK(n == 3 && ban_a && ban_ip2, "three bans in force (%d): Alice, Dave, 127.0.0.2", n);
    CHECK(p2s_unban(g_srv, "test", 4242, out, sizeof out) == -1, "unbanning a number that is not there fails (\"%s\")", out);
    snprintf(cmd, sizeof cmd, "unban %u", ban_ip2);
    CHECK(p2s_command(g_srv, "test", cmd, out, sizeof out) == 0 && p2s_bans(g_srv, NULL, 0) == 2, "/unban (\"%s\")", out);

    /* Announcements: ASCII, a colour, a time on screen, to everyone online. */
    {
        char ascii[200];
        uint32_t ms1, ms2, rgb = 0;
        const int len = p2s_announce_preview("Caf\xC3\xA9 \xC3\xBC" "ber na\xC3\xAFve \xE2\x80\x93 \xE6\x97\xA5\xE6\x9C\xAC \xC5\x92uvre",
                                             ascii, sizeof ascii, &ms1);
        CHECK(!strcmp(ascii, "Cafe uber naive - ?? OEuvre") && len == (int)strlen(ascii),
              "accents dropped, other characters '?' (\"%s\")", ascii);
        static char longer[128];
        memset(longer, 'x', 127);
        longer[127] = 0;
        p2s_announce_preview(longer, NULL, 0, &ms2);
        CHECK(ms1 >= 8000 && ms2 <= 14000 && ms2 > ms1, "8 to 14 s on screen, longer text longer (%u, %u ms)", ms1, ms2);
        CHECK(p2s_colour("#red", &rgb) == 0 && rgb == 0xFF5050u && p2s_colour("#00ff80", &rgb) == 0 && rgb == 0x00FF80u &&
                  p2s_colour("Green", &rgb) == 0 && p2s_colour("#12345", &rgb) == -1 && p2s_colour("#nope", &rgb) == -1,
              "colours by name and #RRGGBB");
        sim *g = try_join("Gina", 7007);
        CHECK(p2s_command(g_srv, "test", "announce #green Server restart in 5 min, caf\xC3\xA9 closes", out, sizeof out) == 0 &&
                  strstr(out, "2 players"),
              "/announce #green reaches the two players online (\"%s\")", out);
        int got = 0;
        sim *to[2] = { f2, g };
        for (int k = 0; k < 2; k++) {
            simmsg *m = sim_wait(to[k], PO_ANNOUNCE, 3000);
            if (!m) continue;
            po_r r;
            po_r_init(&r, m->data, m->len);
            po_r_u8(&r);
            po_r_u8(&r);
            const uint32_t col = po_r_u32(&r), t = po_r_u16(&r);
            char text[PO_ANNOUNCE_MAX + 1];
            po_r_str(&r, text, PO_ANNOUNCE_MAX);
            if (po_r_done(&r) && col == 0x60E060u && t >= 8000 && t <= 14000 && !strcmp(text, "Server restart in 5 min, cafe closes"))
                got++;
            else note("announce: colour %06X, %u ms, \"%s\"", col, t, text);
            free(m);
        }
        CHECK(got == 2, "each player got it: green, its time, ASCII text (%d of 2)", got);
        memset(longer, 'y', 127);
        CHECK(p2s_announce(g_srv, "test", longer, 0xFFFFFF, out, sizeof out) == 0, "127 bytes is allowed");
        static char toolong[200];
        memset(toolong, 'z', 128);
        toolong[128] = 0;
        CHECK(p2s_announce(g_srv, "test", toolong, 0xFFFFFF, out, sizeof out) == -1 && strstr(out, "127"),
              "128 bytes is refused (\"%s\")", out);
        CHECK(p2s_command(g_srv, "test", "announce #mauve Hello", out, sizeof out) == 1, "an unknown colour is refused");
        sim_free(g);
    }

    /* /reload, /status, /shutdown. */
    CHECK(p2s_command(g_srv, "test", "status", out, sizeof out) == 0 && strstr(out, "2 bans"), "/status counts the bans (\"%.80s\")", out);
    CHECK(p2s_command(g_srv, "test", "reload", out, sizeof out) == 0 && p2s_bans(g_srv, NULL, 0) == 2,
          "/reload keeps the bans (read again from bans.txt)");
    CHECK(!p2s_stop_requested(g_srv) && p2s_command(g_srv, "test", "shutdown", out, sizeof out) == 0 && p2s_stop_requested(g_srv),
          "/shutdown asks the program to stop the server");

    /* The audit log: newest first, failures too, searchable. */
    {
        p2s_audit_entry al[200];
        const int na = p2s_audit(g_srv, NULL, al, 200);
        CHECK(na >= 15 && !strcmp(al[0].action, "shutdown") && al[0].ms >= al[na - 1].ms, "the audit log, newest first (%d entries, first \"%s\")",
              na, na ? al[0].action : "");
        CHECK(!strcmp(al[0].by, "test"), "it says who (\"%s\")", al[0].by);
        CHECK(audit_has("kick", "Carol", 1) && audit_has("kick", "999999", 0), "kicks, done and failed");
        CHECK(audit_has("ban", dev_a, 1) && audit_has("ban", "device 12345", 0) && audit_has("unban", "ban 4242", 0) &&
                  audit_has("unban", "ban", 1),
              "bans and unbans, done and failed");
        CHECK(audit_has("announce", "green", 1) && audit_has("announce", "white", 0) && audit_has("reload", "", 1), "announcements and reloads");
        p2s_audit_entry one[3];
        const int nf = p2s_audit(g_srv, "cheating", one, 3);
        CHECK(nf == 1 && !strcmp(one[0].action, "ban") && strstr(one[0].detail, "Cheating"), "the audit log can be searched (%d)", nf);
        CHECK(p2s_command(g_srv, "test", "audit 5", out, sizeof out) == 0 && strstr(out, "newest first") && strstr(out, "shutdown"),
              "/audit shows the latest");
    }
    free_all(&b, 1);
    sim_free(a); sim_free(c); sim_free(d); sim_free(e); sim_free(f2);
    server_down();

    /* Across a restart: the bans and the audit log stay; an ended ban is not loaded. */
    server_up(&cfg);
    CHECK(p2s_bans(g_srv, NULL, 0) == 2, "the bans survive a restart (%d)", p2s_bans(g_srv, NULL, 0));
    sim *a4 = try_join("Alice", 7001);
    CHECK(a4->refused && a4->refuse_code == PO_E_BANNED, "the banned device is still refused after the restart");
    sim_free(a4);
    p2s_audit_entry al[4];
    CHECK(p2s_audit(g_srv, NULL, al, 4) == 4 && !strcmp(al[0].action, "shutdown"), "the audit log survives a restart");
    CHECK(p2s_unban(g_srv, "test", ban_a, out, sizeof out) == 0, "unban Alice");
    sim *a5 = try_join("Alice", 7001);
    CHECK(a5->welcomed, "Alice is welcome after the unban");
    sim_free(a5);
    server_down();
    server_up(&cfg);
    CHECK(p2s_bans(g_srv, NULL, 0) == 1, "the unban survives a restart too (%d left)", p2s_bans(g_srv, NULL, 0));
    server_down();
}

/* ---- 9. Rates: the settings file, the commands, the RATES message --------------------------- */

/* The rates in the player's latest RATES message (thousandths): 1, or 0 when none came. */
static int sim_rates(sim *x, uint32_t m[P2S_RATES], int ms) {
    simmsg *msg = sim_wait(x, PO_RATES, ms), *later;
    if (!msg) return 0;
    while ((later = sim_take(x, PO_RATES)) != NULL) { free(msg); msg = later; }
    po_r r;
    po_r_init(&r, msg->data, msg->len);
    po_r_u8(&r);
    po_r_u8(&r);
    const uint32_t n = po_r_u8(&r);
    for (uint32_t i = 0; i < n; i++) { const uint32_t v = po_r_u32(&r); if (i < P2S_RATES) m[i] = v; }
    const int ok = po_r_done(&r) && n == P2S_RATES;
    free(msg);
    return ok;
}

/* ---- 9b. Movement: the server's most movement updates a second (MOVEMENT) ---- */

static int sim_move_rate(sim *x, int ms) {
    simmsg *msg = sim_wait(x, PO_MOVEMENT, ms);
    if (!msg) return -1;
    po_r r;
    po_r_init(&r, msg->data, msg->len);
    po_r_u8(&r);
    po_r_u8(&r);
    const int v = (int)po_r_u8(&r);
    const int ok = po_r_done(&r);
    free(msg);
    return ok ? v : -2;
}

static void test_movement(void) {
    printf("movement: movement_max_rate, the MOVEMENT message after WELCOME\n");
    p2s_config cfg;
    p2s_config_defaults(&cfg);
    CHECK(cfg.movement_max_rate == 10, "movement_max_rate is 10 by default (%d)", cfg.movement_max_rate);
    cfg.movement_max_rate = 99;
    p2s_config_check(&cfg);
    CHECK(cfg.movement_max_rate == 30, "movement_max_rate is kept to 30 (%d)", cfg.movement_max_rate);
    cfg.movement_max_rate = -5;
    p2s_config_check(&cfg);
    CHECK(cfg.movement_max_rate == 0, "movement_max_rate below 0 is 0, no limit (%d)", cfg.movement_max_rate);
    FILE *f = fopen("test_movement.ini", "wb");
    if (f) { fputs("movement_max_rate = 6\n", f); fclose(f); }
    char err[256] = "";
    p2s_config_defaults(&cfg);
    CHECK(p2s_config_load(&cfg, "test_movement.ini", err, sizeof err) == 0 && cfg.movement_max_rate == 6 && !err[0],
          "movement_max_rate = 6 read from the settings file (%d) %s", cfg.movement_max_rate, err);
    remove("test_movement.ini");

    test_config(&cfg);
    cfg.movement_max_rate = 6;
    server_up(&cfg);
    sim *a = try_join("Alice", 7301);
    CHECK(a->welcomed && sim_move_rate(a, 3000) == 6, "a new player gets MOVEMENT with 6 after WELCOME");
    sim_free(a);
    server_down();
    test_config(&cfg);
    cfg.movement_max_rate = 0;
    server_up(&cfg);
    sim *b = try_join("Bob", 7302);
    CHECK(b->welcomed && sim_move_rate(b, 3000) == 0, "with no limit MOVEMENT says 0");
    sim_free(b);
    server_down();
}

static int file_has(const char *path, const char *text) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    static char buf[256 * 1024];
    const size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return strstr(buf, text) != NULL;
}

static void test_rates(void) {
    printf("rates: the five multipliers, live and saved; rates.txt; the RATES message\n");
    static char out[16 * 1024];
    mkdir_p("test_rates_data");
    remove("test_rates_data/rates.txt");
    remove("test_rates_data/audit.log");
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_rates_data");
    server_up(&cfg);

    double v;
    CHECK(p2s_rate_parse("2", &v) == 0 && v == 2.0 && p2s_rate_parse("x1.5", &v) == 0 && v == 1.5 &&
              p2s_rate_parse("3x", &v) == 0 && v == 3.0 && p2s_rate_parse("250%", &v) == 0 && v == 2.5 &&
              p2s_rate_parse("0", &v) == 0 && v == 0.0 && p2s_rate_parse("100", &v) == 0 &&
              p2s_rate_parse("0.0004", &v) == 0 && v == 0.0,
          "rates parse: 2, x1.5, 3x, 250%%, 0, 100; kept to 0.001");
    CHECK(p2s_rate_parse("101", &v) == -1 && p2s_rate_parse("-1", &v) == -1 && p2s_rate_parse("lots", &v) == -1 &&
              p2s_rate_parse("", &v) == -1 && p2s_rate_parse("nan", &v) == -1 && p2s_rate_parse("2 3", &v) == -1,
          "not rates: 101, -1, words, empty, nan, two numbers");
    CHECK(p2s_rate_which("exp") == P2S_RATE_EXP && p2s_rate_which("Drop") == P2S_RATE_DROP &&
              p2s_rate_which("rare") == P2S_RATE_RARE && p2s_rate_which("meseta") == P2S_RATE_MESETA &&
              p2s_rate_which("tp") == P2S_RATE_TYPE && p2s_rate_which("type-points") == P2S_RATE_TYPE &&
              p2s_rate_which("gold") == -1,
          "rate names and short names");

    p2s_rates live, saved;
    p2s_rates_get(g_srv, &live, &saved);
    int ones = 1;
    for (int i = 0; i < P2S_RATES; i++) ones &= live.v[i] == 1.0 && saved.v[i] == 1.0;
    CHECK(ones, "without rates.txt every rate is 1 (the game as made)");

    p2s_command(g_srv, "test", "/help", out, sizeof out);
    CHECK(strstr(out, "/rates") != NULL, "/help lists /rates");

    sim *a = try_join("Alice", 7101), *b = try_join("Bob", 7102);
    uint32_t m[P2S_RATES] = { 0 };
    CHECK(a->welcomed && sim_rates(a, m, 3000) && m[0] == 1000 && m[4] == 1000, "a new player gets the rates after WELCOME");

    CHECK(p2s_command(g_srv, "test", "rates set exp 10 meseta x2.5", out, sizeof out) == 0 && strstr(out, "experience x10") &&
              strstr(out, "meseta x2.5") && strstr(out, "Not saved"),
          "/rates set changes them live and says they are not saved (\"%s\")", out);
    uint32_t ma[P2S_RATES] = { 0 }, mb[P2S_RATES] = { 0 };
    CHECK(sim_rates(a, ma, 3000) && sim_rates(b, mb, 3000) && ma[P2S_RATE_EXP] == 10000 && ma[P2S_RATE_MESETA] == 2500 &&
              ma[P2S_RATE_DROP] == 1000 && !memcmp(ma, mb, sizeof ma),
          "both players online get the change at once (exp %u, meseta %u)", ma[0], ma[3]);
    CHECK(p2s_command(g_srv, "test", "rates drop 3 rare 0.5 tp 200%", out, sizeof out) == 0, "/rates <name> <value> ... works without set");
    p2s_rates_get(g_srv, &live, &saved);
    CHECK(live.v[P2S_RATE_DROP] == 3.0 && live.v[P2S_RATE_RARE] == 0.5 && live.v[P2S_RATE_TYPE] == 2.0 &&
              live.v[P2S_RATE_EXP] == 10.0 && saved.v[P2S_RATE_EXP] == 1.0,
          "live: drop 3, rare 0.5, type points 2, exp still 10; saved still 1");
    CHECK(p2s_command(g_srv, "test", "rates exp 101", out, sizeof out) == 1 && p2s_command(g_srv, "test", "rates gold 2", out, sizeof out) == 1 &&
              p2s_command(g_srv, "test", "rates exp", out, sizeof out) == 1,
          "out of range, an unknown name and a missing value are refused");
    p2s_rates_get(g_srv, &live, NULL);
    CHECK(live.v[P2S_RATE_EXP] == 10.0, "a refused command changes nothing");
    CHECK(p2s_command(g_srv, "test", "rates", out, sizeof out) == 0 && strstr(out, "live") && strstr(out, "Saved"),
          "/rates shows live and saved when they differ");
    CHECK(!fopen("test_rates_data/rates.txt", "rb"), "nothing is written before a save");

    CHECK(p2s_command(g_srv, "test", "rates save", out, sizeof out) == 0, "/rates save (\"%s\")", out);
    CHECK(file_has("test_rates_data/rates.txt", "experience = 10") && file_has("test_rates_data/rates.txt", "meseta = 2.5") &&
              file_has("test_rates_data/rates.txt", "rare = 0.5"),
          "rates.txt holds them");
    CHECK(p2s_command(g_srv, "test", "rates all 1", out, sizeof out) == 0, "/rates all 1");
    p2s_rates_get(g_srv, &live, &saved);
    CHECK(live.v[P2S_RATE_EXP] == 1.0 && saved.v[P2S_RATE_EXP] == 10.0, "live 1, saved still 10");
    CHECK(p2s_command(g_srv, "test", "rates revert", out, sizeof out) == 0 && sim_rates(a, ma, 3000) && ma[P2S_RATE_EXP] == 10000,
          "/rates revert brings the saved ones back to the players (exp %u)", ma[0]);

    /* A late joiner gets the live set; the audit log has them. */
    sim *c = try_join("Carol", 7103);
    uint32_t mc[P2S_RATES] = { 0 };
    CHECK(c->welcomed && sim_rates(c, mc, 3000) && mc[P2S_RATE_EXP] == 10000 && mc[P2S_RATE_RARE] == 500,
          "a player who joins later gets the live rates");
    CHECK(audit_has("rates", "live", 1) && audit_has("rates", "saved", 1) && audit_has("rates", "back to saved", 1),
          "the audit log records set, save and revert");
    sim_free(a); sim_free(b); sim_free(c);
    server_down();

    /* Across a restart: the saved rates are live. */
    server_up(&cfg);
    p2s_rates_get(g_srv, &live, NULL);
    CHECK(live.v[P2S_RATE_EXP] == 10.0 && live.v[P2S_RATE_MESETA] == 2.5, "the saved rates are live after a restart");
    server_down();

    /* A broken rates.txt: the good lines count, the rest are skipped, the server starts. */
    FILE *f = fopen("test_rates_data/rates.txt", "wb");
    if (f) {
        fputs("\xEF\xBB\xBF# hand-edited\nexperience = 4\ndrop = lots\nrare 3\nmeseta = 500\ngarbage\ntype_points=2x\n", f);
        fclose(f);
    }
    server_up(&cfg);
    CHECK(g_srv != NULL, "a broken rates.txt never stops the server");
    p2s_rates_get(g_srv, &live, NULL);
    CHECK(live.v[P2S_RATE_EXP] == 4.0 && live.v[P2S_RATE_DROP] == 1.0 && live.v[P2S_RATE_MESETA] == 1.0 &&
              live.v[P2S_RATE_TYPE] == 2.0,
          "its good lines count, the broken ones are left at 1 (exp %g, drop %g, meseta %g, tp %g)", live.v[0], live.v[1],
          live.v[3], live.v[4]);
    server_down();
    remove("test_rates_data/rates.txt");
}

/* ---- 10. Mail (the game's Simple Mail): MAIL_SEND, EV_MAIL, held mail, limits ---------------- */

/* MAIL_SEND from x: req, the recipients, `len` bytes of a test record seeded with `seed`. */
static void send_mail(sim *x, uint32_t req, const uint32_t *to, int n, int len, int seed) {
    uint8_t rec[PO_MAIL_MAX + 16];
    for (int i = 0; i < len; i++) rec[i] = (uint8_t)(seed * 13 + i);
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_MAIL_SEND);
    po_w_u32(&w, req);
    po_w_u8(&w, (uint32_t)n);
    for (int i = 0; i < n; i++) po_w_u32(&w, to[i]);
    po_w_blob(&w, rec, (size_t)len);
    sim_send_w(x, PO_CH_CONTROL, &w);
}

/* The RESULT code for req, or -1 when none came. */
static int mail_result(sim *x, uint32_t req) {
    simmsg *m = wait_u32(x, PO_RESULT, req, 3000);
    if (!m) return -1;
    po_r r;
    po_r_init(&r, m->data, m->len);
    po_r_u8(&r);
    po_r_u32(&r);
    const uint32_t type = po_r_u8(&r), code = po_r_u16(&r);
    free(m);
    return type == PO_MAIL_SEND ? (int)code : -2;
}

/* One EV_MAIL for x: 1 when it is from `from` (user and online id) with the record of `seed`. */
static int got_mail(sim *x, const sim *from, int len, int seed, int ms) {
    simmsg *m = sim_wait(x, PO_EV_MAIL, ms);
    if (!m) return 0;
    po_r r;
    po_r_init(&r, m->data, m->len);
    po_r_u8(&r);
    const uint32_t user = po_r_u32(&r);
    char id[PO_NAME_MAX + 1];
    po_r_str(&r, id, PO_NAME_MAX);
    const uint64_t sent = po_r_u64(&r);
    uint8_t rec[PO_MAIL_MAX];
    const size_t n = po_r_blob(&r, rec, sizeof rec);
    int ok = po_r_done(&r) && user == from->user && !strcmp(id, from->online_id) && sent > 0 && n == (size_t)len;
    for (int i = 0; ok && i < len; i++) ok = rec[i] == (uint8_t)(seed * 13 + i);
    free(m);
    return ok;
}

static void test_mail(void) {
    printf("mail: to players online, held for players offline, limits\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    sim *a = try_join("Alice", 7201), *b = try_join("Bob", 7202), *c = try_join("Carol", 7203), *d = try_join("Dave", 7204);
    CHECK(a->welcomed && b->welcomed && c->welcomed && d->welcomed, "four players in");

    /* One recipient online: the game's record (344 bytes) arrives as sent, from the real sender. */
    uint32_t to[3] = { b->user };
    send_mail(a, 1, to, 1, 344, 1);
    CHECK(mail_result(a, 1) == PO_OK, "the sender gets RESULT ok");
    CHECK(got_mail(b, a, 344, 1, 3000), "Bob gets the mail: Alice's user number and online id, the 344 bytes unchanged");
    pump(100);
    CHECK(sim_count(c, PO_EV_MAIL) == 0 && sim_count(d, PO_EV_MAIL) == 0 && sim_count(a, PO_EV_MAIL) == 0,
          "nobody else gets it, the sender neither");

    /* Three recipients, one named twice: one copy each. req 0: no RESULT. */
    uint32_t three[3] = { c->user, d->user, c->user };
    send_mail(b, 0, three, 3, 100, 2);
    CHECK(got_mail(c, b, 100, 2, 3000) && got_mail(d, b, 100, 2, 3000), "Carol and Dave each get Bob's mail");
    pump(200);
    CHECK(sim_count(c, PO_EV_MAIL) == 0 && sim_count(b, PO_RESULT) == 0, "no second copy for Carol; no RESULT asked, none sent");

    /* A recipient offline: held, delivered at their next login (after WELCOME). */
    const uint32_t dave = d->user;
    sim_close(d);
    sim_free(d);
    pump(300);
    to[0] = dave;
    send_mail(a, 2, to, 1, 344, 3);
    CHECK(mail_result(a, 2) == PO_OK, "a mail to a player who is not online is accepted");
    p2s_status st;
    p2s_get_status(g_srv, &st);
    sim *d2 = try_join("Dave", 7204);
    CHECK(d2->welcomed && d2->user == dave && got_mail(d2, a, 344, 3, 3000), "Dave gets it when he comes back");
    sim *d3 = try_join("Dave", 7204);
    pump(300);
    CHECK(d3->welcomed && sim_count(d3, PO_EV_MAIL) == 0, "only once: a later login gets nothing more");
    sim_free(d2);

    /* At most 8 held for one recipient: the oldest go. */
    sim_close(d3);
    sim_free(d3);
    pump(300);
    sim *senders[2] = { b, c };
    for (int i = 0; i < 10; i++) { send_mail(senders[i / 5], 0, to, 1, 20, 40 + i); pump(20); }
    pump(300);
    sim *d4 = try_join("Dave", 7204);
    int n = 0, newest = 1;
    for (int i = 2; i < 10; i++) n += got_mail(d4, senders[i / 5], 20, 40 + i, 3000);
    pump(200);
    newest = sim_count(d4, PO_EV_MAIL) == 0;
    CHECK(n == 8 && newest, "ten held for Dave: the newest 8 arrive, in order (%d)", n);
    sim_free(d4);

    /* A sender's limit: 10 a minute. Alice has sent 2; 8 more pass, the next is refused. */
    to[0] = b->user;
    int ok = 0;
    for (int i = 0; i < 8; i++) { send_mail(a, (uint32_t)(10 + i), to, 1, 8, 60 + i); ok += mail_result(a, (uint32_t)(10 + i)) == PO_OK; }
    send_mail(a, 30, to, 1, 8, 70);
    CHECK(ok == 8 && mail_result(a, 30) == PO_E_TOO_MANY, "10 mails a minute pass, the 11th is refused (%d ok)", ok);
    int arrived = 0;
    for (int i = 0; i < 8; i++) arrived += got_mail(b, a, 8, 60 + i, 3000);
    pump(200);
    CHECK(arrived == 8 && sim_count(b, PO_EV_MAIL) == 0, "the refused one never arrives (%d arrived)", arrived);

    /* Malformed: no recipient, four recipients, an empty or oversize mail. */
    p2s_get_status(g_srv, &st);
    const uint64_t bad0 = st.dropped_bad;
    uint32_t four[4] = { b->user, b->user, b->user, b->user };
    send_mail(c, 40, four, 0, 8, 1);
    send_mail(c, 41, four, 4, 8, 1);
    send_mail(c, 42, four, 1, 0, 1);
    send_mail(c, 43, four, 1, PO_MAIL_MAX + 1, 1);
    CHECK(mail_result(c, 40) == PO_E_BAD_REQUEST && mail_result(c, 41) == PO_E_BAD_REQUEST &&
              mail_result(c, 42) == PO_E_BAD_REQUEST && mail_result(c, 43) == PO_E_BAD_REQUEST,
          "no recipient, four, an empty mail and one over %d bytes: bad request", PO_MAIL_MAX);
    pump(200);
    p2s_get_status(g_srv, &st);
    CHECK(sim_count(b, PO_EV_MAIL) == 0 && st.dropped_bad == bad0 + 4 && st.mail_sent > 0, "none of them is delivered; counted as malformed");
    sim_free(a); sim_free(b); sim_free(c);
    server_down();
}

/* Held mail is kept in mail.txt: held, the server stopped and started, delivered after login. */
static void test_mail_kept(void) {
    printf("mail: held mail kept across a restart (mail.txt)\n");
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_mail_data");
    remove("test_mail_data/mail.txt");
    server_up(&cfg);
    sim *a = try_join("Alice", 7301), *e = try_join("Erin", 7302);
    CHECK(a->welcomed && e->welcomed, "two players in");
    const uint32_t erin = e->user;
    sim_close(e);
    sim_free(e);
    pump(300);
    uint32_t to[1] = { erin };
    send_mail(a, 1, to, 1, 344, 5);
    send_mail(a, 2, to, 1, 100, 6);
    CHECK(mail_result(a, 1) == PO_OK && mail_result(a, 2) == PO_OK, "two mails for Erin, who is offline, are held");
    pump(2600);   /* MAIL_SAVE_MS: written 2 s after the change */
    FILE *f = fopen("test_mail_data/mail.txt", "rb");
    int lines = 0;
    static char line[2 * PO_MAIL_MAX + 128];
    while (f && fgets(line, sizeof line, f)) lines += line[0] != '#';
    if (f) fclose(f);
    CHECK(lines == 2, "mail.txt holds them within seconds, before any stop (%d line(s))", lines);
    sim_close(a);
    server_down();

    /* A broken line is skipped, the rest read. */
    f = fopen("test_mail_data/mail.txt", "ab");
    if (f) { fputs("12\tnot a number\t-\t0\tzz\n", f); fclose(f); }
    server_up(&cfg);
    sim *e2 = try_join("Erin", 7302);
    CHECK(e2->welcomed && e2->user == erin, "Erin back after the restart, the same user number");
    CHECK(got_mail(e2, a, 344, 5, 3000) && got_mail(e2, a, 100, 6, 3000),
          "both held mails delivered after the restart, from Alice, unchanged");
    pump(2600);
    f = fopen("test_mail_data/mail.txt", "rb");
    CHECK(!f, "delivered mail leaves the file (no mail held: no file)");
    if (f) fclose(f);
    sim_free(e2);
    sim_free(a);
    server_down();
}

/* ---- Plugins: the setting, the whitelist, the refusal, the audit ---------- */
static sim *join_with_plugins(const char *name, int seed, int n, uint8_t first) {
    sim *x = sim_new(name, seed);
    x->nplugins = n;
    for (int i = 0; i < n && i < 4; i++) x->plugins[i] = (uint8_t)(first + i);
    sim_join(x, 5000);
    return x;
}

static void test_plugins(void) {
    printf("plugins: allow, refuse, whitelist; a hash on and off the whitelist; the audit\n");
    static char out[16 * 1024];
    mkdir_p("test_plugins_data");
    remove("test_plugins_data/plugins_whitelist.txt");
    remove("test_plugins_data/audit.log");
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_plugins_data");

    /* allow (the default): every game in, plugins or not */
    CHECK(cfg.plugins == P2S_PLUGINS_ALLOW, "plugins = allow by default");
    server_up(&cfg);
    sim *a = join_with_plugins("Ann", 7401, 2, 0x11);
    CHECK(a->welcomed, "allow: a game with two plugins is let in");
    CHECK(p2s_plugins_seen(g_srv, NULL, 0) == 2, "both plugins are listed as seen (%d)", p2s_plugins_seen(g_srv, NULL, 0));
    sim_free(a);
    server_down();

    /* refuse: a game with any plugin is turned away, naming it; one without is in */
    cfg.plugins = P2S_PLUGINS_REFUSE;
    server_up(&cfg);
    a = join_with_plugins("Ann", 7401, 2, 0x11);
    CHECK(a->refused && a->refuse_code == PO_E_PLUGIN && strstr(a->refuse_text, "does not allow plugins") &&
          strstr(a->refuse_text, "plug1 1.0") && strstr(a->refuse_text, "(and 1 more)"),
          "refuse: refused, the plugin named (code %d: \"%s\")", a->refuse_code, a->refuse_text);
    sim_free(a);
    sim *b = join_with_plugins("Ben", 7402, 0, 0);
    CHECK(b->welcomed, "refuse: a game without plugins is let in");
    sim_free(b);
    server_down();

    /* whitelist: only listed hashes */
    cfg.plugins = P2S_PLUGINS_WHITELIST;
    server_up(&cfg);
    a = join_with_plugins("Ann", 7401, 1, 0x21);
    CHECK(a->refused && a->refuse_code == PO_E_PLUGIN && strstr(a->refuse_text, "does not allow the plugin plug1 1.0"),
          "whitelist: a plugin off the list is refused by name (\"%s\")", a->refuse_text);
    sim_free(a);
    CHECK(p2s_command(g_srv, "test", "plugins allow 1", out, sizeof out) == 0 && strstr(out, "Allowed: plug1 1.0"),
          "/plugins allow 1: the seen plugin goes on the whitelist (\"%s\")", out);
    CHECK(audit_has("plugin allowed", "21212121", 1), "the audit log has it (plugin allowed, its hash)");
    a = join_with_plugins("Ann", 7401, 1, 0x21);
    CHECK(a->welcomed, "whitelist: the hash on the list is let in");
    sim_free(a);
    b = join_with_plugins("Ben", 7402, 2, 0x21);   /* 0x21 allowed, 0x22 not */
    CHECK(b->refused && strstr(b->refuse_text, "plug2 1.0"), "whitelist: one plugin off the list is enough to refuse (\"%s\")", b->refuse_text);
    sim_free(b);
    CHECK(p2s_command(g_srv, "test", "plugins allow 12345", out, sizeof out) != 0 && audit_has("plugin allowed", "12345", 0),
          "a bad hash is refused and audited as failed (\"%s\")", out);
    server_down();

    /* the whitelist file is kept across a restart; remove takes it off */
    server_up(&cfg);
    CHECK(p2s_plugins_whitelist(g_srv, NULL, 0) == 1, "plugins_whitelist.txt read at the start (%d)", p2s_plugins_whitelist(g_srv, NULL, 0));
    a = join_with_plugins("Ann", 7401, 1, 0x21);
    CHECK(a->welcomed, "still allowed after the restart");
    sim_free(a);
    CHECK(p2s_command(g_srv, "test", "plugins remove plug1 1.0", out, sizeof out) == 0 && strstr(out, "Removed"),
          "/plugins remove <name> takes it off (\"%s\")", out);
    CHECK(audit_has("plugin removed", "21212121", 1), "the audit log has the removal");
    a = join_with_plugins("Ann", 7401, 1, 0x21);
    CHECK(a->refused && a->refuse_code == PO_E_PLUGIN, "off the whitelist: refused again");
    sim_free(a);

    /* the setting changed live, audited */
    CHECK(p2s_command(g_srv, "test", "plugins allow", out, sizeof out) == 0 && p2s_plugins_get(g_srv) == P2S_PLUGINS_ALLOW &&
          audit_has("plugins", "setting", 1), "/plugins allow: the setting live, audited (\"%s\")", out);
    a = join_with_plugins("Ann", 7401, 1, 0x21);
    CHECK(a->welcomed, "allow again: let in");
    sim_free(a);
    CHECK(p2s_command(g_srv, "test", "plugins", out, sizeof out) == 0 && strstr(out, "Plugins: allow") && strstr(out, "Seen at logins"),
          "/plugins shows the setting, the whitelist and the seen plugins");
    server_down();
    {
        p2s_config c2;
        p2s_config_defaults(&c2);
        FILE *f = fopen("test_plugins_data/p.ini", "wb");
        if (f) { fputs("plugins = whitelist\n", f); fclose(f); }
        char err[300] = "";
        CHECK(p2s_config_load(&c2, "test_plugins_data/p.ini", err, sizeof err) == 0 && c2.plugins == P2S_PLUGINS_WHITELIST && !err[0],
              "Plus1_server.ini: plugins = whitelist");
        f = fopen("test_plugins_data/p.ini", "wb");
        if (f) { fputs("plugins = maybe\n", f); fclose(f); }
        p2s_config_defaults(&c2);
        CHECK(p2s_config_load(&c2, "test_plugins_data/p.ini", err, sizeof err) == 0 && c2.plugins == P2S_PLUGINS_ALLOW && strstr(err, "plugins"),
              "an unknown value keeps allow and says so (\"%s\")", err);
    }
}

/* CARD_SET from x: a card of `clen` and a comment of `nlen` bytes seeded with `seed`. */
static void send_card(sim *x, int clen, int nlen, int seed) {
    uint8_t card[PO_CARD_MAX + 16], note[PO_CARD_NOTE_MAX + 16];
    for (int i = 0; i < clen; i++) card[i] = (uint8_t)(seed * 7 + i);
    for (int i = 0; i < nlen; i++) note[i] = (uint8_t)(seed * 5 + i);
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_CARD_SET);
    po_w_blob(&w, card, (size_t)clen);
    po_w_blob(&w, note, (size_t)nlen);
    sim_send_w(x, PO_CH_CONTROL, &w);
}

/* One EV_CARD for x: 1 when it is from `from` with the card and comment of `seed`. */
static int got_card(sim *x, const sim *from, int clen, int nlen, int seed, int ms) {
    simmsg *m = sim_wait(x, PO_EV_CARD, ms);
    if (!m) return 0;
    po_r r;
    po_r_init(&r, m->data, m->len);
    po_r_u8(&r);
    const uint32_t user = po_r_u32(&r);
    uint8_t card[PO_CARD_MAX], note[PO_CARD_NOTE_MAX];
    const size_t cn = po_r_blob(&r, card, sizeof card), nn = po_r_blob(&r, note, sizeof note);
    int ok = po_r_done(&r) && user == from->user && cn == (size_t)clen && nn == (size_t)nlen;
    for (int i = 0; ok && i < clen; i++) ok = card[i] == (uint8_t)(seed * 7 + i);
    for (int i = 0; ok && i < nlen; i++) ok = note[i] == (uint8_t)(seed * 5 + i);
    free(m);
    return ok;
}

static void test_cards(void) {
    printf("cards: a partner card reaches the others in the sender's room, before the game's room message\n");
    p2s_config cfg;
    test_config(&cfg);
    server_up(&cfg);
    sim *a = try_join("Alice", 7301), *b = try_join("Bob", 7302), *c = try_join("Carol", 7303), *d = try_join("Dave", 7304);
    CHECK(a->welcomed && b->welcomed && c->welcomed && d->welcomed, "four players in");
    /* Alice and Bob in one lobby room, Carol in another, Dave in none. */
    const uint32_t ra = send_create(a, PO_CLASS_LOBBY, 12, 0, NULL, NULL, 0, NULL, 0, NULL);
    CHECK(wait_enter(a, ra, &g_ent, 3000) == 0, "Alice opens a lobby room");
    const uint32_t room = g_ent.info.id;
    CHECK(wait_enter(b, send_join(b, room, NULL, 0, NULL), &g_ent, 3000) == 0, "Bob joins it");
    CHECK(wait_enter(c, send_create(c, PO_CLASS_LOBBY, 12, 0, NULL, NULL, 0, NULL, 0, NULL), &g_ent, 3000) == 0, "Carol opens another");
    pump(200);
    for (int k = 0; k < 4; k++) { sim *p = k == 0 ? a : k == 1 ? b : k == 2 ? c : d; simmsg *m; while ((m = p->head) != NULL) { p->head = m->next; free(m); } p->tail = NULL; p->nmsg = 0; }

    /* The game's order: the card, then the room message telling Bob. Bob gets them in that order. */
    send_card(a, 300, 40, 1);
    const char text[] = "PCard Send";
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_MSG);
    po_w_u32(&w, 0);
    po_w_u32(&w, room);
    po_w_u8(&w, 0);
    po_w_u8(&w, 0);
    po_w_blob(&w, text, sizeof text);
    sim_send_w(a, PO_CH_CONTROL, &w);
    pump(300);
    int order_ok = 0;
    for (simmsg *m = b->head; m; m = m->next) {
        if (m->data[0] == PO_EV_CARD) { order_ok = 1; break; }
        if (m->data[0] == PO_EV_ROOM_MSG) break;
    }
    CHECK(order_ok && sim_count(b, PO_EV_ROOM_MSG) == 1, "Bob gets the card before the room message about it");
    CHECK(got_card(b, a, 300, 40, 1, 1000), "the card and comment arrive unchanged, from Alice's user number");
    CHECK(sim_count(a, PO_EV_CARD) == 0 && sim_count(c, PO_EV_CARD) == 0 && sim_count(d, PO_EV_CARD) == 0,
          "not to the sender, nor to anyone outside the room");

    /* Not in a room: nobody gets it. Malformed: dropped. */
    p2s_status st;
    p2s_get_status(g_srv, &st);
    const uint64_t scope0 = st.dropped_scope, bad0 = st.dropped_bad;
    send_card(d, 100, 10, 2);
    send_card(a, 0, 10, 3);
    send_card(a, PO_CARD_MAX + 1, 10, 3);
    send_card(a, 100, PO_CARD_NOTE_MAX + 1, 3);
    pump(300);
    p2s_get_status(g_srv, &st);
    CHECK(st.dropped_scope == scope0 + 1 && st.dropped_bad == bad0 + 3 && sim_count(a, PO_EV_CARD) + sim_count(b, PO_EV_CARD) +
              sim_count(c, PO_EV_CARD) == 0,
          "a card from a player in no room, an empty card and oversize ones go nowhere");

    /* A sender's limit: 20 a minute (Alice has sent 1 that counted). */
    for (int i = 0; i < 25; i++) send_card(a, 50, 4, 10 + i);
    pump(500);
    int got = 0;
    for (int i = 0; i < 19; i++) got += got_card(b, a, 50, 4, 10 + i, 1000);
    pump(100);
    CHECK(got == 19 && sim_count(b, PO_EV_CARD) == 0, "20 cards a minute pass, the rest are dropped (%d)", got);
    sim_free(a); sim_free(b); sim_free(c); sim_free(d);
    server_down();
}

/* ---- Protection (docs/server-admin.md "Protection") -------------------------------------- */

static void send_info_get(sim *x) {
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_INFO_GET);
    po_w_u32(&w, x->next_req++);
    sim_send_w(x, PO_CH_CONTROL, &w);
}

/* A chat line as the game sends it: a stream data segment whose game message is "03 04". */
static void send_chat(sim *x, uint32_t room, uint16_t to) {
    static const uint8_t line[] = { 0x20, 0x00, 0x00, 0x00, 0x03, 0x04, 'h', 0, 'i', 0 };
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_STREAM);
    po_w_u32(&w, room);
    po_w_u16(&w, x->member_id);
    po_w_u16(&w, to);
    po_w_u16(&w, 3658);
    po_w_u16(&w, 3658);
    po_w_u8(&w, 3);
    po_w_bytes(&w, line, sizeof line);
    sim_send_w(x, PO_CH_STREAM, &w);
}


/* ---- Accounts (docs/server-admin.md "Accounts", docs/protocol.md 4.1 and 4.10) ---------------- */

static void hexs(const uint8_t *p, size_t n, char *out) { for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", p[i]); }

static sim *acct_join(const char *name, int seed, const char *account, const char *password) {
    sim *x = sim_new(name, seed);
    snprintf(x->account, sizeof x->account, "%s", account ? account : "");
    snprintf(x->password, sizeof x->password, "%s", password ? password : "");
    sim_join(x, 8000);
    return x;
}

static int _stricmp_portable(const char *a, const char *b) {
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) { a++; b++; }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

/* An account's role by its exact name (any case), -1 when there is none. */
static int accounts_role_of(const char *name) {
    p2s_account l[8];
    const int n = p2s_accounts(g_srv, name, l, 8);
    for (int i = 0; i < n && i < 8; i++) if (!_stricmp_portable(l[i].name, name)) return l[i].role;
    return -1;
}
static int accounts_role_of_exists(const char *name) { return accounts_role_of(name) >= 0; }

/* A /command from the game's chat; its answer (ok 1/0), the text in `text`. -1: no answer. */
static int chat_cmd(sim *x, const char *line, char *text, size_t cap) {
    uint8_t b[300];
    po_w w;
    po_w_init(&w, b, sizeof b);
    const uint32_t req = x->next_req++;
    po_w_u8(&w, PO_COMMAND);
    po_w_u32(&w, req);
    po_w_str(&w, line, PO_COMMAND_MAX);
    sim_send_w(x, PO_CH_CONTROL, &w);
    text[0] = 0;
    simmsg *m = sim_wait(x, PO_COMMAND_REPLY, 3000);
    if (!m) return -1;
    po_r r;
    po_r_init(&r, m->data, m->len);
    po_r_u8(&r);
    po_r_u32(&r);
    const int ok = (int)po_r_u8(&r);
    po_r_str(&r, text, cap - 1 < PO_TEXT_MAX ? cap - 1 : PO_TEXT_MAX);
    free(m);
    return ok;
}

static void accounts_config(p2s_config *cfg, int mode, int signups) {
    test_config(cfg);
    snprintf(cfg->data_dir, sizeof cfg->data_dir, "test_accounts_data");
    cfg->accounts = mode;
    cfg->signups = signups;
    cfg->login_iterations = 10000;   /* the least: the tests log in often */
    cfg->handshake_ms = 5000;
}

static void test_accounts(void) {
    printf("accounts: the crypto, modes, sign-ups, logins, replays, limits, bans by account, roles, the file, the inbox\n");
    static char out[64 * 1024];
    char text[PO_TEXT_MAX + 1];

    /* The crypto against the standards' published vectors (FIPS 180-4, RFC 4231, RFC 7914 11). */
    {
        uint8_t h[32];
        char hx[65];
        po_sha256_once("abc", 3, h);
        hexs(h, 32, hx);
        CHECK(!strcmp(hx, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256(abc) (%s)", hx);
        static const char LONG[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        po_sha256_once(LONG, strlen(LONG), h);
        hexs(h, 32, hx);
        CHECK(!strcmp(hx, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "SHA-256 of two blocks (%s)", hx);
        uint8_t key[20];
        memset(key, 0x0b, sizeof key);
        po_hmac_sha256(key, sizeof key, "Hi There", 8, h);
        hexs(h, 32, hx);
        CHECK(!strcmp(hx, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"), "HMAC-SHA-256, RFC 4231 case 1 (%s)", hx);
        uint8_t dk[64];
        po_pbkdf2_sha256("passwd", 6, "salt", 4, 1, dk, 64);
        hexs(dk, 32, hx);
        CHECK(!strcmp(hx, "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc"), "PBKDF2-HMAC-SHA-256, RFC 7914 (%s)", hx);
        po_pbkdf2_sha256("Password", 8, "NaCl", 4, 80000, dk, 64);
        hexs(dk, 32, hx);
        CHECK(!strcmp(hx, "4ddcd8f60b98be21830cee5ef22701f9641a4418d04c0414aeff08876b34ab56"), "PBKDF2, 80000 iterations (%s)", hx);
        uint8_t salt[PO_SALT] = { 1, 2, 3 }, ck[32], sk[32], sn[32] = { 9 }, cn[32] = { 7 }, proof[32];
        po_login_keys("hunter22", salt, 10000, ck, sk);
        po_login_proof(ck, sk, "Bob", sn, cn, salt, 10000, proof);
        CHECK(po_login_check(sk, "bob", sn, cn, salt, 10000, proof), "a login proof checks out (any case of the name)");
        sn[0] ^= 1;
        CHECK(!po_login_check(sk, "bob", sn, cn, salt, 10000, proof), "the same proof fails for another server nonce (no replay)");
        CHECK(po_account_name_ok("Bob_9-x") && !po_account_name_ok("ab") && !po_account_name_ok("a b c") &&
                  !po_account_name_ok("seventeen_chars_x") && po_password_ok("123456") && !po_password_ok("12345"),
              "the name and password rules");
    }

    mkdir_p("test_accounts_data");
    remove("test_accounts_data/accounts.txt");
    remove("test_accounts_data/bans.txt");
    remove("test_accounts_data/audit.log");
    remove("test_accounts_data/admin_inbox/t1.cmd");
    remove("test_accounts_data/admin_inbox/t1.out");

    /* Off (the default): an account in HELLO changes nothing. */
    p2s_config cfg;
    accounts_config(&cfg, P2S_ACCOUNTS_OFF, 1);
    {
        p2s_config d;
        p2s_config_defaults(&d);
        CHECK(d.accounts == P2S_ACCOUNTS_OFF && d.signups == 1, "accounts are off by default, sign-ups on");
    }
    server_up(&cfg);
    sim *g = acct_join("Guest", 9001, "nobody", "whatever1");
    CHECK(g->welcomed && !g->challenges && !g->logged_in[0], "off: a player naming an account plays as before (no challenge)");
    sim_free(g);
    server_down();

    /* Required, sign-ups on. */
    accounts_config(&cfg, P2S_ACCOUNTS_REQUIRED, 1);
    server_up(&cfg);
    g = acct_join("Guest", 9002, "", "");
    CHECK(g->refused && g->refuse_code == PO_E_NEED_ACCOUNT && strstr(g->refuse_text, "Settings > NETWORK"),
          "required: no account is refused, saying where to set one (%d \"%s\")", g->refuse_code, g->refuse_text);
    sim_free(g);
    g = acct_join("Guest", 9003, "no way!", "secret99");
    CHECK(g->refused && g->refuse_code == PO_E_ACCOUNT_BAD, "a malformed account name is refused (%d)", g->refuse_code);
    sim_free(g);
    sim *a = acct_join("Alice", 9004, "Alice", "secret99");
    CHECK(a->welcomed && a->chal_kind == 2 && !strcmp(a->logged_in, "Alice") && !strcmp(a->online_id, "Alice"),
          "sign-up: a new name registers and plays (%d, kind %d, \"%s\", id %s)", a->welcomed, a->chal_kind, a->logged_in, a->online_id);
    CHECK(file_has("test_accounts_data/accounts.txt", "Alice\tplayer\t") && file_has("test_accounts_data/accounts.txt", "scram-sha256$10000$") &&
              !file_has("test_accounts_data/accounts.txt", "secret99"),
          "accounts.txt keeps the account with a salted slow hash, never the password");
    CHECK(audit_has("sign-up", "Alice", 1), "the sign-up is in the audit log");
    const uint32_t user_a = a->user;
    sim_free(a);
    pump(100);
    a = acct_join("Alice", 9005, "alice", "secret99");   /* another PC, the name in another case */
    CHECK(a->welcomed && a->chal_kind == 1 && !strcmp(a->logged_in, "Alice") && a->user == user_a,
          "login: the right password, from another PC; the same user number (%u, %u)", a->user, user_a);
    sim *w = acct_join("Mallory", 9006, "Alice", "secret98");
    CHECK(w->refused && w->refuse_code == PO_E_LOGIN && strstr(w->refuse_text, "Wrong") && strstr(w->refuse_text, "taken"),
          "a wrong password is refused; the text says a sign-up's name is taken too (\"%s\")", w->refuse_text);
    sim_free(w);

    /* A recorded login does not work again: a fresh nonce each time. */
    {
        sim *r = sim_new("Replay", 9007);
        snprintf(r->account, sizeof r->account, "Alice");
        r->auto_auth = 0;
        sim_connect(r);
        pump_until(&r->connected, 3000);
        sim_hello(r);
        simmsg *c = sim_wait(r, PO_CHALLENGE, 3000);
        CHECK(c != NULL, "a challenge for a known account");
        free(c);
        sim_send(r, PO_CH_CONTROL, a->last_auth, a->last_auth_len);   /* Alice's own earlier answer, recorded */
        for (int i = 0; i < 300 && !r->refused; i++) pump(10);
        CHECK(r->refused && r->refuse_code == PO_E_LOGIN, "a replayed login is refused (%d)", r->refuse_code);
        sim_free(r);
    }
    /* Malformed account messages. */
    {
        sim *m = sim_new("Bad", 9008);
        snprintf(m->account, sizeof m->account, "Alice");
        m->auto_auth = 0;
        sim_connect(m);
        pump_until(&m->connected, 3000);
        sim_hello(m);
        free(sim_wait(m, PO_CHALLENGE, 3000));
        const uint8_t shortauth[3] = { PO_AUTH, 1, 0 };
        sim_send(m, PO_CH_CONTROL, shortauth, sizeof shortauth);
        for (int i = 0; i < 300 && !m->refused; i++) pump(10);
        CHECK(m->refused && m->refuse_code == PO_E_BAD_HELLO, "a short AUTH is refused (%d)", m->refuse_code);
        sim_free(m);
        sim *e = sim_new("Early", 9009);
        sim_connect(e);
        pump_until(&e->connected, 3000);
        const uint64_t early = status().dropped_early;
        uint8_t fake[66] = { PO_AUTH, 1 };
        sim_send(e, PO_CH_CONTROL, fake, sizeof fake);
        pump(200);
        CHECK(status().dropped_early == early + 1 && !e->welcomed, "an AUTH before HELLO is dropped");
        sim_free(e);
    }

    /* The same account again on another PC: the old session goes (as an install does). */
    {
        sim *a2 = acct_join("Alice", 9010, "ALICE", "secret99");
        CHECK(a2->welcomed, "the account logs in again elsewhere");
        simmsg *n = sim_wait(a, PO_NOTICE, 3000);
        CHECK(n && n->data[1] == PO_E_REPLACED, "the old session is told it was replaced");
        free(n);
        sim_free(a);
        a = a2;
    }

    /* Roles and commands from the game's chat. */
    sim *b = acct_join("Bob", 9011, "Bob", "bobpass1");
    sim *c = acct_join("Carol", 9012, "Carol", "carolpass");
    CHECK(b->welcomed && c->welcomed, "two more accounts");
    CHECK(chat_cmd(b, "/players", text, sizeof text) == 0 && strstr(text, "Not allowed"), "a player's command: not allowed (\"%s\")", text);
    CHECK(chat_cmd(b, "/help", text, sizeof text) == 0 && strstr(text, "moderator or admin"), "a player's /help says commands need a role");
    CHECK(p2s_account_role(g_srv, "test", "bob", P2S_ROLE_MODERATOR, out, sizeof out) == 0, "the operator makes Bob a moderator");
    CHECK(chat_cmd(b, "/players", text, sizeof text) == 1 && strstr(text, "3 players online") && strstr(text, "Carol") && strlen(text) <= PO_TEXT_MAX,
          "a moderator's /players: short, in the game (\"%s\")", text);
    CHECK(chat_cmd(b, "/help", text, sizeof text) == 1 && strstr(text, "/kick") && !strstr(text, "/shutdown") && !strstr(text, "/rates"),
          "a moderator's /help lists only theirs (\"%s\")", text);
    CHECK(chat_cmd(b, "/shutdown", text, sizeof text) == 0 && !p2s_stop_requested(g_srv), "a moderator cannot shut the server down");
    CHECK(p2s_command_as(g_srv, "Boss (web panel)", P2S_ROLE_ADMIN, "/shutdown", out, sizeof out) == 1 && strstr(out, "Not allowed") &&
              p2s_command_as(g_srv, "Boss (web panel)", P2S_ROLE_ADMIN, "/stop", out, sizeof out) == 1 && !p2s_stop_requested(g_srv),
          "an admin's web panel cannot either (\"%s\")", out);
    CHECK(chat_cmd(b, "/rates set all 2", text, sizeof text) == 0, "a moderator cannot change the rates");
    CHECK(audit_has("command", "/players", 1), "every remote command writes an audit entry");
    {
        p2s_audit_entry e[8];
        const int n = p2s_audit(g_srv, "in game", e, 8);
        CHECK(n > 0 && strstr(e[0].by, "Bob"), "the entry names the account (\"%s\")", n ? e[0].by : "");
    }
    CHECK(p2s_account_role(g_srv, "test", "carol", P2S_ROLE_ADMIN, out, sizeof out) == 0, "the operator makes Carol an admin");
    CHECK(chat_cmd(c, "/shutdown", text, sizeof text) == 0 && strstr(text, "Not allowed") && !p2s_stop_requested(g_srv), "an admin cannot shut the server down from the game (\"%s\")", text);
    CHECK(chat_cmd(c, "/account role Alice moderator", text, sizeof text) == 1 && accounts_role_of("Alice") == P2S_ROLE_MODERATOR,
          "an admin makes a moderator (\"%s\")", text);
    CHECK(chat_cmd(c, "/account role Alice admin", text, sizeof text) == 0 && accounts_role_of("Alice") == P2S_ROLE_MODERATOR,
          "an admin cannot make admins (\"%s\")", text);
    CHECK(chat_cmd(c, "/account role Alice 1", text, sizeof text) == 1 && accounts_role_of("Alice") == P2S_ROLE_MODERATOR, "roles by number: 1 moderator");
    CHECK(chat_cmd(c, "/account role Alice 0", text, sizeof text) == 0, "0 (admin) by number: still the operator's");
    CHECK(chat_cmd(c, "/account role Alice 2", text, sizeof text) == 1 && accounts_role_of("Alice") == P2S_ROLE_PLAYER, "an admin unmakes a moderator (2 player)");
    CHECK(chat_cmd(c, "/reload", text, sizeof text) == 0 && chat_cmd(c, "/account mode off", text, sizeof text) == 0,
          "an admin cannot reload or change the accounts settings");
    CHECK(chat_cmd(c, "/rates", text, sizeof text) == 1, "an admin may use /rates");
    CHECK(chat_cmd(b, "/kick Carol", text, sizeof text) == 0 && c->connected, "a moderator cannot kick an admin (\"%s\")", text);
    CHECK(chat_cmd(c, "/account password Alice newpass1", text, sizeof text) == 1, "an admin resets a player's password");
    {
        p2s_audit_entry e[4];
        const int n = p2s_audit(g_srv, "password", e, 4);
        int leaked = 0;
        for (int i = 0; i < n; i++) if (strstr(e[i].target, "newpass1") || strstr(e[i].detail, "newpass1")) leaked = 1;
        CHECK(n > 0 && !leaked && !file_has("test_accounts_data/audit.log", "newpass1"), "the new password is not in the audit log");
    }

    /* Bans by account: by name from the chat; the account is refused on any PC; a guest PC ban stays an option. */
    CHECK(chat_cmd(b, "/ban Alice 30m spamming", text, sizeof text) == 1 && strstr(text, "account"), "a moderator bans an account by name (\"%s\")", text);
    {
        simmsg *n = sim_wait(a, PO_NOTICE, 3000);
        CHECK(n && n->data[1] == PO_E_BANNED, "the banned account is disconnected");
        free(n);
        sim_free(a);
    }
    a = acct_join("Alice", 9013, "alice", "newpass1");
    CHECK(a->refused && a->refuse_code == PO_E_BANNED && strstr(a->refuse_text, "account is banned") && strstr(a->refuse_text, "spamming"),
          "the account is refused on another PC, with the time left and reason (\"%s\")", a->refuse_text);
    sim_free(a);
    {
        p2s_account l[4];
        const int n = p2s_accounts(g_srv, "alice", l, 4);
        CHECK(n == 1 && l[0].ban_id, "the account list shows the ban");
        char cmd[40];
        snprintf(cmd, sizeof cmd, "/unban %u", l[0].ban_id);
        CHECK(chat_cmd(b, cmd, text, sizeof text) == 1, "a moderator lifts it (\"%s\")", text);
    }
    a = acct_join("Alice", 9014, "alice", "newpass1");
    CHECK(a->welcomed, "unbanned, with the reset password");

    /* Limits: wrong passwords per account. */
    {
        p2s_account_settings st;
        p2s_accounts_settings(g_srv, &st);
        st.login_fails_account = 2;
        CHECK(p2s_accounts_configure(g_srv, "test", &st, out, sizeof out) == 0, "limits changed live");
        for (int i = 0; i < 2; i++) { sim *x = acct_join("W", 9020 + i, "Bob", "wrongpass"); sim_free(x); }
        sim *x = acct_join("W", 9023, "Bob", "bobpass1");
        CHECK(x->refused && x->refuse_code == PO_E_LIMIT && strstr(x->refuse_text, "Too many wrong passwords"),
              "after 2 wrong passwords the account waits, even with the right one (\"%s\")", x->refuse_text);
        sim_free(x);
        CHECK(status().login_fails >= 3 && status().login_limited >= 1, "the counters count them");
    }
    sim_free(b);
    sim_free(c);
    sim_free(a);
    server_down();

    /* Sign-ups off; the file survives a restart; the operator's program (admin_inbox). */
    accounts_config(&cfg, P2S_ACCOUNTS_OPTIONAL, 0);
    server_up(&cfg);
    g = acct_join("Guest", 9030, "", "");
    CHECK(g->welcomed && !g->logged_in[0], "optional: a guest plays");
    sim_free(g);
    g = acct_join("Newbie", 9031, "Newbie", "newbie12");
    CHECK(g->refused && g->refuse_code == PO_E_SIGNUPS_OFF && strstr(g->refuse_text, "owner"),
          "sign-ups off: an unknown name is told to ask the owner (\"%s\")", g->refuse_text);
    sim_free(g);
    c = acct_join("Carol", 9032, "carol", "carolpass");
    CHECK(c->welcomed && c->role == P2S_ROLE_ADMIN, "after a restart Carol logs in, still an admin (role %d)", c->role);
    sim_free(c);
    {
        mkdir_p("test_accounts_data/admin_inbox");
        FILE *f = fopen("test_accounts_data/admin_inbox/t1.tmp", "wb");
        if (f) { fputs("# from the website\naccount create Newbie newbie12\naccount role newbie moderator\naccount create x y\n", f); fclose(f); }
        rename("test_accounts_data/admin_inbox/t1.tmp", "test_accounts_data/admin_inbox/t1.cmd");
        for (int i = 0; i < 300 && !file_has("test_accounts_data/admin_inbox/t1.out", "\n"); i++) pump(10);
        CHECK(file_has("test_accounts_data/admin_inbox/t1.out", "ok\tAccount Newbie made") &&
                  file_has("test_accounts_data/admin_inbox/t1.out", "ok\tNewbie is a moderator") &&
                  file_has("test_accounts_data/admin_inbox/t1.out", "failed\t"),
              "the inbox runs a program's commands and answers in a .out file");
        FILE *gone = fopen("test_accounts_data/admin_inbox/t1.cmd", "rb");
        CHECK(!gone, "the .cmd file (passwords in it) is removed");
        if (gone) fclose(gone);
        CHECK(audit_has("account made", "Newbie", 1), "the program's operation is in the audit log");
    }
    g = acct_join("Newbie", 9033, "Newbie", "newbie12");
    CHECK(g->welcomed && g->role == P2S_ROLE_MODERATOR, "the account the program made logs in");
    sim_free(g);
    /* Guests never take a registered name. */
    g = acct_join("Newbie", 9034, "", "");
    CHECK(g->welcomed && strcmp(g->online_id, "Newbie"), "a guest asking for a registered name gets another (%s)", g->online_id);
    sim_free(g);
    /* Operations from the console. */
    CHECK(p2s_command(g_srv, "test", "account create dave daves pass", out, sizeof out) == 0, "/account create (\"%s\")", out);
    g = acct_join("Dave", 9035, "dave", "daves pass");
    CHECK(g->welcomed, "a password with a space works");
    sim_free(g);
    CHECK(p2s_command(g_srv, "test", "account rename dave david", out, sizeof out) == 0 &&
              p2s_command(g_srv, "test", "account list", out, sizeof out) == 0 && strstr(out, "david") && !strstr(out, "dave "),
          "/account rename and list");
    CHECK(p2s_command(g_srv, "test", "account remove david", out, sizeof out) == 0 && !accounts_role_of_exists("david"), "/account remove");
    server_down();

    /* Limits per address (this PC's own address counted: exempt_loopback 0). */
    accounts_config(&cfg, P2S_ACCOUNTS_REQUIRED, 1);
    cfg.exempt_loopback = 0;
    cfg.ip_max_sessions = 0;
    cfg.ip_connects_per_min = 0;
    cfg.signups_per_hour = 1;
    cfg.login_fails_ip = 1;
    server_up(&cfg);
    g = acct_join("S1", 9040, "Signup1", "signup11");
    CHECK(g->welcomed, "a first sign-up from an address");
    sim_free(g);
    g = acct_join("S2", 9041, "Signup2", "signup22");
    CHECK(g->refused && g->refuse_code == PO_E_LIMIT && strstr(g->refuse_text, "new accounts"),
          "a second sign-up from the address within the hour waits (\"%s\")", g->refuse_text);
    sim_free(g);
    g = acct_join("W", 9042, "Signup1", "wrongpass");
    CHECK(g->refused && g->refuse_code == PO_E_LOGIN, "a wrong password");
    sim_free(g);
    g = acct_join("W", 9043, "Carol", "carolpass");
    CHECK(g->refused && g->refuse_code == PO_E_LIMIT && strstr(g->refuse_text, "from your address"),
          "then the address waits, for any account (\"%s\")", g->refuse_text);
    sim_free(g);
    server_down();
}


/* ---- Mutes (docs/server-admin.md "Mutes") ------------------------------------------------------- */

/* A room stream data segment with this game message. */
static void send_stream_msg(sim *x, uint32_t room, uint16_t to, const uint8_t *msg, size_t n) {
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_STREAM);
    po_w_u32(&w, room);
    po_w_u16(&w, x->member_id);
    po_w_u16(&w, to);
    po_w_u16(&w, 3658);
    po_w_u16(&w, 3658);
    po_w_u8(&w, 3);
    po_w_bytes(&w, msg, n);
    sim_send_w(x, PO_CH_STREAM, &w);
}

/* The same chat line wrapped for the room's host, as the game sends it too ("F0 04", the line at +36). */
static void send_chat_wrapped(sim *x, uint32_t room, uint16_t to) {
    uint8_t m[52] = { 52, 0, 0, 0, 0xF0, 0x04, 0x04, 0x41 };
    m[36] = 16; m[40] = 0x03; m[41] = 0x04; m[44] = 'h'; m[46] = 'i';
    send_stream_msg(x, room, to, m, sizeof m);
}

/* Something else of the game's (a character message, "0A 08"): never dropped by a mute. */
static void send_not_chat(sim *x, uint32_t room, uint16_t to) {
    static const uint8_t m[16] = { 16, 0, 0, 0, 0x0A, 0x08, 1, 2, 3, 4 };
    send_stream_msg(x, room, to, m, sizeof m);
}

/* `n` players into one party room (the first opens it); its id. */
static uint32_t party_of(sim **p, int n) {
    uint32_t req = send_create(p[0], PO_CLASS_PARTY, 4, 0, NULL, NULL, 0, NULL, 0, NULL);
    wait_enter(p[0], req, &g_ent, 5000);
    const uint32_t room = g_ent.info.id;
    for (int k = 1; k < n; k++) { req = send_join(p[k], room, NULL, 0, NULL); wait_enter(p[k], req, &g_ent, 5000); }
    pump(100);
    for (int k = 0; k < n; k++) sim_clear(p[k]);
    return room;
}

/* The text of the first NOTICE of kind `kind` (removed), "" when none came within ms. */
static void notice_text(sim *x, int kind, char *out, size_t cap, int ms) {
    out[0] = 0;
    const uint64_t until = now_ms() + (uint64_t)ms;
    for (;;) {
        for (simmsg *prev = NULL, *m = x->head; m; prev = m, m = m->next) {
            if (m->len < 2 || m->data[0] != PO_NOTICE || m->data[1] != kind) continue;
            po_r r;
            po_r_init(&r, m->data, m->len);
            po_r_u8(&r);
            po_r_u8(&r);
            char t[PO_TEXT_MAX + 1];
            po_r_str(&r, t, PO_TEXT_MAX);
            snprintf(out, cap, "%s", t);
            if (prev) prev->next = m->next; else x->head = m->next;
            if (x->tail == m) x->tail = prev;
            x->nmsg--;
            free(m);
            return;
        }
        if (now_ms() >= until) return;
        pump(10);
    }
}

/* A lobby packet (the game's room message, category 4) of `kind` (5: a chat line, 1: an arrival),
 * with request `req` (the game's lobby chat asks for its RESULT; 0: none). */
static void send_lobby_packet_req(sim *x, uint32_t room, int kind, uint32_t req) {
    uint8_t m[40] = { 4, 0, 0, 0, 0x18, 0, 0, 0, 1, 2, 3, 4, 0x11, 0 };
    m[14] = (uint8_t)kind;
    m[20] = 'h'; m[22] = 'i';
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_ROOM_MSG);
    po_w_u32(&w, req);
    po_w_u32(&w, room);
    po_w_u8(&w, 0);
    po_w_u8(&w, 0);
    po_w_blob(&w, m, sizeof m);
    sim_send_w(x, PO_CH_CONTROL, &w);
}
static void send_lobby_packet(sim *x, uint32_t room, int kind) { send_lobby_packet_req(x, room, kind, 0); }

/* Does a chat line from `v` reach `to` (both in `room`)? The direct and the wrapped one; 2: both. */
static int chat_reaches(sim *v, sim *to, uint32_t room) {
    sim_clear(to);
    send_chat(v, room, to->member_id);
    send_chat_wrapped(v, room, to->member_id);
    pump(250);
    return sim_count(to, PO_ROOM_STREAM);
}

static void mutes_config(p2s_config *cfg) {
    test_config(cfg);
    snprintf(cfg->data_dir, sizeof cfg->data_dir, "test_mutes_data");
    cfg->accounts = P2S_ACCOUNTS_OPTIONAL;
    cfg->login_iterations = 10000;
    cfg->handshake_ms = 5000;
}

static void test_mutes(void) {
    printf("mutes: roles, chat and mail dropped while other traffic passes, reconnects, a restart, expiry, the audit log\n");
    static char out[16 * 1024];
    char text[PO_TEXT_MAX + 1];
    mkdir_p("test_mutes_data");
    remove("test_mutes_data/mutes.txt");
    remove("test_mutes_data/accounts.txt");
    remove("test_mutes_data/bans.txt");
    remove("test_mutes_data/audit.log");
    p2s_config cfg;
    mutes_config(&cfg);
    server_up(&cfg);

    sim *mod = acct_join("Mod", 9501, "Mod1", "modpass1");
    sim *pl = acct_join("Plain", 9502, "Plain1", "plainpass");
    sim *v = try_join("Vic", 9503);                  /* a guest: the mute follows the device */
    CHECK(mod->welcomed && pl->welcomed && v->welcomed, "a moderator-to-be, a player with an account, a guest");
    p2s_account_role(g_srv, "test", "Mod1", P2S_ROLE_MODERATOR, out, sizeof out);
    sim *trio[3] = { mod, pl, v };
    uint32_t room = party_of(trio, 3);
    CHECK(chat_reaches(v, mod, room) == 2, "before a mute, both forms of a chat line arrive");

    /* Roles. */
    CHECK(chat_cmd(pl, "/mute Vic", text, sizeof text) == 0 && strstr(text, "Not allowed"), "a player cannot mute (\"%s\")", text);
    CHECK(chat_cmd(mod, "/mute Vic 1 spamming the lobby", text, sizeof text) == 1 && strstr(text, "Mute"),
          "a moderator mutes from the game's chat (\"%s\")", text);
    notice_text(v, PO_E_MUTED, text, sizeof text, 2000);
    CHECK(strstr(text, "You are muted by a moderator (1 minute left). Reason: spamming the lobby") != NULL,
          "the muted player is told, with the time left and the reason (\"%s\")", text);
    CHECK(sim_count(mod, PO_NOTICE) == 0 && sim_count(pl, PO_NOTICE) == 0, "nobody else is told");
    p2s_account_role(g_srv, "test", "Plain1", P2S_ROLE_ADMIN, out, sizeof out);
    CHECK(chat_cmd(mod, "/mute Plain", text, sizeof text) == 0, "a moderator cannot mute an admin (\"%s\")", text);
    CHECK(chat_cmd(pl, "/mutes", text, sizeof text) == 1 && strstr(text, "1 mute") && strstr(text, "Vic"), "/mutes lists it (\"%s\")", text);

    /* What a mute drops: chat (both forms) and Simple Mail; nothing else. */
    const uint64_t d0 = status().mute_dropped;
    CHECK(chat_reaches(v, mod, room) == 0, "a muted player's chat lines arrive nowhere");
    sim_clear(mod);
    send_not_chat(v, room, mod->member_id);
    pump(200);
    CHECK(sim_count(mod, PO_ROOM_STREAM) == 1, "their other game traffic passes");
    const uint32_t to = mod->user, mreq = v->next_req++;
    send_mail(v, mreq, &to, 1, 64, 3);
    CHECK(mail_result(v, mreq) == PO_OK && !sim_wait(mod, PO_EV_MAIL, 300), "their Simple Mail is dropped quietly");
    CHECK(status().mute_dropped - d0 == 3, "the counter counts them (%llu)", (unsigned long long)(status().mute_dropped - d0));
    CHECK(chat_reaches(mod, v, room) == 2, "they still get the others' chat");
    sim_clear(mod);
    send_lobby_packet(v, room, 5);
    send_lobby_packet(v, room, 1);
    pump(250);
    CHECK(sim_count(mod, PO_EV_ROOM_MSG) == 1, "in the lobby: their chat room message is dropped, their arrival packet passes (%d)", sim_count(mod, PO_EV_ROOM_MSG));

    /* A reconnect keeps it, and says so again. */
    sim_free(v);
    pump(200);
    v = try_join("Vic", 9503);
    notice_text(v, PO_E_MUTED, text, sizeof text, 2000);
    CHECK(v->welcomed && strstr(text, "You are muted"), "after a reconnect the guest's device is still muted (\"%s\")", text);
    trio[2] = v;
    for (int k = 0; k < 3; k++) { send_leave(trio[k], room); }
    pump(200);
    room = party_of(trio, 3);
    CHECK(chat_reaches(v, mod, room) == 0, "and their chat still goes nowhere");

    /* An account's mute follows the account, onto another PC. */
    CHECK(p2s_command(g_srv, "test", "mute Plain1 2h", out, sizeof out) == 0, "the console mutes an account (\"%s\")", out);
    sim_free(pl);
    pump(200);
    pl = acct_join("Plain", 9599, "plain1", "plainpass");
    notice_text(pl, PO_E_MUTED, text, sizeof text, 2000);
    CHECK(pl->welcomed && strstr(text, "2 h left") != NULL, "the account is muted on another PC too (\"%s\")", text);

    /* A restart keeps them; a broken line is skipped. */
    sim_free(mod);
    sim_free(pl);
    sim_free(v);
    server_down();
    {
        FILE *f = fopen("test_mutes_data/mutes.txt", "ab");
        if (f) { fputs("this is not a mute\n7\tdevice\tnot-hex\t0\t0\n", f); fclose(f); }
    }
    server_up(&cfg);
    v = try_join("Vic", 9503);
    notice_text(v, PO_E_MUTED, text, sizeof text, 2000);
    CHECK(v->welcomed && strstr(text, "You are muted"), "after a restart the mute holds (\"%s\")", text);
    CHECK(p2s_command(g_srv, "test", "mutes", out, sizeof out) == 0 && strstr(out, "2 mutes"), "both mutes came back, the broken lines skipped (\"%.60s\")", out);

    /* Unmute: the player is told, and their chat arrives again. */
    mod = acct_join("Mod", 9501, "Mod1", "modpass1");
    sim *two[2] = { mod, v };
    room = party_of(two, 2);
    CHECK(chat_reaches(v, mod, room) == 0, "muted: nothing arrives");
    CHECK(chat_cmd(mod, "/unmute Vic", text, sizeof text) == 1 && strstr(text, "lifted"), "a moderator unmutes (\"%s\")", text);
    notice_text(v, PO_E_MUTED, text, sizeof text, 2000);
    CHECK(strstr(text, "no longer muted") != NULL, "the player is told (\"%s\")", text);
    CHECK(chat_reaches(v, mod, room) == 2, "their chat arrives again");
    sim_clear(mod);
    send_lobby_packet(v, room, 5);
    pump(250);
    CHECK(sim_count(mod, PO_EV_ROOM_MSG) == 1, "and their lobby chat too");
    CHECK(chat_cmd(mod, "/unmute Vic", text, sizeof text) == 0, "unmuting someone not muted says so");

    /* Expiry: a timed mute ends by itself (a mute 2 s from its end, set in the file). */
    char vdev[33];
    hex16(v->install, vdev);   /* the guest's device, as /players shows it */
    sim_free(mod);
    sim_free(v);
    server_down();
    {
        FILE *f = fopen("test_mutes_data/mutes.txt", "wb");
        if (f) { fprintf(f, "40\tdevice\t%s\t%llu\t%llu\ttest\tVic\tshort\n", vdev, (unsigned long long)now_ms(), (unsigned long long)(now_ms() + 2500)); fclose(f); }
    }
    server_up(&cfg);
    mod = acct_join("Mod", 9501, "Mod1", "modpass1");
    v = try_join("Vic", 9503);
    two[0] = mod; two[1] = v;
    room = party_of(two, 2);
    CHECK(chat_reaches(v, mod, room) == 0, "a timed mute holds until its end");
    sim_clear(v);
    pump(3000);
    notice_text(v, PO_E_MUTED, text, sizeof text, 1500);
    CHECK(strstr(text, "no longer muted") != NULL, "at its end the player is told (\"%s\")", text);
    CHECK(chat_reaches(v, mod, room) == 2, "and their chat arrives again");
    CHECK(audit_has("mute", "device", 1) || audit_has("mute ended", "device", 1), "the audit log has the mutes");
    CHECK(audit_has("mute ended", "device", 1), "the end is in the audit log");
    {
        p2s_audit_entry e[64];
        const int n = p2s_audit(g_srv, "mute", e, 64);
        int mutes = 0, unmutes = 0;
        for (int i = 0; i < n; i++) { mutes += !strcmp(e[i].action, "mute") && e[i].ok; unmutes += !strcmp(e[i].action, "unmute") && e[i].ok; }
        CHECK(mutes >= 2 && unmutes == 1, "every mute and unmute is in the audit log (%d mutes, %d unmutes)", mutes, unmutes);
    }
    sim_free(mod);
    sim_free(v);
    server_down();
}

static void test_protection(void) {
    printf("protection: address limits, rate limits, chat limit, cool-down, login timeout, idle players stay\n");
    g_limits_expected = 1;
    p2s_config cfg;
    sim *p[12];
    static const char *const NAMES[] = { "Guard" };

    /* 1. Open connections from one address. */
    test_config(&cfg);
    cfg.exempt_loopback = 0;
    cfg.ip_max_sessions = 3;
    cfg.ip_connects_per_min = 0;
    server_up(&cfg);
    for (int i = 0; i < 3; i++) { p[i] = sim_new("Guard", 9000 + i); CHECK(sim_join(p[i], 5000), "connection %d of 3 from one address is let in", i + 1); }
    p[3] = sim_new("Guard", 9003);
    CHECK(!sim_join(p[3], 3000) && p[3]->refused && p[3]->refuse_code == PO_E_LIMIT,
          "the 4th connection from one address is refused (refused %d, code %d)", p[3]->refused, p[3]->refuse_code);
    CHECK(status().refused_limit == 1 && status().connections == 3, "counted as a refused connection, no session made (refused %llu, connections %d)",
          (unsigned long long)status().refused_limit, status().connections);
    sim_free(p[3]);
    sim_close(p[0]);
    sim_free(p[0]);
    pump(200);
    p[0] = sim_new("Guard", 9010);
    CHECK(sim_join(p[0], 5000), "after one leaves, a new one from that address is let in");
    free_all(p, 3);
    server_down();

    /* 2. New connections per minute from one address. */
    test_config(&cfg);
    cfg.exempt_loopback = 0;
    cfg.ip_max_sessions = 0;
    cfg.ip_connects_per_min = 4;
    server_up(&cfg);
    int ok = 0;
    for (int i = 0; i < 4; i++) {
        sim *x = sim_new("Guard", 9100 + i);
        ok += sim_join(x, 5000);
        sim_close(x);
        sim_free(x);
    }
    sim *x5 = sim_new("Guard", 9104);
    CHECK(ok == 4 && !sim_join(x5, 3000) && x5->refuse_code == PO_E_LIMIT,
          "4 connections in a minute are let in, the 5th is refused (in %d, code %d)", ok, x5->refuse_code);
    sim_free(x5);
    server_down();

    /* 3. Message rate: a burst within the bucket passes, a short burst over it drops only the
     * excess, a session that keeps going is dropped and its address paused. */
    test_config(&cfg);
    cfg.exempt_loopback = 0;
    cfg.ip_max_sessions = 0;
    cfg.ip_connects_per_min = 0;
    cfg.msg_rate = 20;
    cfg.msg_burst = 40;
    cfg.flood_drops = 50;
    cfg.cooldown_s = 30;
    server_up(&cfg);
    sim *f = sim_new("Flood", 9200);
    CHECK(sim_join(f, 5000), "the flooder joins");
    pump(100);
    for (int i = 0; i < 30; i++) send_info_get(f);
    pump(300);
    CHECK(sim_count(f, PO_INFO) == 30 && status().limited == 0, "30 requests at once (within the burst of 40) all answered (%d, limited %llu)",
          sim_count(f, PO_INFO), (unsigned long long)status().limited);
    sim_clear(f);
    pump(2500);   /* the bucket fills again */
    for (int i = 0; i < 60; i++) send_info_get(f);
    pump(300);
    const p2s_status s3 = status();
    CHECK(s3.limited >= 15 && s3.limited <= 25 && !f->disconnected && s3.flood_kicks == 0,
          "60 at once: about 20 over the limit are dropped, the player stays (limited %llu)", (unsigned long long)s3.limited);
    sim_clear(f);
    pump(2500);
    for (int i = 0; i < 400; i++) send_info_get(f);
    pump(500);
    const p2s_status s4 = status();
    CHECK(f->disconnected && s4.flood_kicks == 1 && s4.cooldowns == 1 && s4.players == 0,
          "400 at once: the flooder is dropped and its address paused (kicks %llu, cool-downs %llu)",
          (unsigned long long)s4.flood_kicks, (unsigned long long)s4.cooldowns);
    sim_free(f);
    f = sim_new("Flood", 9201);
    CHECK(!sim_join(f, 3000) && f->refuse_code == PO_E_LIMIT, "it is refused during the cool-down (code %d: %s)", f->refuse_code, f->refuse_text);
    sim_free(f);
    server_down();

    /* 4. Normal play never hits a limit (the defaults): 12 players in a lobby room for 4 s,
     * each member 15 datagrams a second to the owner, the owner 15 a second to each member, a
     * room message and a chat line every 2 s each, information requests now and then. */
    test_config(&cfg);
    cfg.exempt_loopback = 0;   /* the address limits are off for one address of 12 players */
    cfg.ip_max_sessions = 0;
    cfg.ip_connects_per_min = 0;
    server_up(&cfg);
    CHECK(join_all(p, 12, 9300, NAMES, 1) == 12, "12 players in");
    uint32_t req = send_create(p[0], PO_CLASS_LOBBY, 12, 0, NULL, NULL, 0, NULL, 0, NULL);
    wait_enter(p[0], req, &g_ent, 5000);
    const uint32_t room = g_ent.info.id;
    for (int k = 1; k < 12; k++) {
        req = send_join(p[k], room, NULL, 0, NULL);
        CHECK(wait_enter(p[k], req, &g_ent, 5000) == 0, "player %d in the room", k);
    }
    static const uint8_t move[120];
    const uint64_t t0 = now_ms();
    uint64_t tick = t0, chat = t0;
    int ticks = 0;
    while (now_ms() - t0 < 4000) {
        if (now_ms() >= tick) {
            tick += 66;
            ticks++;
            for (int k = 1; k < 12; k++) {
                send_dgram(p[k], room, p[k]->member_id, p[0]->member_id, move, sizeof move);
                send_dgram(p[0], room, p[0]->member_id, p[k]->member_id, move, sizeof move);
            }
            if (ticks % 10 == 0) for (int k = 0; k < 12; k++) send_info_get(p[k]);
        }
        if (now_ms() >= chat) {
            chat += 2000;
            for (int k = 0; k < 12; k++) {
                for (int j = 0; j < 12; j++) if (j != k) send_chat(p[k], room, p[j]->member_id);
                send_lobby_packet(p[k], room, 5);   /* a lobby chat line, as the game sends it there */
                po_w w;
                po_w_init(&w, g_out, sizeof g_out);
                po_w_u8(&w, PO_ROOM_MSG);
                po_w_u32(&w, 0);
                po_w_u32(&w, room);
                po_w_u8(&w, 0);
                po_w_u8(&w, 0);
                po_w_blob(&w, move, 64);
                sim_send_w(p[k], PO_CH_CONTROL, &w);
            }
        }
        pump(2);
    }
    pump(300);
    const p2s_status s5 = status();
    int chats = 0;
    for (int k = 0; k < 12; k++) chats += sim_count(p[k], PO_ROOM_STREAM);
    CHECK(s5.limited == 0 && s5.chat_dropped == 0 && s5.flood_kicks == 0 && s5.players == 12,
          "lobby traffic (%d ticks, %llu relayed) hits no limit (limited %llu, chat dropped %llu)", ticks,
          (unsigned long long)s5.relayed_dgrams, (unsigned long long)s5.limited, (unsigned long long)s5.chat_dropped);
    CHECK(chats == 12 * 11 * 2, "every chat line arrived (%d of %d)", chats, 12 * 11 * 2);
    int quiet = 0;
    for (int k = 0; k < 12; k++) quiet += sim_count(p[k], PO_NOTICE);
    CHECK(quiet == 0, "chat within the limit brings no chat-limit notice (%d)", quiet);
    for (int k = 0; k < 12; k++) sim_clear(p[k]);

    /* 5. Chat spam: 10 lines at once to a room of 3: 5 go through, the rest are dropped
     * quietly, the player stays. Datagrams are not chat. */
    sim *q[3] = { p[9], p[10], p[11] };
    for (int k = 0; k < 3; k++) { req = send_leave(q[k], room); pump(100); }
    req = send_create(q[0], PO_CLASS_PARTY, 4, 0, NULL, NULL, 0, NULL, 0, NULL);
    wait_enter(q[0], req, &g_ent, 5000);
    const uint32_t party = g_ent.info.id;
    for (int k = 1; k < 3; k++) { req = send_join(q[k], party, NULL, 0, NULL); wait_enter(q[k], req, &g_ent, 5000); }
    for (int k = 0; k < 3; k++) sim_clear(q[k]);
    pump(5200);   /* a full chat allowance */
    const p2s_status c0 = status();
    for (int i = 0; i < 10; i++) { send_chat(q[0], party, q[1]->member_id); send_chat(q[0], party, q[2]->member_id); }
    pump(300);
    const p2s_status c1 = status();
    CHECK(sim_count(q[1], PO_ROOM_STREAM) == 5 && sim_count(q[2], PO_ROOM_STREAM) == 5 && c1.chat_dropped - c0.chat_dropped == 10 &&
          !q[0]->disconnected && c1.flood_kicks == 0,
          "10 chat lines at once: 5 reach each member, 5 lines dropped quietly, no kick (%d, %d, dropped %llu)",
          sim_count(q[1], PO_ROOM_STREAM), sim_count(q[2], PO_ROOM_STREAM), (unsigned long long)(c1.chat_dropped - c0.chat_dropped));
    {
        char text[PO_TEXT_MAX + 1];
        uint32_t kind = 0;
        const int n0 = sim_count(q[0], PO_NOTICE);
        const int ok = chat_notice_text(q[0], &kind, text);
        CHECK(n0 == 1 && ok && kind == PO_E_LIMIT && !strcmp(text, "Chat limit: 5 lines per 5 s. Some of your lines were not sent.") &&
                  sim_count(q[1], PO_NOTICE) == 0 && sim_count(q[2], PO_NOTICE) == 0 && !q[0]->disconnected,
              "the sender alone gets one chat-limit NOTICE (kind 27) for 10 dropped segments, stays connected (%d; %u \"%s\"; others %d, %d)",
              n0, kind, text, sim_count(q[1], PO_NOTICE), sim_count(q[2], PO_NOTICE));
    }
    /* The same in a party with the wrapped line ("F0 04"), as the game also sends it. */
    for (int k = 0; k < 3; k++) sim_clear(q[k]);
    pump(5200);
    const p2s_status c2 = status();
    for (int i = 0; i < 10; i++) { send_chat_wrapped(q[0], party, q[1]->member_id); send_chat_wrapped(q[0], party, q[2]->member_id); }
    pump(300);
    const p2s_status c3 = status();
    CHECK(sim_count(q[1], PO_ROOM_STREAM) == 5 && sim_count(q[2], PO_ROOM_STREAM) == 5 && c3.chat_dropped - c2.chat_dropped == 10 &&
          !q[0]->disconnected,
          "10 wrapped chat lines at once: 5 reach each member, 5 lines dropped (%d, %d, dropped %llu)",
          sim_count(q[1], PO_ROOM_STREAM), sim_count(q[2], PO_ROOM_STREAM), (unsigned long long)(c3.chat_dropped - c2.chat_dropped));
    CHECK(sim_count(q[0], PO_NOTICE) == 1 && sim_count(q[1], PO_NOTICE) == 0,
          "a new window (5.2 s later): one notice again, to the sender (%d, %d)", sim_count(q[0], PO_NOTICE), sim_count(q[1], PO_NOTICE));
    /* Party chat as the game really sends it between players: a room message (the lobby packet
     * of kind 5) in the party room. */
    for (int k = 0; k < 3; k++) sim_clear(q[k]);
    pump(5200);
    const p2s_status c6 = status();
    for (int i = 0; i < 10; i++) send_lobby_packet_req(q[1], party, 5, 7100u + (uint32_t)i);
    pump(300);
    const p2s_status c7 = status();
    CHECK(sim_count(q[0], PO_EV_ROOM_MSG) == 5 && sim_count(q[2], PO_EV_ROOM_MSG) == 5 && c7.chat_dropped - c6.chat_dropped == 5 &&
          sim_count(q[1], PO_RESULT) == 10 && !q[1]->disconnected,
          "10 party chat lines (room messages) at once: 5 reach each member, 5 dropped, 10 answers (%d, %d, dropped %llu, answers %d)",
          sim_count(q[0], PO_EV_ROOM_MSG), sim_count(q[2], PO_EV_ROOM_MSG), (unsigned long long)(c7.chat_dropped - c6.chat_dropped),
          sim_count(q[1], PO_RESULT));
    CHECK(sim_count(q[1], PO_NOTICE) == 1 && sim_count(q[0], PO_NOTICE) == 0 && sim_count(q[2], PO_NOTICE) == 0,
          "party room-message chat: the sender alone gets one notice (%d; others %d, %d)",
          sim_count(q[1], PO_NOTICE), sim_count(q[0], PO_NOTICE), sim_count(q[2], PO_NOTICE));
    /* 5b. In the lobby a chat line is a room message (the game's lobby packet of kind 5, with a
     * request): 10 at once, 5 reach the others, 5 are dropped quietly, every request still gets
     * its RESULT; arrivals (kind 1) are not chat. */
    sim *l[3] = { p[0], p[1], p[2] };
    for (int k = 0; k < 3; k++) sim_clear(l[k]);
    pump(5200);
    const p2s_status c4 = status();
    for (int i = 0; i < 10; i++) send_lobby_packet_req(l[0], room, 5, 7000u + (uint32_t)i);
    pump(300);
    const p2s_status c5 = status();
    CHECK(sim_count(l[1], PO_EV_ROOM_MSG) == 5 && sim_count(l[2], PO_EV_ROOM_MSG) == 5 && c5.chat_dropped - c4.chat_dropped == 5 &&
          sim_count(l[0], PO_RESULT) == 10 && !l[0]->disconnected && c5.flood_kicks == 0,
          "10 lobby chat lines at once: 5 reach each member, 5 dropped quietly, 10 answers, no kick (%d, %d, dropped %llu, answers %d)",
          sim_count(l[1], PO_EV_ROOM_MSG), sim_count(l[2], PO_EV_ROOM_MSG), (unsigned long long)(c5.chat_dropped - c4.chat_dropped),
          sim_count(l[0], PO_RESULT));
    CHECK(sim_count(l[0], PO_NOTICE) == 1 && sim_count(l[1], PO_NOTICE) == 0 && sim_count(l[2], PO_NOTICE) == 0,
          "lobby chat: the sender alone gets one notice (%d; others %d, %d)",
          sim_count(l[0], PO_NOTICE), sim_count(l[1], PO_NOTICE), sim_count(l[2], PO_NOTICE));
    /* More lines straight after, in the same window: dropped, and no second notice (no spam). */
    for (int k = 0; k < 3; k++) sim_clear(l[k]);
    for (int i = 0; i < 5; i++) send_lobby_packet_req(l[0], room, 5, 7050u + (uint32_t)i);
    pump(300);
    const p2s_status c5b = status();
    CHECK(c5b.chat_dropped - c5.chat_dropped >= 4 && sim_count(l[0], PO_NOTICE) == 0 && sim_count(l[0], PO_RESULT) == 5,
          "5 more lines in the same window: dropped (%llu), no second notice (%d), 5 answers (%d)",
          (unsigned long long)(c5b.chat_dropped - c5.chat_dropped), sim_count(l[0], PO_NOTICE), sim_count(l[0], PO_RESULT));
    for (int k = 0; k < 3; k++) sim_clear(l[k]);
    for (int i = 0; i < 10; i++) send_lobby_packet(l[0], room, 1);
    pump(300);
    CHECK(sim_count(l[1], PO_EV_ROOM_MSG) == 10 && status().chat_dropped == c5b.chat_dropped,
          "10 lobby arrivals (kind 1) are not chat: all reach the others (%d)", sim_count(l[1], PO_EV_ROOM_MSG));
    free_all(p, 12);
    server_down();

    /* 6. A login that never completes is timed out; an idle player stays; malformed messages
     * are dropped without harm. */
    test_config(&cfg);
    server_up(&cfg);
    sim *idle = sim_new("Idle", 9400);
    CHECK(sim_join(idle, 5000), "the idle player joins");
    sim *half = sim_new("Half", 9401);
    sim_connect(half);
    pump_until(&half->connected, 3000);
    CHECK(half->connected && status().connections == 2, "a connection that does not log in is open at first");
    pump(cfg.handshake_ms + 1500);
    CHECK(half->disconnected && status().connections == 1, "a login that never completes is dropped after %d ms (connections %d)",
          cfg.handshake_ms, status().connections);
    pump(cfg.timeout_ms + 2500);
    CHECK(!idle->disconnected && status().players == 1, "an idle player (nothing sent for %d ms) stays", cfg.timeout_ms + 2500);
    static const uint8_t junk[][6] = { { 0xFF }, { PO_ROOM_CREATE, 1 }, { PO_ROOM_DGRAM, 1, 2 }, { PO_MAIL_SEND }, { 0 } };
    for (size_t i = 0; i < sizeof junk / sizeof junk[0]; i++) sim_send(idle, PO_CH_CONTROL, junk[i], 3);
    pump(200);
    send_info_get(idle);
    CHECK(sim_wait(idle, PO_INFO, 2000) != NULL && status().dropped_bad >= 4, "malformed messages are dropped, the server answers on (bad %llu)",
          (unsigned long long)status().dropped_bad);
    sim_free(half);
    sim_free(idle);
    server_down();

    /* 7. The limits change while the server runs (p2s_protect_set). */
    test_config(&cfg);
    cfg.exempt_loopback = 0;
    cfg.ip_max_sessions = 0;
    cfg.ip_connects_per_min = 0;
    server_up(&cfg);
    p2s_protect pr;
    p2s_protect_get(g_srv, &pr);
    CHECK(pr.ip_max_sessions == 0 && pr.chat_lines == cfg.chat_lines, "p2s_protect_get reads the live limits");
    pr.ip_max_sessions = 1;
    pr.chat_seconds = 0;                       /* clamped to 1 */
    CHECK(pr.exempt_loopback == 0, "this PC's own copies are limited in this test");
    pr.exempt_loopback = 5;                    /* any yes is 1 */
    char said[300];
    CHECK(p2s_protect_set(g_srv, "test", &pr, said, sizeof said) == 0 && strstr(said, "live") != NULL, "p2s_protect_set makes limits live");
    p2s_protect back;
    p2s_protect_get(g_srv, &back);
    CHECK(back.exempt_loopback == 1, "exempt_loopback is live and reads back as 1");
    CHECK(back.ip_max_sessions == 1 && back.chat_seconds == 1, "the new limits read back, clamped (chat_seconds %d)", back.chat_seconds);
    pr.exempt_loopback = 0;
    CHECK(p2s_protect_set(g_srv, "test", &pr, said, sizeof said) == 0 && strstr(said, "are limited") != NULL, "this PC's own copies are limited again, live");
    sim *l1 = sim_new("Live", 9500);
    CHECK(sim_join(l1, 5000), "the first connection is let in");
    sim *l2 = sim_new("Live", 9501);
    CHECK(!sim_join(l2, 3000) && l2->refused && l2->refuse_code == PO_E_LIMIT, "the 2nd is refused under the limit set live");
    sim_free(l2);
    pr.ip_max_sessions = 0;
    CHECK(p2s_protect_set(g_srv, "test", &pr, said, sizeof said) == 0, "the limit is turned off live");
    l2 = sim_new("Live", 9502);
    CHECK(sim_join(l2, 5000), "with the limit off the 2nd connection is let in");
    sim_free(l2);
    sim_free(l1);
    server_down();
    g_limits_expected = 0;
}

/* Drop tables (droptables.c) on a made-up table file: list, show, set, the checks, save, revert,
 * reset, a broken saved line skipped, TABLES to a player. */
static void test_droptables(void) {
    printf("droptables: a made-up table, /droptable, droptables.txt, TABLES\n");
    static char out[16 * 1024];
    mkdir_p("test_dt_data");
    remove("test_dt_data/droptables.txt");
    remove("test_dt_data/audit.log");
    {   /* one table (number 5): 3 enemy types, 1 area item, 1 object type */
        uint8_t b[12 + 8 + 3 * 58 + 24 + 72];
        memset(b, 0, sizeof b);
        memcpy(b, "P2DT", 4); b[4] = 1; b[8] = 1;
        uint8_t *t = b + 12;
        t[0] = 5; t[2] = 3; t[4] = 1; t[6] = 1;
        uint8_t *rows = t + 8 + 3 * 16;
        for (int k = 0; k < 3; k++) {   /* the rows hold types 0, 2, 1: a row says its type, not its number */
            rows[42 * k] = (uint8_t)(k ? 3 - k : 0); rows[42 * k + 1] = (uint8_t)k; rows[42 * k + 2] = 0x88; rows[42 * k + 3] = 0x13; }
        FILE *f = fopen("test_dt_data/droptables_game.bin", "wb");
        if (f) { fwrite(b, 1, sizeof b, f); fclose(f); }
        f = fopen("test_dt_data/enemies.txt", "wb");
        if (f) { fputs("1\tTest Beast\n2\tTest Fish\n", f); fclose(f); }
        f = fopen("test_dt_data/areas.txt", "wb");   /* set 1 named (table 5 is in it), set 2 not */
        if (f) { fputs("# test\n1\tTest Field / Other Field\tTest Mission, Second Mission, Third Mission\nbroken\n", f); fclose(f); }
        f = fopen("test_dt_data/droptables.txt", "wb");
        if (f) { fputs("5 enemy 2 100 200 300 0 0 0 0 0 10 20 - - - - -\n5 enemy 9 1 2 3\nnonsense\n", f); fclose(f); }
    }
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_dt_data");
    server_up(&cfg);
    p2s_droptable dt[4];
    CHECK(p2s_droptables(g_srv, dt, 4) == 1 && dt[0].index == 5 && dt[0].enemies == 3 && dt[0].changed == 1,
          "one table read; the good saved line kept, the broken ones skipped (%d changed)", dt[0].changed);
    CHECK(!strcmp(dt[0].area, "Test Field / Other Field (Test Mission, Second Mission)") && !strcmp(dt[0].slot, "levels 100-199, Ranger") &&
              strstr(dt[0].missions, "Third Mission") && strstr(dt[0].label, "Test Field") && strstr(dt[0].label, "Ranger"),
          "the table's area named from areas.txt (%s | %s)", dt[0].label, dt[0].missions);
    CHECK(p2s_command(g_srv, "test", "/droptable list third MISSION", out, sizeof out) == 0 && strstr(out, "  5  Test Field"),
          "/droptable list finds a table by any of its area's missions, case aside (%s)", out);
    CHECK(p2s_command(g_srv, "test", "/droptable list \"set 1\"", out, sizeof out) == 0 && strstr(out, "  5  Test Field") &&
              p2s_command(g_srv, "test", "/droptable list no such place", out, sizeof out) == 0 && !strstr(out, "  5  "),
          "a search by set, and one that finds nothing");
    CHECK(p2s_command(g_srv, "test", "/droptable areas", out, sizeof out) == 0 && strstr(out, "set  1, tables   0- 19: Test Field") &&
              strstr(out, "missions: Test Mission, Second Mission, Third Mission") && strstr(out, "set  2, tables  20- 39: Area set 2"),
          "/droptable areas: the sets by name, an unnamed one by number (%s)", out);
    CHECK(admin_command_role(g_srv, "test", P2S_ROLE_OPERATOR, 1, "/droptable areas", out, sizeof out) == 0 && strstr(out, " 1 Test Field") &&
              strstr(out, " 2 Area set 2;"),
          "/droptable areas from chat (the short form): set numbers and names (%s)", out);
    p2s_droprow r[4];
    CHECK(p2s_droptable_rows(g_srv, 5, P2S_DT_ENEMY, r, 4) == 3 && !strcmp(r[1].name, "Test Fish") && !strcmp(r[2].name, "Test Beast") && r[2].changed &&
              strstr(r[2].line, "5 enemy 2 100 200 300") != NULL,
          "rows named by their type byte, and the saved change (%s)", r[2].line);
    CHECK(p2s_droptable_rows(g_srv, 5, P2S_DT_AREA, r, 4) == 1 && strstr(r[0].what, "100.0% at every enemy level") &&
              p2s_droptable_rows(g_srv, 5, P2S_DT_OBJECT, r, 4) == 1 && strstr(r[0].what, "every box kind: nothing 100.0%"),
          "area and box rows in words: the last area row takes the rest; an empty box gives nothing (%s)", r[0].what);
    CHECK(p2s_command(g_srv, "test", "/droptable set 5 object 0 row 03040500 - - 9000 0 0  03040500 - - 9000 0 0  03040500 - - 9000 0 0  03040500 - - 25000 0 0", out, sizeof out) == 0 &&
              p2s_droptable_rows(g_srv, 5, P2S_DT_OBJECT, r, 4) == 1 && strstr(r[0].what, "box kind 1: 03040500 18.0%, nothing 82.0%") &&
              strstr(r[0].what, "box kind 4: 03040500 50.0%, nothing 50.0%"),
          "box chances as percentages, kinds that differ listed apart (%s)", r[0].what);
    p2s_command(g_srv, "test", "/droptable reset 5", out, sizeof out);
    p2s_command(g_srv, "test", "/droptable revert", out, sizeof out);
    sim *a = try_join("Tabler", 7401);
    simmsg *m = sim_wait(a, PO_TABLES, 3000);
    CHECK(m && m->len == 4 + 5 + 42 && m->data[1] == 1 && m->data[2] == 1 && m->data[4] == 5 && m->data[6] == P2S_DT_ENEMY && m->data[7] == 2,
          "a new player gets TABLES with the changed row");
    CHECK(p2s_command(g_srv, "test", "/droptable set 5 enemy 1 kinds 50001 0 0", out, sizeof out) == 1 && strstr(out, "not a chance"),
          "a chance over 50000 is refused (%s)", out);
    CHECK(p2s_command(g_srv, "test", "/droptable set 5 enemy 1 rareitems 0102A0FF - - - -", out, sizeof out) == 0,
          "an item code (no items.txt: any code) is taken (%s)", out);
    sim_clear(a);
    CHECK(p2s_command(g_srv, "test", "/droptable set 5 enemy 1 kinds 50000 50000 50000", out, sizeof out) == 0 && strstr(out, "live"),
          "kinds changed, live (%s)", out);
    m = sim_wait(a, PO_TABLES, 3000);
    CHECK(m != NULL, "every player gets the new TABLES");
    CHECK(p2s_command(g_srv, "test", "/droptable show 5 enemy 1", out, sizeof out) == 0 && strstr(out, "Test Fish") && strstr(out, "50000 50000 50000"),
          "show (%s)", out);
    CHECK(p2s_command(g_srv, "test", "/droptable save", out, sizeof out) == 0 && file_has("test_dt_data/droptables.txt", "5 enemy 1 50000 50000 50000"),
          "saved in droptables.txt");
    CHECK(file_has("test_dt_data/droptables.txt", "# Test Field / Other Field (Test Mission, Second Mission), levels 100-199, Ranger: Test Fish"),
          "its comments name the area");
    CHECK(p2s_command(g_srv, "test", "/droptable reset all", out, sizeof out) == 0 && p2s_droptables(g_srv, dt, 4) == 1 && dt[0].changed == 0,
          "reset: the game's own, live");
    CHECK(p2s_command(g_srv, "test", "/droptable revert", out, sizeof out) == 0 && p2s_droptables(g_srv, dt, 4) == 1 && dt[0].changed == 2,
          "revert: the saved rows again (%d)", dt[0].changed);
    CHECK(audit_has("droptable", "save", 1), "audited");
    sim_free(a);
    server_down();
}

/* The item spawner (spawn.c): /drop's checks, DROP to the player, DROP_RESULT back, the audit. */
static void test_drops(void) {
    printf("drops: /drop, the DROP message, the game's answer, the audit log\n");
    static char out[4096];
    mkdir_p("test_drops_data");
    remove("test_drops_data/audit.log");
    {   /* a made-up item list in items.txt's format (no game data in the tests) */
        FILE *f = fopen("test_drops_data/items.txt", "wb");
        if (f) {
            fputs("# test\n0102A0FF\tWeapon\tTest Blade\n03040500\tItem\tTest Stone\tvisiphone\n03040600\tItem\tTest Stone Two\nbroken line\n", f);
            fclose(f);
        }
    }
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_drops_data");
    server_up(&cfg);
    uint32_t code = 0;
    char txt[9];
    p2s_item_code_text(0x0102A0FFu, txt);
    CHECK(p2s_item_code_parse("0102a0ff", &code) == 0 && code == 0x0102A0FFu && p2s_item_code_parse("0x0102A0FF", &code) == 0 &&
              !strcmp(txt, "0102A0FF") && p2s_item_code_parse("0102A0F", &code) == -1 && p2s_item_code_parse("monomate", &code) == -1,
          "item codes: 8 hex digits, 0x allowed");
    p2s_command(g_srv, "test", "/help", out, sizeof out);
    CHECK(strstr(out, "/drop") != NULL && strstr(out, "/items") != NULL, "/help lists /drop and /items");
    p2s_item it[8];
    CHECK(p2s_items(g_srv, NULL, NULL, 0) == 3 && p2s_items(g_srv, "stone", it, 8) == 2 && p2s_items(g_srv, "visiphone", it, 8) == 1 &&
              it[0].visiphone && !strcmp(it[0].name, "Test Stone") && p2s_item_name(g_srv, 0x0102A0FFu) &&
              !strcmp(p2s_item_name(g_srv, 0x0102A0FFu), "Test Blade") && p2s_item_name(g_srv, 0x01020304u) == NULL,
          "items.txt: 3 names read (a broken line skipped), search, Visiphone marks");
    CHECK(p2s_command(g_srv, "test", "/items blade", out, sizeof out) == 0 && strstr(out, "0102A0FF") && strstr(out, "Test Blade"),
          "/items finds a name (%s)", out);
    sim *a = try_join("Dropper", 7301);
    CHECK(p2s_command(g_srv, "test", "/drop Nobody 01020304", out, sizeof out) == 1 && strstr(out, "No player"), "no such player");
    CHECK(p2s_command(g_srv, "test", "/drop Dropper monomate", out, sizeof out) == 1 && strstr(out, "No item"), "no such item name");
    CHECK(p2s_command(g_srv, "test", "/drop Dropper 01020304", out, sizeof out) == 1 && strstr(out, "not in a field") &&
              audit_has("drop", "01020304", 0),
          "not in a mission: \"not in a field\", audited (%s)", out);
    const uint32_t ints[PO_INT_ATTRS] = { 1 };
    entered ent;
    const uint32_t req = send_create(a, PO_CLASS_PARTY, 4, PO_RF_AUTO_GRANT, ints, NULL, 0, NULL, 0, NULL);
    CHECK(wait_enter(a, req, &ent, 5000) == 0, "the player opens a party room");
    sim_clear(a);
    CHECK(p2s_command(g_srv, "test", "/drop Dropper stone", out, sizeof out) == 1 && strstr(out, "2 items match"),
          "a name that matches two items is refused (%s)", out);
    CHECK(p2s_command(g_srv, "test", "/drop Dropper test blade", out, sizeof out) == 0 && strstr(out, "answer follows") &&
              strstr(out, "Test Blade"),
          "in a party: asked by name (%s)", out);
    simmsg *m = sim_wait(a, PO_DROP, 3000);
    uint32_t dreq = 0, dcode = 0;
    if (m) {
        po_r r;
        po_r_init(&r, m->data, m->len);
        po_r_u8(&r);
        dreq = po_r_u32(&r);
        po_r_u8(&r);
        dcode = po_r_u32(&r);
        CHECK(po_r_done(&r) && dreq && dcode == 0x0102A0FFu, "DROP carries the item code (%08X)", dcode);
    } else CHECK(0, "the player gets DROP");
    po_w w;
    po_w_init(&w, g_out, sizeof g_out);
    po_w_u8(&w, PO_DROP_RESULT);
    po_w_u32(&w, dreq);
    po_w_u8(&w, PO_DROP_DONE);
    po_w_str(&w, "", PO_TEXT_MAX);
    sim_send_w(a, PO_CH_CONTROL, &w);
    const uint64_t t0 = now_ms();
    while (!audit_has("drop", "0102A0FF", 1) && now_ms() - t0 < 3000) pump(20);
    CHECK(audit_has("drop", "0102A0FF (Test Blade)", 1), "the game's answer \"dropped\" is audited, with the name");
    /* no answer: the server gives up and says so */
    CHECK(p2s_drop(g_srv, "test", a->sid, 0x01020305u, out, sizeof out) == 0, "a second drop is asked");
    sim_close(a);
    const uint64_t t1 = now_ms();
    while (!audit_has("drop", "01020305", 0) && now_ms() - t1 < 3000) pump(20);
    CHECK(audit_has("drop", "01020305", 0), "the player left before answering: audited as not dropped");
    sim_free(a);
    server_down();
}

/* The game's data (src/gamedata.c): the archive cipher's tables are pi's digits, it round-trips,
 * and the LZ77 decoder reads literals, short and long copies and the end mark. No disc needed. */
static void test_gamedata(void) {
    p2g_cipher c;
    const uint8_t key[4] = { 0x6A, 0x01, 0xD0, 0xFE };
    p2g_cipher_init(&c, (const uint8_t *)"", 0);
    CHECK(c.p[0] == 0x243F6A88u && c.p[17] == 0x8979FB1Bu && c.s[0][0] == 0xD1310BA6u && c.s[3][255] == 0x3AC372E6u,
          "the cipher's tables are the digits of pi (%08X %08X %08X %08X)", c.p[0], c.p[17], c.s[0][0], c.s[3][255]);
    p2g_cipher_init(&c, key, 4);
    uint8_t buf[20], orig[20];
    for (int i = 0; i < 20; i++) buf[i] = orig[i] = (uint8_t)(i * 37 + 1);
    p2g_cipher_encrypt(&c, buf, sizeof buf);
    CHECK(memcmp(buf, orig, 16) != 0 && !memcmp(buf + 16, orig + 16, 4), "whole blocks are encrypted, the tail is left");
    p2g_cipher_decrypt(&c, buf, sizeof buf);
    CHECK(!memcmp(buf, orig, sizeof buf), "the cipher round-trips");
    /* flags low bit first: 1 1 1 (A B C), 00 + 1 1 (a short copy of 5 from -3: ABCAB), 1 (D); then
     * 01 + a word (a long copy of 3 from -9: ABC), 01 + 0 (the end). */
    const unsigned w = (unsigned)((8192 - 9) << 3) | (3 - 2);
    const uint8_t src[] = { 0xE7, 'A', 'B', 'C', 0xFD, 'D', 0x0A, (uint8_t)w, (uint8_t)(w >> 8), 0, 0 };
    uint8_t out[32];
    const long n = p2g_lz_decode(src, sizeof src, out, sizeof out);
    CHECK(n == 12 && !memcmp(out, "ABCABCABDABC", 12), "the LZ77 decoder: literals, short and long copies, the end (%ld bytes)", n);
    CHECK(p2g_lz_decode(src, 5, out, sizeof out) < 0, "a cut LZ77 stream is refused");
}

/* ---- The web panel (docs/server-admin.md "Web panel") ---------------------------------------- */

static char g_resp[256 * 1024];
static char g_cookie[100];      /* "p2sweb=<token>" of the last login that set one */
static char g_csrf[80];

/* One request through the panel's handler, from `ip`: its status; the response in g_resp. */
static int web_req(uint32_t ip, const char *method, const char *path, const char *headers, const char *body) {
    static char req[80000];
    snprintf(req, sizeof req, "%s %s HTTP/1.1\r\nHost: 127.0.0.1:29080\r\n%s%s%s\r\n%s", method, path, headers ? headers : "",
             body ? "Content-Type: application/x-www-form-urlencoded\r\n" : "", "", body ? body : "");
    if (body) {   /* its Content-Length, before the blank line */
        char *blank = strstr(req, "\r\n\r\n");
        static char tail[80000];
        snprintf(tail, sizeof tail, "%s", blank + 2);
        snprintf(blank + 2, sizeof req - (size_t)(blank + 2 - req), "Content-Length: %zu\r\n%s", strlen(body), tail);
    }
    size_t n = 0;
    char *r = web_handle(g_srv, ip, req, strlen(req), &n);
    g_resp[0] = '\0';
    if (!r) return -1;
    snprintf(g_resp, sizeof g_resp, "%.*s", (int)n, r);
    free(r);
    int status = 0;
    sscanf(g_resp, "HTTP/1.1 %d", &status);
    return status;
}

/* the session's headers: the cookie and, with csrf, the token */
static const char *web_auth(int csrf) {
    static char h[300];
    snprintf(h, sizeof h, "Cookie: %s\r\n%s%s%s", g_cookie, csrf ? "X-CSRF-Token: " : "", csrf ? g_csrf : "", csrf ? "\r\n" : "");
    return h;
}

static int web_login(uint32_t ip, const char *name, const char *pw) {
    char body[200];
    snprintf(body, sizeof body, "name=%s&password=%s", name, pw);
    const int st = web_req(ip, "POST", "/api/login", NULL, body);
    const char *c = strstr(g_resp, "Set-Cookie: p2sweb=");
    if (st == 200 && c) {
        snprintf(g_cookie, sizeof g_cookie, "%.90s", c + 12);
        g_cookie[strcspn(g_cookie, ";")] = '\0';
        const char *t = strstr(g_resp, "\"csrf\":\"");
        if (t) { snprintf(g_csrf, sizeof g_csrf, "%.64s", t + 8); }
    }
    return st;
}

static uint32_t web_session_of(const char *name) {
    p2s_player l[16];
    const int n = p2s_players(g_srv, l, 16);
    for (int i = 0; i < n; i++) if (!strcmp(l[i].name, name)) return l[i].session;
    return 0;
}
static int web_muted(const char *name) {
    p2s_player l[16];
    const int n = p2s_players(g_srv, l, 16);
    for (int i = 0; i < n; i++) if (!strcmp(l[i].name, name)) return l[i].muted;
    return -1;
}
static int web_audit_by(const char *by, const char *action, int ok) {
    p2s_audit_entry e[64];
    const int n = p2s_audit(g_srv, NULL, e, 64);
    for (int i = 0; i < n; i++) if (!strcmp(e[i].by, by) && !strcmp(e[i].action, action) && e[i].ok == ok) return 1;
    return 0;
}

static void test_web(void) {
    printf("web: HTTP parsing, size limits, login, its limits, sessions, CSRF, permissions, kick and mute, the socket\n");
    static char out[8192];
    const uint32_t LOCAL = 0x7f000001u, LAN = 0x0a000005u, LAN2 = 0x0a000006u;

    /* Framing, before any server state. */
    CHECK(web_request_len("GET / HTTP/1.1\r\nHost: a\r\n", 25) == 0, "a request without its blank line is not whole yet");
    CHECK(web_request_len("GET / HTTP/1.1\r\nHost: a\r\n\r\n", 27) == 27, "a GET is whole at its blank line");
    CHECK(web_request_len("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nab", 41) == 0 &&
              web_request_len("POST /x HTTP/1.1\r\nContent-Length: 5\r\n\r\nabcde", 44) == 44, "a POST is whole with its body");
    CHECK(web_request_len("POST /x HTTP/1.1\r\nContent-Length: 70000\r\n\r\n", 44) == -413, "a body over 64 KB is refused (413)");
    CHECK(web_request_len("POST /x HTTP/1.1\r\ncontent-length: 1\r\nContent-Length: 1\r\n\r\nab", 61) == -400, "two Content-Lengths: 400");
    CHECK(web_request_len("POST /x HTTP/1.1\r\nContent-Length: -1\r\n\r\n", 41) == -400, "a negative Content-Length: 400");
    CHECK(web_request_len("POST /x HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n", 48) == -501, "chunked bodies are not taken (501)");
    {
        static char big[6000];
        memset(big, 'a', sizeof big - 1);
        memcpy(big, "GET / HTTP/1.1\r\nX: ", 19);
        CHECK(web_request_len(big, sizeof big - 1) == -431, "headers over 4 KB are refused (431)");
    }

    mkdir_p("test_web_data");
    remove("test_web_data/accounts.txt");
    remove("test_web_data/bans.txt");
    remove("test_web_data/mutes.txt");
    remove("test_web_data/audit.log");
    p2s_config cfg;
    p2s_config_defaults(&cfg);
    CHECK(!cfg.web_panel && !strcmp(cfg.web_bind, "127.0.0.1") && cfg.web_port == 29080, "the panel is off by default; 127.0.0.1, port 29080");
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_web_data");
    cfg.accounts = P2S_ACCOUNTS_OPTIONAL;
    cfg.login_iterations = 10000;
    cfg.handshake_ms = 5000;
    cfg.login_fails_ip = 3;
    cfg.login_fails_account = 3;
    cfg.web_panel = 1;
    cfg.web_port = g_port + 7;
    server_up(&cfg);
    p2s_account_create(g_srv, "test", "Boss1", "bosspass", P2S_ROLE_ADMIN, out, sizeof out);
    p2s_account_create(g_srv, "test", "Mod1", "modpass1", P2S_ROLE_MODERATOR, out, sizeof out);
    p2s_account_create(g_srv, "test", "Boss2", "bosspass", P2S_ROLE_ADMIN, out, sizeof out);
    p2s_account_create(g_srv, "test", "Plain1", "plainpass", P2S_ROLE_PLAYER, out, sizeof out);

    /* Requests the panel never answers with content. */
    CHECK(web_req(LOCAL, "GET", "/", NULL, NULL) == 200 && strstr(g_resp, "text/html") && strstr(g_resp, "<title>InfinityPlus1 Server</title>"),
          "GET / serves the page, built in");
    CHECK(strstr(g_resp, "Content-Security-Policy: default-src 'none'") && strstr(g_resp, "X-Content-Type-Options: nosniff") &&
              strstr(g_resp, "Cache-Control: no-store"), "with a strict CSP, nosniff and no-store");
    CHECK(web_req(LOCAL, "GET", "/app.js", NULL, NULL) == 200 && web_req(LOCAL, "GET", "/app.css", NULL, NULL) == 200, "its script and style");
    CHECK(web_req(LOCAL, "PUT", "/", NULL, NULL) == 405 && strstr(g_resp, "Allow: GET, POST"), "PUT: 405, only GET and POST");
    CHECK(web_req(LOCAL, "HEAD", "/", NULL, NULL) == 405 && web_req(LOCAL, "DELETE", "/api/me", NULL, NULL) == 405, "HEAD, DELETE: 405");
    CHECK(web_req(LOCAL, "GET", "/server_tests.log", NULL, NULL) == 404 && web_req(LOCAL, "GET", "/../test_web_data/accounts.txt", NULL, NULL) == 404 &&
              web_req(LOCAL, "GET", "/api/../app.js", NULL, NULL) == 401 && !strstr(g_resp, "Boss1"), "nothing from disk: other paths are 404");
    {
        size_t n;
        char *r = web_handle(g_srv, LOCAL, "GET / HTTP/1.1\r\nHost: evil.example:29080\r\n\r\n", 45, &n);
        CHECK(r && !strncmp(r, "HTTP/1.1 400", 12), "a Host that is a name (DNS rebinding) is refused");
        free(r);
        r = web_handle(g_srv, LOCAL, "GET / HTTP/1.1\r\n\r\n", 18, &n);
        CHECK(r && !strncmp(r, "HTTP/1.1 400", 12), "no Host: refused");
        free(r);
        r = web_handle(g_srv, LOCAL, "GET / HTTP/1.1\r\nHost: localhost:29080\r\n X-folded: 1\r\n\r\n", 54, &n);
        CHECK(r && !strncmp(r, "HTTP/1.1 400", 12), "a folded header line is refused");
        free(r);
        r = web_handle(g_srv, LOCAL, "GARBAGE\r\nHost: localhost\r\n\r\n", 29, &n);
        CHECK(r && !strncmp(r, "HTTP/1.1 400", 12), "a request line that is not HTTP: 400");
        free(r);
    }

    /* Login. */
    CHECK(web_req(LOCAL, "GET", "/api/me", NULL, NULL) == 401 && web_req(LOCAL, "GET", "/api/players", NULL, NULL) == 401,
          "the API needs a login");
    CHECK(web_login(LOCAL, "Mod1", "wrongpass") == 401 && strstr(g_resp, "Wrong account name or password"), "a wrong password: 401");
    CHECK(web_audit_by("Mod1 (web)", "web login", 0), "a refused login is in the audit log");
    CHECK(web_login(LOCAL, "Nobody", "whatever1") == 401 && strstr(g_resp, "Wrong account name or password"),
          "an unknown account gets the same answer");
    CHECK(web_login(LOCAL, "Plain1", "plainpass") == 403 && !strstr(g_resp, "Set-Cookie"), "a player's account cannot log in");
    CHECK(web_req(LOCAL, "POST", "/api/login", "Origin: http://evil.example\r\n", "name=Mod1&password=modpass1") == 403,
          "a login from another site's page (Origin) is refused");
    g_cookie[0] = '\0';
    CHECK(web_login(LOCAL, "mod1", "modpass1") == 200 && g_cookie[0] && strlen(g_csrf) == 64, "a moderator logs in (any case of the name)");
    CHECK(strstr(g_resp, "; HttpOnly; SameSite=Strict") && strstr(g_resp, "\"role\":\"moderator\"") && strstr(g_resp, "\"name\":\"Mod1\""),
          "the cookie is HttpOnly and SameSite=Strict; the answer names the account and role");
    CHECK(web_audit_by("Mod1 (web)", "web login", 1), "the login is in the audit log");
    CHECK(!file_has("test_web_data/audit.log", "modpass1"), "the password is in no log");
    CHECK(web_req(LOCAL, "GET", "/api/me", web_auth(0), NULL) == 200, "the cookie opens the session");
    CHECK(web_req(LAN, "GET", "/api/me", web_auth(0), NULL) == 401, "the same cookie from another address does not");
    char mod_cookie[100], mod_csrf[80];
    snprintf(mod_cookie, sizeof mod_cookie, "%s", g_cookie);
    snprintf(mod_csrf, sizeof mod_csrf, "%s", g_csrf);
    /* that address ended the session (another address): log in again */
    CHECK(web_login(LOCAL, "Mod1", "modpass1") == 200 && strcmp(g_cookie, mod_cookie), "a new login, a new session");

    /* Login limits: per account, and per address (the guard's counts, as the game's logins). */
    for (int i = 0; i < 3; i++) web_login(LAN, "Boss1", "nopenope");
    CHECK(web_login(LAN2, "Boss1", "bosspass") == 401 && strstr(g_resp, "Too many wrong passwords for the account Boss1"),
          "after 3 wrong passwords the account waits, even with the right one (\"%s\")", strstr(g_resp, "\r\n\r\n") ? strstr(g_resp, "\r\n\r\n") + 4 : "");
    CHECK(web_login(LAN, "Mod1", "modpass1") == 401 && strstr(g_resp, "Too many wrong passwords from your address"),
          "and the address that sent them waits for every account");
    p2s_status st;
    p2s_get_status(g_srv, &st);
    CHECK(st.login_fails >= 5 && st.login_limited >= 2, "counted with the game's logins (%llu wrong, %llu limited)",
          (unsigned long long)st.login_fails, (unsigned long long)st.login_limited);

    /* CSRF and form rules on changes. */
    sim *v = try_join("Vic", 9701);
    sim *boss = acct_join("BossChar", 9702, "Boss2", "bosspass");
    CHECK(v->welcomed && boss->welcomed, "a guest and an admin in the game");
    const uint32_t vs = web_session_of("Vic"), bs = web_session_of("BossChar");
    char body[300];
    snprintf(body, sizeof body, "session=%u&reason=spam", vs);
    CHECK(web_req(LOCAL, "POST", "/api/kick", web_auth(0), body) == 403 && strstr(g_resp, "out of date"), "a change without the CSRF token: 403");
    {
        char h[300];
        snprintf(h, sizeof h, "Cookie: %s\r\nX-CSRF-Token: %s\r\n", g_cookie, mod_csrf);
        CHECK(web_req(LOCAL, "POST", "/api/kick", h, body) == 403, "an old session's token: 403");
        snprintf(h, sizeof h, "%sOrigin: http://evil.example\r\n", web_auth(1));
        CHECK(web_req(LOCAL, "POST", "/api/kick", h, body) == 403, "a change from another site's page (Origin): 403");
        snprintf(h, sizeof h, "%sOrigin: http://127.0.0.1:29080\r\n", web_auth(1));
        CHECK(web_req(LOCAL, "POST", "/api/mute", h, "session=abc") == 400, "a session that is not a number: 400");
    }
    {
        char req[600];
        snprintf(req, sizeof req, "POST /api/kick HTTP/1.1\r\nHost: 127.0.0.1\r\n%sContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}", web_auth(1));
        size_t n;
        char *r = web_handle(g_srv, LOCAL, req, strlen(req), &n);
        CHECK(r && !strncmp(r, "HTTP/1.1 415", 12), "a change that is not a form: 415");
        free(r);
    }
    {
        static char longb[3000];
        snprintf(longb, sizeof longb, "session=%u&reason=", vs);
        memset(longb + strlen(longb), 'x', 300);
        CHECK(web_req(LOCAL, "POST", "/api/kick", web_auth(1), longb) == 400 && web_session_of("Vic") == vs, "a reason over 127 bytes: 400");
        snprintf(body, sizeof body, "session=%u&time=forever", vs);
        CHECK(web_req(LOCAL, "POST", "/api/mute", web_auth(1), body) == 400, "a time the commands do not take: 400");
        snprintf(body, sizeof body, "session=%u&reason=a%%0Akick%%201", vs);
        CHECK(web_req(LOCAL, "POST", "/api/mute", web_auth(1), body) == 400 && web_muted("Vic") == 0, "a line break in a field: 400");
    }

    /* Permissions: a moderator's chat commands, no more. */
    CHECK(web_req(LOCAL, "GET", "/api/status", web_auth(0), NULL) == 403, "a moderator cannot see the status (as /status)");
    CHECK(web_req(LOCAL, "GET", "/api/players", web_auth(0), NULL) == 200 && strstr(g_resp, "\"name\":\"Vic\"") && strstr(g_resp, "\"account\":\"Boss2\""),
          "a moderator lists the players");
    snprintf(body, sizeof body, "session=%u&reason=test", bs);
    CHECK(web_req(LOCAL, "POST", "/api/mute", web_auth(1), body) == 200 && strstr(g_resp, "\"ok\":false") && strstr(g_resp, "Not allowed") &&
              web_muted("BossChar") == 0, "a moderator cannot mute an admin");
    CHECK(web_req(LOCAL, "POST", "/api/kick", web_auth(1), body) == 200 && strstr(g_resp, "\"ok\":false") && web_session_of("BossChar") == bs,
          "nor kick one");
    snprintf(body, sizeof body, "session=%u&time=5&reason=spamming+the+lobby", vs);
    CHECK(web_req(LOCAL, "POST", "/api/mute", web_auth(1), body) == 200 && strstr(g_resp, "\"ok\":true") && web_muted("Vic") == 1,
          "a moderator mutes a guest");
    CHECK(web_audit_by("Mod1 (web)", "mute", 1), "the audit log names the account and (web)");
    CHECK(web_req(LOCAL, "GET", "/api/players", web_auth(0), NULL) == 200 && strstr(g_resp, "\"muted\":true"), "the list shows the mute");
    snprintf(body, sizeof body, "session=%u", vs);
    CHECK(web_req(LOCAL, "POST", "/api/unmute", web_auth(1), body) == 200 && strstr(g_resp, "\"ok\":true") && web_muted("Vic") == 0 &&
              web_audit_by("Mod1 (web)", "unmute", 1), "and unmutes");
    snprintf(body, sizeof body, "session=%u&reason=bye", vs);
    CHECK(web_req(LOCAL, "POST", "/api/kick", web_auth(1), body) == 200 && strstr(g_resp, "\"ok\":true") && web_audit_by("Mod1 (web)", "kick", 1),
          "and kicks");
    pump(300);
    CHECK(web_session_of("Vic") == 0, "the kicked player is gone");

    /* A role taken away ends the session at once. */
    p2s_account_role(g_srv, "test", "Mod1", P2S_ROLE_PLAYER, out, sizeof out);
    CHECK(web_req(LOCAL, "GET", "/api/players", web_auth(0), NULL) == 401, "a moderator made a player is logged out");
    p2s_account_role(g_srv, "test", "Mod1", P2S_ROLE_MODERATOR, out, sizeof out);
    CHECK(web_req(LOCAL, "GET", "/api/players", web_auth(0), NULL) == 401, "and the old session stays ended");

    /* An admin: the status, a ban; logout. */
    char adm[100];
    CHECK(web_login(LAN2, "Boss1", "bosspass") == 401, "the admin's account still waits after its wrong passwords");

    CHECK(web_login(LOCAL, "Boss2", "bosspass") == 200 && strstr(g_resp, "\"role\":\"admin\""), "an admin logs in");
    snprintf(adm, sizeof adm, "%s", g_cookie);
    CHECK(web_req(LOCAL, "GET", "/api/status", web_auth(0), NULL) == 200 && strstr(g_resp, "\"players\":1") && strstr(g_resp, "\"max_players\":100"),
          "an admin sees the status");
    sim *w2 = try_join("Wes", 9703);
    const uint32_t ws = web_session_of("Wes");
    snprintf(body, sizeof body, "session=%u&kind=device&time=2h&reason=cheating", ws);
    CHECK(w2->welcomed && web_req(LOCAL, "POST", "/api/ban", web_auth(1), body) == 200 && strstr(g_resp, "\"ok\":true") &&
              web_audit_by("Boss2 (web)", "ban", 1), "an admin bans a player's PC for 2 hours");
    pump(300);
    CHECK(web_session_of("Wes") == 0, "the banned player is gone");
    CHECK(web_req(LOCAL, "POST", "/api/logout", web_auth(1), "x=1") == 200 && strstr(g_resp, "Max-Age=0"), "logout");
    CHECK(web_req(LOCAL, "GET", "/api/me", web_auth(0), NULL) == 401, "the session is gone after logout");

    /* The socket: a real browser-like request to the port, on the server's own service loop. */
    {
#ifdef _WIN32
        SOCKET fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
        int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
        struct sockaddr_in a;
        memset(&a, 0, sizeof a);
        a.sin_family = AF_INET;
        a.sin_port = htons((uint16_t)(g_port + 7));
        a.sin_addr.s_addr = htonl(0x7f000001u);
        int got = 0;
        static char rb[64 * 1024];
        if (connect(fd, (struct sockaddr *)&a, sizeof a) == 0) {
            static const char rq[] = "GET / HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n";
            send(fd, rq, (int)strlen(rq), 0);
#ifdef _WIN32
            u_long on = 1;
            ioctlsocket(fd, FIONBIO, &on);
#else
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
#endif
            const uint64_t until = now_ms() + 3000;
            while (now_ms() < until) {
                pump(2);
                const int r = (int)recv(fd, rb + got, (int)(sizeof rb - 1 - got), 0);
                if (r == 0) break;
                if (r > 0) got += r;
            }
            rb[got] = '\0';
        }
        CHECK(got > 0 && !strncmp(rb, "HTTP/1.1 200", 12) && strstr(rb, "</html>"), "over TCP: the whole page, then the connection closes (%d bytes)", got);
#ifdef _WIN32
        closesocket(fd);
#else
        close(fd);
#endif
        /* A stalled client: half a request, then nothing. It is dropped after 5 s; others are served meanwhile. */
#ifdef _WIN32
        SOCKET st2 = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#else
        int st2 = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
        connect(st2, (struct sockaddr *)&a, sizeof a);
        send(st2, "GET / HTTP/1.1\r\nHo", 18, 0);
        const uint64_t t0 = now_ms();
        int closed = 0;
        uint64_t slowest = 0;
#ifdef _WIN32
        u_long on2 = 1;
        ioctlsocket(st2, FIONBIO, &on2);
#else
        fcntl(st2, F_SETFL, fcntl(st2, F_GETFL, 0) | O_NONBLOCK);
#endif
        while (now_ms() - t0 < 8000) {
            const uint64_t s0 = now_ms();
            pump(5);
            if (now_ms() - s0 > slowest) slowest = now_ms() - s0;
            char c;
            const int r = (int)recv(st2, &c, 1, 0);
#ifdef _WIN32
            if (r == 0 || (r < 0 && WSAGetLastError() != WSAEWOULDBLOCK)) { closed = 1; break; }
#else
            if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { closed = 1; break; }
#endif
        }
        const uint64_t took = now_ms() - t0;
        CHECK(slowest < 500, "the service loop never waits on the stalled client (slowest round %llu ms)", (unsigned long long)slowest);
        CHECK(closed && took >= 4500 && took < 7000, "a stalled request is dropped after 5 s (%llu ms)", (unsigned long long)took);
#ifdef _WIN32
        closesocket(st2);
#else
        close(st2);
#endif
    }
    server_down();

    /* Off: nothing listens. */
    p2s_config off;
    test_config(&off);
    server_up(&off);
    CHECK(g_srv && !g_srv->web, "with web_panel off nothing listens");
    server_down();
}

/* The web panel's other pages: each one's API, with the roles of the chat commands. */
static void web_as(const char *cookie, const char *csrf) {
    snprintf(g_cookie, sizeof g_cookie, "%s", cookie);
    snprintf(g_csrf, sizeof g_csrf, "%s", csrf);
}
static int web_get(const char *path) { return web_req(0x7f000001u, "GET", path, web_auth(0), NULL); }
static int web_post(const char *path, const char *body) { return web_req(0x7f000001u, "POST", path, web_auth(1), body); }
static int web_okay(void) { return strstr(g_resp, "\"ok\":true") != NULL; }

static void test_web_pages(void) {
    printf("web pages: rates, announce, items, drop tables, player texts, bans, audit, protection, accounts, plugins\n");
    static char out[8192];
    mkdir_p("test_webp_data");
    remove("test_webp_data/accounts.txt");
    remove("test_webp_data/bans.txt");
    remove("test_webp_data/audit.log");
    remove("test_webp_data/notices.txt");
    remove("test_webp_data/rates.txt");
    remove("test_webp_data/plugins_whitelist.txt");
    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_webp_data");
    cfg.login_iterations = 10000;
    cfg.web_panel = 1;
    cfg.web_port = g_port + 7;
    server_up(&cfg);
    char url[96];
    CHECK(p2s_web_url(g_srv, url, sizeof url) == 0 && !strncmp(url, "http://127.0.0.1:", 17), "p2s_web_url says where (%s)", url);
    p2s_account_create(g_srv, "test", "Boss1", "bosspass", P2S_ROLE_ADMIN, out, sizeof out);
    p2s_account_create(g_srv, "test", "Mod1", "modpass1", P2S_ROLE_MODERATOR, out, sizeof out);
    char admin[100], admin_csrf[80], mod[100], mod_csrf[80];
    web_login(0x7f000001u, "Boss1", "bosspass");
    snprintf(admin, sizeof admin, "%s", g_cookie);
    snprintf(admin_csrf, sizeof admin_csrf, "%s", g_csrf);
    web_login(0x7f000001u, "Mod1", "modpass1");
    snprintf(mod, sizeof mod, "%s", g_cookie);
    snprintf(mod_csrf, sizeof mod_csrf, "%s", g_csrf);
    CHECK(strlen(admin) > 60 && strlen(mod) > 60 && strcmp(admin, mod), "an admin and a moderator logged in");

    /* A moderator: what their chat commands allow, nothing more. */
    web_as(mod, mod_csrf);
    CHECK(web_get("/api/rates") == 403 && strstr(g_resp, "Not allowed: /rates is for an admin"), "moderator: no Rates (as /rates)");
    CHECK(web_get("/api/items") == 403 && web_get("/api/droptables") == 403 && web_post("/api/drop", "session=1&code=00010000") == 403,
          "moderator: no item spawner or drop tables");
    CHECK(web_get("/api/texts") == 403 && web_get("/api/protect") == 403 && web_post("/api/protect_set", "chat_lines=1") == 403,
          "moderator: no Player texts or Protection (no command: admins)");
    CHECK(web_get("/api/accounts") == 403 && web_get("/api/plugins") == 403 && web_post("/api/plugins_mode", "mode=refuse") == 403 &&
              p2s_plugins_get(g_srv) == P2S_PLUGINS_ALLOW, "moderator: no Accounts or Plugins");
    CHECK(web_get("/api/bans") == 200 && web_get("/api/audit") == 200, "moderator: Bans and the Audit log");
    CHECK(web_post("/api/ban_target", "kind=ip&target=10.1.2.3&time=30m&reason=spam") == 200 && web_okay(), "moderator: bans an address");
    CHECK(web_post("/api/announce_preview", "text=Hello+there") == 200 && strstr(g_resp, "\"ascii\":\"Hello there\"") && strstr(g_resp, "\"max\":127"),
          "moderator: the announcement's preview");
    CHECK(web_post("/api/announce", "text=Maintenance+soon&colour=red") == 200 && web_okay() && web_audit_by("Mod1 (web)", "announce", 1),
          "moderator: announces (audited)");
    CHECK(web_post("/api/announce", "text=x&colour=nocolour") == 400, "a colour that is none: 400");

    /* An admin. */
    web_as(admin, admin_csrf);
    /* Rates */
    CHECK(web_get("/api/rates") == 200 && strstr(g_resp, "\"key\":\"experience\"") && strstr(g_resp, "\"key\":\"type_points\""), "admin: the rates");
    CHECK(web_post("/api/rates_set", "experience=2&meseta=150%25") == 200 && web_okay(), "admin: rates made live");
    p2s_rates live, saved;
    p2s_rates_get(g_srv, &live, &saved);
    CHECK(live.v[P2S_RATE_EXP] == 2.0 && live.v[P2S_RATE_MESETA] == 1.5 && live.v[P2S_RATE_DROP] == 1.0 && saved.v[P2S_RATE_EXP] == 1.0,
          "live: experience 2, meseta 1.5, the rest kept; not saved");
    CHECK(web_post("/api/rates_set", "drop=lots") == 400, "a rate that is no number: 400");
    CHECK(web_post("/api/rates_save", "x=1") == 200 && web_okay() && file_has("test_webp_data/rates.txt", "experience = 2"), "saved to rates.txt");
    web_post("/api/rates_set", "experience=5");
    CHECK(web_post("/api/rates_revert", "x=1") == 200 && (p2s_rates_get(g_srv, &live, NULL), live.v[P2S_RATE_EXP] == 2.0), "back to the saved ones");
    /* Item spawner, drop tables (no game data in this folder) */
    CHECK(web_get("/api/items?q=saber") == 200 && strstr(g_resp, "\"total\":0"), "admin: item search (no items.txt: none)");
    CHECK(web_post("/api/drop", "session=999&code=00010000") == 200 && !web_okay(), "a drop for no such player: refused");
    CHECK(web_post("/api/drop", "session=1&code=zz") == 400, "a code that is not hex: 400");
    CHECK(web_get("/api/droptables") == 200 && strstr(g_resp, "\"tables\":[]"), "admin: drop tables (none without the game's data)");
    CHECK(web_get("/api/droprows?table=1&kind=2") == 404, "rows of no table: 404");
    /* Player texts */
    CHECK(web_post("/api/text_set", "which=notices&text=Welcome%21%0ALine+two") == 200 && web_okay() &&
              file_has("test_webp_data/notices.txt", "Welcome!\nLine two") && web_audit_by("Boss1 (web)", "player text", 1),
          "admin: the Notices saved, line breaks kept, audited");
    CHECK(web_get("/api/texts") == 200 && strstr(g_resp, "\"notices\":\"Welcome!\\u000aLine two\""), "and read back");
    {
        static char big[60000];
        strcpy(big, "which=terms&text=");
        memset(big + strlen(big), 'a', 16500);
        CHECK(web_post("/api/text_set", big) == 413, "a text over 16 KB: 413");
    }
    CHECK(web_post("/api/text_set", "which=../../x&text=a") == 400, "only the two texts");
    /* Bans */
    CHECK(web_post("/api/ban_target", "kind=device&target=00112233445566778899aabbccddeeff&time=2h&reason=cheat") == 200 && web_okay(),
          "admin: bans a device id");
    CHECK(web_get("/api/bans") == 200 && strstr(g_resp, "00112233445566778899aabbccddeeff") && strstr(g_resp, "10.1.2.3"), "the bans list");
    {
        const char *id = strstr(g_resp, "{\"id\":");
        char body[40];
        snprintf(body, sizeof body, "id=%d", id ? atoi(id + 6) : 0);
        CHECK(web_post("/api/unban", body) == 200 && web_okay() && web_audit_by("Boss1 (web)", "unban", 1), "admin: unbans");
    }
    CHECK(web_post("/api/ban_target", "kind=ip&target=1.2.3.4+kick&time=") == 400, "a target with a space: 400");
    /* Audit log */
    CHECK(web_get("/api/audit?q=unban&n=5") == 200 && strstr(g_resp, "\"action\":\"unban\"") && !strstr(g_resp, "\"action\":\"announce\""),
          "admin: the audit log, searched");
    /* Protection */
    CHECK(web_get("/api/protect") == 200 && strstr(g_resp, "\"key\":\"chat_lines\",\"value\":5"), "admin: the protection limits");
    CHECK(web_post("/api/protect_set", "chat_lines=7&ip_sessions=0") == 200 && web_okay(), "admin: limits made live");
    p2s_protect pr;
    p2s_protect_get(g_srv, &pr);
    CHECK(pr.chat_lines == 7 && pr.ip_max_sessions == 0 && pr.msg_rate == 50, "chat_lines 7, ip_sessions off, the rest kept");
    CHECK(web_post("/api/protect_set", "msg_rate=-3") == 400, "a limit that is no whole number: 400");
    /* Accounts */
    CHECK(web_get("/api/accounts") == 200 && strstr(g_resp, "\"name\":\"Mod1\"") && strstr(g_resp, "Only the server's operator can change this"),
          "admin: the accounts; the settings read only, with the note");
    CHECK(web_post("/api/account", "op=create&name=Newbie&arg=newpass1") == 200 && web_okay() && accounts_role_of("Newbie") == P2S_ROLE_PLAYER,
          "admin: makes an account");
    CHECK(!file_has("test_webp_data/audit.log", "newpass1"), "its password is in no log");
    CHECK(web_post("/api/account", "op=role&name=Newbie&arg=moderator") == 200 && web_okay() && accounts_role_of("Newbie") == P2S_ROLE_MODERATOR,
          "admin: makes a moderator");
    CHECK(web_post("/api/account", "op=role&name=Newbie&arg=admin") == 200 && !web_okay() && accounts_role_of("Newbie") == P2S_ROLE_MODERATOR,
          "admin: cannot make an admin (the operator's)");
    CHECK(web_post("/api/account_settings", "mode=required") == 403 && strstr(g_resp, "Only the server's operator"), "nor change the accounts settings");
    CHECK(web_post("/api/reload", "x=1") == 403, "nor reload");
    CHECK(web_post("/api/account", "op=rename&name=Newbie&arg=Oldie") == 200 && web_okay() && accounts_role_of("Oldie") == P2S_ROLE_MODERATOR,
          "admin: renames");
    CHECK(web_post("/api/account", "op=password&name=Oldie&arg=12") == 400, "a password too short: 400");
    CHECK(web_post("/api/account", "op=remove&name=Oldie") == 200 && web_okay() && accounts_role_of("Oldie") == -1, "admin: removes");
    CHECK(web_post("/api/account", "op=remove&name=Boss1") == 200 && !web_okay() && accounts_role_of("Boss1") == P2S_ROLE_ADMIN,
          "admin: cannot remove an admin");
    /* Plugins */
    CHECK(web_get("/api/plugins") == 200 && strstr(g_resp, "\"mode\":\"allow\"") && strstr(g_resp, "\"seen\":[]"), "admin: the plugins");
    CHECK(web_post("/api/plugins_mode", "mode=whitelist") == 200 && web_okay() && p2s_plugins_get(g_srv) == P2S_PLUGINS_WHITELIST,
          "admin: the plugin setting");
    CHECK(web_post("/api/plugin_on", "sha256=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa") == 400 &&
              p2s_plugins_whitelist(g_srv, NULL, 0) == 0, "a plugin no game has had cannot be added from the web");
    web_post("/api/plugins_mode", "mode=allow");
    server_down();
}

/* Make game data from disc (/gamedata, the window's Drop tables page, the web panel). With
 * PSP2I_TEST_ISO naming the game's disc image, also a real make (read only). */
static void put_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    if (f) { fputs(text, f); fclose(f); }
}
/* wait for a make started with p2s_gamedata_make (1): the longest service round meanwhile in *slowest */
static int gd_wait(uint64_t *slowest) {
    const uint64_t until = now_ms() + 30000;
    *slowest = 0;
    while (p2s_gamedata_state(g_srv, NULL, NULL, 0) && now_ms() < until) {
        const uint64_t t = now_ms();
        pump(2);
        if (now_ms() - t > *slowest) *slowest = now_ms() - t;
    }
    pump(300);   /* (housekeeping moves the files in) */
    return p2s_gamedata_state(g_srv, NULL, NULL, 0) == 0;
}
static void test_gamedata_make(void) {
    printf("gamedata: Make game data from disc (finding the disc, asking first, all or nothing, roles, the web)\n");
    static char out[4096];
    mkdir_p("test_gd_data");
    mkdir_p("test_gd_discs");
    static const char *const F[] = { "items.txt", "droptables_game.bin", "enemies.txt", "areas.txt", "droptables.txt", "accounts.txt", "audit.log" };
    for (int i = 0; i < 7; i++) { char p[80]; snprintf(p, sizeof p, "test_gd_data/%s", F[i]); remove(p); }
    /* disc images by their ID: another game's, and one that says PSP2i but holds no game */
    put_text("test_gd_discs/a_other.iso", "....ULUS-10529|0123456789ABCDEF|0001|G");
    put_text("test_gd_discs/b_psp2i.iso", "....NPJH-50332|0123456789ABCDEF|0001|G");
    char found[600], id[16];
    CHECK(p2g_disc_id("test_gd_discs/a_other.iso", id, sizeof id) == 0 && !strcmp(id, "ULUS-10529"), "a disc's ID (%s)", id);
    CHECK(p2g_find_disc("test_gd_discs", found, sizeof found) == 0 && strstr(found, "b_psp2i.iso"), "the PSP2i image is found by its ID, not the first one (%s)", found);
    CHECK(p2g_find_disc("test_gd_data", found, sizeof found) != 0, "a folder with none: none");

    p2s_config cfg;
    test_config(&cfg);
    snprintf(cfg.data_dir, sizeof cfg.data_dir, "test_gd_data");
    cfg.login_iterations = 10000;
    cfg.web_panel = 1;
    cfg.web_port = g_port + 7;
    server_up(&cfg);
    CHECK(p2s_gamedata_have(g_srv) == 0 && p2s_gamedata_make(g_srv, "test", 0, out, sizeof out) == -1 && strstr(out, "No disc image"),
          "no disc: says where to put it (\"%.60s\")", out);
    server_down();

    snprintf(cfg.disc, sizeof cfg.disc, "test_gd_discs/a_other.iso");
    server_up(&cfg);
    CHECK(p2s_gamedata_make(g_srv, "test", 1, out, sizeof out) == -1 && strstr(out, "is not the PSP2i disc"), "another game's disc: refused");
    server_down();

    snprintf(cfg.disc, sizeof cfg.disc, "test_gd_discs/b_psp2i.iso");
    put_text("test_gd_data/items.txt", "keep me\n");
    put_text("test_gd_data/droptables.txt", "# saved changes\n");
    server_up(&cfg);
    CHECK(p2s_gamedata_have(g_srv) == 1, "one of the four is there");
    CHECK(p2s_gamedata_make(g_srv, "test", 0, out, sizeof out) == 2 && strstr(out, "Make it again from"), "files there: it asks first (2)");
    uint64_t slowest = 0;
    CHECK(p2s_gamedata_make(g_srv, "test", 1, out, sizeof out) == 1 && strstr(out, "the log says when it is done"), "remake: started on a thread");
    CHECK(p2s_gamedata_make(g_srv, "test", 1, out, sizeof out) == -1 && strstr(out, "already"), "one make at a time");
    CHECK(gd_wait(&slowest), "it ends");
    {
        char last[600];
        uint32_t seq = 0;
        p2s_gamedata_state(g_srv, &seq, last, sizeof last);
        CHECK(seq == 1 && strstr(last, "not made") && file_has("test_gd_data/items.txt", "keep me") &&
                  p2g_find_disc("test_gd_data/gamedata.new", found, sizeof found) != 0,
              "a make that fails says so and leaves the files as they were (\"%.70s\")", last);
    }
    CHECK(p2s_command_as(g_srv, "Mod (test)", P2S_ROLE_MODERATOR, "gamedata remake", out, sizeof out) != 0 && strstr(out, "Not allowed"),
          "a moderator cannot (admins: /gamedata)");
    CHECK(p2s_command_as(g_srv, "Boss (test)", P2S_ROLE_ADMIN, "gamedata", out, sizeof out) == 0 && strstr(out, "1 of 4 files") && strstr(out, "b_psp2i.iso"),
          "an admin's /gamedata says what is there and the disc");
    p2s_account_create(g_srv, "test", "Mod1", "modpass1", P2S_ROLE_MODERATOR, out, sizeof out);
    p2s_account_create(g_srv, "test", "Boss1", "bosspass", P2S_ROLE_ADMIN, out, sizeof out);
    web_login(0x7f000001u, "Mod1", "modpass1");
    CHECK(web_req(0x7f000001u, "GET", "/api/gamedata", web_auth(0), NULL) == 403 &&
              web_req(0x7f000001u, "POST", "/api/gamedata_make", web_auth(1), "overwrite=1") == 403, "web: not for a moderator");
    web_login(0x7f000001u, "Boss1", "bosspass");
    CHECK(web_req(0x7f000001u, "GET", "/api/gamedata", web_auth(0), NULL) == 200 && strstr(g_resp, "\"have\":1"), "web: an admin sees what is there");
    CHECK(web_req(0x7f000001u, "POST", "/api/gamedata_make", web_auth(1), "overwrite=0") == 200 && strstr(g_resp, "\"exists\":true"),
          "web: files there: it asks first");
    server_down();

    const char *iso = getenv("PSP2I_TEST_ISO");
    if (iso && *iso) {
        snprintf(cfg.disc, sizeof cfg.disc, "%s", iso);
        server_up(&cfg);
        const uint64_t t0 = now_ms();
        const int rc = p2s_gamedata_make(g_srv, "test", 1, out, sizeof out);
        const int ended = gd_wait(&slowest);
        const uint64_t ms = now_ms() - t0;
        p2s_item it[4];
        p2s_droptable dt[2];
        char last[600];
        p2s_gamedata_state(g_srv, NULL, last, sizeof last);
        const int items = p2s_items(g_srv, "", it, 4), tables = p2s_droptables(g_srv, dt, 2);
        CHECK(rc == 1 && ended && strstr(last, "Game data: done") && p2s_gamedata_have(g_srv) == 4 && items > 3000 && tables > 700,
              "from the real disc: %d items, %d tables, read again when done (%llu ms)", items, tables, (unsigned long long)ms);
        CHECK(slowest < 200, "the server kept serving meanwhile (slowest round %llu ms)", (unsigned long long)slowest);
        CHECK(file_has("test_gd_data/droptables.txt", "# saved changes") && !file_has("test_gd_data/items.txt", "keep me"),
              "droptables.txt (saved changes) untouched; items.txt made again");
        CHECK(audit_has("game data", "", 1), "audited");
        server_down();
    } else printf("  (PSP2I_TEST_ISO not set: no make from a real disc)\n");
}

/* LAN party (docs/protocol.md 7): the request and answer, the settings, a server answering. */
static ENetSocket lan_socket(void) {
    ENetSocket k = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    ENetAddress any;
    memset(&any, 0, sizeof any);
    any.host = ENET_HOST_ANY;
    enet_socket_bind(k, &any);
    enet_socket_set_option(k, ENET_SOCKOPT_NONBLOCK, 1);
    return k;
}

static void lan_send(ENetSocket k, int port, const void *d, size_t n) {
    ENetAddress a;
    memset(&a, 0, sizeof a);
    enet_address_set_host_ip(&a, "127.0.0.1");
    a.port = (enet_uint16)port;
    ENetBuffer b;
    b.data = (void *)d;
    b.dataLength = n;
    enet_socket_send(k, &a, &b, 1);
}

/* Pumps the server up to `ms` for one datagram on k: its length (0: none). */
static int lan_recv(ENetSocket k, uint8_t *buf, size_t cap, int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    do {
        pump(2);
        ENetAddress from;
        ENetBuffer b;
        b.data = buf;
        b.dataLength = cap;
        const int n = enet_socket_receive(k, &from, &b, 1);
        if (n > 0) return n;
    } while (now_ms() < until);
    return 0;
}

static void test_lan(void) {
    /* The messages. */
    uint8_t req[PO_DISC_REQ_LEN + 8], ans[PO_DISC_ANS_MAX + 8];
    uint16_t ver = 0;
    uint32_t nonce = 0;
    CHECK(po_disc_request(req, 3, 0xA1B2C3D4u) == PO_DISC_REQ_LEN && !memcmp(req, "P2ID", 4) && req[4] == PO_DISC_REQUEST,
          "a request is %d bytes and starts P2ID, kind 1", PO_DISC_REQ_LEN);
    CHECK(po_disc_read_request(req, PO_DISC_REQ_LEN, &ver, &nonce) == 0 && ver == 3 && nonce == 0xA1B2C3D4u,
          "a request reads back (version %u, nonce %08x)", ver, nonce);
    CHECK(po_disc_read_request(req, PO_DISC_REQ_LEN - 1, NULL, NULL) != 0 && po_disc_read_request(req, PO_DISC_REQ_LEN + 1, NULL, NULL) != 0,
          "a request of any other length is refused");
    req[4] = PO_DISC_ANSWER;
    CHECK(po_disc_read_request(req, PO_DISC_REQ_LEN, NULL, NULL) != 0, "a request of the wrong kind is refused");
    po_disc_answer a, b;
    memset(&a, 0, sizeof a);
    a.version = 3; a.nonce = 77; a.port = 29001; a.players = 2; a.max_players = 100;
    memset(a.name, 'N', PO_LABEL_MAX);   /* the longest name */
    const size_t n = po_disc_write_answer(ans, sizeof ans, &a);
    CHECK(n == PO_DISC_ANS_MAX && n <= PO_DISC_REQ_LEN, "the longest answer is %zu bytes, never more than a request (%d)", n, PO_DISC_REQ_LEN);
    CHECK(po_disc_read_answer(ans, n, &b) == 0 && b.version == 3 && b.nonce == 77 && b.port == 29001 && b.players == 2 &&
          b.max_players == 100 && strlen(b.name) == PO_LABEL_MAX, "an answer reads back");
    CHECK(po_disc_read_answer(ans, n - 1, &b) != 0, "a cut answer is refused");
    a.port = 0;
    po_disc_write_answer(ans, sizeof ans, &a);
    CHECK(po_disc_read_answer(ans, n, &b) != 0, "an answer with game port 0 is refused");
    {
        static const uint8_t yes[][4] = { { 192, 168, 1, 20 }, { 10, 0, 0, 5 }, { 172, 16, 0, 1 }, { 172, 31, 255, 1 }, { 169, 254, 3, 4 }, { 127, 0, 0, 1 } };
        static const uint8_t no[][4] = { { 8, 8, 8, 8 }, { 172, 32, 0, 1 }, { 172, 15, 0, 1 }, { 192, 169, 0, 1 }, { 100, 64, 0, 1 } };
        int ok = 1;
        for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) ok &= po_disc_local_addr(yes[i]);
        for (size_t i = 0; i < sizeof no / sizeof *no; i++) ok &= !po_disc_local_addr(no[i]);
        CHECK(ok, "home-network addresses are told apart from the internet's");
    }

    /* The settings. */
    p2s_config cfg;
    p2s_config_defaults(&cfg);
    p2s_config_check(&cfg);
    CHECK(!cfg.lan && cfg.discovery_port == 29000, "LAN party is off by default; the discovery port is the game port - 1 (%u)", cfg.discovery_port);
    FILE *f = fopen("test_lan.ini", "wb");
    if (f) { fputs("port = 30001\nlan = on\n", f); fclose(f); }
    char err[256] = "";
    p2s_config_defaults(&cfg);
    CHECK(p2s_config_load(&cfg, "test_lan.ini", err, sizeof err) == 0 && !err[0] && (p2s_config_check(&cfg), cfg.lan == 1) && cfg.discovery_port == 30000,
          "lan = on read from the settings file; another game port moves the discovery port with it (%u) %s", cfg.discovery_port, err);
    f = fopen("test_lan.ini", "wb");
    if (f) { fputs("lan = 1\ndiscovery_port = 29555\n", f); fclose(f); }
    p2s_config_defaults(&cfg);
    CHECK(p2s_config_load(&cfg, "test_lan.ini", err, sizeof err) == 0 && !err[0] && cfg.lan == 1 && cfg.discovery_port == 29555,
          "discovery_port read from the settings file (%u) %s", cfg.discovery_port, err);
    remove("test_lan.ini");

    /* Off: nobody answers. */
    const int dport = g_port - 1;
    ENetSocket k = lan_socket();
    test_config(&cfg);
    server_up(&cfg);
    po_disc_request(req, PO_VERSION, 1234);
    lan_send(k, dport, req, PO_DISC_REQ_LEN);
    CHECK(lan_recv(k, ans, sizeof ans, 300) == 0 && status().lan_port == 0, "a server not in LAN party mode does not answer");
    server_down();

    /* On. */
    test_config(&cfg);
    cfg.lan = 1;
    snprintf(cfg.server_name, sizeof cfg.server_name, "Living Room");
    server_up(&cfg);
    CHECK(status().lan_port == dport, "LAN party: the discovery port is open (%d)", status().lan_port);
    sim *p = try_join("Lana", 7711);
    CHECK(p->welcomed, "a player is in");
    po_disc_request(req, PO_VERSION, 0xCAFEF00Du);
    lan_send(k, dport, req, PO_DISC_REQ_LEN);
    int got = lan_recv(k, ans, sizeof ans, 1000);
    CHECK(got > 0 && po_disc_read_answer(ans, (size_t)got, &b) == 0 && b.nonce == 0xCAFEF00Du && b.version == PO_VERSION &&
          b.port == g_port && b.players == 1 && b.max_players == 100 && !strcmp(b.name, "Living Room"),
          "the server answers: \"%s\", game port %u, %u of %u players, protocol %u", b.name, b.port, b.players, b.max_players, b.version);
    po_disc_request(req, 2, 5);   /* an older game: answered too (with this server's version) */
    lan_send(k, dport, req, PO_DISC_REQ_LEN);
    got = lan_recv(k, ans, sizeof ans, 1000);
    CHECK(got > 0 && po_disc_read_answer(ans, (size_t)got, &b) == 0 && b.nonce == 5 && b.version == PO_VERSION,
          "a game of another protocol gets this server's version, to tell its player");
    lan_send(k, dport, req, PO_DISC_REQ_LEN - 1);
    lan_send(k, dport, "hello", 5);
    CHECK(lan_recv(k, ans, sizeof ans, 300) == 0, "anything but a request gets no answer");
    CHECK(status().lan_answers == 2, "two answers counted (%llu)", (unsigned long long)status().lan_answers);
    for (int i = 0; i < 80; i++) lan_send(k, dport, req, PO_DISC_REQ_LEN);
    int answered = 0;
    while (lan_recv(k, ans, sizeof ans, 200) > 0) answered++;
    CHECK(answered <= 50 && answered > 0, "a burst of 80 requests gets at most 50 answers a second (%d)", answered);
    server_down();
    enet_socket_destroy(k);

    /* The discovery port and the game port the same: the game server runs, without discovery. */
    test_config(&cfg);
    cfg.lan = 1;
    cfg.discovery_port = (uint16_t)g_port;
    server_up(&cfg);
    CHECK(status().lan_port == 0, "a discovery port equal to the game port is refused; the server still runs");
    server_down();
}

/* The settings file's new name (psp2i_server.ini -> Plus1_server.ini): an old one alone is renamed
 * with every setting; next to a new one it is left alone and the new one is used. */
static void test_ini_rename(void) {
    printf("ini rename\n");
    char msg[300];
    remove("test_old_server.ini");
    remove("test_Plus1_server.ini");
    CHECK(p2s_config_rename_old("test_old_server.ini", "test_Plus1_server.ini", msg, sizeof msg) == 0 && !msg[0],
          "no old settings file: nothing to do");
    FILE *f = fopen("test_old_server.ini", "wb");
    if (f) { fputs("port = 30123\nmax_players = 7\n", f); fclose(f); }
    CHECK(p2s_config_rename_old("test_old_server.ini", "test_Plus1_server.ini", msg, sizeof msg) == 1 && strstr(msg, "renamed"),
          "the old file is renamed (%s)", msg);
    f = fopen("test_old_server.ini", "rb");
    CHECK(!f, "the old name is gone");
    if (f) fclose(f);
    p2s_config cfg;
    char err[256];
    p2s_config_defaults(&cfg);
    CHECK(p2s_config_load(&cfg, "test_Plus1_server.ini", err, sizeof err) == 0 && cfg.port == 30123 && cfg.max_players == 7,
          "the new file holds the old settings (port %u, max_players %d)", cfg.port, cfg.max_players);
    f = fopen("test_old_server.ini", "wb");
    if (f) { fputs("port = 30999\n", f); fclose(f); }
    CHECK(p2s_config_rename_old("test_old_server.ini", "test_Plus1_server.ini", msg, sizeof msg) == 2 && strstr(msg, "left as it is"),
          "both there: the old one is left alone (%s)", msg);
    p2s_config_defaults(&cfg);
    CHECK(p2s_config_load(&cfg, "test_Plus1_server.ini", err, sizeof err) == 0 && cfg.port == 30123,
          "both there: the new one is kept as it was (port %u)", cfg.port);
    f = fopen("test_old_server.ini", "rb");
    CHECK(f != NULL, "both there: the old one is still there");
    if (f) fclose(f);
    remove("test_old_server.ini");
    remove("test_Plus1_server.ini");
    /* the first start's file: every key explained and commented out, so the defaults stay */
    CHECK(p2s_config_write_default("test_Plus1_server.ini") == 0, "the default settings file is written");
    CHECK(p2s_config_write_default("test_Plus1_server.ini") == 1, "an existing settings file is left alone");
    p2s_config d;
    p2s_config_defaults(&d);
    p2s_config_defaults(&cfg);
    cfg.port = 1;
    cfg.max_players = 1;
    CHECK(p2s_config_load(&cfg, "test_Plus1_server.ini", err, sizeof err) == 0 && !err[0] && cfg.port == 1 && cfg.max_players == 1,
          "every line of the default file is a comment (%s)", err);
    char *txt = NULL;
    f = fopen("test_Plus1_server.ini", "rb");
    if (f) { txt = calloc(1, 8192); if (txt) fread(txt, 1, 8191, f); fclose(f); }
    static const char *const KEYS[] = { "port", "bind", "name", "max_players", "spare_slots", "lobby_rooms", "lobby_room_size",
        "party_rooms", "party_room_size", "other_rooms", "handshake_ms", "timeout_ms", "health_s", "data", "disc", "ip_sessions",
        "ip_connects_per_minute", "msg_rate", "msg_burst", "relay_rate", "relay_burst", "flood_drops", "cooldown_s", "chat_lines",
        "chat_seconds", "exempt_loopback", "movement_max_rate", "accounts", "signups", "login_fails_per_address",
        "login_fails_per_account", "login_wait_minutes", "signups_per_hour", "login_iterations", "plugins", "web_panel",
        "web_bind", "web_port", "lan", "discovery_port" };
    int missing = 0;
    for (size_t i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++) {
        char k[64];
        snprintf(k, sizeof k, "\n# %s = ", KEYS[i]);
        if (!txt || !strstr(txt, k)) { missing++; printf("  missing: %s\n", KEYS[i]); }
    }
    CHECK(!missing, "the default file names every setting (%d missing)", missing);
    char want[64];
    snprintf(want, sizeof want, "# port = %u ", d.port);
    CHECK(txt && strstr(txt, want), "it shows the default port (%u)", d.port);
    free(txt);
    remove("test_Plus1_server.ini");
}

#ifdef _WIN32
/* The window's server (gui/server_psp2i.c) ends when /shutdown reaches it from outside the window:
 * its thread returns, which the window shows as Stopped. Its data: server/data next to this program. */
static volatile int g_wquit, g_wup;
static int g_wrc;
static void window_log(const char *line) { if (g_log) fprintf(g_log, "window: %s\n", line); }
static void window_up(void) { g_wup = 1; }
static DWORD WINAPI window_thread(void *cfg) { g_wrc = srvw_run((const srvw_config *)cfg, &g_wquit); return 0; }
static void test_window_stop(void) {
    printf("the window's server: /shutdown from outside\n");
    wchar_t dir[MAX_PATH + 16], a[MAX_PATH + 60], b[MAX_PATH + 60];
    CHECK(srvw_server_dir(dir, MAX_PATH + 16) == 0, "its data folder");
    swprintf(a, MAX_PATH + 60, L"%ls\\admin_inbox", dir);
    CreateDirectoryW(a, NULL);
    srvw_config c;
    memset(&c, 0, sizeof c);
    c.online = 1;
    c.game_port = g_port;
    c.player_limit = 10;
    c.log = window_log;
    c.up = window_up;
    for (int way = 0; way < 3; way++) {   /* admin_inbox, a command, the window's own Stop */
        static const char *const WAY[] = { "/shutdown in admin_inbox", "a /shutdown command", "the window's own Stop" };
        g_wquit = g_wup = 0;
        g_wrc = -1;
        HANDLE t = CreateThread(NULL, 0, window_thread, &c, 0, NULL);
        for (int i = 0; i < 500 && !g_wup; i++) Sleep(10);
        CHECK(g_wup && WaitForSingleObject(t, 200) == WAIT_TIMEOUT, "it runs");
        if (way == 0) {
            swprintf(a, MAX_PATH + 60, L"%ls\\admin_inbox\\t.tmp", dir);
            swprintf(b, MAX_PATH + 60, L"%ls\\admin_inbox\\t.cmd", dir);
            FILE *f = _wfopen(a, L"wb");
            if (f) { fputs("/shutdown test\n", f); fclose(f); }
            CHECK(f && MoveFileExW(a, b, MOVEFILE_REPLACE_EXISTING), "/shutdown put in admin_inbox");
        } else if (way == 1) {
            char out[400];
            CHECK(srvw_command("/shutdown test", out, sizeof out) == 0 && strstr(out, "stopping"), "the command is answered (\"%s\")", out);
        } else g_wquit = 1;
        const int ended = WaitForSingleObject(t, 5000) == WAIT_OBJECT_0;
        srvw_status_t st;
        CHECK(ended && g_wrc == 0 && srvw_status(&st) != 0, "%s: it stops, as asked (result %d)", WAY[way], g_wrc);
        if (!ended) { g_wquit = 1; WaitForSingleObject(t, 5000); }
        CloseHandle(t);
    }
}
#endif

int main(int argc, char **argv) {
    const char *only = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--port") && i + 1 < argc) g_port = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--only") && i + 1 < argc) only = argv[++i];
    }
    if (enet_initialize() != 0) { printf("ENet did not start\n"); return 2; }
    g_log = fopen("server_tests.log", "w");
    const uint64_t t0 = now_ms();
    if (!only || !strcmp(only, "gamedata")) test_gamedata();
    if (!only || !strcmp(only, "index")) test_index();
    if (!only || !strcmp(only, "drops")) test_drops();
    if (!only || !strcmp(only, "droptables")) test_droptables();
    if (!only || !strcmp(only, "capacity")) test_capacity();
    if (!only || !strcmp(only, "rooms")) test_rooms();
    if (!only || !strcmp(only, "relay")) test_relay();
    if (!only || !strcmp(only, "internet_party")) test_internet_party();
    if (!only || !strcmp(only, "member_ids")) test_member_ids();
    if (!only || !strcmp(only, "party_in_mission")) test_party_in_mission();
    if (!only || !strcmp(only, "party_password")) test_party_password();
    if (!only || !strcmp(only, "texts")) test_texts();
    if (!only || !strcmp(only, "screens")) test_screens();
    if (!only || !strcmp(only, "admin")) test_admin();
    if (!only || !strcmp(only, "rates")) test_rates();
    if (!only || !strcmp(only, "movement")) test_movement();
    if (!only || !strcmp(only, "mail")) test_mail();
    if (!only || !strcmp(only, "mail")) test_mail_kept();
    if (!only || !strcmp(only, "plugins")) test_plugins();
    if (!only || !strcmp(only, "cards")) test_cards();
    if (!only || !strcmp(only, "accounts")) test_accounts();
    if (!only || !strcmp(only, "mutes")) test_mutes();
    if (!only || !strcmp(only, "web")) test_web();
    if (!only || !strcmp(only, "web")) test_web_pages();
    if (!only || !strcmp(only, "gamedata")) test_gamedata_make();
    if (!only || !strcmp(only, "protection")) test_protection();
    if (!only || !strcmp(only, "lan")) test_lan();
    if (!only || !strcmp(only, "ini_rename")) test_ini_rename();
#ifdef _WIN32
    if (!only || !strcmp(only, "window")) test_window_stop();
#endif
    printf("protection: the other tests' traffic hit no protection limit\n");
    CHECK(g_limit_hits == 0, "%llu limit hits outside the protection test", (unsigned long long)g_limit_hits);
    printf("%d checks, %d failed (%.1f s)\n", g_checks, g_failed, (double)(now_ms() - t0) / 1000.0);
    if (g_log) fclose(g_log);
    enet_deinitialize();
    return g_failed ? 1 : 0;
}
