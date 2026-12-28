/* The HTTPS stand-in: the game's sceHttp/sceSsl calls answered on the PC.
 *
 * The game posts its infra commands to SEGA's front server (game.psp2infinity.jp:12020): a body of
 * 1-5 packets {u32 length, u8 com 30, u8 sub, u8, u8 sequence, fields}. The answer is either reply
 * packets (com 31), taken by com and sub alone (TPsuInfraClient::ExecCom, 0x08A6B08C), or a raw
 * body (a text, a picture). Traced from the game.
 *
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"
#include "oc_client.h"
#include "proto.h"

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdlib.h>
#include <string.h>

#define HTTP_ERROR_NOT_FOUND 0x80431100u /* an id the game never got from us */
#define HTTP_ERROR_NET       0x80431085u /* no server: the game shows its network error */

#define MAX_OBJ 16
typedef struct {
    int used;
    uint8_t *resp;
    uint32_t resp_len, read_pos;
    int sent;
} request;
static int g_tmpl[MAX_OBJ], g_conn[MAX_OBJ];
static request g_req[MAX_OBJ];

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static int new_id(int *table) {
    for (int i = 0; i < MAX_OBJ; i++)
        if (!table[i]) { table[i] = 1; return i + 1; }
    return -1;
}

/* ---- The answers ------------------------------------------------------------------------- */

typedef struct { uint8_t *p; uint32_t len, cap; } buf;

static void b_add(buf *b, const void *d, uint32_t n) {
    if (b->len + n > b->cap) {
        uint32_t cap = b->cap ? b->cap * 2 : 1024;
        while (cap < b->len + n) cap *= 2;
        uint8_t *q = (uint8_t *)realloc(b->p, cap);
        if (!q) return;
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->len, d, n);
    b->len += n;
}

/* A reply packet: header {u32 length, u8 31, u8 sub, the request's bytes 6 and 7}, then s16 200
 * (status) and s16 0 (result) at +8 (the game's check, 0x08A63EA0), then the sub's fields. */
static uint8_t *reply(buf *b, int sub, uint32_t len, const uint8_t *rq) {
    uint8_t p[128];
    memset(p, 0, sizeof p);
    put32(p, len);
    p[4] = 31;
    p[5] = (uint8_t)sub;
    p[6] = rq ? rq[6] : 0;
    p[7] = rq ? rq[7] : 0;
    put16(p + 8, 200);
    put16(p + 10, 0);
    const uint32_t at = b->len;
    b_add(b, p, len);
    return b->p ? b->p + at : NULL;
}

/* The server status block (16 bytes at +12 of sub 129, SetServerInfo 0x08A6ADEC): keep-alive and
 * the alive interval 60 s each, every timer off. With an interval of 0 the game sends an alive
 * every frame. */
static void status_reply(buf *b, const uint8_t *rq) {
    uint8_t *p = reply(b, 0x81, 28, rq);
    if (!p) return;
    put16(p + 12 + 2, 60);
    put16(p + 12 + 4, 60);
}

static void login_reply(buf *b, const uint8_t *rq, const oc_identity *id) {
    uint8_t *p = reply(b, 1, 76, rq);
    if (!p) return;
    put32(p + 12, id->user);       /* RcvInfraLogin: UserNo */
    /* Everything else 0 but +68/+69, as in the reply the game got on the old working build
     * [old build, 2026-12-16: "4C 00 00 00 1F 01 06 01 C8 00 00 00 <player id>", zeros, +68..+69
     * 0C 0C]. RcvInfraLogin keeps +16..+32 and +48..+55 in its state (0x08A63014-0x08A63058).
     * [test, 2026-12-16 20:56: the lobby, Form Party and Find Party work with this reply.] */
    const int lobby = id->lobby_size > 0 && id->lobby_size < 256 ? id->lobby_size : 12;
    p[68] = (uint8_t)lobby;        /* a lobby room's size when the game creates one */
    p[69] = (uint8_t)lobby;        /* the lobby search keeps rooms with fewer members than this */
    /* +36..+39 (0 here) are the "account status" the scripts read (RcvInfraLogin stores them at
     * 0x08A63070; infra.get_account_status, 0x089574A4). */
}

