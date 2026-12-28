/* Flood and spam protection (docs/server-admin.md, "Protection"): per-address connection limits
 * and cool-downs, token buckets on every message a session sends, a chat-line limit.
 *
 * Every check is O(1) per message or connection: the addresses live in a fixed pool, found
 * through a hash index, sized from the settings at start. When the pool is full (many addresses
 * at once) a new address is let in untracked: the server's own player and slot limits still hold.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WINDOW_MS 60000u      /* connections are counted per address per minute */
#define FLOOD_WINDOW_MS 10000u /* over-limit messages are counted per session over 10 s */

struct ipent {
    uint32_t ip;
    int used;
    int sessions;              /* connections open now */
    int conns;                 /* new connections in the current window */
    uint64_t win_ms;           /* the window's start */
    uint64_t cool_until;       /* refused until then (a cool-down) */
    uint64_t logged_ms;        /* the last refusal written to the log (one a minute) */
    int fails;                 /* accounts: wrong passwords in the window from fail_ms */
    uint64_t fail_ms;
    int signups;               /* accounts: sign-ups in the hour from signup_ms */
    uint64_t signup_ms;
};

static int is_loopback(uint32_t ip) { return (ip >> 24) == 127; }

int guard_init(p2s_server *s) {
    s->nip = s->nsessions + 1024;
    s->ips = (struct ipent *)calloc((size_t)s->nip, sizeof *s->ips);
    if (!s->ips || idx_init(&s->by_ip, (uint32_t)s->nip)) return -1;
    return 0;
}

void guard_free(p2s_server *s) {
    idx_free(&s->by_ip);
    free(s->ips);
    s->ips = NULL;
}

static int stale(const p2s_server *s, const struct ipent *e, uint64_t now) {
    return e->sessions <= 0 && now - e->win_ms >= WINDOW_MS && e->cool_until <= now && (!e->fails || now - e->fail_ms >= (uint64_t)s->cfg.login_wait_min * 60000u) &&
           (!e->signups || now - e->signup_ms >= 3600000u);
}

static void ip_forget(p2s_server *s, struct ipent *e) {
    idx_del(&s->by_ip, e->ip, e);
    memset(e, 0, sizeof *e);
}

static struct ipent *ip_find(p2s_server *s, uint32_t ip, int make, uint64_t now) {
    struct ipent *e = (struct ipent *)idx_get(&s->by_ip, ip);
    if (e || !make) return e;
    for (int pass = 0; pass < 2; pass++) {
        /* A free entry: the scan starts where the last one ended. */
        for (int k = 0; k < s->nip; k++) {
            const int i = (s->ip_hand + k) % s->nip;
            struct ipent *f = &s->ips[i];
            if (f->used && stale(s, f, now)) ip_forget(s, f);
            if (f->used) continue;
            s->ip_hand = i + 1;
            f->used = 1;
            f->ip = ip;
            f->win_ms = now;
            if (idx_put(&s->by_ip, ip, f) != 0) { memset(f, 0, sizeof *f); return NULL; }
            return f;
        }
    }
    return NULL; /* every entry busy: let it in untracked */
}

void guard_housekeeping(p2s_server *s, uint64_t now) {
    if (now < s->next_ip_sweep) return;
    s->next_ip_sweep = now + 5000;
    for (int i = 0; i < s->nip; i++)
        if (s->ips[i].used && stale(s, &s->ips[i], now)) ip_forget(s, &s->ips[i]);
}

int guard_admit(p2s_server *s, uint32_t ip, char *why, size_t cap) {
    const p2s_config *c = &s->cfg;
    if (!ip || (c->exempt_loopback && is_loopback(ip))) return 0;
    if (!c->ip_max_sessions && !c->ip_connects_per_min && !c->cooldown_s) return 0;
    const uint64_t now = p2s_now_ms();
    struct ipent *e = ip_find(s, ip, 1, now);
    if (!e) return 0;
    if (now - e->win_ms >= WINDOW_MS) { e->win_ms = now; e->conns = 0; }
    e->conns++;
    int code = 0;
    if (e->cool_until > now) {
        snprintf(why, cap, "Your address is paused for %llu s after sending too much. Try again then.",
                 (unsigned long long)((e->cool_until - now + 999) / 1000));
        code = 1;
    } else if (c->ip_max_sessions && e->sessions >= c->ip_max_sessions) {
        snprintf(why, cap, "Too many connections from your address (%d at most). Close one and try again.",
                 c->ip_max_sessions);
        code = 2;
    } else if (c->ip_connects_per_min && e->conns > c->ip_connects_per_min) {
        snprintf(why, cap, "Too many connections from your address in a minute. Wait a moment and try again.");
        code = 3;
    }
    if (!code) return 0;
    s->st.refused_limit++;
    if (now - e->logged_ms >= 60000u) {
        e->logged_ms = now;
        slog(s, 1, "refusing connections from %u.%u.%u.%u: %s (%d this minute; one log line a minute)",
             ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255,
             code == 1 ? "cool-down" : code == 2 ? "too many open" : "too many new", e->conns);
    }
    return code;
}

