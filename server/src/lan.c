/* LAN party mode (docs/server-admin.md "LAN party", docs/protocol.md 7): the server answers games
 * on the home network that look for a server (their server set to "auto").
 *
 * One UDP socket on cfg.discovery_port, every address of this PC, non-blocking, read in every
 * p2s_service() round. A valid request (exactly PO_DISC_REQ_LEN bytes) from a home-network
 * address gets one ANSWER: the server's protocol version, game port, players and name. Anything
 * else is dropped without a word. An answer is never larger than its request, and at most
 * LAN_PER_SECOND go out a second, so the port is of no use for flooding anyone.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <string.h>

#define LAN_PER_SECOND 50
#define LAN_DRAIN      32      /* requests read in one round at most */

int lan_start(p2s_server *s) {
    if (s->cfg.discovery_port == s->cfg.port) {
        slog(s, 1, "LAN party: the discovery port %u is the game port: no LAN discovery (pick another discovery_port)",
             s->cfg.discovery_port);
        return -1;
    }
    ENetSocket k = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (k == ENET_SOCKET_NULL) {
        slog(s, 1, "LAN party: no UDP socket for discovery: games must type this PC's address");
        return -1;
    }
    ENetAddress a;
    memset(&a, 0, sizeof a);
    a.host = ENET_HOST_ANY;    /* broadcasts reach only a socket on every address, whatever "bind" says */
    a.port = s->cfg.discovery_port;
    if (enet_socket_bind(k, &a) != 0 || enet_socket_set_option(k, ENET_SOCKOPT_NONBLOCK, 1) != 0) {
        enet_socket_destroy(k);
        slog(s, 1, "LAN party: cannot use UDP port %u for discovery (is another server running?): "
                   "games must type this PC's address", s->cfg.discovery_port);
        return -1;
    }
    s->lan_sock = k;
    s->st.lan_port = s->cfg.discovery_port;
    slog(s, 0, "LAN party: games on this network that look for a server find this one (UDP port %u)",
         s->cfg.discovery_port);
    return 0;
}

void lan_service(p2s_server *s) {
    uint8_t in[PO_DISC_REQ_LEN + 1], out[PO_DISC_ANS_MAX];
    for (int i = 0; i < LAN_DRAIN; i++) {
        ENetAddress from;
        ENetBuffer b;
        b.data = in;
        b.dataLength = sizeof in;   /* one byte more than a request: a longer datagram shows as too long */
        const int n = enet_socket_receive(s->lan_sock, &from, &b, 1);
        if (n == 0 || n == -1) return;   /* nothing waiting (or a socket error: tried again next round) */
        if (n < 0) continue;             /* too long for a request */
        uint16_t version;
        uint32_t nonce;
        const uint8_t *ip = (const uint8_t *)&from.host;   /* network order: a.b.c.d */
        if (po_disc_read_request(in, (size_t)n, &version, &nonce) != 0 || !po_disc_local_addr(ip) || !from.port) continue;
        const uint64_t now = p2s_now_ms();
        if (now - s->lan_window_ms >= 1000) { s->lan_window_ms = now; s->lan_in_window = 0; }
        if (s->lan_in_window >= LAN_PER_SECOND) continue;
        s->lan_in_window++;
        po_disc_answer ans;
        memset(&ans, 0, sizeof ans);
        ans.version = PO_VERSION;
        ans.nonce = nonce;
        ans.port = s->cfg.port;
        ans.players = (uint16_t)(s->nready > 65535 ? 65535 : s->nready);
        ans.max_players = (uint16_t)s->cfg.max_players;
        memcpy(ans.name, s->cfg.server_name, sizeof ans.name - 1);
        const size_t len = po_disc_write_answer(out, sizeof out, &ans);
        if (!len) continue;
        ENetBuffer ob;
        ob.data = out;
        ob.dataLength = len;
        if (enet_socket_send(s->lan_sock, &from, &ob, 1) > 0) {
            s->st.lan_answers++;
            slog(s, 2, "LAN party: answered %u.%u.%u.%u:%u (its protocol %u)", ip[0], ip[1], ip[2], ip[3], from.port, version);
        }
    }
}

void lan_stop(p2s_server *s) {
    if (s->lan_sock != ENET_SOCKET_NULL) enet_socket_destroy(s->lan_sock);
    s->st.lan_port = 0;
    s->lan_sock = ENET_SOCKET_NULL;
}
