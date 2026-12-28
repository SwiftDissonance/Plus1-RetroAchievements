/* server_load: a stress run against a running PSP2i server.
 *
 *   server_load [--host H] [--port N] [--players N] [--seconds S] [--hz N]
 *
 * N simulated players connect (one ENet client host holding N connections), each finds a lobby
 * room as the game does (a search for lobby rooms with free places, fullest first; it joins the
 * first, or opens a room when there is none), one player at a time. Then, for S seconds, lobby-like
 * traffic:
 *   - each member sends a 120-byte ROOM_DGRAM to the room's owner, 15 times a second;
 *   - the owner sends a 120-byte ROOM_DGRAM to each member, 15 times a second;
 *   - each member sends a 64-byte ROOM_MSG to the whole room every 2 seconds.
 * With --movement old|new the datagrams are the lobby's real movement instead (docs/movement.md):
 * each player in turn stands, walks straight or circles (--mix S,W,C percent, default 40,35,25,
 * each spell 2-8 s); a walking player sends a 20-byte ROOM_DGRAM to every other member of its room
 * once per update: walking straight every 0.75 s; circling every 0.75 s (old: the game's own) or
 * --circle-rate a second (new, default 10), walking straight --straight-rate a second (new, default
 * 1.33); each walk's start and stop one 16-byte datagram to each.
 * It prints what was sent and received, the losses, the delays and its own bandwidth.
 *
 * MIT License (see LICENSE at the repository root).
 */
#include "../../net/proto.h"

#include <enet/enet.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

static uint64_t now_us(void) {
#ifdef _WIN32
    static LARGE_INTEGER f;
    LARGE_INTEGER c;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000u + (uint64_t)(c.QuadPart % f.QuadPart) * 1000000u / (uint64_t)f.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif
}

enum { P_CONNECTING, P_HELLO, P_READY, P_SEARCHING, P_ENTERING, P_IN_ROOM, P_NO_ROOM, P_FAILED };

typedef struct {
    ENetPeer *peer;
    int idx, state;
    uint32_t user, room, req, next_req;
    uint16_t me, owner;
    uint16_t members[PO_MEMBERS_MAX];
    int nmembers; /* everyone in the room, me included */
    uint32_t found;  /* the first room a search returned */
    uint64_t next_msg_us;
    int move;                /* --movement: 0 standing, 1 straight, 2 circling */
    uint64_t move_until_us, next_move_us;
} player;

static int g_movement;       /* 0: the 15 Hz star; 1: movement as the game sends it; 2: ours */
static int g_mix[3] = { 40, 35, 25 };
static double g_circle_rate = 10.0, g_straight_rate = 1.0 / 0.75;
static uint32_t g_rng = 12345u;
static uint32_t rnd(void) { g_rng = g_rng * 1664525u + 1013904223u; return g_rng >> 8; }

static player *g_p;
static int g_n;
static int g_placing = -1, g_queue_at;
static int *g_queue, g_queued;

/* Counters. */
static uint64_t g_dg_sent, g_dg_recv, g_msg_sent, g_msg_expect, g_msg_recv, g_bad;
static uint64_t g_lat_sum_us, g_lat_n, g_lat_max_us;
static uint64_t g_hist[1001]; /* delays in ms, the last bucket: 1 s or more */
static uint64_t g_bytes_in, g_bytes_out;
static int g_counting;

static void send_pkt(player *p, int channel, const po_w *w) {
    if (w->err || !p->peer) return;
    const enet_uint32 flags = channel == PO_CH_ROOM ? (ENET_PACKET_FLAG_UNSEQUENCED | ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT)
                                                    : ENET_PACKET_FLAG_RELIABLE;
    ENetPacket *k = enet_packet_create(w->p, w->len, flags);
    if (k && enet_peer_send(p->peer, (enet_uint8)channel, k) != 0) enet_packet_destroy(k);
}

