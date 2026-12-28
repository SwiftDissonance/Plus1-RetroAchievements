/* sceNet, sceNetInet (sockets), sceNetApctl, sceNetResolver, sceNetUpnp and the infrastructure
 * network dialog, for Internet Multi Mode.
 *
 * The game's room traffic uses NP P2P sockets [traced: 0x08CB6A74, 0x08D9C3B4, 0x08D9DEB8]:
 * sceNetInetSocket(AF_INET, 6 = datagram P2P or 10 = stream P2P), addresses {len, family, port at
 * +2, address at +4, 3658 at +8}, non-blocking (recv with MSG_DONTWAIT, select with a zero
 * timeout), errors as 0x80010000 | errno (11 EAGAIN, 119 EINPROGRESS, 120 EALREADY).
 * Here every such socket goes through the server, scoped to the room: datagrams as ROOM_DGRAM
 * (unreliable), streams as ROOM_STREAM (reliable, ordered) with a small connect/accept/close
 * exchange in the first byte. A room member's address is 10.80.<member id>: the game connects to
 * it and the relay finds the member.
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

#ifndef PO_ROOM_STREAM
#define PO_ROOM_STREAM 0x41
#endif
#ifndef PO_CH_STREAM
#define PO_CH_STREAM 4
#endif

#define E_AGAIN       11
#define E_BADF        9
#define E_INVAL       22
#define E_MSGSIZE     90
#define E_NOTSOCK     88
#define E_CONNRESET   104
#define E_ISCONN      127
#define E_NOTCONN     128
#define E_CONNREFUSED 111
#define E_INPROGRESS  119
#define E_ALREADY     120
#define E_TIMEDOUT    116
#define MSG_DONTWAIT  0x80
#define SOL_SOCKET    0xFFFF
#define SO_NBIO       0x1009
#define SO_ERROR      0x1007

static void ok(void) { psp_ret(0); }

/* ---- The room: who is who ---------------------------------------------------------------- */

static uint32_t g_room;
static uint16_t g_me, g_owner;

void online_room_set_owner(uint16_t owner) { g_owner = owner; }

/* A player's address: 10.<81 + session bits 16-21>.<bits 8-15>.<bits 0-7> of its session number
 * on the server, known from the handshake, before any room. The game announces its own address
 * (from the access point's info) to the other games' servers in its link handshake, so every
 * player needs its own [traced: F0 02 carries "10.80.0.1:14001" style addresses]. */
