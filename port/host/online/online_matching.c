/* sceNpMatching2 through the PSP2i server: contexts, servers and worlds, rooms, events.
 *
 * Traced from the game (TPspNpMatching2, 0x08CB0000-0x08CB7000); the request blocks follow the
 * public NP Matching2 layouts, checked against the game's own requests (dumped in its log) and
 * against what its callbacks read:
 * - CreateContext(communication id, passphrase, u16 *context, 1); ContextStart(ctx);
 *   RegisterSignalingCallback(ctx, cb, arg); ContextStop(ctx); DestroyContext(ctx).
 * - Requests take an option block {+0 callback, +4 argument, +8 timeout, +12 u16 app id} and a
 *   u32 *request id; the callback is cb(ctx, request id, event, error, data, argument).
 * - CreateJoinRoom(ctx, request, option, {room event cb, arg}, {room message cb, arg}, &id) and
 *   JoinRoom(...) the same: answered with {room data internal *}. The room data: +16 room id
 *   (u64), +36 the members (a list), +40 their count, +44 me, +48 the owner. A member: +0 next,
 *   +4 its NP id (36 bytes), +40 its online name *, +56 its member id.
 * - Room events: cb(ctx, -, room id (u64 in a2/a3), event, data, arg): 0x1101 joined and
 *   0x1102 left ({member *}), 0x1104 destroyed, 0x1105 owner ({u16 old, u16 new}).
 * - Room messages: SendRoomMessage's cast type is 1 for everyone, 2 for one member (at +12).
 *   Received: cb(ctx, -, room id, sender member id, 0x2102, info, arg), the info {+1 cast,
 *   +8 the sender's user info *, +12 the message *, +16 its length}.
 * - Signaling: cb(ctx, -, room id, member id, 0x5102 established / 0x5101 dead, error, arg); on
 *   "established" with the owner the game starts its lobby session to the owner's address, from
 *   SignalingGetConnectionStatus(ctx, room id, member, &status (2 active), &address, &port).
 * - SearchRoom: answered with {+0 start, +4 total, +8 count, +12 rooms *}; a room: +0 next,
 *   +24 room id (u64), +32 the maximum (word), +36 the members (word: the lobby filter keeps rooms
 *   under the login reply's +69), +40 the password mask (u64), +48 the owner's user info *, +60
 *   flags (0x40000000 closed), +64/+68 int attributes, +72/+76 searchable binary attributes,
 *   +80/+84 binary attributes.
 *
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"
#include "oc_client.h"
#include "proto.h"

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define M2_ERROR          0x80550C01u
#define M2_ERR_NOT_FOUND  0x80022B04u /* answer errors (negative): the game logs and goes on */
/* The PSP's own matching server errors, the ones the game's join path names [traced: joinRoomCb's
 * error branch 0x08CB4AB0 and the infra error mapper 0x0886F070 test 0x80550D17 and 0x80550D19;
 * a 0x80550D19 for a room with a password and free places becomes 0x80550D17]. Anything else
 * there (our 0x80022Bxx) is taken as a network failure: the game shut its session down on a
 * wrong password (2026-12-17). */
#define M2_ERR_PASSWORD   0x80550D17u /* wrong password */
#define M2_ERR_ROOM_FULL  0x80550D19u /* room full (or closed: a party in its mission) */
#define M2_ERR_GENERIC    0x80022B01u

#define EV_GET_SERVER_INFO     0x0001
#define EV_GET_WORLD_INFO_LIST 0x0002
#define EV_GET_USER_INFO_LIST  0x0005
#define EV_CREATE_JOIN         0x0101
#define EV_JOIN                0x0102
#define EV_LEAVE               0x0103
#define EV_KICKOUT             0x0105
#define EV_SEARCH              0x0106
#define EV_SEND_MSG            0x0108
#define EV_SET_INTERNAL        0x0109
#define EV_GET_EXTERNAL_LIST   0x010A
#define EV_SET_EXTERNAL        0x010B

#define RE_JOINED   0x1101
#define RE_LEFT     0x1102
#define RE_KICKED   0x1103
#define RE_GONE     0x1104
#define RE_OWNER    0x1105
#define RE_DATA     0x1106
#define RE_MDATA    0x1107
#define RM_MESSAGE  0x2102
#define SIG_DEAD    0x5101
#define SIG_UP      0x5102

#define F_FULL   0x20000000u
#define F_CLOSED 0x40000000u
#define F_AUTO   0x80000000u

#define ATTR_INT0      0x004C /* the 8 searchable int attributes: 0x4C-0x53 */
#define ATTR_SBIN      0x0054 /* the searchable binary attribute */
#define ATTR_BIN_EXT0  0x0055 /* binary attributes, external: 0x55-0x56 */
#define ATTR_BIN_INT0  0x0057 /* internal: 0x57-0x58 */

static void ok(void) { psp_ret(0); }

/* ---- Guest memory for the answers' data -------------------------------------------------- */

#define ARENA (512u * 1024u)
static uint32_t g_arena, g_arena_pos;

/* Space in guest memory, zeroed; valid until about 512 KB later. */
static uint32_t galloc(uint32_t n) {
    if (!g_arena) g_arena = psp_sysmem_alloc(ARENA, 1);
    if (!g_arena) return 0;
    n = (n + 15) & ~15u;
    if (n > ARENA / 4) return 0;
    if (g_arena_pos + n > ARENA) g_arena_pos = 0;
    const uint32_t a = g_arena + g_arena_pos;
    g_arena_pos += n;
    for (uint32_t i = 0; i < n; i += 4) psp_write32(a + i, 0);
    return a;
}

static void gwrite(uint32_t a, const void *p, uint32_t n) { if (a && n) psp_mem_write_block(a, p, n); }

/* ---- State ------------------------------------------------------------------------------- */

static int g_ctx_used;
static uint16_t g_ctx = 1;
static uint32_t g_sig_cb, g_sig_arg;
static uint32_t g_next_id = 1;

/* The room this player is in. */
static struct {
    uint32_t id;
    uint16_t me, owner;
    uint8_t max;
    uint32_t app_flags;
    int nm;
    po_member m[PO_MEMBERS_MAX];
    uint32_t ev_cb, ev_arg, msg_cb, msg_arg;
} g_rm;

/* Requests sent to the server and not answered yet. */
enum { R_CREATE = 1, R_JOIN, R_LEAVE, R_SEARCH, R_FETCH, R_SET, R_KICK };
#define MAX_PENDING 32
typedef struct {
    int used, kind;
    uint32_t proto_req, game_req;
    uint32_t cb, arg;
    uint32_t ev_cb, ev_arg, msg_cb, msg_arg;
    uint32_t event;
    /* create/join */
    int entered;
    po_room room;
    uint16_t me;
    int nm;
    po_member m[PO_MEMBERS_MAX];
    /* search/fetch */
    uint32_t total, start;
    int n;
    po_room rooms[PO_SEARCH_MAX];
} pending;
static pending *g_p[MAX_PENDING];

