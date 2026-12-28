/* Rooms (lobby rooms and party rooms): create, join, leave, search, events, and the room relay.
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <stdlib.h>
#include <string.h>

static const char *const CLASS_NAME[PO_CLASSES] = { "lobby", "party", "other" };

/* The most rooms of each class: lobby rooms as set; party rooms 0 = as many as players. */
int rooms_cap(p2s_server *s, int cls) {
    if (cls == PO_CLASS_LOBBY) return s->cfg.lobby_rooms_max;
    if (cls == PO_CLASS_PARTY) return s->cfg.party_rooms_max ? s->cfg.party_rooms_max : s->cfg.max_players;
    return s->cfg.other_rooms_max;
}

static int class_size(p2s_server *s, int cls) {
    return cls == PO_CLASS_LOBBY ? s->cfg.lobby_room_size : cls == PO_CLASS_PARTY ? s->cfg.party_room_size : PO_MEMBERS_MAX;
}

int rooms_count(p2s_server *s, int cls) { return cls >= 0 && cls < PO_CLASSES ? s->ncls[cls] : 0; }

int rooms_init(p2s_server *s) {
    uint32_t total = 0;
    for (int c = 0; c < PO_CLASSES; c++) {
        s->cls_cap[c] = rooms_cap(s, c);
        s->cls_rooms[c] = (room **)calloc((size_t)(s->cls_cap[c] ? s->cls_cap[c] : 1), sizeof(room *));
        if (!s->cls_rooms[c]) return -1;
        total += (uint32_t)s->cls_cap[c];
    }
    s->scratch = (room **)calloc(total ? total : 1, sizeof(room *));
    if (!s->scratch) return -1;
    return idx_init(&s->rooms_by_id, total);
}

static room *room_by_id(p2s_server *s, uint32_t id) { return id ? (room *)idx_get(&s->rooms_by_id, id) : NULL; }

static member *member_by_id(room *rm, uint16_t id) {
    if (!id) return NULL;
    for (int i = 0; i < rm->max; i++)
        if (rm->m[i].s && rm->m[i].id == id) return &rm->m[i];
    return NULL;
}

static void fill_room(const room *rm, po_room *out, const uint16_t *want, int nwant) {
    memset(out, 0, sizeof *out);
    out->id = rm->id;
    out->cls = rm->cls;
    out->max_members = rm->max;
    out->members = (uint8_t)rm->nm;
    out->owner = rm->owner;
    {
        member *o = member_by_id((room *)rm, rm->owner);
        if (o && o->s) {
            out->owner_user = o->s->user;
            memcpy(out->owner_id, o->s->online_id, sizeof out->owner_id);
        }
    }
    out->flags = rm->flags;
    out->app_flags = rm->app_flags;
    memcpy(out->ints, rm->ints, sizeof out->ints);
    for (int i = 0; i < rm->nbin; i++) {
        int take = nwant < 0;
        for (int k = 0; k < nwant && !take; k++) take = want[k] == rm->bin[i].id;
        if (take) out->bin[out->nbin++] = rm->bin[i];
    }
}

static void fill_member(const room *rm, const member *m, po_member *out, const session *viewer, int initial) {
    memset(out, 0, sizeof *out);
    out->id = m->id;
    out->user = m->s->user;
    out->session = m->s->sid;
    memcpy(out->online_id, m->s->online_id, sizeof out->online_id);
    out->flags = (uint8_t)((m->id == rm->owner ? PO_MF_OWNER : 0) | (m->s == viewer ? PO_MF_ME : 0) |
                           (initial ? PO_MF_INITIAL : 0));
    out->team = m->team;
    out->joined_ms = m->joined_ms;
    out->nbin = m->nbin;
    memcpy(out->bin, m->bin, sizeof out->bin[0] * m->nbin);
}

static void room_send_all(p2s_server *s, room *rm, const session *except, const po_w *w) {
    if (w->err) { slog(s, 1, "internal: a room %u event did not fit", rm->id); return; }
    session *to[PO_MEMBERS_MAX];
    int n = 0;
    for (int i = 0; i < rm->max; i++)
        if (rm->m[i].s && rm->m[i].s != except) to[n++] = rm->m[i].s;
    send_many(s, to, n, PO_CH_CONTROL, w->p, w->len);
}