uint32_t online_player_ip(uint32_t session) {
    const uint8_t b[4] = { 10, (uint8_t)(81 + ((session >> 16) & 63)), (uint8_t)(session >> 8), (uint8_t)session };
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

uint32_t online_member_ip(uint16_t member) {
    const uint32_t session = online_member_session(member);
    if (session) return online_player_ip(session);
    const uint8_t b[4] = { 10, 80, (uint8_t)(member >> 8), (uint8_t)member };
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* A virtual address back to a member id: 0 when it is none. 0.0.0.0 and 127.x are the player: the
 * game takes its own address as 0 [traced: renewRoomMemberConnectionStatus, 0x08CB4F60], and every
 * copy's client connects to its own local server there right after "preparing GlobalMainServer"
 * (ports 13009, 12000, 12039: "Room Owner IPAddr = 0.0.0.0" is that local server). Sending those
 * to the room's owner instead crashed the member's game (tested 2026-12-16). */
static uint16_t member_of(const uint8_t ip[4]) {
    if (ip[0] == 10 && ip[1] == 80) return (uint16_t)(ip[2] << 8 | ip[3]);
    if (ip[0] == 10 && ip[1] >= 81 && ip[1] < 81 + 64) {
        const uint32_t session = (uint32_t)(ip[1] - 81) << 16 | (uint32_t)ip[2] << 8 | ip[3];
        const uint16_t m = online_member_by_session(session);
        if (m) return m;
        oc_identity id;
        if (oc_identity_get(&id) == 0 && id.session == session) return g_me;
        return 0;
    }
    if ((ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0) || ip[0] == 127) return g_me;
    return 0;
}

/* Stream and datagram traffic in the log: sizes and the first bytes, the first few hundred
 * (PSP2I_ONLINE_TRAFFIC_LOG=<count> logs more, to trace later messages such as chat). */
static int g_traffic_logged;
static void log_traffic(const char *dir, int fd, int stream, uint16_t member, uint16_t port, const uint8_t *d, uint32_t n) {
    static int cap = -1;
    if (cap < 0) { const char *e = getenv("PSP2I_ONLINE_TRAFFIC_LOG"); cap = e && atoi(e) > 0 ? atoi(e) : 400; }
    if (g_traffic_logged >= cap) return;
    g_traffic_logged++;
    char hex[3 * 64 + 1] = "";
    for (uint32_t i = 0; i < n && i < 64; i++) snprintf(hex + 3 * i, 4, " %02X", d[i]);
    online_log("inet: %s %s fd %d %s member %u port %u: %u bytes:%s", stream ? "stream" : "dgram", dir, fd,
               dir[0] == 's' ? "to" : "from", member, port, n, hex);
}

/* ---- Sockets ----------------------------------------------------------------------------- */

#define MAX_SOCK 64
#define BACKLOG 16
enum { T_DGRAM = 1, T_STREAM = 2 };
enum { ST_OPEN = 0, ST_LISTEN, ST_CONNECTING, ST_CONNECTED, ST_PEER_CLOSED, ST_RESET };
enum { K_SYN = 1, K_ACK, K_DATA, K_FIN, K_RST };

typedef struct pkt { struct pkt *next; uint16_t member, port; uint32_t len; uint64_t hold_until; uint8_t data[]; } pkt;

typedef struct {
    int used, type, nbio, state, err;
    uint16_t port;              /* bound, local */
    uint32_t bound_at;          /* bind order: a datagram goes to the latest socket on its port */
    uint16_t peer, peer_port;   /* stream: the other end */
    pkt *head, *tail;           /* datagrams in, or stream bytes in (one pkt per chunk) */
    uint32_t rx_off;            /* stream: bytes of head already read */
    int nback;
    struct { uint16_t member, port; } back[BACKLOG];
} sock;

static sock g_s[MAX_SOCK];
static uint16_t g_next_port = 0xC000;
static uint32_t g_errno;

static void set_errno(int e) { g_errno = 0x80010000u | (uint32_t)e; }

static sock *sock_get(uint32_t fd) { return fd >= 1 && fd <= MAX_SOCK && g_s[fd - 1].used ? &g_s[fd - 1] : NULL; }

static void pkts_free(sock *s) {
    while (s->head) { pkt *n = s->head->next; free(s->head); s->head = n; }
    s->tail = NULL;
    s->rx_off = 0;
}

static void push(sock *s, uint16_t member, uint16_t port, const uint8_t *d, uint32_t n) {
    pkt *p = (pkt *)malloc(sizeof *p + n);
    if (!p) return;
    p->next = NULL;
    p->member = member;
    p->port = port;
    p->len = n;
    p->hold_until = 0;
    if (n) memcpy(p->data, d, n);
    /* The session's "your own character" message (C:0A S:08, 2792 B) is kept only when the client's
     * character table (*0x08ED8CEC) already exists [traced: the handler 0x08A642DC -> 0x08ABB4A8
     * skips it otherwise; the table is made at area set-up, 0x08ABB3A4 from 0x08ACD6A0, which on
     * our loopback came ~1 s after the message]. Without it the player's own entry stays empty and
     * the mission terminal closes at once (the client never registers the room's objects, 01 05).
     * So hold it until the table exists (at most 10 s). [test, 2026-12-16 22:02, Internet mode, a
     * party of one: the message was released when the table was ready, the client sent its 01 05s and
     * the Mission Terminal opened (the user).]
     * Why a hold and not something else (online-timing, 2026-12-17): the game's own code never fills
     * the entry later; the handler simply drops an early 0A 08 [traced: only 0x08ABB4A8 stores T+88,
     * and the old build drops it too]. So in the real game network timing brings the message, and
     * the burst after it (10 06, 10 05, 10 06, 10 23, 02 1B, 0C 1F), after the table: on a same-PC
     * loopback it arrives in the frame it is sent (vb 9322 vs the table at 9351). Handing a kept copy
     * to the handler once the table exists, with the rest of the burst delivered at once, filled the
     * entry and the pillar's objects registered, but the Mission Terminal still closed (two user runs,
     * 60 fps); this hold, which delays the burst as a network would, works at 30 and 60 fps (user
     * runs). The hold acts only while the table is missing, so between PCs, where the message comes
     * later, it never waits. */
    if (s->type == T_STREAM && n >= 8 && d[4] == 0x0A && d[5] == 0x08) p->hold_until = psp_sched_now_us() + 10000000u;
    if (s->tail) s->tail->next = p; else s->head = p;
    s->tail = p;
}

/* Send to a member: a datagram, or a stream segment (kind + data). */
static int relay(int stream, uint16_t to, uint16_t sport, uint16_t dport, int kind, const uint8_t *d, uint32_t n) {
    if (!g_room || !to) return -1;
    if (n > PO_DGRAM_MAX - 1) return -1;
    static uint8_t b[16 + PO_DGRAM_MAX];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, stream ? PO_ROOM_STREAM : PO_ROOM_DGRAM);
    po_w_u32(&w, g_room);
    po_w_u16(&w, g_me);
    po_w_u16(&w, to);
    po_w_u16(&w, sport);
    po_w_u16(&w, dport);
    if (stream) po_w_u8(&w, (uint32_t)kind);
    po_w_bytes(&w, d, n);
    if (w.err) return -1;
    if (to == g_me) { online_room_dgram_in(b, w.len); return 0; } /* to ourselves: no server */
    return oc_send(stream ? PO_CH_STREAM : PO_CH_ROOM, b, w.len);
}

static sock *stream_for(uint16_t member, uint16_t sport, uint16_t dport) {
    for (int i = 0; i < MAX_SOCK; i++) {
        sock *s = &g_s[i];
        if (s->used && s->type == T_STREAM && s->state != ST_LISTEN && s->peer == member && s->peer_port == sport &&
            s->port == dport)
            return s;
    }
    return NULL;
}

void online_room_dgram_in(const uint8_t *m, size_t len) {
    if (len < 13) return;
    po_r r;
    po_r_init(&r, m, 13);
    const int type = (int)po_r_u8(&r);
    const uint32_t room = po_r_u32(&r);
    const uint16_t from = (uint16_t)po_r_u16(&r);
    po_r_u16(&r);
    const uint16_t sport = (uint16_t)po_r_u16(&r), dport = (uint16_t)po_r_u16(&r);
    if (room != g_room) return;
    const uint8_t *d = m + 13;
    uint32_t n = (uint32_t)(len - 13);
    if (type == PO_ROOM_DGRAM) {
        /* Several sockets may share a port (the room owner binds its two datagram sockets to the
         * same virtual port): the one bound first gets it [tested: the owner reads the members'
         * hello on its first socket and on that one only]. */
        sock *to = NULL;
        for (int i = 0; i < MAX_SOCK; i++) {
            sock *s = &g_s[i];
            if (s->used && s->type == T_DGRAM && s->port == dport && (!to || s->bound_at < to->bound_at)) to = s;
        }
        if (to) push(to, from, sport, d, n);
        return;
    }
    if (!n) return;
    const int kind = d[0];
    d++;
    n--;
    sock *s = stream_for(from, sport, dport);
    switch (kind) {
    case K_SYN:
        if (s) return; /* again */
        for (int i = 0; i < MAX_SOCK; i++) {
            sock *l = &g_s[i];
            if (!l->used || l->type != T_STREAM || l->state != ST_LISTEN || l->port != dport) continue;
            if (l->nback < BACKLOG) {
                l->back[l->nback].member = from;
                l->back[l->nback].port = sport;
                l->nback++;
            }
            return;
        }
        relay(1, from, dport, sport, K_RST, NULL, 0);
        return;
    case K_ACK:
        if (s && s->state == ST_CONNECTING) { s->state = ST_CONNECTED; online_log("inet: stream to member %u port %u connected", from, sport); }
        return;
    case K_DATA:
        if (s && (s->state == ST_CONNECTED || s->state == ST_CONNECTING)) push(s, from, sport, d, n);
        else if (!s) relay(1, from, dport, sport, K_RST, NULL, 0);
        return;
    case K_FIN:
        if (s) s->state = ST_PEER_CLOSED;
        return;
    case K_RST:
        if (s) { s->err = s->state == ST_CONNECTING ? E_CONNREFUSED : E_CONNRESET; s->state = ST_RESET; }
        return;
    }
}

/* Take what the server relayed (game thread). */
static void pump(void) {
    static uint8_t b[PO_PACKET_MAX];
    for (int guard = 0; guard < 512; guard++) {
        const size_t n = oc_recv(OC_Q_ROOM, b, sizeof b, 1);
        if (!n) break;
        online_room_dgram_in(b, n);
    }
}

void online_room_set(uint32_t room, uint16_t me) {
    if (room == g_room && me == g_me) return;
    /* Out of a room: every stream through it ends. */
    for (int i = 0; i < MAX_SOCK; i++) {
        sock *s = &g_s[i];
        if (!s->used || s->type != T_STREAM) continue;
        if (s->state == ST_CONNECTED || s->state == ST_CONNECTING) { s->state = ST_RESET; s->err = E_CONNRESET; }
        s->nback = 0;
    }
    online_log("inet: room %u, member %u", room, me);
    g_room = room;
    g_me = me;
}

void online_room_member_gone(uint16_t member) {
    for (int i = 0; i < MAX_SOCK; i++) {
        sock *s = &g_s[i];
        if (!s->used || s->type != T_STREAM) continue;
        if (s->peer == member && (s->state == ST_CONNECTED || s->state == ST_CONNECTING)) {
            s->state = ST_RESET;
            s->err = E_CONNRESET;
        }
        for (int k = 0; k < s->nback;)
            if (s->back[k].member == member) { memmove(&s->back[k], &s->back[k + 1], sizeof s->back[0] * (size_t)(s->nback - k - 1)); s->nback--; }
            else k++;
    }
}

/* A walk's stop held for a moment: a sharp turn through the stick's
 * centre makes the game send a stop and a start a frame or two apart, and the watcher shows the
 * stop. A stop (16 bytes, byte 6 = 2, byte 8 = 1) that follows a move (20 bytes, byte 6 = 3)
 * waits movement_stop_hold ms per member: a start or a move in that time drops it (and the
 * start with it); else it goes out late. */
#define HOLD_MAX 16
static struct { int used; uint16_t to, sport, dport; uint64_t due; uint8_t d[16]; } g_held[HOLD_MAX];
static struct { uint16_t to; uint64_t at; } g_moved[HOLD_MAX];
static unsigned g_held_n, g_held_dropped;

static uint64_t *moved_at(uint16_t to) {
    int free_i = -1, old_i = 0;
    for (int i = 0; i < HOLD_MAX; i++) {
        if (g_moved[i].to == to && g_moved[i].at) return &g_moved[i].at;
        if (!g_moved[i].at && free_i < 0) free_i = i;
        if (g_moved[i].at < g_moved[old_i].at) old_i = i;
    }
    const int i = free_i >= 0 ? free_i : old_i;
    g_moved[i].to = to;
    g_moved[i].at = 0;
    return &g_moved[i].at;
}

/* 1: the datagram was held or dropped here. */
static int movement_hold(uint16_t to, uint16_t sport, uint16_t dport, const uint8_t *b, uint32_t len) {
    const uint32_t hold_ms = online_move_stop_hold_ms();
    if (!hold_ms || to == 0xFFFF || len < 9) return 0;
    const uint64_t now = psp_sched_now_us();
    int held = -1;
    for (int i = 0; i < HOLD_MAX; i++) if (g_held[i].used && g_held[i].to == to) held = i;
    if (len == 20 && b[6] == 3) {
        *moved_at(to) = now;
        if (held >= 0) {
            g_held[held].used = 0;
            g_held_dropped++;
            online_log("move: stop to member %u dropped: the walk went on (%u held, %u dropped)", to, g_held_n, g_held_dropped);
        }
        return 0;
    }
    if (len != 16 || b[6] != 2) return 0;
    if (held >= 0) {
        g_held[held].used = 0;
        g_held_dropped++;
        online_log("move: stop and start (byte 8 = %u) to member %u both dropped: a turn through the stick's centre (%u held, %u dropped)",
                   b[8], to, g_held_n, g_held_dropped);
        return 1;
    }
    uint64_t *m = moved_at(to);
    if (b[8] != 1 || !*m || now - *m > 1500000u) return 0;
    for (int i = 0; i < HOLD_MAX; i++) {
        if (g_held[i].used) continue;
        g_held[i].used = 1;
        g_held[i].to = to;
        g_held[i].sport = sport;
        g_held[i].dport = dport;
        g_held[i].due = now + (uint64_t)hold_ms * 1000u;
        memcpy(g_held[i].d, b, 16);
        g_held_n++;
        return 1;
    }
    return 0;
}

static void movement_release(void) {
    const uint64_t now = psp_sched_now_us();
    for (int i = 0; i < HOLD_MAX; i++) {
        if (!g_held[i].used || now < g_held[i].due) continue;
        g_held[i].used = 0;
        *moved_at(g_held[i].to) = 0;
        relay(0, g_held[i].to, g_held[i].sport, g_held[i].dport, 0, g_held[i].d, 16);
        online_log("move: stop to member %u sent after the hold", g_held[i].to);
    }
}

void online_inet_vblank(void) {
    pump();
    movement_release();
}

/* A P2P address: +2 the port, +4 the address, +8 the virtual port. The game's streams put their
 * own port at +2 and the NP port 3658 at +8; its datagram sockets put 3658 at +2 and tell
 * themselves apart by the virtual port at +8 [traced: two datagram sockets bound with +2 = 3658].
 * A socket's port in the relay is +2, or +8 when +2 is the NP port. */
#define NP_PORT 3658
static void read_addr(uint32_t a, uint8_t ip[4], uint16_t *port) {
    *port = (uint16_t)(psp_read8(a + 2) << 8 | psp_read8(a + 3));
    const uint16_t vport = (uint16_t)(psp_read8(a + 8) << 8 | psp_read8(a + 9));
    if (*port == NP_PORT && vport) *port = vport;
    for (int i = 0; i < 4; i++) ip[i] = psp_read8(a + 4 + (uint32_t)i);
}

static void write_addr_kind(uint32_t a, uint32_t lenp, uint16_t member, uint16_t port, int dgram) {
    if (!a) return;
    const uint32_t ip = online_member_ip(member);
    const uint16_t p2 = dgram ? NP_PORT : port, p8 = dgram ? port : NP_PORT;
    psp_write8(a, 16);
    psp_write8(a + 1, 2);
    psp_write8(a + 2, (uint8_t)(p2 >> 8));
    psp_write8(a + 3, (uint8_t)p2);
    psp_write32(a + 4, ip);
    psp_write8(a + 8, (uint8_t)(p8 >> 8));
    psp_write8(a + 9, (uint8_t)p8);
    for (int i = 10; i < 16; i++) psp_write8(a + (uint32_t)i, 0);
    if (lenp) psp_write32(lenp, 16);
}

static void write_addr(uint32_t a, uint32_t lenp, uint16_t member, uint16_t port) {
    write_addr_kind(a, lenp, member, port, 0);
}

static void inet_socket(void) {
    const uint32_t type = psp_arg(1);
    for (int i = 0; i < MAX_SOCK; i++)
        if (!g_s[i].used) {
            memset(&g_s[i], 0, sizeof g_s[i]);
            g_s[i].used = 1;
            g_s[i].type = type == 1 || type == 10 ? T_STREAM : T_DGRAM;
            online_log("inet: socket %d (type %u)", i + 1, type);
            psp_ret((uint32_t)i + 1);
            return;
        }
    set_errno(24);
    psp_ret(0xFFFFFFFFu);
}

static void inet_bind(void) {
    sock *s = sock_get(psp_arg(0));
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    uint8_t ip[4];
    uint16_t port;
    read_addr(psp_arg(1), ip, &port);
    s->port = port ? port : g_next_port++;
    static uint32_t binds;
    s->bound_at = ++binds;
    online_log("inet: socket %d bound to port %u (+2 %u, +8 %u)", (int)(s - g_s) + 1, s->port,
               psp_read8(psp_arg(1) + 2) << 8 | psp_read8(psp_arg(1) + 3), psp_read8(psp_arg(1) + 8) << 8 | psp_read8(psp_arg(1) + 9));
    psp_ret(0);
}

static void inet_listen(void) {
    sock *s = sock_get(psp_arg(0));
    if (!s || s->type != T_STREAM) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    s->state = ST_LISTEN;
    s->nback = 0;
    online_log("inet: socket %d listens on port %u", (int)(s - g_s) + 1, s->port);
    psp_ret(0);
}

static void inet_accept(void) {
    sock *l = sock_get(psp_arg(0));
    if (!l || l->state != ST_LISTEN) { set_errno(E_INVAL); psp_ret(0xFFFFFFFFu); return; }
    pump();
    if (!l->nback) { set_errno(E_AGAIN); psp_ret(0xFFFFFFFFu); return; }
    int fd = 0;
    for (int i = 0; i < MAX_SOCK && !fd; i++)
        if (!g_s[i].used) fd = i + 1;
    if (!fd) { set_errno(24); psp_ret(0xFFFFFFFFu); return; }
    sock *s = &g_s[fd - 1];
    memset(s, 0, sizeof *s);
    s->used = 1;
    s->type = T_STREAM;
    s->state = ST_CONNECTED;
    s->port = l->port;
    s->peer = l->back[0].member;
    s->peer_port = l->back[0].port;
    memmove(&l->back[0], &l->back[1], sizeof l->back[0] * (size_t)(l->nback - 1));
    l->nback--;
    relay(1, s->peer, s->port, s->peer_port, K_ACK, NULL, 0);
    /* The address the game sees is the member's NP P2P address, port 3658 (as signaling gives it):
     * the game matches an accepted stream to a room member by it. Its own source port stays ours. */
    write_addr(psp_arg(1), psp_arg(2), s->peer, 3658);
    online_log("inet: socket %d accepted member %u (port %u) on port %u", fd, s->peer, s->peer_port, s->port);
    psp_ret((uint32_t)fd);
}

static void inet_connect(void) {
    sock *s = sock_get(psp_arg(0));
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    uint8_t ip[4];
    uint16_t port;
    read_addr(psp_arg(1), ip, &port);
    const uint16_t to = member_of(ip);
    if (!s->port) s->port = g_next_port++;
    if (s->type == T_DGRAM) { s->peer = to; s->peer_port = port; psp_ret(0); return; }
    if (s->state == ST_CONNECTED) { set_errno(E_ISCONN); psp_ret(0xFFFFFFFFu); return; }
    if (s->state == ST_CONNECTING) { set_errno(E_ALREADY); psp_ret(0xFFFFFFFFu); return; }
    if (!to || !g_room) {
        online_log("inet: connect to %u.%u.%u.%u:%u: not a room member", ip[0], ip[1], ip[2], ip[3], port);
        set_errno(E_CONNREFUSED);
        psp_ret(0xFFFFFFFFu);
        return;
    }
    s->peer = to;
    s->peer_port = port;
    s->state = ST_CONNECTING;
    s->err = 0;
    relay(1, to, s->port, port, K_SYN, NULL, 0);
    online_log("inet: socket %d connects to member %u port %u (from port %u)", (int)(s - g_s) + 1, to, port, s->port);
    set_errno(E_INPROGRESS);
    psp_ret(0xFFFFFFFFu);
}

static void inet_send_common(sock *s, uint32_t data, uint32_t len, uint32_t to_addr) {
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    static uint8_t b[PO_DGRAM_MAX];
    if (s->type == T_DGRAM) {
        uint16_t to = s->peer, port = s->peer_port;
        if (to_addr) {
            uint8_t ip[4];
            read_addr(to_addr, ip, &port);
            to = member_of(ip);
            if (ip[0] == 255 && ip[1] == 255 && ip[2] == 255 && ip[3] == 255) to = 0xFFFF;
        }
        if (len > PO_DGRAM_MAX - 1) { set_errno(E_MSGSIZE); psp_ret(0xFFFFFFFFu); return; }
        if (!s->port) s->port = g_next_port++;
        psp_mem_read_block(b, data, len);
        log_traffic("sent", (int)(s - g_s) + 1, 0, to, port, b, len);
        if (g_room && movement_hold(to, s->port, port, b, len)) { psp_ret(len); return; }
        if (to == 0xFFFF) relay(0, 0, s->port, port, 0, b, len), (void)0;
        else if (to) relay(0, to, s->port, port, 0, b, len);
        psp_ret(len); /* sent, or lost like a datagram to nobody */
        return;
    }
    if (s->state == ST_CONNECTING) { set_errno(E_AGAIN); psp_ret(0xFFFFFFFFu); return; }
    if (s->state != ST_CONNECTED) {
        static int logged;
        if (logged++ < 50)
            online_log("inet: stream send on socket %d refused: state %d (member %u port %u), %u bytes", (int)(s - g_s) + 1, s->state,
                       s->peer, s->peer_port, len);
        set_errno(s->err ? s->err : E_NOTCONN);
        psp_ret(0xFFFFFFFFu);
        return;
    }
    for (uint32_t done = 0; done < len;) {
        const uint32_t n = len - done < PO_DGRAM_MAX - 2 ? len - done : PO_DGRAM_MAX - 2;
        psp_mem_read_block(b, data + done, n);
        log_traffic("sent", (int)(s - g_s) + 1, 1, s->peer, s->peer_port, b, n);
        if (relay(1, s->peer, s->port, s->peer_port, K_DATA, b, n) != 0) { set_errno(E_CONNRESET); psp_ret(0xFFFFFFFFu); return; }
        done += n;
    }
    psp_ret(len);
}

static void inet_send(void) { inet_send_common(sock_get(psp_arg(0)), psp_arg(1), psp_arg(2), 0); }
static void inet_sendto(void) { inet_send_common(sock_get(psp_arg(0)), psp_arg(1), psp_arg(2), psp_arg(4)); }

/* The head is held back (see push): the character table doesn't exist yet. */
static int held(sock *s) {
    pkt *p = s->head;
    if (!p || !p->hold_until || s->rx_off) return 0;
    if (psp_read32(0x08ED8CECu) != 0 || psp_sched_now_us() >= p->hold_until) {
        online_log("inet: character message (0A 08) released (%s)", psp_read32(0x08ED8CECu) ? "table ready" : "timeout");
        p->hold_until = 0;
        return 0;
    }
    return 1;
}

static int readable(sock *s) {
    if (s->state == ST_LISTEN) return s->nback > 0;
    if (s->head) return !held(s);
    return s->type == T_STREAM && (s->state == ST_PEER_CLOSED || s->state == ST_RESET);
}

static void inet_recv_common(sock *s, uint32_t buf, uint32_t cap, uint32_t flags, uint32_t from, uint32_t fromlen) {
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    pump();
    const int nowait = (flags & MSG_DONTWAIT) || s->nbio;
    for (int waited = 0; !readable(s) && !nowait && waited < 30000; waited++) {
        if (online_wait_us(1000) != 0) break;
        pump();
    }
    if (!s->head || held(s)) {
        if (s->type == T_STREAM && s->state == ST_PEER_CLOSED && !s->head) { psp_ret(0); return; }
        if (s->type == T_STREAM && s->state == ST_RESET) { set_errno(s->err ? s->err : E_CONNRESET); psp_ret(0xFFFFFFFFu); return; }
        set_errno(E_AGAIN);
        psp_ret(0xFFFFFFFFu);
        return;
    }
    if (s->type == T_DGRAM) {
        pkt *p = s->head;
        s->head = p->next;
        if (!s->head) s->tail = NULL;
        const uint32_t n = p->len < cap ? p->len : cap;
        if (n && buf) psp_mem_write_block(buf, p->data, n);
        log_traffic("read", (int)(s - g_s) + 1, 0, p->member, p->port, p->data, n);
        write_addr_kind(from, fromlen, p->member, p->port, 1);
        free(p);
        psp_ret(n);
        return;
    }
    uint32_t done = 0;
    while (s->head && done < cap && !held(s)) {
        pkt *p = s->head;
        uint32_t n = p->len - s->rx_off;
        if (n > cap - done) n = cap - done;
        if (n && buf) psp_mem_write_block(buf + done, p->data + s->rx_off, n);
        log_traffic("read", (int)(s - g_s) + 1, 1, s->peer, s->peer_port, p->data + s->rx_off, n);
        done += n;
        s->rx_off += n;
        if (s->rx_off >= p->len) { s->head = p->next; if (!s->head) s->tail = NULL; free(p); s->rx_off = 0; }
    }
    write_addr(from, fromlen, s->peer, s->peer_port);
    psp_ret(done);
}

static void inet_recv(void) { inet_recv_common(sock_get(psp_arg(0)), psp_arg(1), psp_arg(2), psp_arg(3), 0, 0); }
static void inet_recvfrom(void) {
    inet_recv_common(sock_get(psp_arg(0)), psp_arg(1), psp_arg(2), psp_arg(3), psp_arg(4), psp_arg(5));
}

static void inet_close(void) {
    sock *s = sock_get(psp_arg(0));
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    if (s->type == T_STREAM && (s->state == ST_CONNECTED || s->state == ST_CONNECTING))
        relay(1, s->peer, s->port, s->peer_port, K_FIN, NULL, 0);
    pkts_free(s);
    online_log("inet: socket %d closed", (int)(s - g_s) + 1);
    memset(s, 0, sizeof *s);
    psp_ret(0);
}

static void inet_shutdown(void) { psp_ret(0); }
static void inet_abort(void) { psp_ret(0); }
static void inet_get_errno(void) { psp_ret(g_errno); }

static void inet_setsockopt(void) {
    sock *s = sock_get(psp_arg(0));
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    if (psp_arg(1) == SOL_SOCKET && psp_arg(2) == SO_NBIO && psp_arg(3)) s->nbio = psp_read32(psp_arg(3)) != 0;
    psp_ret(0);
}

static void inet_getsockopt(void) {
    sock *s = sock_get(psp_arg(0));
    if (!s) { set_errno(E_BADF); psp_ret(0xFFFFFFFFu); return; }
    const uint32_t val = psp_arg(3), lenp = psp_arg(4);
    uint32_t v = 0;
    if (psp_arg(1) == SOL_SOCKET && psp_arg(2) == SO_ERROR) {
        v = s->state == ST_RESET ? (uint32_t)s->err : 0;
        if (s->state == ST_RESET) s->err = 0;
    }
    if (val) psp_write32(val, v);
    if (lenp) psp_write32(lenp, 4);
    psp_ret(0);
}

/* select(n, read set, write set, except set, timeout): sets of 256 bits. */
static void inet_select(void) {
    const int n = (int)psp_arg(0);
    const uint32_t rs = psp_arg(1), ws = psp_arg(2), es = psp_arg(3), tv = psp_arg(4);
    uint32_t want_r[8] = { 0 }, want_w[8] = { 0 };
    for (int i = 0; i < 8; i++) {
        if (rs) want_r[i] = psp_read32(rs + 4u * (uint32_t)i);
        if (ws) want_w[i] = psp_read32(ws + 4u * (uint32_t)i);
    }
    uint64_t wait_us = 0;
    if (tv) wait_us = (uint64_t)psp_read32(tv) * 1000000u + psp_read32(tv + 4);
    else wait_us = 60000000u;
    uint32_t got_r[8], got_w[8];
    int count = 0;
    for (uint64_t waited = 0;; waited += 1000) {
        pump();
        memset(got_r, 0, sizeof got_r);
        memset(got_w, 0, sizeof got_w);
        count = 0;
        for (int fd = 0; fd < n && fd < 256; fd++) {
            const uint32_t bit = 1u << (fd & 31);
            sock *s = sock_get((uint32_t)fd);
            if (!s) continue;
            if ((want_r[fd >> 5] & bit) && readable(s)) { got_r[fd >> 5] |= bit; count++; }
            if ((want_w[fd >> 5] & bit) &&
                (s->type == T_DGRAM || s->state == ST_CONNECTED || s->state == ST_RESET || s->state == ST_PEER_CLOSED)) {
                got_w[fd >> 5] |= bit;
                count++;
            }
        }
        if (count || waited >= wait_us || online_wait_us(1000) != 0) break;
    }
    for (int i = 0; i < 8; i++) {
        if (rs) psp_write32(rs + 4u * (uint32_t)i, got_r[i]);
        if (ws) psp_write32(ws + 4u * (uint32_t)i, got_w[i]);
        if (es) psp_write32(es + 4u * (uint32_t)i, 0);
    }
    psp_ret((uint32_t)count);
}

static void inet_addr(void) {
    char s[64];
    psp_str(psp_arg(0), s, sizeof s);
    unsigned a, b, c, d;
    if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4) { psp_ret(0xFFFFFFFFu); return; }
    psp_ret((uint32_t)(a & 0xFF) | (uint32_t)(b & 0xFF) << 8 | (uint32_t)(c & 0xFF) << 16 | (uint32_t)(d & 0xFF) << 24);
}

