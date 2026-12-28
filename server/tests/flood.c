/* server_flood: checks a running server's flood protection (docs/server-admin.md, "Protection")
 * from outside, as a misbehaving client would hit it. The server must run with its default limits
 * and with exempt_loopback = 0 (or be reached from another PC).
 *
 *   server_flood [--host H] [--port N] [--from A.B.C] [--sessions N] [--connects N] [--burst N]
 *
 * Each part uses its own local address A.B.C.<n> (default 127.0.0.x: on Windows and Linux every
 * 127.x address is this PC), so the parts do not share the per-address counts:
 *   1. sessions (from .201): N+2 connections open at once (N = ip_sessions, default 4): N are
 *      welcomed, the rest get REFUSE code 27 (PO_E_LIMIT);
 *   2. connects (from .202): N+3 connections one after the other, each closed before the next
 *      (N = ip_connects_per_minute, default 20): the first N are welcomed, then REFUSE 27;
 *   3. flood (from .203): one player sends INFO_GET as fast as it can, `--burst` (default 600)
 *      messages, past msg_burst 200 + flood_drops 100: it must be dropped (NOTICE or a disconnect
 *      with PO_E_KICKED), and a new connection from the address is refused (27, the cool-down).
 * It prints each result and exits 0 when all three behave.
 *
 * MIT License (see LICENSE at the repository root). */
#include "../../net/proto.h"

#include <enet/enet.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
static void nap(int ms) { Sleep((DWORD)ms); }
#else
#include <unistd.h>
static void nap(int ms) { usleep((useconds_t)ms * 1000u); }
#endif

static ENetAddress g_srv;
static const char *g_from = "127.0.0";
static int g_hellos;

typedef struct {
    ENetHost *host;
    ENetPeer *peer;
    int connected, welcomed, refused, code, gone, notice, kicked;
    unsigned gone_data;
    char text[PO_TEXT_MAX + 1];
} cli;

static void send_on(cli *c, int ch, const po_w *w) {
    ENetPacket *k = enet_packet_create(w->p, w->len, ENET_PACKET_FLAG_RELIABLE);
    if (k && enet_peer_send(c->peer, (enet_uint8)ch, k) != 0) enet_packet_destroy(k);
}

static void hello(cli *c, int idx) {
    uint8_t b[256];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_HELLO);
    po_w_bytes(&w, PO_MAGIC, 4);
    po_w_u16(&w, PO_VERSION);
    uint8_t id[PO_INSTALL_ID];
    uint32_t v = 0x5EEDF100u ^ (uint32_t)(idx * 2654435761u);
    for (int i = 0; i < PO_INSTALL_ID; i++) { v ^= v << 13; v ^= v >> 17; v ^= v << 5; id[i] = (uint8_t)v; }
    po_w_bytes(&w, id, sizeof id);
    char name[32];
    snprintf(name, sizeof name, "Flood%d", idx);
    po_w_str(&w, name, 32);
    const uint8_t local[4] = { 127, 0, 0, 1 };
    po_w_bytes(&w, local, 4);
    po_w_str(&w, "server_flood", PO_LABEL_MAX);
    po_w_u32(&w, 0);
    po_w_str(&w, "", 16);
    po_w_u8(&w, 0);
    send_on(c, PO_CH_CONTROL, &w);
}