void guard_attach(p2s_server *s, session *x) {
    const uint64_t now = p2s_now_ms();
    x->tokens = (int64_t)s->cfg.msg_burst * 1000;
    x->relay_tokens = (int64_t)s->cfg.relay_burst * 1000;
    x->chat_tokens = (int64_t)s->cfg.chat_lines * 1000000;
    x->bucket_ms = now;
    x->flood_win_ms = now;
    x->chat_notice_ms = 0;
    const uint32_t ip = session_ipv4(x);
    if (!ip || (s->cfg.exempt_loopback && is_loopback(ip))) return;
    struct ipent *e = ip_find(s, ip, 0, now);
    if (e) { e->sessions++; x->ip_tracked = 1; x->ip = ip; }
}

void guard_detach(p2s_server *s, session *x) {
    if (!x->ip_tracked) return;
    struct ipent *e = ip_find(s, x->ip, 0, 0);
    if (e && e->sessions > 0) e->sessions--;
    x->ip_tracked = 0;
}

static void refill(int64_t *tokens, int64_t cap, int64_t per_ms, uint64_t ms) {
    if (*tokens >= cap) return;
    const int64_t add = ms > 3600000u ? cap : (int64_t)ms * per_ms;
    *tokens = *tokens + add > cap ? cap : *tokens + add;
}

static void cooldown(p2s_server *s, session *x) {
    if (!s->cfg.cooldown_s) return;
    const uint32_t ip = session_ipv4(x);
    if (!ip || (s->cfg.exempt_loopback && is_loopback(ip))) return;
    const uint64_t now = p2s_now_ms();
    struct ipent *e = ip_find(s, ip, 1, now);
    if (!e) return;
    e->cool_until = now + (uint64_t)s->cfg.cooldown_s * 1000u;
    s->st.cooldowns++;
}

/* A chat line, as the game sends it [seen in our runs' logs]:
 *  - in the lobby AND in a party, a room message (ROOM_MSG: req, room, cast, n ids, blob) whose
 *    blob is the game's "lobby packet" (category 4, u32 at +0) of kind 5 (+14): the line (text,
 *    symbol chat, short-cut words); kind 1 is the player's arrival. One message reaches the whole
 *    room. Returns 1, *req the request (the sender waits for its RESULT). [A splitscreen party run,
 *    2026-12-19: each line crossed the server only this way; the game's stream frames for it
 *    ("F0 04" from a member, "03 04" from the owner) went to the sender's own address only.]
 *  - a room stream data segment (kind 3) whose game message is chat ("03 04" at +4,
 *    docs/protocol.md 4.3), or the same inside an "F0 04" wrapper (at +40), when one is sent to
 *    another member. One copy goes to each other member as its own segment. Returns 2.
 * 0: not chat. The chat limit and mutes (admin.c) both use it. */
int guard_chat_kind(const uint8_t *d, size_t len, uint32_t *req) {
    if (req) *req = 0;
    if (len < 1) return 0;
    if (d[0] == PO_ROOM_MSG) {
        po_r r;
        po_r_init(&r, d, len);
        po_r_u8(&r);
        const uint32_t q = po_r_u32(&r);
        po_r_u32(&r);
        po_r_u8(&r);
        const uint32_t n = po_r_u8(&r);
        for (uint32_t i = 0; i < n; i++) po_r_u16(&r);
        uint8_t m[16];
        const size_t ml = po_r_u16(&r);
        if (r.err || ml < 16) return 0;
        po_r_bytes(&r, m, 16);
        if (r.err || m[0] != 4 || m[1] || m[2] || m[3] || m[14] != 5) return 0;
        if (req) *req = q;
        return 1;
    }
    if (len < 20 || d[0] != PO_ROOM_STREAM || d[13] != 3) return 0;
    const uint8_t *g = d + 14;
    const size_t n = len - 14;
    if ((g[4] == 0x03 && g[5] == 0x04) || (n >= 42 && g[4] == 0xF0 && g[5] == 0x04 && g[40] == 0x03 && g[41] == 0x04))
        return 2;
    return 0;
}