/* UTF-8 to UTF-16LE (the texts the game shows). */
static void utf16(buf *b, const uint8_t *s, uint32_t n) {
    for (uint32_t i = 0; i < n;) {
        uint32_t c = s[i++];
        if (c >= 0xC0 && c < 0xE0 && i < n) c = (c & 0x1F) << 6 | (s[i++] & 0x3F);
        else if (c >= 0xE0 && c < 0xF0 && i + 1 < n) { c = (c & 0x0F) << 12 | (s[i] & 0x3F) << 6 | (s[i + 1] & 0x3F); i += 2; }
        else if (c >= 0xF0 && i + 2 < n) { c = '?'; i += 3; }
        else if (c >= 0x80) c = '?';
        if (c == '\r') continue;
        uint8_t u[2] = { (uint8_t)c, (uint8_t)(c >> 8) };
        b_add(b, u, 2);
    }
}

static void text_body(buf *b, int kind) {
    uint32_t n = 0;
    uint8_t *t = oc_text(kind, &n);
    if (!t) {
        static const char none[] = "(The server sent no text.)";
        utf16(b, (const uint8_t *)none, sizeof none - 1);
        return;
    }
    utf16(b, t, n);
    free(t);
    if (b->len > 16384) b->len = 16384; /* the size tested in the game */
}

/* A GIM picture of the lobby screens' layout: 256 x 128, 8-bit indexed, its palette after it;
 * 34,000 bytes. All zero: fully transparent, so the game's own board shows behind. */
#define GIM_W 256
#define GIM_H 128
static void gim_block(uint8_t *p, int type, uint32_t size, uint32_t child) {
    put16(p, (uint32_t)type);
    put16(p + 2, 0);
    put32(p + 4, size);
    put32(p + 8, child);
    put32(p + 12, 16);
}

static void gim_info(uint8_t *p, int format, int w, int h, int bpp, uint32_t bytes) {
    put16(p + 0x00, 0x30);
    put16(p + 0x02, 0);
    put16(p + 0x04, (uint32_t)format);
    put16(p + 0x06, 0);          /* pixel order: normal */
    put16(p + 0x08, (uint32_t)w);
    put16(p + 0x0A, (uint32_t)h);
    put16(p + 0x0C, (uint32_t)bpp);
    put16(p + 0x0E, 16);
    put16(p + 0x10, 1);
    put16(p + 0x12, 2);
    put32(p + 0x18, 0x30);
    put32(p + 0x1C, 0x40);
    put32(p + 0x20, 0x40 + bytes);
    put16(p + 0x28, 1);          /* one level */
    put16(p + 0x2A, 1);
    put16(p + 0x2C, 3);          /* one frame */
    put16(p + 0x2E, 1);
    put32(p + 0x30, 0x40);
}

uint8_t *online_gim_blank(uint32_t *len) {
    const uint32_t pix = GIM_W * GIM_H, pal = 256 * 4;
    const uint32_t img = 16 + 0x40 + pix, plt = 16 + 0x40 + pal;
    const uint32_t total = 16 + 16 + 16 + img + plt;
    uint8_t *g = (uint8_t *)calloc(1, total);
    if (!g) return NULL;
    memcpy(g, "MIG.00.1PSP", 12);
    gim_block(g + 0x10, 0x02, total - 0x10, 16);
    gim_block(g + 0x20, 0x03, total - 0x20, 16);
    gim_block(g + 0x30, 0x04, img, img);
    gim_info(g + 0x40, 0x05, GIM_W, GIM_H, 8, pix);
    gim_block(g + 0x30 + img, 0x05, plt, plt);
    gim_info(g + 0x30 + img + 16, 0x03, 256, 1, 32, pal);
    *len = total;
    return g;
}