static void pump(cli *c, int n, int ms) {
    for (int t = 0; t < ms; t++) {
        for (int i = 0; i < n; i++) {
            if (!c[i].host) continue;
            ENetEvent e;
            while (enet_host_service(c[i].host, &e, 0) > 0) {
                if (e.type == ENET_EVENT_TYPE_CONNECT) { c[i].connected = 1; hello(&c[i], ++g_hellos); }
                else if (e.type == ENET_EVENT_TYPE_DISCONNECT) { c[i].gone = 1; c[i].gone_data = e.data; }
                else if (e.type == ENET_EVENT_TYPE_RECEIVE) {
                    const uint8_t *d = e.packet->data;
                    const size_t len = e.packet->dataLength;
                    if (len >= 1 && d[0] == PO_WELCOME) c[i].welcomed = 1;
                    else if (len >= 6 && d[0] == PO_REFUSE) {
                        /* u8 type, u16 code, u16 version, then the text (a length byte, the bytes) */
                        c[i].refused = 1;
                        c[i].code = d[1] | d[2] << 8;
                        size_t tl = d[5];
                        if (tl > len - 6) tl = len - 6;
                        if (tl > PO_TEXT_MAX) tl = PO_TEXT_MAX;
                        memcpy(c[i].text, d + 6, tl);
                        c[i].text[tl] = 0;
                    } else if (len >= 1 && d[0] == PO_NOTICE) c[i].notice = 1;
                    enet_packet_destroy(e.packet);
                }
            }
        }
        nap(1);
    }
}

static int open_cli(cli *c, int last) {
    memset(c, 0, sizeof *c);
    ENetAddress me;
    char ip[40];
    snprintf(ip, sizeof ip, "%s.%d", g_from, last);
    if (enet_address_set_host_ip(&me, ip) != 0) return -1;
    me.port = 0;
    c->host = enet_host_create(&me, 1, PO_CHANNELS, 0, 0);
    if (!c->host) return -1;
    c->host->maximumPacketSize = PO_PACKET_MAX;
    c->peer = enet_host_connect(c->host, &g_srv, PO_CHANNELS, 0);
    return c->peer ? 0 : -1;
}

static void close_cli(cli *c) {
    if (!c->host) return;
    if (c->peer && !c->gone) {
        enet_peer_disconnect(c->peer, 0);
        for (int t = 0; t < 300 && !c->gone; t++) pump(c, 1, 1);
        if (!c->gone) enet_peer_reset(c->peer);
    }
    enet_host_destroy(c->host);
    c->host = NULL;
}

static const char *shown(const cli *c) { return c->text; }