static void send_hello(player *p) {
    uint8_t b[256];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_HELLO);
    po_w_bytes(&w, PO_MAGIC, 4);
    po_w_u16(&w, PO_VERSION);
    uint8_t id[PO_INSTALL_ID];
    uint32_t v = 0xA5A5F00Du ^ (uint32_t)(p->idx * 2654435761u);
    for (int i = 0; i < PO_INSTALL_ID; i++) { v ^= v << 13; v ^= v >> 17; v ^= v << 5; id[i] = (uint8_t)v; }
    po_w_bytes(&w, id, sizeof id);
    char name[32];
    snprintf(name, sizeof name, "Load%d", p->idx + 1);
    po_w_str(&w, name, 32);
    const uint8_t local[4] = { 127, 0, 0, 1 };
    po_w_bytes(&w, local, 4);
    po_w_str(&w, "server_load", PO_LABEL_MAX);
    po_w_u32(&w, 0);
    po_w_str(&w, "", 16);   /* no account (protocol 2) */
    po_w_u8(&w, 0);   /* no plugins (protocol 3) */
    send_pkt(p, PO_CH_CONTROL, &w);
    p->state = P_HELLO;
}

static void send_search(player *p) {
    uint8_t b[64];
    po_w w;
    po_w_init(&w, b, sizeof b);
    p->req = ++p->next_req;
    po_w_u8(&w, PO_ROOM_SEARCH);
    po_w_u32(&w, p->req);
    po_w_u8(&w, PO_CLASS_LOBBY);
    po_w_u32(&w, 1);
    po_w_u8(&w, PO_SEARCH_MAX);
    po_w_u8(&w, PO_SF_FREE_ONLY);
    po_w_u32(&w, 0);
    po_w_u32(&w, 0);
    po_w_u8(&w, 0);
    po_w_u8(&w, 0);
    send_pkt(p, PO_CH_CONTROL, &w);
    p->found = 0;
    p->state = P_SEARCHING;
}

static void send_join_or_create(player *p) {
    uint8_t b[128];
    po_w w;
    po_w_init(&w, b, sizeof b);
    p->req = ++p->next_req;
    static const uint8_t none[PO_PASSWORD];
    if (p->found) {
        po_w_u8(&w, PO_ROOM_JOIN);
        po_w_u32(&w, p->req);
        po_w_u32(&w, p->found);
        po_w_bytes(&w, none, PO_PASSWORD);
        po_w_u8(&w, 0);
        po_w_u8(&w, 0);
    } else {
        po_w_u8(&w, PO_ROOM_CREATE);
        po_w_u32(&w, p->req);
        po_w_u8(&w, PO_CLASS_LOBBY);
        po_w_u8(&w, 12);
        po_w_u32(&w, 0);
        po_w_u32(&w, 0);
        po_w_bytes(&w, none, PO_PASSWORD);
        for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(&w, i == 0 ? 66 : 0);
        po_w_u8(&w, 0);
        po_w_u8(&w, 0);
        po_w_u8(&w, 0);
    }
    send_pkt(p, PO_CH_CONTROL, &w);
    p->state = P_ENTERING;
}

static void placed(player *p, int state) {
    p->state = state;
    if (g_placing == p->idx) g_placing = -1;
}

static void add_member(player *p, uint16_t id) {
    for (int i = 0; i < p->nmembers; i++)
        if (p->members[i] == id) return;
    if (p->nmembers < PO_MEMBERS_MAX) p->members[p->nmembers++] = id;
}

static void del_member(player *p, uint16_t id) {
    for (int i = 0; i < p->nmembers; i++)
        if (p->members[i] == id) { p->members[i] = p->members[--p->nmembers]; return; }
}

static void delay(const uint8_t *payload, size_t n) {
    if (n < 8) return;
    uint64_t t = 0;
    for (int i = 0; i < 8; i++) t |= (uint64_t)payload[i] << (8 * i);
    const uint64_t now = now_us();
    if (t > now) return;
    const uint64_t d = now - t;
    g_lat_sum_us += d;
    g_lat_n++;
    if (d > g_lat_max_us) g_lat_max_us = d;
    g_hist[d / 1000 > 1000 ? 1000 : d / 1000]++;
}

