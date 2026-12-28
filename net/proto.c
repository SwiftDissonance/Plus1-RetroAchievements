/* The PSP2i online protocol's codec. See proto.h and docs/protocol.md.
 * MIT License (see LICENSE at the repository root). */
#include "proto.h"

#include <stdio.h>
#include <string.h>

/* ---- Writer ------------------------------------------------------------------------------ */

void po_w_init(po_w *w, uint8_t *buf, size_t cap) {
    w->p = buf;
    w->cap = cap;
    w->len = 0;
    w->err = 0;
}

static int w_room(po_w *w, size_t n) {
    if (w->err || n > w->cap - w->len) { w->err = 1; return 0; }
    return 1;
}

void po_w_u8(po_w *w, uint32_t v) {
    if (!w_room(w, 1)) return;
    w->p[w->len++] = (uint8_t)v;
}

void po_w_u16(po_w *w, uint32_t v) {
    if (!w_room(w, 2)) return;
    w->p[w->len++] = (uint8_t)v;
    w->p[w->len++] = (uint8_t)(v >> 8);
}

void po_w_u32(po_w *w, uint32_t v) {
    if (!w_room(w, 4)) return;
    for (int i = 0; i < 4; i++) w->p[w->len++] = (uint8_t)(v >> (8 * i));
}

void po_w_u64(po_w *w, uint64_t v) {
    if (!w_room(w, 8)) return;
    for (int i = 0; i < 8; i++) w->p[w->len++] = (uint8_t)(v >> (8 * i));
}

void po_w_bytes(po_w *w, const void *p, size_t n) {
    if (!w_room(w, n)) return;
    if (n) memcpy(w->p + w->len, p, n);
    w->len += n;
}

void po_w_str(po_w *w, const char *s, size_t max) {
    size_t n = s ? strlen(s) : 0;
    if (max > 255) max = 255;
    if (n > max) n = max;
    po_w_u8(w, (uint32_t)n);
    po_w_bytes(w, s, n);
}

void po_w_blob(po_w *w, const void *p, size_t n) {
    if (n > 0xFFFF) { w->err = 1; return; }
    po_w_u16(w, (uint32_t)n);
    po_w_bytes(w, p, n);
}

/* ---- Reader ------------------------------------------------------------------------------ */

void po_r_init(po_r *r, const void *buf, size_t len) {
    r->p = (const uint8_t *)buf;
    r->len = buf ? len : 0;
    r->pos = 0;
    r->err = 0;
}

static int r_have(po_r *r, size_t n) {
    if (r->err || n > r->len - r->pos) { r->err = 1; return 0; }
    return 1;
}

uint32_t po_r_u8(po_r *r) {
    if (!r_have(r, 1)) return 0;
    return r->p[r->pos++];
}

uint32_t po_r_u16(po_r *r) {
    if (!r_have(r, 2)) return 0;
    const uint32_t v = (uint32_t)r->p[r->pos] | (uint32_t)r->p[r->pos + 1] << 8;
    r->pos += 2;
    return v;
}

uint32_t po_r_u32(po_r *r) {
    if (!r_have(r, 4)) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) v |= (uint32_t)r->p[r->pos + (size_t)i] << (8 * i);
    r->pos += 4;
    return v;
}

uint64_t po_r_u64(po_r *r) {
    if (!r_have(r, 8)) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v |= (uint64_t)r->p[r->pos + (size_t)i] << (8 * i);
    r->pos += 8;
    return v;
}

void po_r_bytes(po_r *r, void *out, size_t n) {
    if (!r_have(r, n)) { if (out && n) memset(out, 0, n); return; }
    if (n) memcpy(out, r->p + r->pos, n);
    r->pos += n;
}

void po_r_str(po_r *r, char *out, size_t max) {
    const size_t n = po_r_u8(r);
    out[0] = '\0';
    if (r->err) return;
    if (n > max || !r_have(r, n)) { r->err = 1; return; }
    memcpy(out, r->p + r->pos, n);
    out[n] = '\0';
    /* No NUL inside a string. */
    if (memchr(out, 0, n)) r->err = 1;
    r->pos += n;
}

size_t po_r_blob(po_r *r, void *out, size_t max) {
    const size_t n = po_r_u16(r);
    if (r->err) return 0;
    if (n > max || !r_have(r, n)) { r->err = 1; return 0; }
    if (n) memcpy(out, r->p + r->pos, n);
    r->pos += n;
    return n;
}