/* ---- Simple Mail (docs/protocol.md 4.8) ----------------------------------------------------
 * Sending [traced: the builder 0x088DA79C]: infra sub 10, at most 376 bytes, cut to the text's
 * length ((379 - 2 x (128 - characters)) & ~3): +8 the sender's user number, +12..+27 the
 * sender's ids, +28/+32/+36 up to three recipients' user numbers (0: none), and from +32 the
 * mail record the recipient keeps. The game's answer (RcvInfraMailSend, 0x08A63704) needs only
 * status 200, result 0.
 * Receiving: infra sub 133 (RcvInfraNewMail, 0x08A63674; also sub 21), a packet the server pushes
 * in any answer: the 12-byte reply header, then the 344-byte record that TInfraMailsManager::
 * TakeMail (0x0886D700) keeps (8 at most). Record +8 is the sender's user number (the game drops
 * a mail from a player on its blacklist), +20 64 bytes of the sender's data, +84 the text's length
 * in characters, +88 the text, UTF-16. Our record is the request's bytes from +32 with +0..+7 (the
 * request's other recipients) zeroed; +8 is set from the server's word on who sent it. */
#define MAIL_RECORD 344

static void mail_send(const uint8_t *p, uint32_t len) {
    if (len < 40) { online_log("mail: a %u-byte send is too short", len); return; }
    uint32_t to[PO_MAIL_TO_MAX];
    int n = 0;
    for (int i = 0; i < PO_MAIL_TO_MAX; i++) {
        const uint32_t u = get32(p + 28 + 4 * i);
        if (u) to[n++] = u;
    }
    if (!n) { online_log("mail: a send with no recipient"); return; }
    uint8_t rec[MAIL_RECORD];
    memset(rec, 0, sizeof rec);
    const uint32_t have = len - 32 < MAIL_RECORD ? len - 32 : MAIL_RECORD;
    memcpy(rec, p + 32, have);
    memset(rec, 0, 8);
    uint8_t b[MAIL_RECORD + 32];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_MAIL_SEND);
    po_w_u32(&w, 0);   /* no RESULT wanted: the game has its answer already */
    po_w_u8(&w, (uint32_t)n);
    for (int i = 0; i < n; i++) po_w_u32(&w, to[i]);
    po_w_blob(&w, rec, sizeof rec);
    char hex[3 * 128 + 1];
    hex[0] = 0;
    for (uint32_t i = 0; i < len && i < 128; i++) snprintf(hex + 3 * i, 4, " %02X", p[i]);
    online_log("mail: the game's send:%s", hex);
    const int ok = !w.err && oc_send(PO_CH_CONTROL, b, w.len) == 0;
    online_log("mail: %u bytes to %d player(s) (user %u%s)%s", len, n, to[0], n > 1 ? ", ..." : "", ok ? "" : ": not sent (not connected)");
}

/* The answer's result for "nothing for you": the game takes 4081 quietly (no error logged;
 * 0x08A63EA0), so Check Mail with no new mail, or a partner card we do not have, is not an error. */
#define RESULT_NOTHING 4081

/* ---- Partner cards (docs/protocol.md 4.9) ---------------------------------------------------
 * [traced: the senders 0x08A6C148 and 0x08A6C28C, the answer RcvInfraPCardRecvReq 0x08A64024]
 * Sub 26 uploads my card: +8 my user number, +12..+27 my ids, the card from +28 (at most 356
 * bytes; its own length is 228 + 2 x the two text lengths in bits 20-25 and 14-19 of its word at
 * +224). Sub 27 uploads the comment the same way (a character count, then UTF-16; at most 180).
 * The game then tells the recipient by a room message, and the recipient's sub 28 (32 bytes) asks
 * for the card of the user number at +28. Its answer: the card, then the comment right after the
 * card's own length. The server never keeps cards: our CARD_SET goes to the others in our room
 * before the game's room message (same ordered channel), and their client answers sub 28 from
 * what it got. In a party the game swaps cards by itself and never asks. */
