/* Simulated players for the server's tests: real ENet connections, one per player, all serviced
 * from one thread together with the server.
 * MIT License (see LICENSE at the repository root). */
#ifndef P2S_TEST_SIM_H
#define P2S_TEST_SIM_H

#include "psp2i_server.h"
#include "../../net/proto.h"
#include "../../net/crypto.h"

#include <enet/enet.h>

#include <stddef.h>
#include <stdint.h>

typedef struct simmsg {
    struct simmsg *next;
    int channel;
    size_t len;
    uint8_t data[];
} simmsg;

typedef struct sim {
    ENetHost *host;
    ENetPeer *peer;
    int connected, disconnected;
    uint8_t install[PO_INSTALL_ID];
    char name[33];
    uint16_t version;
    int nplugins;                 /* HELLO's plugins (protocol 3): name "plugN", version "1.0", sha256 all bytes plugins[i] */
    uint8_t plugins[4];
    int welcomed;
    uint32_t sid, user, login_key;
    uint8_t mac[6];
    char online_id[PO_NAME_MAX + 1];
    int refused, refuse_code;
    unsigned refuse_version;   /* REFUSE's version field: the server's */
    char refuse_text[PO_TEXT_MAX + 1];
    simmsg *head, *tail;
    int nmsg;
    uint32_t next_req;
    uint16_t member_id; /* in the room the tests put it in */
    uint32_t room_id;
    int in_list;
    /* Accounts: the account HELLO names ("" none) and its password; auto_auth (1 by default) answers
     * a CHALLENGE at once. What the WELCOME said: the account logged in and its role. */
    char account[PO_ACCOUNT_MAX + 1], password[80];
    int auto_auth, challenges, chal_kind;
    char logged_in[PO_ACCOUNT_MAX + 1], server_name[PO_LABEL_MAX + 1];
    int role;
    uint8_t last_auth[128];
    size_t last_auth_len;
} sim;

extern p2s_server *g_srv;
extern int g_port;

void sleep_ms(int ms);
uint64_t now_ms(void);

/* Pump the server and every simulated player for `ms` milliseconds. */
void pump(int ms);
/* Pump until *flag becomes nonzero or `ms` pass; returns *flag. */
int pump_until(volatile int *flag, int ms);

sim *sim_new(const char *name, int seed);
void sim_connect(sim *x);
void sim_hello(sim *x);
/* Connect, say HELLO and wait for the answer (WELCOME or REFUSE): 1 welcomed, 0 not. */
int  sim_join(sim *x, int ms);
/* Close the connection politely, or drop it without a word (the server must time it out). */
void sim_close(sim *x);
void sim_drop(sim *x);
void sim_free(sim *x);

void sim_send(sim *x, int channel, const uint8_t *data, size_t len);
void sim_send_w(sim *x, int channel, const po_w *w);
/* AUTH for a CHALLENGE message with this password (docs/protocol.md 4.1). */
void sim_auth(sim *x, const uint8_t *challenge, size_t n, const char *password);

/* The first message of a type (removed from the queue), or NULL. */
simmsg *sim_take(sim *x, int type);
simmsg *sim_wait(sim *x, int type, int ms);
/* The RESULT for a request, or -1 after `ms`. */
int  sim_wait_result(sim *x, uint32_t req, int ms);
int  sim_count(sim *x, int type);
void sim_clear(sim *x);

#endif