static void on_packet(player *p, const uint8_t *d, size_t n) {
    if (!n) return;
    po_r r;
    po_r_init(&r, d, n);
    po_r_u8(&r);
    switch (d[0]) {
    case PO_WELCOME:
        po_r_u16(&r);
        po_r_u32(&r);
        p->user = po_r_u32(&r);
        if (p->state == P_HELLO) {
            p->state = P_READY;
            g_queue[g_queued++] = p->idx;
        }
        break;
    case PO_REFUSE:
        p->state = P_FAILED;
        break;
    case PO_SEARCH_PART: {
        const uint32_t req = po_r_u32(&r);
        po_r_u32(&r);
        po_r_u32(&r);
        po_r_u8(&r);
        const int last = (int)po_r_u8(&r);
        const int k = (int)po_r_u8(&r);
        if (req != p->req || p->state != P_SEARCHING) break;
        if (k && !p->found) p->found = po_r_u32(&r); /* the first room's id */
        if (last) send_join_or_create(p);
        break;
    }
    case PO_ROOM_ENTER: {
        const uint32_t req = po_r_u32(&r);
        static po_room room;
        if (req != p->req || po_r_room(&r, &room) != 0) { g_bad++; break; }
        p->me = (uint16_t)po_r_u16(&r);
        p->room = room.id;
        p->owner = room.owner;
        p->nmembers = 0;
        break;
    }
    case PO_EV_MEMBER_IN: {
        const uint32_t room = po_r_u32(&r);
        po_member m;
        if (po_r_member(&r, &m) != 0) { g_bad++; break; }
        if (room == p->room) add_member(p, m.id);
        break;
    }
    case PO_ROOM_READY:
        if (po_r_u32(&r) == p->req && p->state == P_ENTERING) {
            placed(p, P_IN_ROOM);
            p->next_msg_us = 0;
        }
        break;
    case PO_EV_MEMBER_OUT:
        if (po_r_u32(&r) == p->room) del_member(p, (uint16_t)po_r_u16(&r));
        break;
    case PO_EV_OWNER:
        if (po_r_u32(&r) == p->room) p->owner = (uint16_t)po_r_u16(&r);
        break;
    case PO_EV_ROOM_GONE:
        if (po_r_u32(&r) == p->room) { p->room = 0; p->state = P_NO_ROOM; }
        break;
    case PO_RESULT: {
        const uint32_t req = po_r_u32(&r);
        po_r_u8(&r);
        const int code = (int)po_r_u16(&r);
        if (req != p->req || p->state != P_ENTERING || code == PO_OK) break;
        if (code == PO_E_ROOM_FULL || code == PO_E_NOT_FOUND) send_search(p); /* someone was faster: look again */
        else placed(p, P_NO_ROOM);
        break;
    }
    case PO_ROOM_DGRAM:
        if (n < 13) { g_bad++; break; }
        if (g_counting) { g_dg_recv++; delay(d + 13, n - 13); }
        break;
    case PO_EV_ROOM_MSG: {
        po_r_u32(&r);
        po_r_u16(&r);
        uint8_t body[PO_ROOM_MSG_MAX];
        const size_t len = po_r_blob(&r, body, sizeof body);
        if (r.err) { g_bad++; break; }
        if (g_counting) { g_msg_recv++; delay(body, len); }
        break;
    }
    default: break;
    }
}

static ENetHost *g_host;

static void service(int timeout_ms) {
    ENetEvent e;
    int rc = enet_host_service(g_host, &e, (enet_uint32)timeout_ms);
    while (rc > 0) {
        player *p = (player *)e.peer->data;
        switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT:
            if (p) send_hello(p);
            break;
        case ENET_EVENT_TYPE_RECEIVE:
            if (p) on_packet(p, e.packet->data, e.packet->dataLength);
            enet_packet_destroy(e.packet);
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
            if (p) { p->peer = NULL; if (g_placing == p->idx) g_placing = -1; p->state = P_FAILED; }
            break;
        default: break;
        }
        rc = enet_host_check_events(g_host, &e);
    }
    g_bytes_in += g_host->totalReceivedData;
    g_bytes_out += g_host->totalSentData;
    g_host->totalReceivedData = 0;
    g_host->totalSentData = 0;
}

static void put_time(uint8_t *b) {
    const uint64_t t = now_us();
    for (int i = 0; i < 8; i++) b[i] = (uint8_t)(t >> (8 * i));
}

static void traffic_tick(void) {
    uint8_t b[16 + 120];
    for (int i = 0; i < g_n; i++) {
        player *p = &g_p[i];
        if (p->state != P_IN_ROOM || p->nmembers < 2) continue;
        for (int k = 0; k < p->nmembers; k++) {
            const uint16_t to = p->members[k];
            if (to == p->me || (p->me != p->owner && to != p->owner)) continue;
            po_w w;
            po_w_init(&w, b, sizeof b);
            po_w_u8(&w, PO_ROOM_DGRAM);
            po_w_u32(&w, p->room);
            po_w_u16(&w, p->me);
            po_w_u16(&w, to);
            po_w_u16(&w, 3658);
            po_w_u16(&w, 3658);
            uint8_t payload[120];
            memset(payload, 0x5A, sizeof payload);
            put_time(payload);
            po_w_bytes(&w, payload, sizeof payload);
            send_pkt(p, PO_CH_ROOM, &w);
            g_dg_sent++;
        }
    }
}