static void room_close(p2s_server *s, room *rm, const char *why) {
    /* Out of its class's list (the last one takes its place) and the index. */
    room **list = s->cls_rooms[rm->cls];
    const int last = --s->ncls[rm->cls];
    if (rm->cls_slot != last) {
        list[rm->cls_slot] = list[last];
        list[rm->cls_slot]->cls_slot = rm->cls_slot;
    }
    list[last] = NULL;
    idx_del(&s->rooms_by_id, rm->id, rm);
    slog(s, 0, "room %u (%s) closed: %s; %s rooms: %d of %d", rm->id, CLASS_NAME[rm->cls], why, CLASS_NAME[rm->cls],
         s->ncls[rm->cls], s->cls_cap[rm->cls]);
    sevent(s, P2S_EV_ROOM_CLOSE, NULL, rm->id, rm->cls, why);
    free(rm);
}

void rooms_free_all(p2s_server *s) {
    for (int c = 0; c < PO_CLASSES; c++) {
        for (int i = 0; i < s->ncls[c] && s->cls_rooms[c]; i++) free(s->cls_rooms[c][i]);
        free(s->cls_rooms[c]);
        s->cls_rooms[c] = NULL;
        s->ncls[c] = 0;
    }
    free(s->scratch);
    s->scratch = NULL;
    idx_free(&s->rooms_by_id);
}

/* The room's state to one player: ROOM_ENTER, every member (EV_MEMBER_IN, initial), ROOM_READY. */
static void send_state(p2s_server *s, session *x, room *rm, uint32_t req) {
    po_w w;
    po_room pr;
    fill_room(rm, &pr, NULL, -1);
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_ROOM_ENTER);
    po_w_u32(&w, req);
    po_w_room(&w, &pr);
    po_w_u16(&w, x->member_id);
    send_w(s, x, PO_CH_CONTROL, &w);
    for (int i = 0; i < rm->max; i++) {
        if (!rm->m[i].s) continue;
        po_member pm;
        fill_member(rm, &rm->m[i], &pm, x, 1);
        po_w_init(&w, s->buf, sizeof s->buf);
        po_w_u8(&w, PO_EV_MEMBER_IN);
        po_w_u32(&w, rm->id);
        po_w_member(&w, &pm);
        send_w(s, x, PO_CH_CONTROL, &w);
    }
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_ROOM_READY);
    po_w_u32(&w, req);
    po_w_u32(&w, rm->id);
    send_w(s, x, PO_CH_CONTROL, &w);
}

static member *add_member(room *rm, session *x, uint8_t team, const po_bin *bins, int nbin) {
    member *slot = NULL;
    for (int i = 0; i < rm->max && !slot; i++)
        if (!rm->m[i].s) slot = &rm->m[i];
    if (!slot) return NULL;
    /* The lowest free id (see P2S_FIRST_MEMBER): ids stay in 16 .. 16 + the room's size - 1. */
    uint16_t id = P2S_FIRST_MEMBER;
    while (member_by_id(rm, id)) id++;
    memset(slot, 0, sizeof *slot);
    slot->s = x;
    slot->id = id;
    slot->team = team;
    slot->joined_ms = p2s_now_ms();
    slot->nbin = (uint8_t)nbin;
    memcpy(slot->bin, bins, sizeof bins[0] * (size_t)nbin);
    rm->nm++;
    x->room = rm;
    x->member_id = id;
    return slot;
}

