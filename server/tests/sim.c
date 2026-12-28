/* Simulated players for the server's tests. MIT License (see LICENSE at the repository root). */
#include "sim.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

p2s_server *g_srv;
int g_port = 29151;

#define SIMS_MAX 256
static sim *g_sims[SIMS_MAX];
static int g_nsims;

void sleep_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
#endif
}

uint64_t now_ms(void) { return p2s_now_ms(); }

static void queue(sim *x, int channel, const uint8_t *data, size_t len) {
    simmsg *m = (simmsg *)malloc(sizeof *m + len);
    if (!m) return;
    m->next = NULL;
    m->channel = channel;
    m->len = len;
    memcpy(m->data, data, len);
    if (x->tail) x->tail->next = m; else x->head = m;
    x->tail = m;
    x->nmsg++;
}

static void on_packet(sim *x, int channel, const uint8_t *d, size_t n) {
    if (n && d[0] == PO_WELCOME && !x->welcomed) {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        po_r_u16(&r);
        x->sid = po_r_u32(&r);
        x->user = po_r_u32(&r);
        po_r_bytes(&r, x->mac, 6);
        po_r_str(&r, x->online_id, PO_NAME_MAX);
        x->login_key = po_r_u32(&r);
        po_r_str(&r, x->server_name, PO_LABEL_MAX);
        po_r_u16(&r); po_r_u16(&r); po_r_u8(&r); po_r_u8(&r); po_r_u64(&r);
        po_r_str(&r, x->logged_in, PO_ACCOUNT_MAX);
        x->role = (int)po_r_u8(&r);
        if (po_r_done(&r)) x->welcomed = 1;
    } else if (n && d[0] == PO_CHALLENGE) {
        x->challenges++;
        if (x->auto_auth) sim_auth(x, d, n, x->password);
    } else if (n && d[0] == PO_REFUSE) {
        po_r r;
        po_r_init(&r, d, n);
        po_r_u8(&r);
        x->refuse_code = (int)po_r_u16(&r);
        x->refuse_version = po_r_u16(&r);
        po_r_str(&r, x->refuse_text, PO_TEXT_MAX);
        x->refused = 1;
    }
    queue(x, channel, d, n);
}

static void service(sim *x) {
    if (!x->host) return;
    ENetEvent e;
    while (enet_host_service(x->host, &e, 0) > 0) {
        switch (e.type) {
        case ENET_EVENT_TYPE_CONNECT: x->connected = 1; break;
        case ENET_EVENT_TYPE_RECEIVE:
            on_packet(x, e.channelID, e.packet->data, e.packet->dataLength);
            enet_packet_destroy(e.packet);
            break;
        case ENET_EVENT_TYPE_DISCONNECT: x->disconnected = 1; x->connected = 0; break;
        default: break;
        }
    }
}

void pump(int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    do {
        if (g_srv) p2s_service(g_srv, 0);
        for (int i = 0; i < g_nsims; i++) service(g_sims[i]);
        if (g_srv) p2s_service(g_srv, 0);
        sleep_ms(1);
    } while (now_ms() < until);
}

int pump_until(volatile int *flag, int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    while (!*flag && now_ms() < until) pump(1);
    return *flag;
}

sim *sim_new(const char *name, int seed) {
    sim *x = (sim *)calloc(1, sizeof *x);
    if (!x) { fprintf(stderr, "out of memory\n"); exit(2); }
    snprintf(x->name, sizeof x->name, "%s", name);
    uint32_t v = 0x9E3779B9u * (uint32_t)(seed + 1);
    for (int i = 0; i < PO_INSTALL_ID; i++) {
        v ^= v << 13; v ^= v >> 17; v ^= v << 5;
        x->install[i] = (uint8_t)v;
    }
    x->version = PO_VERSION;
    x->auto_auth = 1;
    x->next_req = 1;
    if (g_nsims < SIMS_MAX) { g_sims[g_nsims++] = x; x->in_list = 1; }
    return x;
}

void sim_connect(sim *x) {
    x->host = enet_host_create(NULL, 1, PO_CHANNELS, 0, 0);
    if (!x->host) { fprintf(stderr, "cannot create a client host\n"); exit(2); }
    ENetAddress a;
    enet_address_set_host_ip(&a, "127.0.0.1");
    a.port = (enet_uint16)g_port;
    x->peer = enet_host_connect(x->host, &a, PO_CHANNELS, 0);
    x->connected = x->disconnected = 0;
}

void sim_hello(sim *x) {
    uint8_t b[1024];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_HELLO);
    po_w_bytes(&w, PO_MAGIC, 4);
    po_w_u16(&w, x->version);
    po_w_bytes(&w, x->install, PO_INSTALL_ID);
    po_w_str(&w, x->name, 32);
    const uint8_t local[4] = { 127, 0, 0, 1 };
    po_w_bytes(&w, local, 4);
    po_w_str(&w, "server tests", PO_LABEL_MAX);
    po_w_u32(&w, 0);
    po_w_str(&w, x->account, PO_ACCOUNT_MAX);
    po_w_u8(&w, (uint32_t)x->nplugins);
    for (int i = 0; i < x->nplugins && i < 4; i++) {
        char nm[16];
        snprintf(nm, sizeof nm, "plug%d", i + 1);
        po_w_str(&w, nm, PO_PLUGIN_NAME_MAX);
        po_w_str(&w, "1.0", PO_PLUGIN_VER_MAX);
        uint8_t sha[32];
        memset(sha, x->plugins[i], sizeof sha);
        po_w_bytes(&w, sha, 32);
    }
    sim_send_w(x, PO_CH_CONTROL, &w);
}