const uint8_t *po_r_rest(po_r *r, size_t *n) {
    if (r->err) { *n = 0; return NULL; }
    *n = r->len - r->pos;
    const uint8_t *p = r->p + r->pos;
    r->pos = r->len;
    return p;
}

int po_r_done(const po_r *r) { return !r->err && r->pos == r->len; }

/* ---- Compound fields --------------------------------------------------------------------- */

void po_w_bins(po_w *w, const po_bin *b, int n) {
    po_w_u8(w, (uint32_t)n);
    for (int i = 0; i < n; i++) {
        po_w_u16(w, b[i].id);
        po_w_blob(w, b[i].data, b[i].len > PO_BIN_MAX ? PO_BIN_MAX : b[i].len);
    }
}

int po_r_bins(po_r *r, po_bin *b, int max) {
    const int n = (int)po_r_u8(r);
    if (r->err || n > max) { r->err = 1; return -1; }
    for (int i = 0; i < n; i++) {
        b[i].id = (uint16_t)po_r_u16(r);
        b[i].len = (uint16_t)po_r_blob(r, b[i].data, PO_BIN_MAX);
        if (r->err) return -1;
        for (int k = 0; k < i; k++)
            if (b[k].id == b[i].id) { r->err = 1; return -1; } /* one value per id */
    }
    return n;
}

void po_w_room(po_w *w, const po_room *room) {
    po_w_u32(w, room->id);
    po_w_u8(w, room->cls);
    po_w_u8(w, room->max_members);
    po_w_u8(w, room->members);
    po_w_u16(w, room->owner);
    po_w_u32(w, room->owner_user);
    po_w_str(w, room->owner_id, PO_NAME_MAX);
    po_w_u32(w, room->flags);
    po_w_u32(w, room->app_flags);
    for (int i = 0; i < PO_INT_ATTRS; i++) po_w_u32(w, room->ints[i]);
    po_w_bins(w, room->bin, room->nbin);
}

int po_r_room(po_r *r, po_room *room) {
    room->id = po_r_u32(r);
    room->cls = (uint8_t)po_r_u8(r);
    room->max_members = (uint8_t)po_r_u8(r);
    room->members = (uint8_t)po_r_u8(r);
    room->owner = (uint16_t)po_r_u16(r);
    room->owner_user = po_r_u32(r);
    po_r_str(r, room->owner_id, PO_NAME_MAX);
    room->flags = po_r_u32(r);
    room->app_flags = po_r_u32(r);
    for (int i = 0; i < PO_INT_ATTRS; i++) room->ints[i] = po_r_u32(r);
    const int n = po_r_bins(r, room->bin, PO_ROOM_BINS_MAX);
    room->nbin = n > 0 ? (uint8_t)n : 0;
    if (!r->err && (room->max_members > PO_MEMBERS_MAX || room->members > room->max_members)) r->err = 1;
    return r->err ? -1 : 0;
}

void po_w_member(po_w *w, const po_member *m) {
    po_w_u16(w, m->id);
    po_w_u32(w, m->user);
    po_w_u32(w, m->session);
    po_w_str(w, m->online_id, PO_NAME_MAX);
    po_w_u8(w, m->flags);
    po_w_u8(w, m->team);
    po_w_u64(w, m->joined_ms);
    po_w_bins(w, m->bin, m->nbin);
}

int po_r_member(po_r *r, po_member *m) {
    m->id = (uint16_t)po_r_u16(r);
    m->user = po_r_u32(r);
    m->session = po_r_u32(r);
    po_r_str(r, m->online_id, PO_NAME_MAX);
    m->flags = (uint8_t)po_r_u8(r);
    m->team = (uint8_t)po_r_u8(r);
    m->joined_ms = po_r_u64(r);
    const int n = po_r_bins(r, m->bin, PO_MEMBER_BINS_MAX);
    m->nbin = n > 0 ? (uint8_t)n : 0;
    return r->err ? -1 : 0;
}

static size_t bins_size(const po_bin *b, int n) {
    size_t s = 1;
    for (int i = 0; i < n; i++) s += 2 + 2 + (b[i].len > PO_BIN_MAX ? PO_BIN_MAX : b[i].len);
    return s;
}

size_t po_room_size(const po_room *room) {
    return 4 + 1 + 1 + 1 + 2 + 4 + 1 + strlen(room->owner_id) + 4 + 4 + 4 * PO_INT_ATTRS + bins_size(room->bin, room->nbin);
}