static pending *pend_new(int kind, uint32_t opt, uint32_t event) {
    for (int i = 0; i < MAX_PENDING; i++)
        if (!g_p[i]) {
            pending *p = (pending *)calloc(1, sizeof *p);
            if (!p) return NULL;
            p->used = 1;
            p->kind = kind;
            p->proto_req = oc_next_req();
            p->game_req = g_next_id++;
            p->event = event;
            if (opt) { p->cb = psp_read32(opt); p->arg = psp_read32(opt + 4); }
            g_p[i] = p;
            return p;
        }
    return NULL;
}

static pending *pend_find(uint32_t proto_req) {
    for (int i = 0; i < MAX_PENDING; i++)
        if (g_p[i] && g_p[i]->proto_req == proto_req) return g_p[i];
    return NULL;
}

static void pend_free(pending *p) {
    for (int i = 0; i < MAX_PENDING; i++)
        if (g_p[i] == p) g_p[i] = NULL;
    free(p);
}

static void request_cb(uint32_t cb, uint32_t arg, uint32_t req, uint32_t event, uint32_t error, uint32_t data) {
    if (!cb) return;
    const uint32_t args[6] = { g_ctx, req, event, error, data, arg };
    online_call(cb, args, 6);
}

/* Answer later (next vblank) without the server: for local requests. */
typedef struct { uint32_t cb, arg, req, event, error, data; } later_cb;
static void later_deliver(void *v) {
    later_cb *q = (later_cb *)v;
    online_log("matching: request %u answered (event 0x%04X, error 0x%08X)", q->req, q->event, q->error);
    request_cb(q->cb, q->arg, q->req, q->event, q->error, q->data);
    free(q);
}

static uint32_t answer_later(uint32_t opt, uint32_t req_out, uint32_t event, uint32_t error, uint32_t data) {
    const uint32_t id = g_next_id++;
    if (req_out) psp_write32(req_out, id);
    if (!opt || !psp_read32(opt)) return id;
    later_cb *q = (later_cb *)calloc(1, sizeof *q);
    if (!q) return id;
    q->cb = psp_read32(opt);
    q->arg = psp_read32(opt + 4);
    q->req = id;
    q->event = event;
    q->error = error;
    q->data = data;
    online_later(later_deliver, q);
    return id;
}

/* ---- Building the game's structures ------------------------------------------------------ */

static uint32_t online_name(const char *id) {
    const uint32_t a = galloc(52);
    for (int i = 0; i < 48 && id[i]; i++) psp_write8(a + (uint32_t)i, (uint8_t)id[i]);
    return a;
}

/* SceNpId: the online id (16), its terminator and 3 bytes, 8 option bytes, 8 reserved. */
static void npid(uint32_t a, const char *id) {
    for (int i = 0; i < 16 && id[i]; i++) psp_write8(a + (uint32_t)i, (uint8_t)id[i]);
}

/* User info: NP id (36), online name * (+36), avatar * (+40). */
static uint32_t user_info(const char *id) {
    const uint32_t a = galloc(48);
    npid(a, id);
    psp_write32(a + 36, online_name(id));
    return a;
}

static uint32_t member_rec(const po_member *m, uint32_t next, int owner) {
    const uint32_t a = galloc(80);
    psp_write32(a, next);
    npid(a + 4, m->online_id);
    psp_write32(a + 40, online_name(m->online_id));
    const uint64_t ticks = m->joined_ms * 1000u;
    psp_write32(a + 48, (uint32_t)ticks);
    psp_write32(a + 52, (uint32_t)(ticks >> 32));
    psp_write16(a + 56, m->id);
    psp_write8(a + 58, m->team);
    psp_write32(a + 68, owner ? F_AUTO : 0);
    return a;
}

static const po_member *member_get(uint16_t id) {
    for (int i = 0; i < g_rm.nm; i++)
        if (g_rm.m[i].id == id) return &g_rm.m[i];
    return NULL;
}

uint32_t online_member_session(uint16_t member) {
    const po_member *m = g_rm.id ? member_get(member) : NULL;
    return m ? m->session : 0;
}

uint16_t online_member_by_session(uint32_t session) {
    for (int i = 0; g_rm.id && i < g_rm.nm; i++)
        if (g_rm.m[i].session == session) return g_rm.m[i].id;
    return 0;
}

/* Binary attributes {u16 id, pad, data *, u32 size} for the ids in [lo, hi]. */
static uint32_t bins_rec(const po_room *r, uint16_t lo, uint16_t hi, uint32_t *count) {
    int n = 0;
    for (int i = 0; i < r->nbin; i++) n += r->bin[i].id >= lo && r->bin[i].id <= hi;
    *count = (uint32_t)n;
    if (!n) return 0;
    const uint32_t a = galloc(12u * (uint32_t)n);
    int k = 0;
    for (int i = 0; i < r->nbin; i++) {
        const po_bin *b = &r->bin[i];
        if (b->id < lo || b->id > hi) continue;
        const uint32_t d = galloc(b->len ? b->len : 1);
        gwrite(d, b->data, b->len);
        psp_write16(a + 12u * (uint32_t)k, b->id);
        psp_write32(a + 12u * (uint32_t)k + 4, d);
        psp_write32(a + 12u * (uint32_t)k + 8, b->len);
        k++;
    }
    return a;
}

/* Room data internal, from the room and its members (g_rm). */
static uint32_t room_internal(const po_room *info) {
    const uint32_t a = galloc(80);
    psp_write16(a, 1);
    psp_write32(a + 4, 1);
    psp_write32(a + 16, g_rm.id);
    psp_write32(a + 32, g_rm.max);
    uint32_t next = 0, me = 0, owner = 0, first = 0;
    for (int i = g_rm.nm - 1; i >= 0; i--) {
        next = member_rec(&g_rm.m[i], next, g_rm.m[i].id == g_rm.owner);
        if (g_rm.m[i].id == g_rm.me) me = next;
        if (g_rm.m[i].id == g_rm.owner) owner = next;
        first = next;
    }
    psp_write32(a + 36, first);
    psp_write32(a + 40, (uint32_t)g_rm.nm);
    psp_write32(a + 44, me);
    psp_write32(a + 48, owner);
    psp_write32(a + 60, g_rm.app_flags);
    uint32_t nb = 0;
    const uint32_t bins = info ? bins_rec(info, ATTR_BIN_INT0, ATTR_BIN_INT0 + 1, &nb) : 0;
    psp_write32(a + 64, bins);
    psp_write32(a + 68, nb);
    return a;
}