/* What a chat message costs, in millionths of a line: a lobby line 1; a party segment to one
 * member that line's share (each other member gets a copy). */
static int chat_cost(const session *x, const uint8_t *d, size_t len, uint32_t *req) {
    const int kind = guard_chat_kind(d, len, req);
    if (kind != 2) return kind ? 1000000 : 0;
    const uint16_t to = (uint16_t)(d[7] | d[8] << 8);
    int others = x->room ? x->room->nm - 1 : 1;
    if (others < 1) others = 1;
    return to == 0 ? 1000000 : 1000000 / others;
}
/* When the chat limit drops a line, the sender, and only the sender, is told: a NOTICE of kind
 * 27 (PO_E_LIMIT), as a mute tells the muted player (admin.c; docs/protocol.md 4.1), at most
 * once per chat_seconds, so a player who keeps typing is not flooded with notices. */
static void chat_notice(p2s_server *s, session *x, uint64_t now) {
    const p2s_config *c = &s->cfg;
    const int secs = c->chat_seconds ? c->chat_seconds : 1;
    if (x->chat_notice_ms && now - x->chat_notice_ms < (uint64_t)secs * 1000u) return;
    x->chat_notice_ms = now ? now : 1;
    char text[PO_TEXT_MAX + 1];
    snprintf(text, sizeof text, "Chat limit: %d line%s per %d s. Some of your lines were not sent.",
             c->chat_lines, c->chat_lines == 1 ? "" : "s", secs);
    send_notice(s, x, PO_E_LIMIT, text);
}

int guard_message(p2s_server *s, session *x, const uint8_t *data, size_t len) {
    const p2s_config *c = &s->cfg;
    const uint64_t now = p2s_now_ms();
    const uint64_t ms = now > x->bucket_ms ? now - x->bucket_ms : 0;
    x->bucket_ms = now;
    const int relay = len && (data[0] == PO_ROOM_DGRAM || data[0] == PO_ROOM_STREAM);
    int over = 0;
    if (relay) {
        if (c->relay_rate) {
            refill(&x->relay_tokens, (int64_t)c->relay_burst * 1000, c->relay_rate, ms);
            if (x->relay_tokens >= 1000) x->relay_tokens -= 1000; else over = 1;
        }
    } else if (c->msg_rate) {
        refill(&x->tokens, (int64_t)c->msg_burst * 1000, c->msg_rate, ms);
        if (x->tokens >= 1000) x->tokens -= 1000; else over = 1;
    }
    /* The other buckets fill too while this one is used. */
    if (relay && c->msg_rate) refill(&x->tokens, (int64_t)c->msg_burst * 1000, c->msg_rate, ms);
    if (!relay && c->relay_rate) refill(&x->relay_tokens, (int64_t)c->relay_burst * 1000, c->relay_rate, ms);
    if (c->chat_lines) {
        const int64_t cap = (int64_t)c->chat_lines * 1000000;
        refill(&x->chat_tokens, cap, (int64_t)c->chat_lines * 1000 / (c->chat_seconds ? c->chat_seconds : 1), ms);
        uint32_t req = 0;
        const int cost = over || x->state != S_READY ? 0 : chat_cost(x, data, len, &req);
        if (cost) {
            if (x->chat_tokens >= cost) x->chat_tokens -= cost;
            else {
                /* No kick; a lobby line's request still gets its "ok", as for a mute, so the
                   sender's game does not wait. The sender alone is told (chat_notice). */
                s->st.chat_dropped++;
                if (req) send_result(s, x, req, PO_ROOM_MSG, PO_OK);
                chat_notice(s, x, now);
                return 1;
            }
        }
    }
    if (!over) return 0;
    s->st.limited++;
    if (now - x->flood_win_ms >= FLOOD_WINDOW_MS) { x->flood_win_ms = now; x->flood_over = 0; }
    if (c->flood_drops && ++x->flood_over > c->flood_drops) {
        char ip[80];
        session_ip_text(x, ip, sizeof ip);
        slog(s, 0, "dropped %s from %s: kept sending over the rate limit (%d over in %u s)%s", who(x), ip,
             x->flood_over, FLOOD_WINDOW_MS / 1000u, c->cooldown_s ? "; its address is paused" : "");
        s->st.flood_kicks++;
        cooldown(s, x);
        session_drop(s, x, PO_E_KICKED, "You sent too much too fast and were disconnected. Wait a minute before coming back.",
                     PO_CAUSE_SERVER, "flooding");
        return 2;
    }
    return 1;
}