size_t po_member_size(const po_member *m) {
    return 2 + 4 + 4 + 1 + strlen(m->online_id) + 1 + 1 + 8 + bins_size(m->bin, m->nbin);
}

/* ---- Helpers ----------------------------------------------------------------------------- */

uint32_t po_fnv1a32(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h;
}

uint64_t po_fnv1a64(const void *p, size_t n) {
    const uint8_t *b = (const uint8_t *)p;
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; }
    return h;
}

void po_online_id(const char *in, char *out) {
    size_t n = 0;
    for (const char *c = in ? in : ""; *c && n < PO_NAME_MAX; c++) {
        const char ch = *c;
        const int ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        if (ok) out[n++] = ch;
        else if (ch == ' ' && n) out[n++] = '_';
    }
    while (n && out[n - 1] == '_') n--;
    if (n < 3) {
        static const char PAD[] = "Player";
        if (!n) { memcpy(out, PAD, sizeof PAD - 1); n = sizeof PAD - 1; }
        else while (n < 3) out[n++] = '_';
    }
    out[n] = '\0';
}

const char *po_type_name(int type) {
    switch (type) {
    case PO_HELLO: return "HELLO";
    case PO_WELCOME: return "WELCOME";
    case PO_REFUSE: return "REFUSE";
    case PO_NOTICE: return "NOTICE";
    case PO_CHALLENGE: return "CHALLENGE";
    case PO_AUTH: return "AUTH";
    case PO_COMMAND: return "COMMAND";
    case PO_COMMAND_REPLY: return "COMMAND_REPLY";
    case PO_INFO_GET: return "INFO_GET";
    case PO_INFO: return "INFO";
    case PO_RESULT: return "RESULT";
    case PO_ROOM_CREATE: return "ROOM_CREATE";
    case PO_ROOM_JOIN: return "ROOM_JOIN";
    case PO_ROOM_LEAVE: return "ROOM_LEAVE";
    case PO_ROOM_SEARCH: return "ROOM_SEARCH";
    case PO_ROOM_FETCH: return "ROOM_FETCH";
    case PO_ROOM_SET: return "ROOM_SET";
    case PO_MEMBER_SET: return "MEMBER_SET";
    case PO_ROOM_MSG: return "ROOM_MSG";
    case PO_ROOM_GRANT: return "ROOM_GRANT";
    case PO_ROOM_KICK: return "ROOM_KICK";
    case PO_ROOM_ENTER: return "ROOM_ENTER";
    case PO_EV_MEMBER_IN: return "EV_MEMBER_IN";
    case PO_EV_MEMBER_OUT: return "EV_MEMBER_OUT";
    case PO_EV_OWNER: return "EV_OWNER";
    case PO_EV_ROOM_GONE: return "EV_ROOM_GONE";
    case PO_EV_ROOM_DATA: return "EV_ROOM_DATA";
    case PO_EV_MEMBER_DATA: return "EV_MEMBER_DATA";
    case PO_EV_ROOM_MSG: return "EV_ROOM_MSG";
    case PO_ROOM_READY: return "ROOM_READY";
    case PO_SEARCH_PART: return "SEARCH_PART";
    case PO_ROOM_DGRAM: return "ROOM_DGRAM";
    case PO_ROOM_STREAM: return "ROOM_STREAM";
    case PO_CONTENT_GET: return "CONTENT_GET";
    case PO_CONTENT_PART_M: return "CONTENT_PART";
    case PO_CONTENT_CHANGED: return "CONTENT_CHANGED";
    default: return "?";
    }
}