void rooms_leave(p2s_server *s, session *x, int cause, const uint8_t *opt, size_t optlen) {
    room *rm = x->room;
    if (!rm) return;
    member *me = member_by_id(rm, x->member_id);
    const uint16_t mid = x->member_id;
    x->room = NULL;
    x->member_id = 0;
    if (me) memset(me, 0, sizeof *me);
    rm->nm--;
    slog(s, 2, "%s left room %u (cause %d); %d member(s) left", who(x), rm->id, cause, rm->nm);
    if (rm->nm <= 0) { room_close(s, rm, "empty"); return; }
    po_w w;
    if (mid == rm->owner && !(rm->flags & PO_RF_AUTO_GRANT)) {
        /* The owner hosted the room: without auto-grant, the room closes with them. */
        po_w_init(&w, s->buf, sizeof s->buf);
        po_w_u8(&w, PO_EV_ROOM_GONE);
        po_w_u32(&w, rm->id);
        po_w_u8(&w, PO_CAUSE_OWNER_LEFT);
        room_send_all(s, rm, NULL, &w);
        for (int i = 0; i < rm->max; i++)
            if (rm->m[i].s) { rm->m[i].s->room = NULL; rm->m[i].s->member_id = 0; }
        room_close(s, rm, "its owner left");
        return;
    }
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_MEMBER_OUT);
    po_w_u32(&w, rm->id);
    po_w_u16(&w, mid);
    po_w_u8(&w, (uint32_t)cause);
    po_w_blob(&w, opt, optlen > PO_OPT_MAX ? PO_OPT_MAX : optlen);
    room_send_all(s, rm, NULL, &w);
    if (mid == rm->owner) {
        /* Ownership passes to the member who has been there longest. */
        member *next = NULL;
        for (int i = 0; i < rm->max; i++) {
            member *m = &rm->m[i];
            if (!m->s) continue;
            if (!next || m->joined_ms < next->joined_ms || (m->joined_ms == next->joined_ms && m->id < next->id)) next = m;
        }
        rm->owner = next->id;
        po_w_init(&w, s->buf, sizeof s->buf);
        po_w_u8(&w, PO_EV_OWNER);
        po_w_u32(&w, rm->id);
        po_w_u16(&w, rm->owner);
        po_w_u16(&w, mid);
        po_w_u8(&w, PO_CAUSE_OWNER_LEFT);
        room_send_all(s, rm, NULL, &w);
        slog(s, 0, "room %u: %s is its owner now", rm->id, who(next->s));
    }
}

static void on_create(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const int cls = (int)po_r_u8(r);
    int max = (int)po_r_u8(r);
    const uint32_t flags = po_r_u32(r);
    const uint32_t app_flags = po_r_u32(r);
    uint8_t pass[PO_PASSWORD];
    po_r_bytes(r, pass, sizeof pass);
    uint32_t ints[PO_INT_ATTRS];
    for (int i = 0; i < PO_INT_ATTRS; i++) ints[i] = po_r_u32(r);
    static po_bin rbin[PO_ROOM_BINS_MAX];
    po_bin mbin[PO_MEMBER_BINS_MAX];
    const int nr = po_r_bins(r, rbin, PO_ROOM_BINS_MAX);
    const int nmb = po_r_bins(r, mbin, PO_MEMBER_BINS_MAX);
    const uint8_t team = (uint8_t)po_r_u8(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; if (!r->err) send_result(s, x, req, PO_ROOM_CREATE, PO_E_BAD_REQUEST); return; }
    if (cls >= PO_CLASSES || max < 1 || (flags & ~PO_RF_ALL)) { send_result(s, x, req, PO_ROOM_CREATE, PO_E_BAD_REQUEST); return; }
    if (max > class_size(s, cls)) max = class_size(s, cls);
    /* The player's own room does not count: leaving it may free the place. */
    const int mine = x->room && x->room->cls == cls && x->room->nm == 1;
    if (s->ncls[cls] - mine >= s->cls_cap[cls]) {
        slog(s, 0, "%s cannot open a %s room: all %d are in use", who(x), CLASS_NAME[cls], s->cls_cap[cls]);
        send_result(s, x, req, PO_ROOM_CREATE, PO_E_ROOM_LIMIT);
        return;
    }
    room *rm = (room *)calloc(1, sizeof *rm + sizeof(member) * (size_t)max);
    if (!rm) { send_result(s, x, req, PO_ROOM_CREATE, PO_E_ROOM_LIMIT); return; }
    if (x->room) rooms_leave(s, x, PO_CAUSE_OTHER_ROOM, NULL, 0);
    uint32_t id = s->next_room;
    for (int guard = 0; guard < 1000000; guard++) {
        if (!id) id = 1;
        if (!room_by_id(s, id)) break;
        id++;
    }
    s->next_room = id + 1;
    rm->id = id;
    rm->cls = (uint8_t)cls;
    rm->max = (uint8_t)max;
    rm->cls_slot = s->ncls[cls];
    s->cls_rooms[cls][s->ncls[cls]++] = rm;
    idx_put(&s->rooms_by_id, id, rm);
    rm->flags = flags;
    rm->app_flags = app_flags;
    if (flags & PO_RF_PASSWORD) memcpy(rm->password, pass, sizeof pass);
    memcpy(rm->ints, ints, sizeof ints);
    rm->nbin = (uint8_t)(nr > 0 ? nr : 0);
    memcpy(rm->bin, rbin, sizeof rbin[0] * rm->nbin);
    rm->created_ms = p2s_now_ms();
    add_member(rm, x, team, mbin, nmb > 0 ? nmb : 0);
    rm->owner = x->member_id;
    slog(s, 0, "room %u (%s, up to %d) opened by %s; %s rooms: %d of %d", rm->id, CLASS_NAME[cls], max, who(x),
         CLASS_NAME[cls], s->ncls[cls], s->cls_cap[cls]);
    sevent(s, P2S_EV_ROOM_OPEN, x, rm->id, cls, CLASS_NAME[cls]);
    send_state(s, x, rm, req);
}