void p2s_protect_get(p2s_server *s, p2s_protect *o) {
    const p2s_config *c = &s->cfg;
    o->ip_max_sessions = c->ip_max_sessions; o->ip_connects_per_min = c->ip_connects_per_min;
    o->msg_rate = c->msg_rate; o->msg_burst = c->msg_burst;
    o->relay_rate = c->relay_rate; o->relay_burst = c->relay_burst;
    o->flood_drops = c->flood_drops; o->cooldown_s = c->cooldown_s;
    o->chat_lines = c->chat_lines; o->chat_seconds = c->chat_seconds;
    o->exempt_loopback = c->exempt_loopback;
}

int p2s_protect_set(p2s_server *s, const char *by, const p2s_protect *p, char *out, size_t cap) {
    if (!p) {
        if (out && cap) snprintf(out, cap, "No limits given.");
        admin_audit(s, by, "protection", "live", 0, "no limits");
        return -1;
    }
    p2s_config c = s->cfg;           /* the clamping is the config's own */
    c.ip_max_sessions = p->ip_max_sessions; c.ip_connects_per_min = p->ip_connects_per_min;
    c.msg_rate = p->msg_rate; c.msg_burst = p->msg_burst;
    c.relay_rate = p->relay_rate; c.relay_burst = p->relay_burst;
    c.flood_drops = p->flood_drops; c.cooldown_s = p->cooldown_s;
    c.chat_lines = p->chat_lines; c.chat_seconds = p->chat_seconds;
    c.exempt_loopback = p->exempt_loopback;
    p2s_config_check(&c);
    s->cfg = c;
    char t[200];
    snprintf(t, sizeof t, "this PC's own copies %s; per address %d open, %d new/min; messages %d/s burst %d; room %d/s burst %d; drop after %d, cool-down %d s; chat %d in %d s",
             c.exempt_loopback ? "are not limited" : "are limited", c.ip_max_sessions, c.ip_connects_per_min, c.msg_rate, c.msg_burst, c.relay_rate, c.relay_burst, c.flood_drops,
             c.cooldown_s, c.chat_lines, c.chat_seconds);
    if (out && cap) snprintf(out, cap, "Protection limits are live: %s (0 = off).", t);
    admin_audit(s, by, "protection", "live", 1, t);
    return 0;
}

/* ---- Logins from an address (accounts.c) -------------------------------------------------- */

static int login_tracked(p2s_server *s, uint32_t ip) { return ip && !(s->cfg.exempt_loopback && is_loopback(ip)); }

uint64_t guard_login_wait(p2s_server *s, uint32_t ip, int signup) {
    const p2s_config *c = &s->cfg;
    if (!login_tracked(s, ip) || (signup ? !c->signups_per_hour : !c->login_fails_ip)) return 0;
    const uint64_t now = p2s_now_ms();
    const struct ipent *e = ip_find(s, ip, 0, now);
    if (!e) return 0;
    if (signup) {
        if (e->signups < c->signups_per_hour || now - e->signup_ms >= 3600000u) return 0;
        return 3600000u - (now - e->signup_ms);
    }
    const uint64_t win = (uint64_t)c->login_wait_min * 60000u;
    if (e->fails < c->login_fails_ip || now - e->fail_ms >= win) return 0;
    return win - (now - e->fail_ms);
}

void guard_login_count(p2s_server *s, uint32_t ip, int signup) {
    if (!login_tracked(s, ip)) return;
    const uint64_t now = p2s_now_ms();
    struct ipent *e = ip_find(s, ip, 1, now);
    if (!e) return;   /* every entry busy: not counted (the per-account limit still holds) */
    if (signup) {
        if (!e->signups || now - e->signup_ms >= 3600000u) { e->signups = 0; e->signup_ms = now; }
        e->signups++;
    } else {
        if (!e->fails || now - e->fail_ms >= (uint64_t)s->cfg.login_wait_min * 60000u) { e->fails = 0; e->fail_ms = now; }
        e->fails++;
    }
}