static uint32_t room_external(const po_room *r, uint32_t next) {
    const uint32_t a = galloc(96);
    psp_write32(a, next);
    psp_write16(a + 4, 1);
    psp_write32(a + 8, 1);
    psp_write16(a + 12, r->max_members);
    psp_write32(a + 24, r->id);
    psp_write32(a + 32, r->max_members);
    psp_write32(a + 36, r->members);
    if (r->flags & PO_RF_PASSWORD) psp_write32(a + 40, 1);
    psp_write32(a + 48, user_info(r->owner_id[0] ? r->owner_id : "Player"));
    uint32_t flags = r->app_flags;
    if (r->members >= r->max_members) flags |= F_FULL;
    if (r->flags & PO_RF_CLOSED) flags |= F_CLOSED;
    psp_write32(a + 60, flags);
    const uint32_t ints = galloc(8u * PO_INT_ATTRS);
    for (int i = 0; i < PO_INT_ATTRS; i++) {
        psp_write16(ints + 8u * (uint32_t)i, (uint32_t)(ATTR_INT0 + i));
        psp_write32(ints + 8u * (uint32_t)i + 4, r->ints[i]);
    }
    psp_write32(a + 64, ints);
    psp_write32(a + 68, PO_INT_ATTRS);
    uint32_t n = 0;
    psp_write32(a + 72, bins_rec(r, ATTR_SBIN, ATTR_SBIN, &n));
    psp_write32(a + 76, n);
    psp_write32(a + 80, bins_rec(r, ATTR_BIN_EXT0, ATTR_BIN_EXT0 + 1, &n));
    psp_write32(a + 84, n);
    return a;
}

/* ---- Reading the game's requests --------------------------------------------------------- */

/* Binary attributes {u16 id, pad, data *, u32 size} from the game, appended to bins. */
static void read_bins(uint32_t a, uint32_t n, po_bin *bins, int *nb, int cap) {
    for (uint32_t i = 0; a && i < n && *nb < cap; i++) {
        const uint32_t e = a + 12u * i;
        po_bin *b = &bins[*nb];
        b->id = (uint16_t)psp_read16(e);
        uint32_t len = psp_read32(e + 8);
        const uint32_t ptr = psp_read32(e + 4);
        if (len > PO_BIN_MAX) { online_log("matching: attribute 0x%04X is %u bytes: cut to %u", b->id, len, PO_BIN_MAX); len = PO_BIN_MAX; }
        b->len = (uint16_t)(ptr ? len : 0);
        if (b->len) psp_mem_read_block(b->data, ptr, b->len);
        (*nb)++;
    }
}

/* Int attributes {u16 id, pad, u32 value}: into the 8 slots and a mask. */
static uint32_t read_ints(uint32_t a, uint32_t n, uint32_t ints[PO_INT_ATTRS]) {
    uint32_t mask = 0;
    for (uint32_t i = 0; a && i < n; i++) {
        const uint32_t id = psp_read16(a + 8u * i);
        if (id < ATTR_INT0 || id >= ATTR_INT0 + PO_INT_ATTRS) continue;
        ints[id - ATTR_INT0] = psp_read32(a + 8u * i + 4);
        mask |= 1u << (id - ATTR_INT0);
    }
    return mask;
}

static void send_w(const po_w *w) {
    if (w->err) { online_log("matching: a message did not fit: not sent"); return; }
    oc_send(PO_CH_CONTROL, w->p, w->len);
}

/* ---- Contexts, servers, worlds ----------------------------------------------------------- */

static void m2_init(void) { online_log("matching: init"); psp_ret(0); }

static void m2_term(void) {
    g_ctx_used = 0;
    /* The game ends matching only when it unloads its online module, backing out of Internet Multi
     * Mode (not around missions or parties: none in the mission runs' logs). The connection ends
     * there too, as Multi Mode's does: the next entry logs in again, with the account and server
     * then set on Settings > NETWORK (accounts, 2026-12-17). */
    online_log("matching: term: leaving Internet Multi Mode, disconnecting from the server");
    oc_stop();
    psp_ret(0);
}

static void create_context(void) {
    char comm[16];
    psp_str(psp_arg(0), comm, sizeof comm);
    g_ctx_used = 1;
    if (psp_arg(2)) psp_write16(psp_arg(2), g_ctx);
    online_log("matching: context %u created (%s)", g_ctx, comm);
    psp_ret(0);
}

static void context_start(void) { online_log("matching: context %u started", psp_arg(0) & 0xFFFF); psp_ret(0); }

static void forget_room(void) {
    memset(&g_rm, 0, sizeof g_rm);
    online_room_set(0, 0);
    online_room_set_owner(0);
}

static void context_stop(void) {
    if (g_rm.id) {
        uint8_t b[32];
        po_w w;
        po_w_init(&w, b, sizeof b);
        po_w_u8(&w, PO_ROOM_LEAVE);
        po_w_u32(&w, 0);
        po_w_u32(&w, g_rm.id);
        po_w_blob(&w, NULL, 0);
        send_w(&w);
    }
    forget_room();
    for (int i = 0; i < MAX_PENDING; i++) if (g_p[i]) pend_free(g_p[i]);
    online_log("matching: context %u stopped", psp_arg(0) & 0xFFFF);
    psp_ret(0);
}

static void destroy_context(void) {
    g_ctx_used = 0;
    online_log("matching: context %u destroyed", psp_arg(0) & 0xFFFF);
    psp_ret(0);
}

static void register_signaling(void) {
    g_sig_cb = psp_arg(1);
    g_sig_arg = psp_arg(2);
    psp_ret(0);
}

static void get_server_ids(void) {
    const uint32_t out = psp_arg(1), max = psp_arg(2);
    if (out && max) psp_write16(out, 1);
    psp_ret(max ? 1u : 0u);
}

static void get_server_info(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    const uint32_t d = galloc(16);
    psp_write16(d, req ? psp_read16(req) : 1);
    psp_write8(d + 2, 1); /* available */
    answer_later(opt, out, EV_GET_SERVER_INFO, 0, d);
    psp_ret(0);
}

static void get_world_info_list(void) {
    const uint32_t opt = psp_arg(2), out = psp_arg(3);
    const uint32_t world = galloc(64), d = galloc(16);
    psp_write32(world + 4, 1);
    psp_write32(d, world);
    psp_write32(d + 4, 1);
    answer_later(opt, out, EV_GET_WORLD_INFO_LIST, 0, d);
    psp_ret(0);
}

static void get_user_info_list(void) {
    /* Friends' rooms: none on this server. */
    const uint32_t d = galloc(16);
    answer_later(psp_arg(2), psp_arg(3), EV_GET_USER_INFO_LIST, 0, d);
    psp_ret(0);
}

/* ---- Rooms ------------------------------------------------------------------------------- */

static int connected(void) { return oc_state(NULL, 0, NULL) == OC_READY; }