#define CARD_BASE 356
#define CARD_NOTE 180
typedef struct {
    uint32_t user;
    uint32_t clen, nlen;
    uint8_t card[PO_CARD_MAX], note[PO_CARD_NOTE_MAX];
} card_entry;
static card_entry g_cards[16];      /* the latest card of the last players who sent one */
static int g_card_next;
static uint8_t g_my_card[PO_CARD_MAX];
static uint32_t g_my_clen;

static void card_upload(const uint8_t *p, uint32_t len) {
    if (len <= 28) return;
    if (p[5] == 26) {
        g_my_clen = len - 28 < PO_CARD_MAX ? len - 28 : PO_CARD_MAX;
        memcpy(g_my_card, p + 28, g_my_clen);
        return;
    }
    if (!g_my_clen) { online_log("card: a comment with no card before it"); return; }
    const uint32_t nlen = len - 28 < PO_CARD_NOTE_MAX ? len - 28 : PO_CARD_NOTE_MAX;
    static uint8_t b[PO_CARD_MAX + PO_CARD_NOTE_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_CARD_SET);
    po_w_blob(&w, g_my_card, g_my_clen);
    po_w_blob(&w, p + 28, nlen);
    const int ok = !w.err && oc_send(PO_CH_CONTROL, b, w.len) == 0;
    online_log("card: my card (%u + %u bytes) to the players in my room%s", g_my_clen, nlen, ok ? "" : ": not sent (not connected)");
}

static void card_answer(buf *b, const uint8_t *rq, uint32_t len) {
    const uint32_t user = len >= 32 ? get32(rq + 28) : 0;
    const card_entry *c = NULL;
    for (int i = 0; i < (int)(sizeof g_cards / sizeof g_cards[0]); i++)
        if (g_cards[i].user && g_cards[i].user == user) c = &g_cards[i];
    if (!c) {
        uint8_t *q = reply(b, 28, 28, rq);
        if (q) put16(q + 10, RESULT_NOTHING);
        online_log("card: the game asks for user %u's card; we have none", user);
        return;
    }
    uint32_t own = c->clen;
    if (c->clen >= 228) {
        const uint32_t w = get32(c->card + 224);
        own = 228 + 2 * (((w >> 20) & 63) + ((w >> 14) & 63));
        if (own > c->clen) own = c->clen;
    }
    uint32_t total = 12 + own + CARD_NOTE;
    if (total < 12 + CARD_BASE) total = 12 + CARD_BASE;
    total = (total + 3) & ~3u;
    static uint8_t pk[12 + PO_CARD_MAX + PO_CARD_NOTE_MAX + 4];
    memset(pk, 0, sizeof pk);
    put32(pk, total);
    pk[4] = 31;
    pk[5] = 28;
    pk[6] = rq[6];
    pk[7] = rq[7];
    put16(pk + 8, 200);
    put16(pk + 10, 0);
    memcpy(pk + 12, c->card, own);
    memcpy(pk + 12 + own, c->note, c->nlen);
    b_add(b, pk, total);
    online_log("card: user %u's card to the game (%u + %u bytes)", user, own, c->nlen);
}

/* ---- What the server sent: mails wait for the game's next request, cards wait to be asked for ---- */
typedef struct {
    uint32_t from;
    uint8_t rec[MAIL_RECORD];
} mail_in;
static mail_in g_inbox[64];
static int g_ninbox;