/* One movement datagram from p to every other member of its room. */
static void move_send(player *p, int bytes) {
    uint8_t b[16 + 20];
    for (int k = 0; k < p->nmembers; k++) {
        const uint16_t to = p->members[k];
        if (to == p->me) continue;
        po_w w;
        po_w_init(&w, b, sizeof b);
        po_w_u8(&w, PO_ROOM_DGRAM);
        po_w_u32(&w, p->room);
        po_w_u16(&w, p->me);
        po_w_u16(&w, to);
        po_w_u16(&w, 3658);
        po_w_u16(&w, 3658);
        uint8_t payload[20];
        memset(payload, 0x5A, sizeof payload);
        put_time(payload);
        po_w_bytes(&w, payload, (size_t)bytes);
        send_pkt(p, PO_CH_ROOM, &w);
        g_dg_sent++;
    }
}

static void movement(uint64_t now) {
    for (int i = 0; i < g_n; i++) {
        player *p = &g_p[i];
        if (p->state != P_IN_ROOM || p->nmembers < 2) continue;
        if (now >= p->move_until_us) {   /* the next spell: stand, walk straight or circle */
            const int was = p->move, r = (int)(rnd() % 100u);
            p->move = r < g_mix[0] ? 0 : r < g_mix[0] + g_mix[1] ? 1 : 2;
            p->move_until_us = now + 2000000u + (uint64_t)(rnd() % 6000000u);
            if (p->move_until_us == 0) p->move_until_us = 1;
            if ((was == 0) != (p->move == 0)) move_send(p, 16);   /* a walk's start or stop */
            p->next_move_us = now + (uint64_t)(rnd() % 750000u);
        }
        if (!p->move || now < p->next_move_us) continue;
        const uint64_t gap = g_movement != 2 ? 750000u : (uint64_t)(1e6 / (p->move == 2 ? g_circle_rate : g_straight_rate));
        p->next_move_us += gap;
        if (p->next_move_us < now) p->next_move_us = now + gap;
        move_send(p, 20);
    }
}

static void messages(uint64_t now) {
    uint8_t b[64 + 32];
    for (int i = 0; i < g_n; i++) {
        player *p = &g_p[i];
        if (p->state != P_IN_ROOM || p->nmembers < 2 || now < p->next_msg_us) continue;
        if (!p->next_msg_us) { p->next_msg_us = now + (uint64_t)i * 2000000u / (uint64_t)g_n; continue; }
        p->next_msg_us += 2000000u;
        po_w w;
        po_w_init(&w, b, sizeof b);
        po_w_u8(&w, PO_ROOM_MSG);
        po_w_u32(&w, 0);
        po_w_u32(&w, p->room);
        po_w_u8(&w, 0);
        po_w_u8(&w, 0);
        uint8_t body[64];
        memset(body, 0x4C, sizeof body);
        put_time(body);
        po_w_blob(&w, body, sizeof body);
        send_pkt(p, PO_CH_CONTROL, &w);
        g_msg_sent++;
        g_msg_expect += (uint64_t)(p->nmembers - 1);
    }
}