/* CreateJoinRoom(ctx, request, option, {event cb, arg}, {message cb, arg}, &id). */
static void create_join_room(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), evp = psp_arg(3), msgp = psp_arg(4), out = psp_arg(5);
    if (!req || !connected()) { psp_ret(M2_ERROR); return; }
    pending *p = pend_new(R_CREATE, opt, EV_CREATE_JOIN);
    if (!p) { psp_ret(M2_ERROR); return; }
    if (evp) { p->ev_cb = psp_read32(evp); p->ev_arg = psp_read32(evp + 4); }
    if (msgp) { p->msg_cb = psp_read32(msgp); p->msg_arg = psp_read32(msgp + 4); }
    const uint32_t max = psp_read32(req + 16), flags = psp_read32(req + 20);
    uint32_t ints[PO_INT_ATTRS] = { 0 };
    read_ints(psp_read32(req + 32), psp_read32(req + 36), ints);
    static po_bin bins[PO_ROOM_BINS_MAX], mb[PO_MEMBER_BINS_MAX];
    int nb = 0, nmb = 0;
    read_bins(psp_read32(req + 24), psp_read32(req + 28), bins, &nb, PO_ROOM_BINS_MAX);
    read_bins(psp_read32(req + 40), psp_read32(req + 44), bins, &nb, PO_ROOM_BINS_MAX);
    read_bins(psp_read32(req + 48), psp_read32(req + 52), bins, &nb, PO_ROOM_BINS_MAX);
    read_bins(psp_read32(req + 92), psp_read32(req + 96), mb, &nmb, PO_MEMBER_BINS_MAX);
    const uint32_t pw = psp_read32(req + 56);
    uint8_t pass[PO_PASSWORD] = { 0 };
    if (pw) psp_mem_read_block(pass, pw, PO_PASSWORD);
    const int cls = max > 4 ? PO_CLASS_LOBBY : PO_CLASS_PARTY;
    static uint8_t b[PO_PACKET_MAX];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_CREATE);
    po_w_u32(&w, p->proto_req);
    po_w_u8(&w, (uint32_t)cls);
    po_w_u8(&w, max > PO_MEMBERS_MAX ? PO_MEMBERS_MAX : max);
    po_w_u32(&w, (pw ? PO_RF_PASSWORD : 0) | ((flags & F_AUTO) ? PO_RF_AUTO_GRANT : 0));
    po_w_u32(&w, flags);
    po_w_bytes(&w, pass, PO_PASSWORD);
    for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, ints[i]);
    po_w_bins(&w, bins, nb);
    po_w_bins(&w, mb, nmb);
    po_w_u8(&w, psp_read8(req + 100));
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    online_log("matching: create a %s room (up to %u, flags 0x%08X, %d attribute(s)): request %u", cls == PO_CLASS_LOBBY ? "lobby" : "party",
               max, flags, nb, p->game_req);
    psp_ret(0);
}

/* JoinRoom(ctx, request {u64 room, password *, group *, member attributes *, count, ...}, option,
 * {event cb, arg}, {message cb, arg}, &id). */
static void join_room(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), evp = psp_arg(3), msgp = psp_arg(4), out = psp_arg(5);
    if (!req || !connected()) { psp_ret(M2_ERROR); return; }
    pending *p = pend_new(R_JOIN, opt, EV_JOIN);
    if (!p) { psp_ret(M2_ERROR); return; }
    if (evp) { p->ev_cb = psp_read32(evp); p->ev_arg = psp_read32(evp + 4); }
    if (msgp) { p->msg_cb = psp_read32(msgp); p->msg_arg = psp_read32(msgp + 4); }
    const uint32_t room = psp_read32(req);
    const uint32_t pw = psp_read32(req + 8);
    uint8_t pass[PO_PASSWORD] = { 0 };
    if (pw) psp_mem_read_block(pass, pw, PO_PASSWORD);
    static po_bin mb[PO_MEMBER_BINS_MAX];
    int nmb = 0;
    read_bins(psp_read32(req + 16), psp_read32(req + 20), mb, &nmb, PO_MEMBER_BINS_MAX);
    static uint8_t b[PO_PACKET_MAX];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_JOIN);
    po_w_u32(&w, p->proto_req);
    po_w_u32(&w, room);
    po_w_bytes(&w, pass, PO_PASSWORD);
    po_w_bins(&w, mb, nmb);
    po_w_u8(&w, 0);
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    online_log("matching: join room %u: request %u", room, p->game_req);
    psp_ret(0);
}

/* LeaveRoom(ctx, {u64 room, option data (16 + u32 length)}, option, &id). */
static void leave_room(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    const uint32_t room = req ? psp_read32(req) : g_rm.id;
    if (!connected() || !g_rm.id || room != g_rm.id) {
        /* Not in that room (or no server): it is left. */
        forget_room();
        answer_later(opt, out, EV_LEAVE, 0, 0);
        psp_ret(0);
        return;
    }
    pending *p = pend_new(R_LEAVE, opt, EV_LEAVE);
    if (!p) { psp_ret(M2_ERROR); return; }
    uint8_t optdata[PO_OPT_MAX] = { 0 };
    uint32_t optlen = req ? psp_read32(req + 24) : 0;
    if (optlen > PO_OPT_MAX) optlen = PO_OPT_MAX;
    if (optlen) psp_mem_read_block(optdata, req + 8, optlen);
    uint8_t b[64];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_LEAVE);
    po_w_u32(&w, p->proto_req);
    po_w_u32(&w, room);
    po_w_blob(&w, optdata, optlen);
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    online_log("matching: leave room %u: request %u", room, p->game_req);
    forget_room();
    psp_ret(0);
}

/* SearchRoom(ctx, request, option, &id): request +16 start index, +20 max, +24 flag filter,
 * +28 flag values, +32 int filters {u8 operator, pad, u16 id, pad, u32 value} *, +36 count,
 * +48 attribute ids *, +52 count. */