static void on_join(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    uint8_t pass[PO_PASSWORD];
    po_r_bytes(r, pass, sizeof pass);
    po_bin mbin[PO_MEMBER_BINS_MAX];
    const int nmb = po_r_bins(r, mbin, PO_MEMBER_BINS_MAX);
    const uint8_t team = (uint8_t)po_r_u8(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; if (!r->err) send_result(s, x, req, PO_ROOM_JOIN, PO_E_BAD_REQUEST); return; }
    room *rm = room_by_id(s, id);
    int code = PO_OK;
    if (!rm) code = PO_E_NOT_FOUND;
    else if (x->room == rm) code = PO_E_BAD_REQUEST;
    else if (rm->flags & PO_RF_CLOSED) code = PO_E_CLOSED;
    else if (rm->nm >= rm->max) code = PO_E_ROOM_FULL;
    else if ((rm->flags & PO_RF_PASSWORD) && memcmp(rm->password, pass, sizeof pass)) code = PO_E_PASSWORD;
    if (code) {
        slog(s, 2, "%s cannot join room %u: %s", who(x), id, po_error_name(code));
        send_result(s, x, req, PO_ROOM_JOIN, code);
        return;
    }
    if (x->room) rooms_leave(s, x, PO_CAUSE_OTHER_ROOM, NULL, 0);
    member *m = add_member(rm, x, team, mbin, nmb > 0 ? nmb : 0);
    if (!m) { send_result(s, x, req, PO_ROOM_JOIN, PO_E_ROOM_FULL); return; }
    slog(s, 0, "%s joined room %u (%s): %d of %d", who(x), rm->id, CLASS_NAME[rm->cls], rm->nm, rm->max);
    /* The others hear of the new member; the new member gets the whole room. */
    po_member pm;
    fill_member(rm, m, &pm, NULL, 0);
    po_w w;
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_MEMBER_IN);
    po_w_u32(&w, rm->id);
    po_w_member(&w, &pm);
    room_send_all(s, rm, x, &w);
    send_state(s, x, rm, req);
}

static void on_leave(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    uint8_t opt[PO_OPT_MAX];
    const size_t optlen = po_r_blob(r, opt, sizeof opt);
    if (!po_r_done(r)) { s->st.dropped_bad++; if (!r->err) send_result(s, x, req, PO_ROOM_LEAVE, PO_E_BAD_REQUEST); return; }
    if (!x->room || x->room->id != id) { send_result(s, x, req, PO_ROOM_LEAVE, PO_E_NOT_IN_ROOM); return; }
    rooms_leave(s, x, PO_CAUSE_LEAVE, opt, optlen);
    send_result(s, x, req, PO_ROOM_LEAVE, PO_OK);
}

typedef struct { uint8_t attr, op; uint32_t value; } cond;

static int cond_ok(const room *rm, const cond *c) {
    const uint32_t a = rm->ints[c->attr], v = c->value;
    switch (c->op) {
    case PO_OP_EQ: return a == v;
    case PO_OP_NE: return a != v;
    case PO_OP_LT: return a < v;
    case PO_OP_LE: return a <= v;
    case PO_OP_GT: return a > v;
    case PO_OP_GE: return a >= v;
    default: return 0;
    }
}