static uint64_t percentile(double q) {
    uint64_t total = 0;
    for (int i = 0; i <= 1000; i++) total += g_hist[i];
    if (!total) return 0;
    const uint64_t want = (uint64_t)((double)total * q);
    uint64_t run = 0;
    for (int i = 0; i <= 1000; i++) {
        run += g_hist[i];
        if (run > want) return (uint64_t)i;
    }
    return 1000;
}

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    int port = PO_DEFAULT_PORT, seconds = 60, hz = 15;
    g_n = 400;
    for (int i = 1; i < argc; i++) {
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(argv[i], "--host") && v) { host = v; i++; }
        else if (!strcmp(argv[i], "--port") && v) { port = atoi(v); i++; }
        else if (!strcmp(argv[i], "--players") && v) { g_n = atoi(v); i++; }
        else if (!strcmp(argv[i], "--seconds") && v) { seconds = atoi(v); i++; }
        else if (!strcmp(argv[i], "--hz") && v) { hz = atoi(v); i++; }
        else if (!strcmp(argv[i], "--movement") && v) { g_movement = !strcmp(v, "new") ? 2 : !strcmp(v, "old") ? 1 : -1; i++; }
        else if (!strcmp(argv[i], "--circle-rate") && v) { g_circle_rate = atof(v); i++; }
        else if (!strcmp(argv[i], "--straight-rate") && v) { g_straight_rate = atof(v); i++; }
        else if (!strcmp(argv[i], "--mix") && v) { sscanf(v, "%d,%d,%d", &g_mix[0], &g_mix[1], &g_mix[2]); i++; }
        else { printf("usage: server_load [--host H] [--port N] [--players N] [--seconds S] [--hz N] [--movement old|new] "
                      "[--circle-rate N] [--straight-rate N] [--mix S,W,C]\n"); return 2; }
    }
    if (g_n < 1 || g_n > 4000 || hz < 1 || hz > 120 || seconds < 1 || g_movement < 0 || g_circle_rate < 1.0 ||
        g_circle_rate > 60.0 || g_straight_rate < 0.5 || g_straight_rate > 60.0 || g_mix[0] < 0 || g_mix[1] < 0 || g_mix[2] < 0 || g_mix[0] + g_mix[1] + g_mix[2] != 100) {
        printf("out of range\n");
        return 2;
    }
    if (enet_initialize() != 0) { printf("ENet did not start\n"); return 2; }
    g_host = enet_host_create(NULL, (size_t)g_n, PO_CHANNELS, 0, 0);
    if (!g_host) { printf("cannot create the client host\n"); return 2; }
    g_host->maximumPacketSize = PO_PACKET_MAX;
    enet_socket_set_option(g_host->socket, ENET_SOCKOPT_RCVBUF, 8 * 1024 * 1024);
    enet_socket_set_option(g_host->socket, ENET_SOCKOPT_SNDBUF, 8 * 1024 * 1024);
    ENetAddress a;
    if (enet_address_set_host(&a, host) != 0) { printf("cannot resolve %s\n", host); return 2; }
    a.port = (enet_uint16)port;
    g_p = (player *)calloc((size_t)g_n, sizeof *g_p);
    g_queue = (int *)calloc((size_t)g_n, sizeof *g_queue);
    if (!g_p || !g_queue) return 2;

    /* 1. Connect everyone. */
    const uint64_t t0 = now_us();
    for (int i = 0; i < g_n; i++) {
        g_p[i].idx = i;
        g_p[i].peer = enet_host_connect(g_host, &a, PO_CHANNELS, 0);
        if (!g_p[i].peer) { printf("cannot connect player %d\n", i); return 2; }
        g_p[i].peer->data = &g_p[i];
        enet_peer_timeout(g_p[i].peer, 0, 10000, 30000);
    }
    /* 2. Welcomed, then placed in rooms one at a time (like players arriving). */
    for (;;) {
        service(1);
        if (g_placing < 0 && g_queue_at < g_queued) {
            player *p = &g_p[g_queue[g_queue_at++]];
            if (p->state == P_READY) { g_placing = p->idx; send_search(p); }
        }
        int settled = 0;
        for (int i = 0; i < g_n; i++) settled += g_p[i].state >= P_IN_ROOM;
        if (settled == g_n) break;
        if (now_us() - t0 > (uint64_t)(30 + g_n / 10) * 1000000u) { printf("placement timed out\n"); break; }
    }
    int in_room = 0, no_room = 0, failed = 0, rooms = 0, sizes[PO_MEMBERS_MAX + 1] = { 0 };
    for (int i = 0; i < g_n; i++) {
        const player *p = &g_p[i];
        in_room += p->state == P_IN_ROOM;
        no_room += p->state == P_NO_ROOM;
        failed += p->state == P_FAILED || p->state < P_IN_ROOM;
        if (p->state == P_IN_ROOM && p->me == p->owner) { rooms++; sizes[p->nmembers]++; }
    }
    printf("players: %d asked, %d in lobby rooms, %d without a room, %d failed; set up in %.1f s\n", g_n, in_room, no_room,
           failed, (double)(now_us() - t0) / 1e6);
    printf("rooms: %d (members: ", rooms);
    for (int k = 1; k <= PO_MEMBERS_MAX; k++)
        if (sizes[k]) printf("%d x %d ", sizes[k], k);
    printf(")\n");
    fflush(stdout);

    /* 3. Lobby traffic. */
    g_counting = 1;
    g_bytes_in = g_bytes_out = 0;
    const uint64_t start = now_us(), end = start + (uint64_t)seconds * 1000000u;
    const uint64_t tick = 1000000u / (uint64_t)hz;
    uint64_t next_tick = start, next_report = start + 10000000u;
    while (now_us() < end) {
        const uint64_t now = now_us();
        if (g_movement) movement(now);
        else if (now >= next_tick) {
            traffic_tick();
            next_tick += tick;
            if (next_tick < now) next_tick = now + tick; /* fell behind: do not burst */
        }
        messages(now);
        enet_host_flush(g_host);
        service(1);
        if (now >= next_report) {
            next_report += 10000000u;
            printf("  %4.0f s: datagrams %llu sent, %llu received; room messages %llu sent, %llu/%llu delivered\n",
                   (double)(now - start) / 1e6, (unsigned long long)g_dg_sent, (unsigned long long)g_dg_recv,
                   (unsigned long long)g_msg_sent, (unsigned long long)g_msg_recv, (unsigned long long)g_msg_expect);
            fflush(stdout);
        }
    }
    const double secs = (double)(now_us() - start) / 1e6;
    /* Let what is on the way arrive. */
    const uint64_t drain = now_us() + 1500000u;
    while (now_us() < drain) service(5);
    g_counting = 0;

    const double dg_loss = g_dg_sent ? 100.0 * (double)(g_dg_sent - (g_dg_recv < g_dg_sent ? g_dg_recv : g_dg_sent)) / (double)g_dg_sent : 0;
    const double msg_loss = g_msg_expect ? 100.0 * (double)(g_msg_expect - (g_msg_recv < g_msg_expect ? g_msg_recv : g_msg_expect)) / (double)g_msg_expect : 0;
    if (g_movement)
        printf("traffic for %.1f s, movement %s (stand/straight/circle %d/%d/%d%%, updates a second straight %.2f, circling %.2f):\n",
               secs, g_movement == 2 ? "new" : "old (the game's own)", g_mix[0], g_mix[1], g_mix[2],
               g_movement == 2 ? g_straight_rate : 1.0 / 0.75, g_movement == 2 ? g_circle_rate : 1.0 / 0.75);
    else printf("traffic for %.1f s at %d Hz:\n", secs, hz);
    printf("  datagrams: %llu sent, %llu received (loss %.3f%%)\n", (unsigned long long)g_dg_sent,
           (unsigned long long)g_dg_recv, dg_loss);
    printf("  room messages: %llu sent, %llu deliveries expected, %llu received (loss %.3f%%)\n",
           (unsigned long long)g_msg_sent, (unsigned long long)g_msg_expect, (unsigned long long)g_msg_recv, msg_loss);
    printf("  delay through the server: mean %.2f ms, p50 %llu ms, p99 %llu ms, max %.1f ms\n",
           g_lat_n ? (double)g_lat_sum_us / (double)g_lat_n / 1000.0 : 0.0, (unsigned long long)percentile(0.5),
           (unsigned long long)percentile(0.99), (double)g_lat_max_us / 1000.0);
    printf("  this client: out %.1f KB/s, in %.1f KB/s (%.2f / %.2f KB/s per player)\n", (double)g_bytes_out / 1024.0 / secs,
           (double)g_bytes_in / 1024.0 / secs, (double)g_bytes_out / 1024.0 / secs / (in_room ? in_room : 1),
           (double)g_bytes_in / 1024.0 / secs / (in_room ? in_room : 1));
    printf("  malformed answers: %llu\n", (unsigned long long)g_bad);
    fflush(stdout);

    for (int i = 0; i < g_n; i++)
        if (g_p[i].peer) enet_peer_disconnect(g_p[i].peer, 0);
    const uint64_t bye = now_us() + 1000000u;
    while (now_us() < bye) service(5);
    enet_host_destroy(g_host);
    enet_deinitialize();
    free(g_p);
    free(g_queue);
    return dg_loss > 1.0 || msg_loss > 0.0 || failed ? 1 : 0;
}