static void take_incoming(void) {
    static uint8_t m[PO_CARD_MAX + PO_CARD_NOTE_MAX + 64];
    size_t n;
    while (g_ninbox < (int)(sizeof g_inbox / sizeof g_inbox[0]) && (n = oc_recv(OC_Q_MAIL, m, sizeof m, 1)) > 0) {
        po_r r;
        po_r_init(&r, m, n);
        const uint32_t type = po_r_u8(&r);
        const uint32_t from = po_r_u32(&r);
        if (type == PO_EV_CARD) {
            card_entry *c = NULL;
            for (int i = 0; i < (int)(sizeof g_cards / sizeof g_cards[0]); i++)
                if (g_cards[i].user == from) c = &g_cards[i];
            if (!c) { c = &g_cards[g_card_next]; g_card_next = (g_card_next + 1) % (int)(sizeof g_cards / sizeof g_cards[0]); }
            card_entry e;
            memset(&e, 0, sizeof e);
            e.user = from;
            e.clen = (uint32_t)po_r_blob(&r, e.card, sizeof e.card);
            e.nlen = (uint32_t)po_r_blob(&r, e.note, sizeof e.note);
            if (!po_r_done(&r) || !e.clen) { online_log("card: a card from the server was not understood"); continue; }
            *c = e;
            online_log("card: user %u's card arrived (%u + %u bytes)", from, e.clen, e.nlen);
            continue;
        }
        char id[PO_NAME_MAX + 1];
        po_r_str(&r, id, PO_NAME_MAX);
        po_r_u64(&r);
        uint8_t rec[PO_MAIL_MAX];
        const size_t len = po_r_blob(&r, rec, sizeof rec);
        if (!po_r_done(&r)) { online_log("mail: a mail from the server was not understood"); continue; }
        mail_in *mi = &g_inbox[g_ninbox++];
        memset(mi, 0, sizeof *mi);
        mi->from = from;
        memcpy(mi->rec, rec, len < MAIL_RECORD ? len : MAIL_RECORD);
        online_log("mail: from %s (user %u), %u bytes", id, from, (unsigned)len);
    }
}

/* The oldest mail waiting, as a reply packet of `sub` (21: Check Mail's answer, 133: a push). */
static void mail_give(buf *b, int sub, const uint8_t *rq) {
    if (!g_ninbox) return;
    uint8_t pk[12 + MAIL_RECORD];
    memset(pk, 0, sizeof pk);
    put32(pk, sizeof pk);
    pk[4] = 31;
    pk[5] = (uint8_t)sub;
    pk[6] = rq ? rq[6] : 6;
    pk[7] = rq ? rq[7] : 0;
    put16(pk + 8, 200);
    put16(pk + 10, 0);
    memcpy(pk + 12, g_inbox[0].rec, MAIL_RECORD);
    put32(pk + 12 + 8, g_inbox[0].from);
    b_add(b, pk, sizeof pk);
    online_log("mail: from user %u to the game (sub %d)", g_inbox[0].from, sub);
    g_ninbox--;
    memmove(&g_inbox[0], &g_inbox[1], (size_t)g_ninbox * sizeof g_inbox[0]);
}