/* Fullest rooms with free places first, then full ones; the oldest first among equals. */
static int by_fill(const void *pa, const void *pb) {
    const room *a = *(room *const *)pa, *b = *(room *const *)pb;
    const int af = a->nm >= a->max, bf = b->nm >= b->max;
    if (af != bf) return af - bf;
    if (a->nm != b->nm) return b->nm - a->nm;
    return a->id < b->id ? -1 : a->id > b->id;
}

/* Rooms to one player, in parts of about PO_PART_MAX bytes. */
static void send_rooms(p2s_server *s, session *x, uint32_t req, uint32_t total, uint32_t start, room **list, int n,
                       const uint16_t *want, int nwant) {
    int at = 0, part = 0;
    static po_room pr;
    do {
        po_w w;
        po_w_init(&w, s->buf, sizeof s->buf);
        po_w_u8(&w, PO_SEARCH_PART);
        po_w_u32(&w, req);
        po_w_u32(&w, total);
        po_w_u32(&w, start);
        po_w_u8(&w, (uint32_t)part);
        const size_t last_at = w.len;
        po_w_u8(&w, 0);
        const size_t count_at = w.len;
        po_w_u8(&w, 0);
        int k = 0;
        while (at < n) {
            fill_room(list[at], &pr, want, nwant);
            if (k && w.len + po_room_size(&pr) > PO_PART_MAX) break;
            po_w_room(&w, &pr);
            at++;
            k++;
        }
        if (w.err) { slog(s, 1, "internal: a search part did not fit"); return; }
        w.p[last_at] = at >= n;
        w.p[count_at] = (uint8_t)k;
        send_w(s, x, PO_CH_CONTROL, &w);
        part++;
    } while (at < n);
}