static void search_room(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    if (!req || !connected()) { psp_ret(M2_ERROR); return; }
    pending *p = pend_new(R_SEARCH, opt, EV_SEARCH);
    if (!p) { psp_ret(M2_ERROR); return; }
    uint32_t start = psp_read32(req + 16), max = psp_read32(req + 20);
    const uint32_t ffilter = psp_read32(req + 24), fattr = psp_read32(req + 28);
    const uint32_t ifs = psp_read32(req + 32), nif = psp_read32(req + 36);
    const uint32_t ids = psp_read32(req + 48), nids = psp_read32(req + 52);
    if (!max || max > PO_SEARCH_MAX) max = PO_SEARCH_MAX;
    int free_only = (ffilter & F_FULL) && !(fattr & F_FULL);
    uint8_t b[256];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_SEARCH);
    po_w_u32(&w, p->proto_req);
    po_w_u8(&w, PO_CLASS_ANY);
    po_w_u32(&w, start ? start : 1);
    po_w_u8(&w, max);
    po_w_u8(&w, free_only ? PO_SF_FREE_ONLY : 0);
    /* The full and closed bits are the server's to know; the others are the rooms' own. */
    po_w_u32(&w, ffilter & ~(F_FULL | F_CLOSED));
    po_w_u32(&w, fattr & ~(F_FULL | F_CLOSED));
    int nc = 0;
    uint8_t conds[PO_CONDS_MAX][6];
    for (uint32_t i = 0; ifs && i < nif && nc < PO_CONDS_MAX; i++) {
        const uint32_t e = ifs + 12u * i;
        const uint32_t op = psp_read8(e), id = psp_read16(e + 4), v = psp_read32(e + 8);
        if (id < ATTR_INT0 || id >= ATTR_INT0 + PO_INT_ATTRS || op < PO_OP_EQ || op > PO_OP_GE) continue;
        conds[nc][0] = (uint8_t)(id - ATTR_INT0);
        conds[nc][1] = (uint8_t)op;
        memcpy(&conds[nc][2], &v, 4);
        nc++;
    }
    po_w_u8(&w, (uint32_t)nc);
    for (int i = 0; i < nc; i++) {
        uint32_t v;
        memcpy(&v, &conds[i][2], 4);
        po_w_u8(&w, conds[i][0]);
        po_w_u8(&w, conds[i][1]);
        po_w_u32(&w, v);
    }
    int nw = 0;
    uint16_t want[PO_WANT_MAX];
    for (uint32_t i = 0; ids && i < nids && nw < PO_WANT_MAX; i++) {
        const uint16_t id = (uint16_t)psp_read16(ids + 2u * i);
        if (id >= ATTR_SBIN) want[nw++] = id;
    }
    po_w_u8(&w, (uint32_t)nw);
    for (int i = 0; i < nw; i++) po_w_u16(&w, want[i]);
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    char cs[PO_CONDS_MAX * 24 + 1] = "";
    size_t cl = 0;
    for (int i = 0; i < nc && cl < sizeof cs - 24; i++) {
        uint32_t v;
        memcpy(&v, &conds[i][2], 4);
        cl += (size_t)snprintf(cs + cl, sizeof cs - cl, " [int %u op %u %u]", conds[i][0], conds[i][1], v);
    }
    online_log("matching: search from %u, up to %u, %d condition(s)%s, flags 0x%08X/0x%08X%s: request %u", start, max, nc, cs,
               ffilter, fattr, free_only ? ", free places only" : "", p->game_req);
    psp_ret(0);
}

/* GetRoomDataExternalList(ctx, {u64 *rooms, count, attribute ids *, count}, option, &id). */
static void get_room_external_list(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    if (!req || !connected()) { psp_ret(M2_ERROR); return; }
    pending *p = pend_new(R_FETCH, opt, EV_GET_EXTERNAL_LIST);
    if (!p) { psp_ret(M2_ERROR); return; }
    const uint32_t rooms = psp_read32(req), n = psp_read32(req + 4);
    uint8_t b[256];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_FETCH);
    po_w_u32(&w, p->proto_req);
    const uint32_t k = n > PO_FETCH_MAX ? PO_FETCH_MAX : n;
    po_w_u8(&w, k);
    for (uint32_t i = 0; i < k; i++) po_w_u32(&w, rooms ? psp_read32(rooms + 8u * i) : 0);
    po_w_u8(&w, 3);
    po_w_u16(&w, ATTR_SBIN);
    po_w_u16(&w, ATTR_BIN_EXT0);
    po_w_u16(&w, ATTR_BIN_EXT0 + 1);
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    psp_ret(0);
}

static void room_set_common(int internal) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    if (!req || !connected() || !g_rm.id) { psp_ret(M2_ERROR); return; }
    pending *p = pend_new(R_SET, opt, internal ? EV_SET_INTERNAL : EV_SET_EXTERNAL);
    if (!p) { psp_ret(M2_ERROR); return; }
    uint32_t ints[PO_INT_ATTRS] = { 0 }, imask = 0, fmask = 0, fval = 0, rf_set = 0, rf_clear = 0;
    static po_bin bins[PO_ROOM_BINS_MAX];
    int nb = 0;
    if (internal) {
        /* {u64 room, u32 flag filter, u32 flag values, bins *, count, ...} */
        fmask = psp_read32(req + 8);
        fval = psp_read32(req + 12);
        /* The closed bit is the server's: a party room is closed while its mission runs [log: the
         * leader's SetRoomDataInternal with filter and flags 0x40000000 at the mission start, spec
         * 4.12; flags 0 again on the return]. Find Party searches for rooms without it (flag filter
         * 0x64000000), and a closed room refuses joins. Without this, a player could find and join
         * a party in a mission, and the leader's game kicked them out at once. */
        if (fmask & F_CLOSED) {
            if (fval & F_CLOSED) rf_set = PO_RF_CLOSED; else rf_clear = PO_RF_CLOSED;
        }
        online_log("matching: room data: flag filter 0x%08X, flags 0x%08X%s", fmask, fval,
                   rf_set ? " (closed)" : rf_clear ? " (open)" : "");
        read_bins(psp_read32(req + 16), psp_read32(req + 20), bins, &nb, PO_ROOM_BINS_MAX);
    } else {
        /* {u64 room, ints *, count, searchable bins *, count, bins *, count} */
        imask = read_ints(psp_read32(req + 8), psp_read32(req + 12), ints);
        read_bins(psp_read32(req + 16), psp_read32(req + 20), bins, &nb, PO_ROOM_BINS_MAX);
        read_bins(psp_read32(req + 24), psp_read32(req + 28), bins, &nb, PO_ROOM_BINS_MAX);
    }
    static uint8_t b[PO_PACKET_MAX];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_SET);
    po_w_u32(&w, p->proto_req);
    po_w_u32(&w, g_rm.id);
    po_w_u32(&w, rf_set);
    po_w_u32(&w, rf_clear);
    po_w_bytes(&w, "\0\0\0\0\0\0\0\0", 8);
    po_w_u32(&w, fmask & ~(F_FULL | F_CLOSED));
    po_w_u32(&w, fval);
    po_w_u8(&w, imask);
    for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, ints[i]);
    po_w_bins(&w, bins, nb);
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    psp_ret(0);
}

static void set_room_internal(void) { room_set_common(1); }
static void set_room_external(void) { room_set_common(0); }