/* Build the answer to one POST. 0, or -1 when there is no server to answer for. */
static int answer(const uint8_t *body, uint32_t n, request *rq) {
    oc_identity id;
    const int ready = oc_state(NULL, 0, NULL) == OC_READY && oc_identity_get(&id) == 0;
    buf b = { NULL, 0, 0 };
    int raw = 0, packets = 0;
    char seen[160];
    int sl = 0;
    seen[0] = '\0';
    if (ready) take_incoming();
    for (uint32_t at = 0; at + 8 <= n;) {
        const uint8_t *p = body + at;
        const uint32_t len = get32(p);
        if (len < 8 || len > n - at) break;
        const int com = p[4], sub = p[5];
        packets++;
        if (sl < (int)sizeof seen - 12) sl += snprintf(seen + sl, sizeof seen - (size_t)sl, " %d/%d", com, sub);
        if (!ready && sub != 13) { free(b.p); online_log("https: sub %d with no server: the game gets a network error", sub); return -1; }
        switch (sub) {
        case 16: raw = 1; text_body(&b, PO_CONTENT_TERMS); break;      /* the Terms of Use */
        case 15: raw = 1; text_body(&b, PO_CONTENT_NOTICES); break;    /* the Notices */
        case 25: {                                                      /* a picture */
            raw = 1;
            const uint32_t which = len >= 16 ? get32(p + 12) : 0;
            if (which == 0) {
                uint32_t gl = 0;
                uint8_t *g = online_screens_picture(len >= 20 ? get32(p + 16) : 0, &gl);
                if (g) { b_add(&b, g, gl); free(g); }
            }
            /* which >= 1: the Notices' own pictures; none. */
            break;
        }
        case 24: raw = 1; break;
        case 14: reply(&b, 14, 16, p); break;                            /* no patch */
        case 20: reply(&b, 20, 28, p); break;                            /* five server load rates: 0 */
        case 1:
            login_reply(&b, p, &id);
            status_reply(&b, p);                                         /* the alive interval with it */
            break;
        case 128: status_reply(&b, p); break;
        case 13: reply(&b, 13, 28, p); break;                            /* logout */
        case 10: mail_send(p, len); reply(&b, 10, 28, p); break;         /* Simple Mail: sent */
        case 21:                                                         /* Check Mail */
            if (g_ninbox) mail_give(&b, 21, p);
            else { uint8_t *q = reply(&b, 21, 28, p); if (q) put16(q + 10, RESULT_NOTHING); }
            break;
        case 26: case 27: card_upload(p, len); reply(&b, sub, 28, p); break; /* my partner card, its comment */
        case 28: card_answer(&b, p, len); break;                         /* someone's partner card */
        default: reply(&b, sub, 28, p); break;                           /* 3 alive, 4, 30, 6, 17, 7, ... */
        }
        at += len;
    }
    if (!raw && ready) while (g_ninbox) mail_give(&b, 133, NULL);
    online_log("https: %d command(s):%s -> %s, %u bytes", packets, seen, raw ? "raw" : "replies", b.len);
    rq->resp = b.p;
    rq->resp_len = b.len;
    rq->read_pos = 0;
    return 0;
}

/* ---- sceHttp ----------------------------------------------------------------------------- */

static void ok(void) { psp_ret(0); }

static void create_template(void) {
    const int id = new_id(g_tmpl);
    psp_ret(id > 0 ? (uint32_t)id : 0x80431001u);
}

static void create_connection(void) {
    char host[128];
    psp_str(psp_arg(1), host, sizeof host);
    const int id = new_id(g_conn);
    online_log("https: connection %d to %s:%u", id, host, psp_arg(3) & 0xFFFF);
    psp_ret(id > 0 ? (uint32_t)id : 0x80431001u);
}

static void delete_connection(void) {
    const uint32_t id = psp_arg(0);
    if (id >= 1 && id <= MAX_OBJ) g_conn[id - 1] = 0;
    psp_ret(0);
}

static request *req_get(uint32_t id) { return id >= 1 && id <= MAX_OBJ && g_req[id - 1].used ? &g_req[id - 1] : NULL; }

static void create_request(void) {
    for (int i = 0; i < MAX_OBJ; i++)
        if (!g_req[i].used) {
            memset(&g_req[i], 0, sizeof g_req[i]);
            g_req[i].used = 1;
            psp_ret((uint32_t)i + 1);
            return;
        }
    psp_ret(0x80431001u);
}

static void delete_request(void) {
    request *r = req_get(psp_arg(0));
    if (r) { free(r->resp); memset(r, 0, sizeof *r); }
    psp_ret(0);
}

static void send_request(void) {
    request *r = req_get(psp_arg(0));
    const uint32_t data = psp_arg(1), size = psp_arg(2);
    if (!r) { psp_ret(HTTP_ERROR_NOT_FOUND); return; }
    free(r->resp);
    r->resp = NULL;
    r->resp_len = 0;
    uint8_t *body = (uint8_t *)malloc(size ? size : 1);
    if (!body) { psp_ret(0x80431001u); return; }
    if (size && data) psp_mem_read_block(body, data, size);
    const int rc = answer(body, data ? size : 0, r);
    free(body);
    r->sent = rc == 0;
    psp_ret(rc == 0 ? 0 : HTTP_ERROR_NET);
}

static void get_status_code(void) {
    request *r = req_get(psp_arg(0));
    if (!r || !r->sent) { psp_ret(HTTP_ERROR_NOT_FOUND); return; }
    if (psp_arg(1)) psp_write32(psp_arg(1), 200);
    psp_ret(0);
}