const char *po_error_name(int code) {
    switch (code) {
    case PO_OK: return "ok";
    case PO_E_BAD_REQUEST: return "bad request";
    case PO_E_NOT_FOUND: return "not found";
    case PO_E_ROOM_FULL: return "room full";
    case PO_E_ROOM_LIMIT: return "no more rooms of that kind";
    case PO_E_PASSWORD: return "wrong password";
    case PO_E_NOT_IN_ROOM: return "not in that room";
    case PO_E_NOT_OWNER: return "not the room's owner";
    case PO_E_PARTY_LIMIT: return "the party directory is full";
    case PO_E_NOT_IN_GROUP: return "not in an ad hoc group";
    case PO_E_CLOSED: return "the room is closed";
    case PO_E_VERSION: return "protocol version mismatch";
    case PO_E_FULL: return "server full";
    case PO_E_BANNED: return "banned";
    case PO_E_BAD_HELLO: return "bad handshake";
    case PO_E_REPLACED: return "connected again elsewhere";
    case PO_E_KICKED: return "kicked";
    case PO_E_SHUTDOWN: return "server shutting down";
    case PO_E_LIMIT: return "over a limit";
    case PO_E_NEED_ACCOUNT: return "an account is needed";
    case PO_E_LOGIN: return "wrong account name or password";
    case PO_E_PLUGIN: return "a plugin not allowed";
    case PO_E_SIGNUPS_OFF: return "sign-ups are closed";
    case PO_E_ACCOUNT_BAD: return "not a valid account name or password";
    default: return "error";
    }
}

void po_version_text(char *out, size_t cap, unsigned server_version, unsigned game_version) {
    if (!out || !cap) return;
    if (game_version < server_version)
        snprintf(out, cap, "This server needs a newer version of InfinityPlus1 (protocol %u; your game has %u). "
                 "Update your game.", server_version, game_version);
    else
        snprintf(out, cap, "This server runs an older version of InfinityPlus1 (protocol %u; your game has %u). "
                 "Its operator needs to update it, or play there with the matching older game.", server_version, game_version);
}

/* ---- LAN discovery (docs/protocol.md 7) -------------------------------------------------- */

size_t po_disc_request(uint8_t *out, uint16_t version, uint32_t nonce) {
    memset(out, 0, PO_DISC_REQ_LEN);   /* what the fields leave is padding: zeros */
    po_w w;
    po_w_init(&w, out, PO_DISC_REQ_LEN);
    po_w_bytes(&w, PO_DISC_MAGIC, 4);
    po_w_u8(&w, PO_DISC_REQUEST);
    po_w_u16(&w, version);
    po_w_u32(&w, nonce);
    return PO_DISC_REQ_LEN;
}

int po_disc_read_request(const void *buf, size_t len, uint16_t *version, uint32_t *nonce) {
    if (!buf || len != PO_DISC_REQ_LEN || memcmp(buf, PO_DISC_MAGIC, 4) != 0) return -1;
    po_r r;
    po_r_init(&r, (const uint8_t *)buf + 4, len - 4);
    if (po_r_u8(&r) != PO_DISC_REQUEST) return -1;
    const uint32_t v = po_r_u16(&r), n = po_r_u32(&r);
    if (r.err) return -1;
    if (version) *version = (uint16_t)v;
    if (nonce) *nonce = n;
    return 0;
}

size_t po_disc_write_answer(uint8_t *out, size_t cap, const po_disc_answer *a) {
    po_w w;
    po_w_init(&w, out, cap);
    po_w_bytes(&w, PO_DISC_MAGIC, 4);
    po_w_u8(&w, PO_DISC_ANSWER);
    po_w_u16(&w, a->version);
    po_w_u32(&w, a->nonce);
    po_w_u16(&w, a->port);
    po_w_u16(&w, a->players);
    po_w_u16(&w, a->max_players);
    po_w_str(&w, a->name, PO_LABEL_MAX);
    return w.err ? 0 : w.len;
}

int po_disc_read_answer(const void *buf, size_t len, po_disc_answer *a) {
    if (!buf || len < 5 || len > PO_DISC_ANS_MAX || memcmp(buf, PO_DISC_MAGIC, 4) != 0) return -1;
    po_r r;
    po_r_init(&r, (const uint8_t *)buf + 4, len - 4);
    if (po_r_u8(&r) != PO_DISC_ANSWER) return -1;
    memset(a, 0, sizeof *a);
    a->version = (uint16_t)po_r_u16(&r);
    a->nonce = po_r_u32(&r);
    a->port = (uint16_t)po_r_u16(&r);
    a->players = (uint16_t)po_r_u16(&r);
    a->max_players = (uint16_t)po_r_u16(&r);
    po_r_str(&r, a->name, PO_LABEL_MAX);
    if (!po_r_done(&r) || !a->port) return -1;
    return 0;
}

int po_disc_local_addr(const uint8_t ip[4]) {
    return ip[0] == 10 || ip[0] == 127 || (ip[0] == 172 && (ip[1] & 0xF0) == 16) ||
           (ip[0] == 192 && ip[1] == 168) || (ip[0] == 169 && ip[1] == 254);
}