static void inet_ntop(void) {
    const uint32_t src = psp_arg(1), dst = psp_arg(2), size = psp_arg(3);
    char s[20];
    snprintf(s, sizeof s, "%u.%u.%u.%u", psp_read8(src), psp_read8(src + 1), psp_read8(src + 2), psp_read8(src + 3));
    const size_t n = strlen(s) + 1;
    if (!dst || size < n) { psp_ret(0); return; }
    for (size_t i = 0; i < n; i++) psp_write8(dst + (uint32_t)i, (uint8_t)s[i]);
    psp_ret(dst);
}

/* ---- Access point, resolver, UPnP ------------------------------------------------------- */

static void apctl_get_info(void) {
    const uint32_t code = psp_arg(0), out = psp_arg(1);
    if (!out) { psp_ret(0x80410A05u); return; }
    char s[64] = "";
    uint32_t num = 0;
    int is_num = 0;
    switch (code) {
    case 0: snprintf(s, sizeof s, "PSP2i"); break;            /* profile */
    case 2: snprintf(s, sizeof s, "PSP2i"); break;            /* SSID */
    case 3: num = 5; is_num = 1; break;
    case 5: num = 100; is_num = 1; break;                     /* strength */
    case 6: num = 1; is_num = 1; break;
    case 8: {                                                 /* IP: this player's own */
        oc_identity id;
        const uint32_t ip = online_player_ip(oc_identity_get(&id) == 0 ? id.session : 0);
        snprintf(s, sizeof s, "%u.%u.%u.%u", ip & 255, ip >> 8 & 255, ip >> 16 & 255, ip >> 24);
        break;
    }
    case 9: snprintf(s, sizeof s, "255.255.0.0"); break;
    case 10: case 11: case 12: snprintf(s, sizeof s, "10.80.0.254"); break;
    default: is_num = 1; break;
    }
    if (is_num) psp_write32(out, num);
    else for (size_t i = 0; i <= strlen(s); i++) psp_write8(out + (uint32_t)i, (uint8_t)s[i]);
    if (is_num) online_log("inet: access point info %u -> %u", code, num);
    else online_log("inet: access point info %u -> %s", code, s);
    psp_ret(0);
}