static void on_search(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const int cls = (int)po_r_u8(r);
    uint32_t start = po_r_u32(r);
    const int max = (int)po_r_u8(r);
    const uint32_t sflags = po_r_u8(r);
    const uint32_t app_mask = po_r_u32(r), app_value = po_r_u32(r);
    const int nc = (int)po_r_u8(r);
    cond c[PO_CONDS_MAX];
    if (nc > PO_CONDS_MAX) r->err = 1;
    for (int i = 0; i < nc && !r->err; i++) {
        c[i].attr = (uint8_t)po_r_u8(r);
        c[i].op = (uint8_t)po_r_u8(r);
        c[i].value = po_r_u32(r);
        if (c[i].attr >= PO_INT_ATTRS || c[i].op < PO_OP_EQ || c[i].op > PO_OP_GE) r->err = 1;
    }
    const int nwant = (int)po_r_u8(r);
    uint16_t want[PO_WANT_MAX];
    if (nwant > PO_WANT_MAX) r->err = 1;
    for (int i = 0; i < nwant && !r->err; i++) want[i] = (uint16_t)po_r_u16(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    if ((cls >= PO_CLASSES && cls != PO_CLASS_ANY) || max < 1 || max > PO_SEARCH_MAX) {
        send_result(s, x, req, PO_ROOM_SEARCH, PO_E_BAD_REQUEST);
        return;
    }
    if (!start) start = 1;
    room **hits = s->scratch;
    int n = 0;
    for (int k = 0; k < PO_CLASSES; k++) {
        if (cls != PO_CLASS_ANY && k != cls) continue;
        for (int i = 0; i < s->ncls[k]; i++) {
            room *rm = s->cls_rooms[k][i];
            if (rm->flags & PO_RF_HIDDEN) continue;
            if ((sflags & PO_SF_FREE_ONLY) && (rm->nm >= rm->max || (rm->flags & PO_RF_CLOSED))) continue;
            if ((rm->app_flags & app_mask) != (app_value & app_mask)) continue;
            int ok = 1;
            for (int j = 0; j < nc && ok; j++) ok = cond_ok(rm, &c[j]);
            if (ok) hits[n++] = rm;
        }
    }
    qsort(hits, (size_t)n, sizeof hits[0], by_fill);
    const int from = (int)(start - 1 < (uint32_t)n ? start - 1 : (uint32_t)n);
    const int count = n - from < max ? n - from : max;
    slog(s, 2, "%s searched %s rooms from %u: %d found, %d returned", who(x),
         cls == PO_CLASS_ANY ? "all" : CLASS_NAME[cls], start, n, count);
    send_rooms(s, x, req, (uint32_t)n, start, hits + from, count, want, nwant);
}

static void on_fetch(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const int n = (int)po_r_u8(r);
    uint32_t ids[PO_FETCH_MAX];
    if (n > PO_FETCH_MAX) r->err = 1;
    for (int i = 0; i < n && !r->err; i++) ids[i] = po_r_u32(r);
    const int nwant = (int)po_r_u8(r);
    uint16_t want[PO_WANT_MAX];
    if (nwant > PO_WANT_MAX) r->err = 1;
    for (int i = 0; i < nwant && !r->err; i++) want[i] = (uint16_t)po_r_u16(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    room *found[PO_FETCH_MAX];
    int k = 0;
    for (int i = 0; i < n; i++) {
        room *rm = room_by_id(s, ids[i]);
        int dup = 0;
        for (int j = 0; j < k && !dup; j++) dup = found[j] == rm;
        if (rm && !dup) found[k++] = rm;
    }
    send_rooms(s, x, req, (uint32_t)k, 1, found, k, want, nwant);
}

static int apply_bins(po_bin *have, uint8_t *nhave, int cap, const po_bin *in, int nin) {
    for (int i = 0; i < nin; i++) {
        int at = -1;
        for (int k = 0; k < *nhave && at < 0; k++)
            if (have[k].id == in[i].id) at = k;
        if (!in[i].len) {
            if (at >= 0) { memmove(&have[at], &have[at + 1], sizeof have[0] * (size_t)(*nhave - at - 1)); (*nhave)--; }
            continue;
        }
        if (at < 0) {
            if (*nhave >= cap) return -1;
            at = (*nhave)++;
        }
        have[at] = in[i];
    }
    return 0;
}

static void on_room_set(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    const uint32_t fset = po_r_u32(r), fclear = po_r_u32(r);
    uint8_t pass[PO_PASSWORD];
    po_r_bytes(r, pass, sizeof pass);
    const uint32_t amask = po_r_u32(r), aval = po_r_u32(r);
    const uint32_t imask = po_r_u8(r);
    uint32_t ints[PO_INT_ATTRS];
    for (int i = 0; i < PO_INT_ATTRS; i++) ints[i] = po_r_u32(r);
    static po_bin bins[PO_ROOM_BINS_MAX];
    const int nb = po_r_bins(r, bins, PO_ROOM_BINS_MAX);
    if (!po_r_done(r)) { s->st.dropped_bad++; if (!r->err) send_result(s, x, req, PO_ROOM_SET, PO_E_BAD_REQUEST); return; }
    room *rm = x->room;
    if (!rm || rm->id != id) { send_result(s, x, req, PO_ROOM_SET, PO_E_NOT_IN_ROOM); return; }
    if ((fset | fclear) & ~PO_RF_ALL) { send_result(s, x, req, PO_ROOM_SET, PO_E_BAD_REQUEST); return; }
    static po_bin keep[PO_ROOM_BINS_MAX];
    uint8_t nkeep = rm->nbin;
    memcpy(keep, rm->bin, sizeof keep[0] * nkeep);
    if (apply_bins(keep, &nkeep, PO_ROOM_BINS_MAX, bins, nb > 0 ? nb : 0) != 0) {
        send_result(s, x, req, PO_ROOM_SET, PO_E_BAD_REQUEST);
        return;
    }
    memcpy(rm->bin, keep, sizeof keep[0] * nkeep);
    rm->nbin = nkeep;
    rm->flags = (rm->flags | fset) & ~fclear;
    if (fset & PO_RF_PASSWORD) memcpy(rm->password, pass, sizeof pass);
    rm->app_flags = (rm->app_flags & ~amask) | (aval & amask);
    for (int i = 0; i < PO_INT_ATTRS; i++)
        if (imask & (1u << i)) rm->ints[i] = ints[i];
    send_result(s, x, req, PO_ROOM_SET, PO_OK);
    static po_room pr;
    fill_room(rm, &pr, NULL, -1);
    po_w w;
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_ROOM_DATA);
    po_w_u32(&w, rm->id);
    po_w_u16(&w, x->member_id);
    po_w_room(&w, &pr);
    room_send_all(s, rm, NULL, &w);
}

static void on_member_set(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    const uint32_t team = po_r_u8(r);
    po_bin bins[PO_MEMBER_BINS_MAX];
    const int nb = po_r_bins(r, bins, PO_MEMBER_BINS_MAX);
    if (!po_r_done(r)) { s->st.dropped_bad++; if (!r->err) send_result(s, x, req, PO_MEMBER_SET, PO_E_BAD_REQUEST); return; }
    room *rm = x->room;
    member *m = rm && rm->id == id ? member_by_id(rm, x->member_id) : NULL;
    if (!m) { send_result(s, x, req, PO_MEMBER_SET, PO_E_NOT_IN_ROOM); return; }
    po_bin keep[PO_MEMBER_BINS_MAX];
    uint8_t nkeep = m->nbin;
    memcpy(keep, m->bin, sizeof keep[0] * nkeep);
    if (apply_bins(keep, &nkeep, PO_MEMBER_BINS_MAX, bins, nb > 0 ? nb : 0) != 0) {
        send_result(s, x, req, PO_MEMBER_SET, PO_E_BAD_REQUEST);
        return;
    }
    memcpy(m->bin, keep, sizeof keep[0] * nkeep);
    m->nbin = nkeep;
    if (team != 0xFF) m->team = (uint8_t)team;
    send_result(s, x, req, PO_MEMBER_SET, PO_OK);
    po_member pm;
    fill_member(rm, m, &pm, NULL, 0);
    po_w w;
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_MEMBER_DATA);
    po_w_u32(&w, rm->id);
    po_w_member(&w, &pm);
    room_send_all(s, rm, NULL, &w);
}