static void get_content_length(void) {
    request *r = req_get(psp_arg(0));
    if (!r || !r->sent) { psp_ret(HTTP_ERROR_NOT_FOUND); return; }
    if (psp_arg(1)) { psp_write32(psp_arg(1), r->resp_len); psp_write32(psp_arg(1) + 4, 0); }
    psp_ret(0);
}

static void read_data(void) {
    request *r = req_get(psp_arg(0));
    const uint32_t out = psp_arg(1), cap = psp_arg(2);
    if (!r || !r->sent) { psp_ret(HTTP_ERROR_NOT_FOUND); return; }
    uint32_t n = r->resp_len - r->read_pos;
    if (n > cap) n = cap;
    if (n && out) psp_mem_write_block(out, r->resp + r->read_pos, n);
    r->read_pos += n;
    psp_ret(n);
}

void online_http_reset(void) {
    for (int i = 0; i < MAX_OBJ; i++) { free(g_req[i].resp); memset(&g_req[i], 0, sizeof g_req[i]); }
    memset(g_tmpl, 0, sizeof g_tmpl);
    memset(g_conn, 0, sizeof g_conn);
}

void online_http_register(void) {
    online_http_reset();
    psp_hle_register(0xAB1ABE07, "sceHttp", "sceHttpInit", ok);
    psp_hle_register(0xD1C8945E, "sceHttp", "sceHttpEnd", ok);
    psp_hle_register(0xE4D21302, "sceHttp", "sceHttpsInit", ok);
    psp_hle_register(0xF9D8EB63, "sceHttp", "sceHttpsEnd", ok);
    psp_hle_register(0xBAC31BF1, "sceHttp", "sceHttpsEnableOption", ok);
    psp_hle_register(0xB3FAF831, "sceHttp", "sceHttpsDisableOption", ok);
    psp_hle_register(0x9B1F1F36, "sceHttp", "sceHttpCreateTemplate", create_template);
    psp_hle_register(0x47940436, "sceHttp", "sceHttpSetResolveTimeOut", ok);
    psp_hle_register(0x03D9526F, "sceHttp", "sceHttpSetResolveRetry", ok);
    psp_hle_register(0x8ACD1F73, "sceHttp", "sceHttpSetConnectTimeOut", ok);
    psp_hle_register(0x9988172D, "sceHttp", "sceHttpSetSendTimeOut", ok);
    psp_hle_register(0x1F0FC3E3, "sceHttp", "sceHttpSetRecvTimeOut", ok);
    psp_hle_register(0xAE948FEE, "sceHttp", "sceHttpDisableAuth", ok);
    psp_hle_register(0x0B12ABFB, "sceHttp", "sceHttpDisableCookie", ok);
    psp_hle_register(0x0809C831, "sceHttp", "sceHttpEnableRedirect", ok);
    psp_hle_register(0x8EEFD953, "sceHttp", "sceHttpCreateConnection", create_connection);
    psp_hle_register(0x5152773B, "sceHttp", "sceHttpDeleteConnection", delete_connection);
    psp_hle_register(0x47347B50, "sceHttp", "sceHttpCreateRequest", create_request);
    psp_hle_register(0xA5512E01, "sceHttp", "sceHttpDeleteRequest", delete_request);
    psp_hle_register(0xBB70706F, "sceHttp", "sceHttpSendRequest", send_request);
    psp_hle_register(0x4CC7D78F, "sceHttp", "sceHttpGetStatusCode", get_status_code);
    psp_hle_register(0x0282A3BD, "sceHttp", "sceHttpGetContentLength", get_content_length);
    psp_hle_register(0xEDEEB999, "sceHttp", "sceHttpReadData", read_data);
    psp_hle_register(0x957ECBE2, "sceSsl", "sceSslInit", ok);
    psp_hle_register(0x191CDEFF, "sceSsl", "sceSslEnd", ok);
}