static void resolver_create(void) { if (psp_arg(0)) psp_write32(psp_arg(0), 1); psp_ret(0); }

static void resolver_ntoa(void) {
    /* Every name (the infra server's) resolves to the stand-in, which never opens a socket. */
    char name[128];
    psp_str(psp_arg(1), name, sizeof name);
    if (psp_arg(2)) psp_write32(psp_arg(2), online_member_ip(0xFFFE));
    online_log("inet: resolve %s", name);
    psp_ret(0);
}

/* ---- The network dialog: Internet Multi Mode connects here ------------------------------- */

static psp_hle_fn g_nc_init, g_nc_update, g_nc_status, g_nc_shutdown;
static uint32_t g_nc_param;
enum { NC_NONE = 0, NC_INIT, NC_VISIBLE, NC_QUIT, NC_FINISHED };
static int g_nc_state, g_nc_mine;

static void nc_init_start(void) {
    const uint32_t param = psp_arg(0);
    const uint32_t action = param ? psp_read32(param + 0x30) : 0;
    if (action == 2 || action == 4 || action == 5) { g_nc_mine = 0; if (g_nc_init) g_nc_init(); else psp_ret(0); return; }
    if (g_nc_state != NC_NONE) { psp_ret(0x80110001u); return; }
    g_nc_mine = 1;
    g_nc_param = param;
    g_nc_state = NC_INIT;
    online_log("network dialog (action %u): connecting to the server", action);
    oc_start();
    psp_ret(0);
}