int sim_join(sim *x, int ms) {
    sim_connect(x);
    if (!pump_until(&x->connected, ms)) return 0;
    sim_hello(x);
    const uint64_t until = now_ms() + (uint64_t)ms;
    while (!x->welcomed && !x->refused && now_ms() < until) pump(1);
    return x->welcomed;
}

void sim_close(sim *x) {
    if (x->peer && x->connected) enet_peer_disconnect(x->peer, 0);
    pump(30);
    if (x->host) enet_host_destroy(x->host);
    x->host = NULL;
    x->peer = NULL;
    x->connected = 0;
}

void sim_drop(sim *x) {
    if (x->host) enet_host_destroy(x->host);
    x->host = NULL;
    x->peer = NULL;
    x->connected = 0;
}

void sim_clear(sim *x) {
    while (x->head) { simmsg *n = x->head->next; free(x->head); x->head = n; }
    x->tail = NULL;
    x->nmsg = 0;
}

void sim_free(sim *x) {
    if (!x) return;
    sim_drop(x);
    sim_clear(x);
    for (int i = 0; i < g_nsims; i++)
        if (g_sims[i] == x) { g_sims[i] = g_sims[--g_nsims]; break; }
    free(x);
}

void sim_send(sim *x, int channel, const uint8_t *data, size_t len) {
    if (!x->peer) return;
    const enet_uint32 flags = channel == PO_CH_ROOM ? (ENET_PACKET_FLAG_UNSEQUENCED | ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT)
                                                    : ENET_PACKET_FLAG_RELIABLE;
    ENetPacket *p = enet_packet_create(data, len, flags);
    if (p && enet_peer_send(x->peer, (enet_uint8)channel, p) != 0) enet_packet_destroy(p);
    enet_host_flush(x->host);
}

void sim_send_w(sim *x, int channel, const po_w *w) {
    if (w->err) { fprintf(stderr, "test bug: a message did not fit\n"); exit(2); }
    sim_send(x, channel, w->p, w->len);
}

simmsg *sim_take(sim *x, int type) {
    simmsg *prev = NULL;
    for (simmsg *m = x->head; m; prev = m, m = m->next) {
        if (!m->len || m->data[0] != type) continue;
        if (prev) prev->next = m->next; else x->head = m->next;
        if (x->tail == m) x->tail = prev;
        x->nmsg--;
        m->next = NULL;
        return m;
    }
    return NULL;
}

simmsg *sim_wait(sim *x, int type, int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    for (;;) {
        simmsg *m = sim_take(x, type);
        if (m || now_ms() >= until) return m;
        pump(1);
    }
}

int sim_wait_result(sim *x, uint32_t req, int ms) {
    const uint64_t until = now_ms() + (uint64_t)ms;
    for (;;) {
        simmsg *prev = NULL;
        for (simmsg *m = x->head; m; prev = m, m = m->next) {
            if (m->len != 8 || m->data[0] != PO_RESULT) continue;
            po_r r;
            po_r_init(&r, m->data, m->len);
            po_r_u8(&r);
            if (po_r_u32(&r) != req) continue;
            po_r_u8(&r);
            const int code = (int)po_r_u16(&r);
            if (prev) prev->next = m->next; else x->head = m->next;
            if (x->tail == m) x->tail = prev;
            x->nmsg--;
            free(m);
            return code;
        }
        if (now_ms() >= until) return -1;
        pump(1);
    }
}

int sim_count(sim *x, int type) {
    int n = 0;
    for (simmsg *m = x->head; m; m = m->next) n += m->len && m->data[0] == type;
    return n;
}

/* The answer to a CHALLENGE with `password` (docs/protocol.md 4.1); kind and salt from it. */
void sim_auth(sim *x, const uint8_t *d, size_t n, const char *password) {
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
    if (!po_r_done(&r)) return;
    x->chal_kind = (int)kind;
    po_login_keys(password, salt, iter, ck, sk);
    po_random(cn, sizeof cn);
    if (kind == 1) po_login_proof(ck, sk, account, nonce, cn, salt, iter, v);
    else memcpy(v, sk, PO_KEY);
    uint8_t b[128];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_AUTH);
    po_w_u8(&w, kind);
    po_w_bytes(&w, cn, PO_NONCE);
    po_w_bytes(&w, v, PO_KEY);
    memcpy(x->last_auth, w.p, w.len);
    x->last_auth_len = w.len;
    sim_send_w(x, PO_CH_CONTROL, &w);
}