/* KickoutRoomMember(ctx, {u64 room, u16 member, option data}, option, &id). */
static void kickout(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    if (!req || !connected() || !g_rm.id) { psp_ret(M2_ERROR); return; }
    pending *p = pend_new(R_KICK, opt, EV_KICKOUT);
    if (!p) { psp_ret(M2_ERROR); return; }
    const uint16_t target = (uint16_t)psp_read16(req + 8);
    uint32_t optlen = psp_read32(req + 28);
    if (optlen > PO_OPT_MAX) optlen = PO_OPT_MAX;
    uint8_t optdata[PO_OPT_MAX] = { 0 };
    if (optlen) psp_mem_read_block(optdata, req + 12, optlen);
    uint8_t b[64];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_KICK);
    po_w_u32(&w, p->proto_req);
    po_w_u32(&w, g_rm.id);
    po_w_u16(&w, target);
    po_w_blob(&w, optdata, optlen);
    send_w(&w);
    if (out) psp_write32(out, p->game_req);
    online_log("matching: the owner removes member %u", target);
    psp_ret(0);
}

static void deliver_msg(uint16_t from, const uint8_t *msg, size_t len);

/* A message to everyone reaches its sender too, a frame later [traced: the lobby's handlers skip
 * their own messages, 0x08CB3A78, 0x08CB3C88; the member's own lobby data comes back this way:
 * without it, its own entry stays empty in GetLobbyPlayerInfo]. */
typedef struct { uint32_t room; uint16_t from; uint32_t len; uint8_t data[]; } echo_msg;
static void echo_later(void *ctx) {
    echo_msg *e = ctx;
    if (e->room == g_rm.id && g_rm.msg_cb) deliver_msg(e->from, e->data, e->len);
    free(e);
}

/* The first 200 room messages, sent and received, go to the game log (their first 32 bytes;
 * PSP2I_ONLINE_TRAFFIC_LOG=<count> logs more). */
static void log_msg(const char *dir, int cast, uint16_t who, const uint8_t *d, size_t n) {
    static int logged, cap = -1;
    if (cap < 0) { const char *e = getenv("PSP2I_ONLINE_TRAFFIC_LOG"); cap = e && atoi(e) > 0 ? atoi(e) : 200; }
    if (logged >= cap) return;
    logged++;
    char hex[32 * 3 + 1];
    size_t k = 0;
    for (size_t i = 0; i < n && i < 32; i++) k += (size_t)snprintf(hex + k, sizeof hex - k, "%02X ", d[i]);
    hex[k] = 0;
    online_log("matching: message %s %s %u, %u bytes: %s", dir, cast == 1 ? "everyone; from" : cast ? "to" : "from",
               who, (unsigned)n, hex);
}

/* SendRoomMessage(ctx, {u64 room, u8 cast, target at +12, message * +20, length +24}, option, &id). */
static void send_room_message(void) {
    const uint32_t req = psp_arg(1), opt = psp_arg(2), out = psp_arg(3);
    if (!req || !connected() || !g_rm.id) { psp_ret(M2_ERROR); return; }
    const uint32_t cast = psp_read8(req + 8), msg = psp_read32(req + 20);
    uint32_t len = psp_read32(req + 24);
    if (len > PO_ROOM_MSG_MAX) { online_log("matching: a %u-byte room message is too long", len); psp_ret(M2_ERROR); return; }
    static uint8_t data[PO_ROOM_MSG_MAX];
    if (len && msg) psp_mem_read_block(data, msg, len);
    uint16_t to[PO_MEMBERS_MAX];
    int n = 0, listed = 0;
    /* The game's cast types [traced: sendRoomMessage 0x08CB22C0]: 1 everyone, 2 one member (its
     * id at +12); 3: a list {u16 *ids, u32 count} at +12. */
    if (cast == 2) { to[n++] = (uint16_t)psp_read16(req + 12); listed = 1; }
    else if (cast == 3) {
        const uint32_t ids = psp_read32(req + 12), k = psp_read32(req + 16);
        for (uint32_t i = 0; ids && i < k && n < PO_MEMBERS_MAX; i++) to[n++] = (uint16_t)psp_read16(ids + 2u * i);
        listed = 1;
    }
    log_msg("sent", cast == 2 ? 2 : 1, cast == 2 ? to[0] : g_rm.me, data, len);
    static uint8_t b[PO_ROOM_MSG_MAX + 256];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_ROOM_MSG);
    po_w_u32(&w, 0);
    po_w_u32(&w, g_rm.id);
    po_w_u8(&w, listed ? 1u : 0u);
    po_w_u8(&w, (uint32_t)n);
    for (int i = 0; i < n; i++) po_w_u16(&w, to[i]);
    po_w_blob(&w, data, len);
    send_w(&w);
    if (!listed) {
        echo_msg *e = malloc(sizeof *e + len);
        if (e) {
            e->room = g_rm.id; e->from = g_rm.me; e->len = len;
            memcpy(e->data, data, len);
            online_later(echo_later, e);
        }
    }
    answer_later(opt, out, EV_SEND_MSG, 0, 0);
    psp_ret(0);
}

/* SignalingGetConnectionStatus(ctx, room (a2/a3), member (t0), &status, &address, &port). */
static void signaling_status(void) {
    const uint16_t member = (uint16_t)psp_arg(4);
    const uint32_t st = psp_arg(5), addr = psp_arg(6), port = psp_arg(7);
    const int known = g_rm.id && member_get(member) != NULL;
    if (st) psp_write32(st, known ? 2u : 0u);
    if (addr) psp_write32(addr, known ? (member == g_rm.me ? 0 : online_member_ip(member)) : 0);
    if (port) { psp_write8(port, 3658 >> 8); psp_write8(port + 1, 3658 & 0xFF); }
    psp_ret(known ? 0 : M2_ERROR);
}

static void abort_request(void) { online_log("matching: abort request %u", psp_arg(1)); psp_ret(0); }

/* ---- From the server ---------------------------------------------------------------------- */

static void room_event(uint32_t event, uint32_t data) {
    if (!g_rm.ev_cb) return;
    const uint32_t args[7] = { g_ctx, 0, g_rm.id, 0, event, data, g_rm.ev_arg };
    online_call(g_rm.ev_cb, args, 7);
}

typedef struct { uint32_t room; uint16_t member; uint32_t event; } sig_later;

static void sig_deliver(void *v) {
    sig_later *q = (sig_later *)v;
    if (g_sig_cb && q->room == g_rm.id) {
        online_log("matching: signaling %s with member %u", q->event == SIG_UP ? "established" : "dead", q->member);
        const uint32_t args[8] = { g_ctx, 0, q->room, 0, q->member, q->event, 0, g_sig_arg };
        online_call(g_sig_cb, args, 8);
    }
    free(q);
}

static void signal_member(uint16_t member, uint32_t event) {
    sig_later *q = (sig_later *)calloc(1, sizeof *q);
    if (!q) return;
    q->room = g_rm.id;
    q->member = member;
    q->event = event;
    online_later(sig_deliver, q);
}