static void nc_poll(void) {
    if (g_nc_state != NC_VISIBLE) return;
    char why[256];
    int code = 0;
    const int st = oc_state(why, sizeof why, &code);
    if (st != OC_READY && st != OC_FAILED) return;
    if (g_nc_param) psp_write32(g_nc_param + 0x1C, st == OC_READY ? 0 : 0x80410A0Bu);
    g_nc_state = NC_QUIT;
    online_log("network dialog: %s", st == OC_READY ? "connected" : why);
}

static void nc_update(void) {
    if (!g_nc_mine) { if (g_nc_update) g_nc_update(); else psp_ret(0); return; }
    nc_poll();
    psp_ret(0);
}

static void nc_get_status(void) {
    if (!g_nc_mine) { if (g_nc_status) g_nc_status(); else psp_ret(0); return; }
    nc_poll();
    const int s = g_nc_state;
    if (g_nc_state == NC_INIT) g_nc_state = NC_VISIBLE;
    else if (g_nc_state == NC_FINISHED) { g_nc_state = NC_NONE; g_nc_mine = 0; }
    psp_ret((uint32_t)s);
}

static void nc_shutdown_start(void) {
    if (!g_nc_mine) { if (g_nc_shutdown) g_nc_shutdown(); else psp_ret(0); return; }
    if (g_nc_state == NC_QUIT || g_nc_state == NC_VISIBLE) g_nc_state = NC_FINISHED;
    psp_ret(0);
}