static void on_room_msg(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    const uint32_t cast = po_r_u8(r);
    const int n = (int)po_r_u8(r);
    uint16_t ids[PO_MEMBERS_MAX];
    if (n > PO_MEMBERS_MAX || cast > 1) r->err = 1;
    for (int i = 0; i < n && !r->err; i++) ids[i] = (uint16_t)po_r_u16(r);
    const uint32_t plen = po_r_u16(r);
    if (plen > PO_ROOM_MSG_MAX) r->err = 1;
    const size_t at = r->pos;
    if (!r->err && plen > r->len - r->pos) r->err = 1;
    if (!r->err) r->pos += plen;
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    room *rm = x->room;
    if (!rm || rm->id != id) {
        s->st.dropped_scope++;
        if (req) send_result(s, x, req, PO_ROOM_MSG, PO_E_NOT_IN_ROOM);
        return;
    }
    session *to[PO_MEMBERS_MAX];
    int k = 0;
    for (int i = 0; i < rm->max; i++) {
        member *m = &rm->m[i];
        if (!m->s || m->s == x) continue;
        int take = cast == 0;
        for (int j = 0; j < n && !take; j++) take = ids[j] == m->id;
        if (take) to[k++] = m->s;
    }
    po_w w;
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_ROOM_MSG);
    po_w_u32(&w, rm->id);
    po_w_u16(&w, x->member_id);
    po_w_blob(&w, r->p + at, plen);
    if (!w.err) send_many(s, to, k, PO_CH_CONTROL, w.p, w.len);
    if (req) send_result(s, x, req, PO_ROOM_MSG, PO_OK);
}

static void on_grant(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    const uint16_t target = (uint16_t)po_r_u16(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    room *rm = x->room;
    if (!rm || rm->id != id) { send_result(s, x, req, PO_ROOM_GRANT, PO_E_NOT_IN_ROOM); return; }
    if (rm->owner != x->member_id) { send_result(s, x, req, PO_ROOM_GRANT, PO_E_NOT_OWNER); return; }
    member *m = member_by_id(rm, target);
    if (!m) { send_result(s, x, req, PO_ROOM_GRANT, PO_E_NOT_FOUND); return; }
    const uint16_t old = rm->owner;
    rm->owner = target;
    send_result(s, x, req, PO_ROOM_GRANT, PO_OK);
    po_w w;
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_OWNER);
    po_w_u32(&w, rm->id);
    po_w_u16(&w, target);
    po_w_u16(&w, old);
    po_w_u8(&w, PO_CAUSE_GRANT);
    room_send_all(s, rm, NULL, &w);
    slog(s, 0, "room %u: %s gave it to %s", rm->id, who(x), who(m->s));
}