/* The member update the game reads on 0x1101/0x1102: {member *, u8 cause, option data}. */
static uint32_t member_update(const po_member *m, int cause) {
    const uint32_t d = galloc(32);
    psp_write32(d, member_rec(m, 0, m->id == g_rm.owner));
    psp_write8(d + 4, (uint32_t)cause);
    return d;
}

static void on_entered(pending *p) {
    memset(&g_rm, 0, sizeof g_rm);
    g_rm.id = p->room.id;
    g_rm.me = p->me;
    g_rm.owner = p->room.owner;
    g_rm.max = p->room.max_members;
    g_rm.app_flags = p->room.app_flags;
    g_rm.nm = p->nm;
    memcpy(g_rm.m, p->m, sizeof p->m[0] * (size_t)p->nm);
    g_rm.ev_cb = p->ev_cb;
    g_rm.ev_arg = p->ev_arg;
    g_rm.msg_cb = p->msg_cb;
    g_rm.msg_arg = p->msg_arg;
    online_room_set(g_rm.id, g_rm.me);
    online_room_set_owner(g_rm.owner);
    const uint32_t d = galloc(16);
    psp_write32(d, room_internal(&p->room));
    online_log("matching: in room %u as member %u (owner %u, %d member(s))", g_rm.id, g_rm.me, g_rm.owner, g_rm.nm);
    request_cb(p->cb, p->arg, p->game_req, p->event, 0, d);
    for (int i = 0; i < g_rm.nm; i++)
        if (g_rm.m[i].id != g_rm.me) signal_member(g_rm.m[i].id, SIG_UP);
}

static uint32_t error_of(int code) {
    switch (code) {
    case PO_E_NOT_FOUND: return M2_ERR_NOT_FOUND;
    case PO_E_ROOM_FULL: return M2_ERR_ROOM_FULL;
    case PO_E_CLOSED: return M2_ERR_ROOM_FULL; /* a party in its mission: "can't join", as a full one */
    case PO_E_PASSWORD: return M2_ERR_PASSWORD;
    default: return M2_ERR_GENERIC;
    }
}

static void on_result(const uint8_t *d, size_t n) {
    po_r r;
    po_r_init(&r, d, n);
    po_r_u8(&r);
    const uint32_t req = po_r_u32(&r);
    po_r_u8(&r);
    const int code = (int)po_r_u16(&r);
    pending *p = pend_find(req);
    if (!p) return;
    online_log("matching: request %u: %s", p->game_req, po_error_name(code));
    request_cb(p->cb, p->arg, p->game_req, p->event, code ? error_of(code) : 0, code ? 0 : galloc(16));
    pend_free(p);
}

static void on_search_part(const uint8_t *d, size_t n) {
    po_r r;
    po_r_init(&r, d, n);
    po_r_u8(&r);
    const uint32_t req = po_r_u32(&r);
    pending *p = pend_find(req);
    if (!p) return;
    p->total = po_r_u32(&r);
    p->start = po_r_u32(&r);
    po_r_u8(&r);
    const int last = (int)po_r_u8(&r), k = (int)po_r_u8(&r);
    for (int i = 0; i < k && !r.err; i++) {
        static po_room tmp;
        if (po_r_room(&r, &tmp) != 0) break;
        if (p->n < PO_SEARCH_MAX) p->rooms[p->n++] = tmp;
    }
    if (!last) return;
    uint32_t next = 0;
    for (int i = p->n - 1; i >= 0; i--) next = room_external(&p->rooms[i], next);
    const uint32_t res = galloc(32);
    if (p->kind == R_SEARCH) {
        psp_write32(res, p->start);
        psp_write32(res + 4, p->total);
        psp_write32(res + 8, (uint32_t)p->n);
        psp_write32(res + 12, next);
    } else {
        psp_write32(res, next);
        psp_write32(res + 4, (uint32_t)p->n);
    }
    online_log("matching: %s: %u room(s) in all, %d returned", p->kind == R_SEARCH ? "search" : "fetch", p->total, p->n);
    request_cb(p->cb, p->arg, p->game_req, p->event, 0, res);
    pend_free(p);
}

static void on_message(const uint8_t *d, size_t n) {
    po_r r;
    po_r_init(&r, d, n);
    const int type = (int)po_r_u8(&r);
    switch (type) {
    case PO_RESULT: on_result(d, n); return;
    case PO_SEARCH_PART: on_search_part(d, n); return;
    case PO_ROOM_ENTER: {
        const uint32_t req = po_r_u32(&r);
        pending *p = pend_find(req);
        if (!p) return;
        po_r_room(&r, &p->room);
        p->me = (uint16_t)po_r_u16(&r);
        p->entered = 1;
        p->nm = 0;
        return;
    }
    case PO_EV_MEMBER_IN: {
        const uint32_t room = po_r_u32(&r);
        po_member m;
        if (po_r_member(&r, &m) != 0) return;
        if (m.flags & PO_MF_INITIAL) {
            for (int i = 0; i < MAX_PENDING; i++) {
                pending *p = g_p[i];
                if (p && p->entered && p->room.id == room && p->nm < PO_MEMBERS_MAX) { p->m[p->nm++] = m; return; }
            }
            return;
        }
        if (room != g_rm.id || g_rm.nm >= PO_MEMBERS_MAX) return;
        g_rm.m[g_rm.nm++] = m;
        online_log("matching: %s joined (member %u)", m.online_id, m.id);
        room_event(RE_JOINED, member_update(&m, 0));
        signal_member(m.id, SIG_UP);
        return;
    }
    case PO_ROOM_READY: {
        const uint32_t req = po_r_u32(&r);
        pending *p = pend_find(req);
        if (!p || !p->entered) return;
        on_entered(p);
        pend_free(p);
        return;
    }
    case PO_EV_MEMBER_OUT: {
        const uint32_t room = po_r_u32(&r);
        const uint16_t id = (uint16_t)po_r_u16(&r);
        const int cause = (int)po_r_u8(&r);
        if (room != g_rm.id) return;
        for (int i = 0; i < g_rm.nm; i++) {
            if (g_rm.m[i].id != id) continue;
            const po_member gone = g_rm.m[i];
            g_rm.m[i] = g_rm.m[--g_rm.nm];
            online_log("matching: %s left (member %u, cause %d)", gone.online_id, id, cause);
            online_room_member_gone(id);
            room_event(RE_LEFT, member_update(&gone, cause));
            signal_member(id, SIG_DEAD);
            break;
        }
        return;
    }
    case PO_EV_OWNER: {
        const uint32_t room = po_r_u32(&r);
        const uint16_t neu = (uint16_t)po_r_u16(&r), old = (uint16_t)po_r_u16(&r);
        const int cause = (int)po_r_u8(&r);
        if (room != g_rm.id) return;
        g_rm.owner = neu;
        online_room_set_owner(neu);
        const uint32_t dd = galloc(32);
        psp_write16(dd, old);
        psp_write16(dd + 2, neu);
        psp_write8(dd + 4, (uint32_t)cause);
        online_log("matching: member %u owns the room now", neu);
        room_event(RE_OWNER, dd);
        return;
    }
    case PO_EV_ROOM_GONE: {
        const uint32_t room = po_r_u32(&r);
        const int cause = (int)po_r_u8(&r);
        if (room != g_rm.id) return;
        online_log("matching: out of room %u (cause %d)", room, cause);
        const uint32_t dd = galloc(32);
        psp_write8(dd, (uint32_t)cause);
        /* A kicked member gets "kicked out" (0x1103) alone: the room still exists. With "destroyed"
         * (0x1104) after it as well, the game shut its whole network session down (2026-12-17). */
        room_event(cause == PO_CAUSE_KICK ? RE_KICKED : RE_GONE, dd);
        forget_room();
        return;
    }
    case PO_EV_ROOM_DATA: {
        const uint32_t room = po_r_u32(&r);
        po_r_u16(&r);
        static po_room info;
        if (po_r_room(&r, &info) != 0 || room != g_rm.id) return;
        g_rm.app_flags = info.app_flags;
        const uint32_t dd = galloc(32);
        psp_write32(dd, room_internal(&info));
        room_event(RE_DATA, dd);
        return;
    }
    case PO_EV_MEMBER_DATA: return;
    case PO_EV_ROOM_MSG: {
        const uint32_t room = po_r_u32(&r);
        const uint16_t from = (uint16_t)po_r_u16(&r);
        static uint8_t msg[PO_ROOM_MSG_MAX];
        const size_t len = po_r_blob(&r, msg, sizeof msg);
        if (r.err || room != g_rm.id || !g_rm.msg_cb) return;
        log_msg("read", 0, from, msg, len);
        deliver_msg(from, msg, len);
        return;
    }
    default: return;
    }
}