void online_inet_register(void) {
    for (int i = 0; i < MAX_SOCK; i++) pkts_free(&g_s[i]);
    memset(g_s, 0, sizeof g_s);
    g_room = 0;
    g_me = 0;
    g_nc_state = NC_NONE;
    g_nc_mine = 0;
    psp_hle_register(0x39AF39A6, "sceNet", "sceNetInit", ok);
    psp_hle_register(0x281928A9, "sceNet", "sceNetTerm", ok);
    psp_hle_register(0x50647530, "sceNet", "sceNetFreeThreadinfo", ok);
    psp_hle_register(0x17943399, "sceNetInet", "sceNetInetInit", ok);
    psp_hle_register(0xA9ED66B9, "sceNetInet", "sceNetInetTerm", ok);
    psp_hle_register(0x8B7B220F, "sceNetInet", "sceNetInetSocket", inet_socket);
    psp_hle_register(0x1A33F9AE, "sceNetInet", "sceNetInetBind", inet_bind);
    psp_hle_register(0xD10A1A7A, "sceNetInet", "sceNetInetListen", inet_listen);
    psp_hle_register(0xDB094E1B, "sceNetInet", "sceNetInetAccept", inet_accept);
    psp_hle_register(0x410B34AA, "sceNetInet", "sceNetInetConnect", inet_connect);
    psp_hle_register(0x7AA671BC, "sceNetInet", "sceNetInetSend", inet_send);
    psp_hle_register(0x05038FC7, "sceNetInet", "sceNetInetSendto", inet_sendto);
    psp_hle_register(0xCDA85C99, "sceNetInet", "sceNetInetRecv", inet_recv);
    psp_hle_register(0xC91142E4, "sceNetInet", "sceNetInetRecvfrom", inet_recvfrom);
    psp_hle_register(0x8D7284EA, "sceNetInet", "sceNetInetClose", inet_close);
    psp_hle_register(0x4CFE4E56, "sceNetInet", "sceNetInetShutdown", inet_shutdown);
    psp_hle_register(0x80A21ABD, "sceNetInet", "sceNetInetSocketAbort", inet_abort);
    psp_hle_register(0x2FE71FE7, "sceNetInet", "sceNetInetSetsockopt", inet_setsockopt);
    psp_hle_register(0x4A114C7C, "sceNetInet", "sceNetInetGetsockopt", inet_getsockopt);
    psp_hle_register(0x5BE8D595, "sceNetInet", "sceNetInetSelect", inet_select);
    psp_hle_register(0x8CA3A97E, "sceNetInet", "sceNetInetGetErrno", inet_get_errno);
    psp_hle_register(0xB75D5B0A, "sceNetInet", "sceNetInetInetAddr", inet_addr);
    psp_hle_register(0xD0792666, "sceNetInet", "sceNetInetInetNtop", inet_ntop);
    psp_hle_register(0xE2F91F9B, "sceNetApctl", "sceNetApctlInit", ok);
    psp_hle_register(0xB3EDD0EC, "sceNetApctl", "sceNetApctlTerm", ok);
    psp_hle_register(0x2BEFDF23, "sceNetApctl", "sceNetApctlGetInfo", apctl_get_info);
    psp_hle_register(0xF3370E61, "sceNetResolver", "sceNetResolverInit", ok);
    psp_hle_register(0x6138194A, "sceNetResolver", "sceNetResolverTerm", ok);
    psp_hle_register(0x244172AF, "sceNetResolver", "sceNetResolverCreate", resolver_create);
    psp_hle_register(0x94523E09, "sceNetResolver", "sceNetResolverDelete", ok);
    psp_hle_register(0x224C5F44, "sceNetResolver", "sceNetResolverStartNtoA", resolver_ntoa);
    psp_hle_register(0xE24220B5, "sceNetUpnp", "sceNetUpnpInit", ok);
    psp_hle_register(0x3432B2E5, "sceNetUpnp", "sceNetUpnpStart", ok);
    psp_hle_register(0x3E32ED9E, "sceNetUpnp", "sceNetUpnpStop", ok);
    psp_hle_register(0x540491EF, "sceNetUpnp", "sceNetUpnpTerm", ok);
    psp_hle_register(0x27045362, "sceNetUpnp", "sceNetUpnpGetNatInfo", ok);
    /* The network dialog: Internet Multi Mode here, ad hoc to zmbkilla's layer. */
    g_nc_init = psp_hle_replace(0x4DB1E739, nc_init_start);
    g_nc_update = psp_hle_replace(0x91E70E35, nc_update);
    g_nc_status = psp_hle_replace(0x6332AA39, nc_get_status);
    g_nc_shutdown = psp_hle_replace(0xF88155F6, nc_shutdown_start);
}