static void on_kick(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t id = po_r_u32(r);
    const uint16_t target = (uint16_t)po_r_u16(r);
    uint8_t opt[PO_OPT_MAX];
    const size_t optlen = po_r_blob(r, opt, sizeof opt);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    room *rm = x->room;
    if (!rm || rm->id != id) { send_result(s, x, req, PO_ROOM_KICK, PO_E_NOT_IN_ROOM); return; }
    if (rm->owner != x->member_id) { send_result(s, x, req, PO_ROOM_KICK, PO_E_NOT_OWNER); return; }
    member *m = member_by_id(rm, target);
    if (!m || m->s == x) { send_result(s, x, req, PO_ROOM_KICK, PO_E_NOT_FOUND); return; }
    session *out = m->s;
    po_w w;
    po_w_init(&w, s->buf, sizeof s->buf);
    po_w_u8(&w, PO_EV_ROOM_GONE);
    po_w_u32(&w, rm->id);
    po_w_u8(&w, PO_CAUSE_KICK);
    send_w(s, out, PO_CH_CONTROL, &w);
    slog(s, 0, "room %u: %s removed %s", rm->id, who(x), who(out));
    rooms_leave(s, out, PO_CAUSE_KICK, opt, optlen);
    send_result(s, x, req, PO_ROOM_KICK, PO_OK);
}

void rooms_handle(p2s_server *s, session *x, int type, po_r *r, size_t len) {
    (void)len;
    switch (type) {
    case PO_ROOM_CREATE: on_create(s, x, r); break;
    case PO_ROOM_JOIN: on_join(s, x, r); break;
    case PO_ROOM_LEAVE: on_leave(s, x, r); break;
    case PO_ROOM_SEARCH: on_search(s, x, r); break;
    case PO_ROOM_FETCH: on_fetch(s, x, r); break;
    case PO_ROOM_SET: on_room_set(s, x, r); break;
    case PO_MEMBER_SET: on_member_set(s, x, r); break;
    case PO_ROOM_MSG: on_room_msg(s, x, r); break;
    case PO_ROOM_GRANT: on_grant(s, x, r); break;
    case PO_ROOM_KICK: on_kick(s, x, r); break;
    default: s->st.dropped_bad++; break;
    }
}

/* ROOM_DGRAM: u8 type, u32 room, u16 from member, u16 to member (0: all others), u16 source port,
 * u16 destination port, then the datagram. Forwarded unchanged to the member(s) it is for. */
#define DGRAM_HEAD 13

void rooms_dgram(p2s_server *s, session *x, const uint8_t *data, size_t len) {
    if (len < DGRAM_HEAD || len - DGRAM_HEAD > PO_DGRAM_MAX) { s->st.dropped_bad++; return; }
    po_r r;
    po_r_init(&r, data, DGRAM_HEAD);
    po_r_u8(&r);
    const uint32_t id = po_r_u32(&r);
    const uint16_t from = (uint16_t)po_r_u16(&r), to = (uint16_t)po_r_u16(&r);
    room *rm = x->room;
    if (!rm || rm->id != id) { s->st.dropped_scope++; return; }
    if (from != x->member_id) { s->st.dropped_spoof++; return; }
    session *dst[PO_MEMBERS_MAX];
    int n = 0;
    if (to == 0) {
        for (int i = 0; i < rm->max; i++)
            if (rm->m[i].s && rm->m[i].s != x) dst[n++] = rm->m[i].s;
    } else {
        member *m = member_by_id(rm, to);
        if (!m || m->s == x) { s->st.dropped_scope++; return; }
        dst[n++] = m->s;
    }
    s->st.relayed_dgrams++;
    /* Datagrams stay unreliable; stream segments go reliable and in order. */
    send_many(s, dst, n, data[0] == PO_ROOM_STREAM ? PO_CH_STREAM : PO_CH_ROOM, data, len);
}