int main(int argc, char **argv) {
    const char *host = "127.0.0.1";
    int port = 29001, nsess = 4, nconn = 20, burst = 600;
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--host") && v) { host = v; i++; }
        else if (!strcmp(a, "--port") && v) { port = atoi(v); i++; }
        else if (!strcmp(a, "--from") && v) { g_from = v; i++; }
        else if (!strcmp(a, "--sessions") && v) { nsess = atoi(v); i++; }
        else if (!strcmp(a, "--connects") && v) { nconn = atoi(v); i++; }
        else if (!strcmp(a, "--burst") && v) { burst = atoi(v); i++; }
        else { printf("server_flood [--host H] [--port N] [--from A.B.C] [--sessions N] [--connects N] [--burst N]\n"); return 2; }
    }
    if (nsess < 1 || nsess > 60 || nconn < 1 || nconn > 500 || burst < 1) { printf("out of range\n"); return 2; }
    if (enet_initialize() != 0) { printf("ENet did not start\n"); return 2; }
    if (enet_address_set_host(&g_srv, host) != 0) { printf("cannot resolve %s\n", host); return 2; }
    g_srv.port = (enet_uint16)port;
    int fails = 0;

    /* 1. More sessions at once than ip_sessions. */
    {
        const int n = nsess + 2;
        cli *c = (cli *)calloc((size_t)n, sizeof *c);
        int ok = 0, ref = 0, other = 0;
        for (int i = 0; i < n; i++) {
            if (open_cli(&c[i], 201)) { printf("1. cannot open connection %d\n", i); return 2; }
            for (int t = 0; t < 2000 && !c[i].welcomed && !c[i].refused && !c[i].gone; t += 10) pump(c, n, 10);
        }
        pump(c, n, 300);
        for (int i = 0; i < n; i++) {
            if (c[i].welcomed) ok++;
            else if (c[i].refused && c[i].code == PO_E_LIMIT) ref++;
            else other++;
        }
        const cli *r = NULL;
        for (int i = 0; i < n; i++) if (c[i].refused) { r = &c[i]; break; }
        printf("1. sessions: %d at once from %s.201: %d welcomed, %d refused with code %d, %d other%s%s%s\n", n, g_from, ok, ref,
               PO_E_LIMIT, other, r ? " (\"" : "", r ? shown(r) : "", r ? "\")" : "");
        if (ok != nsess || ref != 2 || other) { printf("   FAIL: expected %d welcomed and 2 refused\n", nsess); fails++; }
        for (int i = 0; i < n; i++) close_cli(&c[i]);
        free(c);
    }

    /* 2. More new connections in a minute than ip_connects_per_minute. */
    {
        const int n = nconn + 3;
        int ok = 0, ref = 0, other = 0, first_ref = -1;
        char text[PO_TEXT_MAX + 1] = "";
        for (int i = 0; i < n; i++) {
            cli c;
            if (open_cli(&c, 202)) { printf("2. cannot open connection %d\n", i); return 2; }
            for (int t = 0; t < 2000 && !c.welcomed && !c.refused && !c.gone; t += 10) pump(&c, 1, 10);
            if (c.welcomed) ok++;
            else if (c.refused && c.code == PO_E_LIMIT) { ref++; if (first_ref < 0) { first_ref = i + 1; snprintf(text, sizeof text, "%s", shown(&c)); } }
            else other++;
            close_cli(&c);
        }
        printf("2. connects: %d one after another from %s.202: %d welcomed, %d refused with code %d (the first: number %d, \"%s\"), %d other\n",
               n, g_from, ok, ref, PO_E_LIMIT, first_ref, text, other);
        if (ok != nconn || ref != 3 || other) { printf("   FAIL: expected %d welcomed and 3 refused\n", nconn); fails++; }
    }

    /* 3. A message flood: dropped, then the address cools down. */
    {
        cli c;
        if (open_cli(&c, 203)) { printf("3. cannot connect\n"); return 2; }
        for (int t = 0; t < 2000 && !c.welcomed && !c.refused && !c.gone; t += 10) pump(&c, 1, 10);
        if (!c.welcomed) { printf("3. flood: not welcomed (refused %d, code %d)\n   FAIL\n", c.refused, c.code); fails++; }
        else {
            int sent = 0;
            for (int i = 0; i < burst && !c.gone; i++) {
                uint8_t b[16];
                po_w w;
                po_w_init(&w, b, sizeof b);
                po_w_u8(&w, PO_INFO_GET);
                po_w_u32(&w, (uint32_t)(i + 1));
                send_on(&c, PO_CH_CONTROL, &w);
                sent++;
                if (i % 50 == 49) enet_host_flush(c.host);
            }
            enet_host_flush(c.host);
            for (int t = 0; t < 5000 && !c.gone; t += 10) pump(&c, 1, 10);
            printf("3. flood: %d INFO_GET at once from %s.203: %s (notice %d, disconnect code %u%s)\n", sent, g_from,
                   c.gone ? "disconnected" : "still connected", c.notice, c.gone_data, c.gone_data == PO_E_KICKED ? ": kicked" : "");
            if (!c.gone) { printf("   FAIL: expected a drop\n"); fails++; }
            close_cli(&c);
            cli d;
            if (open_cli(&d, 203)) { printf("3. cannot reconnect\n"); return 2; }
            for (int t = 0; t < 2000 && !d.welcomed && !d.refused && !d.gone; t += 10) pump(&d, 1, 10);
            printf("3. cool-down: a new connection from %s.203: %s (code %d, \"%s\")\n", g_from,
                   d.welcomed ? "welcomed" : d.refused ? "refused" : "no answer", d.code, shown(&d));
            if (!d.refused || d.code != PO_E_LIMIT) { printf("   FAIL: expected a refusal with code %d\n", PO_E_LIMIT); fails++; }
            close_cli(&d);
        }
    }
    enet_deinitialize();
    printf("%s\n", fails ? "FAILED" : "all passed");
    return fails ? 1 : 0;
}