void online_matching_vblank(void) {
    static uint8_t b[PO_PACKET_MAX];
    for (int guard = 0; guard < 256; guard++) {
        const size_t n = oc_recv(OC_Q_CONTROL, b, sizeof b, 1);
        if (!n) break;
        on_message(b, n);
    }
    /* Lost the server: every request still waiting fails, the room is gone. */
    if (oc_state(NULL, 0, NULL) == OC_FAILED) {
        for (int i = 0; i < MAX_PENDING; i++) {
            pending *p = g_p[i];
            if (!p) continue;
            request_cb(p->cb, p->arg, p->game_req, p->event, M2_ERR_GENERIC, 0);
            pend_free(p);
        }
        if (g_rm.id) {
            online_log("matching: the server is gone: out of room %u", g_rm.id);
            const uint32_t dd = galloc(32);
            psp_write8(dd, PO_CAUSE_DISCONNECT);
            room_event(RE_GONE, dd);
            forget_room();
        }
    }
}

void online_matching_register(void) {
    for (int i = 0; i < MAX_PENDING; i++) if (g_p[i]) pend_free(g_p[i]);
    memset(&g_rm, 0, sizeof g_rm);
    g_ctx_used = 0;
    g_sig_cb = 0;
    psp_hle_register(0x2E61F6E1, "sceNpMatching2", "sceNpMatching2Init", m2_init);
    psp_hle_register(0x8BF37D8C, "sceNpMatching2", "sceNpMatching2Term", m2_term);
    psp_hle_register(0x5030CC53, "sceNpMatching2", "sceNpMatching2CreateContext", create_context);
    psp_hle_register(0x190FF903, "sceNpMatching2", "sceNpMatching2ContextStart", context_start);
    psp_hle_register(0x2B3892FC, "sceNpMatching2", "sceNpMatching2ContextStop", context_stop);
    psp_hle_register(0x3DE70241, "sceNpMatching2", "sceNpMatching2DestroyContext", destroy_context);
    psp_hle_register(0xA3C298D1, "sceNpMatching2", "sceNpMatching2RegisterSignalingCallback", register_signaling);
    psp_hle_register(0xF47342FC, "sceNpMatching2", "sceNpMatching2GetServerIdListLocal", get_server_ids);
    psp_hle_register(0x4EE3A8EC, "sceNpMatching2", "sceNpMatching2GetServerInfo", get_server_info);
    psp_hle_register(0xA53E7C69, "sceNpMatching2", "sceNpMatching2GetWorldInfoList", get_world_info_list);
    psp_hle_register(0x81C13E6D, "sceNpMatching2", "sceNpMatching2SearchRoom", search_room);
    psp_hle_register(0xAAD0946A, "sceNpMatching2", "sceNpMatching2CreateJoinRoom", create_join_room);
    psp_hle_register(0x7BBFC427, "sceNpMatching2", "sceNpMatching2JoinRoom", join_room);
    psp_hle_register(0xC870535A, "sceNpMatching2", "sceNpMatching2LeaveRoom", leave_room);
    psp_hle_register(0x97529ECC, "sceNpMatching2", "sceNpMatching2KickoutRoomMember", kickout);
    psp_hle_register(0xE6C93DBD, "sceNpMatching2", "sceNpMatching2SetRoomDataInternal", set_room_internal);
    psp_hle_register(0xD7D4AEB2, "sceNpMatching2", "sceNpMatching2SetRoomDataExternal", set_room_external);
    psp_hle_register(0x12C5A111, "sceNpMatching2", "sceNpMatching2GetRoomDataExternalList", get_room_external_list);
    psp_hle_register(0xC8FC5D41, "sceNpMatching2", "sceNpMatching2GetUserInfoList", get_user_info_list);
    psp_hle_register(0xF940D9AD, "sceNpMatching2", "sceNpMatching2SendRoomMessage", send_room_message);
    psp_hle_register(0x6D6D0C75, "sceNpMatching2", "sceNpMatching2SignalingGetConnectionStatus", signaling_status);
    psp_hle_register(0xFADBA9DB, "sceNpMatching2", "sceNpMatching2AbortRequest", abort_request);
}

/* A room message to the game's message callback. */
static void deliver_msg(uint16_t from, const uint8_t *msg, size_t len) {
    const po_member *m = member_get(from);
    const uint32_t gm = galloc((uint32_t)len + 1), info = galloc(32);
    gwrite(gm, msg, (uint32_t)len);
    psp_write8(info + 1, 1);
    psp_write32(info + 8, user_info(m ? m->online_id : "Player"));
    psp_write32(info + 12, gm);
    psp_write32(info + 16, (uint32_t)len);
    const uint32_t args[8] = { g_ctx, 0, g_rm.id, 0, from, RM_MESSAGE, info, g_rm.msg_arg };
    online_call(g_rm.msg_cb, args, 8);
}
