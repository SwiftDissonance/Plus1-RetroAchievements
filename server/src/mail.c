/* Mail between players (docs/protocol.md 4.8): the game's Simple Mail, addressed by user number.
 *
 * The server does not read a mail: it is opaque bytes (the client's record) with checked length.
 * It adds who sent it (the sender's own user number and online id, never what the client says).
 * A recipient who is online gets it at once; one who is not gets it at their next login, as long
 * across restarts: held mail is kept in mail.txt in the data folder, written a moment
 * (MAIL_SAVE_MS) after each change, so a crash loses at most that. Limits: MAIL_PER_USER held per
 * recipient (the oldest goes first), held mail in all, and MAIL_PER_MINUTE sent per player.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#endif

#define MAIL_SAVE_MS 2000u

typedef struct held_mail {
    struct held_mail *next;
    uint32_t to, from;
    char from_id[PO_NAME_MAX + 1];
    uint64_t sent_ms;
    uint16_t len;
    uint8_t data[PO_MAIL_MAX];
} held_mail;

static int held_cap(const p2s_server *s) {
    const int n = s->cfg.max_players * 4;
    return n < 256 ? 256 : n;
}

static void send_mail(p2s_server *s, session *to, uint32_t from, const char *from_id, uint64_t sent_ms,
                      const uint8_t *data, size_t len) {
    uint8_t b[PO_MAIL_MAX + 64];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_EV_MAIL);
    po_w_u32(&w, from);
    po_w_str(&w, from_id, PO_NAME_MAX);
    po_w_u64(&w, sent_ms);
    po_w_blob(&w, data, len);
    send_w(s, to, PO_CH_CONTROL, &w);
}

/* Keep a mail for a player who is not online. */
static void changed(p2s_server *s) {
    if (!s->mail_dirty) s->mail_save_due = p2s_now_ms() + MAIL_SAVE_MS;
    s->mail_dirty = 1;
}

static void hold(p2s_server *s, uint32_t to, uint32_t from, const char *from_id, uint64_t now, const uint8_t *data, size_t len) {
    /* At most MAIL_PER_USER for one recipient: drop their oldest. */
    int for_them = 0;
    held_mail *oldest = NULL, *oldest_prev = NULL, *prev = NULL;
    for (held_mail *m = s->mail_held; m; prev = m, m = m->next)
        if (m->to == to) {
            if (!for_them) { oldest = m; oldest_prev = prev; }
            for_them++;
        }
    if (for_them >= P2S_MAIL_PER_USER || s->nmail_held >= held_cap(s)) {
        /* Full for them: their oldest goes; full overall: the server's oldest goes. */
        held_mail *drop = for_them >= P2S_MAIL_PER_USER ? oldest : s->mail_held;
        held_mail *drop_prev = for_them >= P2S_MAIL_PER_USER ? oldest_prev : NULL;
        if (drop) {
            if (drop_prev) drop_prev->next = drop->next;
            else s->mail_held = drop->next;
            if (s->mail_tail == drop) s->mail_tail = drop_prev;
            free(drop);
            s->nmail_held--;
            s->st.mail_dropped++;
        }
    }
    held_mail *m = (held_mail *)calloc(1, sizeof *m);
    if (!m) return;
    m->to = to;
    m->from = from;
    snprintf(m->from_id, sizeof m->from_id, "%s", from_id);
    m->sent_ms = now;
    m->len = (uint16_t)len;
    memcpy(m->data, data, len);
    if (s->mail_tail) s->mail_tail->next = m;
    else s->mail_held = m;
    s->mail_tail = m;
    s->nmail_held++;
    changed(s);
}

/* ---- mail.txt: the held mail, kept across restarts ------------------------------------------
 * One mail a line, oldest first, tab-separated: recipient's user number, sender's user number,
 * sender's online id, sent (ms since 1970), the mail's bytes in hex. Written whole to mail.txt.new,
 * then renamed over mail.txt; a broken line is skipped when reading. No mail held: no file. */

static void mail_path(const p2s_server *s, char *out, size_t cap) {
    snprintf(out, cap, "%s/mail.txt", s->cfg.data_dir[0] ? s->cfg.data_dir : ".");
}

static void save(p2s_server *s) {
    char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
    mail_path(s, path, sizeof path);
    s->mail_dirty = 0;
    if (!s->mail_held) {   /* every mail delivered: the file goes */
        if (remove(path) != 0 && errno != ENOENT) slog(s, 1, "held mail: cannot remove %s (%s)", path, strerror(errno));
        return;
    }
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { admin_make_data_dir(s); f = fopen(tmp, "wb"); }
    if (!f) { slog(s, 1, "held mail: cannot write %s (%s)", tmp, strerror(errno)); return; }
    fprintf(f, "# InfinityPlus1 server: Simple Mail held for players who are not online (docs/server-admin.md).\n"
               "# The server rewrites this file. One mail a line, tab-separated: to (user number), from (user\n"
               "# number), from (online id), sent (ms since 1970), the mail's bytes in hex.\n");
    static const char HEX[] = "0123456789abcdef";
    for (const held_mail *m = s->mail_held; m; m = m->next) {
        char hex[2 * PO_MAIL_MAX + 1];
        for (int i = 0; i < m->len; i++) { hex[2 * i] = HEX[m->data[i] >> 4]; hex[2 * i + 1] = HEX[m->data[i] & 15]; }
        hex[2 * m->len] = '\0';
        fprintf(f, "%u\t%u\t%s\t%llu\t%s\n", m->to, m->from, m->from_id[0] ? m->from_id : "-", (unsigned long long)m->sent_ms, hex);
    }
    const int bad = ferror(f);
    if (fclose(f) != 0 || bad) { slog(s, 1, "held mail: cannot write %s", tmp); remove(tmp); return; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        slog(s, 1, "held mail: cannot replace %s (error %lu)", path, (unsigned long)GetLastError());
        remove(tmp);
    }
#else
    if (rename(tmp, path) != 0) { slog(s, 1, "held mail: cannot replace %s (%s)", path, strerror(errno)); remove(tmp); }
#endif
}

static int unhex_mail(const char *h, uint8_t *out, size_t cap) {
    size_t n = strlen(h);
    while (n && (h[n - 1] == '\n' || h[n - 1] == '\r')) n--;
    if (!n || n % 2 || n / 2 > cap) return -1;
    for (size_t i = 0; i < n; i++) {
        const char c = h[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return -1;
        if (i % 2) out[i / 2] |= (uint8_t)v; else out[i / 2] = (uint8_t)(v << 4);
    }
    return (int)(n / 2);
}

void mail_init(p2s_server *s) {
    char path[P2S_PATH_MAX + 32];
    mail_path(s, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    static char line[2 * PO_MAIL_MAX + 128];
    int n = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        char *fld[5];
        int k = 0;
        for (char *p = line; k < 5; k++) {
            fld[k] = p;
            char *t = k < 4 ? strchr(p, '\t') : NULL;
            if (k < 4 && !t) break;
            if (t) { *t = '\0'; p = t + 1; }
        }
        uint8_t data[PO_MAIL_MAX];
        char *end;
        const unsigned long to = k == 5 ? strtoul(fld[0], &end, 10) : 0;
        const unsigned long from = k == 5 ? strtoul(fld[1], &end, 10) : 0;
        const unsigned long long sent = k == 5 ? strtoull(fld[3], &end, 10) : 0;
        const int len = k == 5 ? unhex_mail(fld[4], data, sizeof data) : -1;
        if (k != 5 || !to || to > 0x7FFFFFFFul || from > 0x7FFFFFFFul || strlen(fld[2]) > PO_NAME_MAX || len <= 0) { bad++; continue; }
        hold(s, (uint32_t)to, (uint32_t)from, strcmp(fld[2], "-") ? fld[2] : "", sent, data, (size_t)len);
        n++;
    }
    fclose(f);
    s->mail_dirty = 0;   /* as read: nothing to write back (unless lines were dropped, below) */
    if (bad) { slog(s, 1, "held mail: %d broken line(s) in %s skipped", bad, path); changed(s); }
    if (n) slog(s, 1, "held mail: %d mail(s) for players not online, from %s", n, path);
}

void mail_housekeeping(p2s_server *s, uint64_t now) {
    if (s->mail_dirty && now >= s->mail_save_due) save(s);
}

/* MAIL_SEND: req (0: no RESULT), u8 n (1-3) x u32 user number, blob mail (<= PO_MAIL_MAX). */
void mail_handle(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t n = po_r_u8(r);
    uint32_t to[PO_MAIL_TO_MAX];
    for (uint32_t i = 0; i < n && i < PO_MAIL_TO_MAX; i++) to[i] = po_r_u32(r);
    uint8_t data[PO_MAIL_MAX];
    const size_t len = po_r_blob(r, data, sizeof data);
    if (!po_r_done(r) || n < 1 || n > PO_MAIL_TO_MAX || !len) {
        s->st.dropped_bad++;
        if (req) send_result(s, x, req, PO_MAIL_SEND, PO_E_BAD_REQUEST);
        return;
    }
    if (admin_muted(s, x)) {   /* a muted player's mail goes nowhere, quietly (docs/server-admin.md "Mutes") */
        s->st.mute_dropped++;
        slog(s, 2, "%s: mail dropped (muted)", who(x));
        if (req) send_result(s, x, req, PO_MAIL_SEND, PO_OK);
        return;
    }
    const uint64_t now = p2s_now_ms();
    if (now - x->mail_window_ms >= 60000u) { x->mail_window_ms = now; x->mail_sent = 0; }
    if (x->mail_sent >= P2S_MAIL_PER_MINUTE) {
        s->st.mail_dropped++;
        slog(s, 1, "%s: mail refused (more than %d a minute)", who(x), P2S_MAIL_PER_MINUTE);
        if (req) send_result(s, x, req, PO_MAIL_SEND, PO_E_TOO_MANY);
        return;
    }
    x->mail_sent++;
    for (uint32_t i = 0; i < n; i++) {
        if (!to[i]) continue;
        int dup = 0;
        for (uint32_t j = 0; j < i; j++) dup |= to[j] == to[i];
        if (dup) continue;
        session *t = (session *)idx_get(&s->by_user, to[i]);
        s->st.mail_sent++;
        if (t && t->state == S_READY) {
            send_mail(s, t, x->user, x->online_id, now, data, len);
            slog(s, 2, "mail: %s -> %s (%u bytes)", who(x), who(t), (unsigned)len);
        } else {
            hold(s, to[i], x->user, x->online_id, now, data, len);
            slog(s, 2, "mail: %s -> user %u, not online: held (%u bytes)", who(x), to[i], (unsigned)len);
        }
    }
    if (req) send_result(s, x, req, PO_MAIL_SEND, PO_OK);
}

/* A player past the handshake: the mail held for them, oldest first. */
void mail_welcome(p2s_server *s, session *x) {
    held_mail *prev = NULL, *m = s->mail_held;
    int n = 0;
    while (m) {
        held_mail *next = m->next;
        if (m->to == x->user) {
            send_mail(s, x, m->from, m->from_id, m->sent_ms, m->data, m->len);
            if (prev) prev->next = next;
            else s->mail_held = next;
            if (s->mail_tail == m) s->mail_tail = prev;
            free(m);
            s->nmail_held--;
            n++;
        } else prev = m;
        m = next;
    }
    if (n) changed(s);
    if (n) slog(s, 1, "%s: %d held mail(s) delivered", who(x), n);
}

void mail_free(p2s_server *s) {
    if (s->mail_dirty) save(s);
    while (s->mail_held) {
        held_mail *m = s->mail_held;
        s->mail_held = m->next;
        free(m);
    }
    s->mail_tail = NULL;
    s->nmail_held = 0;
}

/* ---- Partner cards (docs/protocol.md 4.9) -------------------------------------------------
 * The game hands a partner card over in the lobby through its server: the sender uploads its card
 * and a comment, tells the recipient by a room message, and the recipient asks the server for the
 * sender's card. The client answers that question on the spot, so the card must be there first:
 * the sender's CARD_SET goes to everyone else in the sender's room, ahead of the game's room
 * message on the same ordered channel. Nothing is kept on the server. */

/* CARD_SET: blob card (1-PO_CARD_MAX), blob comment (<= PO_CARD_NOTE_MAX). No answer. */
void card_handle(p2s_server *s, session *x, po_r *r) {
    uint8_t card[PO_CARD_MAX], note[PO_CARD_NOTE_MAX];
    const size_t clen = po_r_blob(r, card, sizeof card);
    const size_t nlen = po_r_blob(r, note, sizeof note);
    if (!po_r_done(r) || !clen) { s->st.dropped_bad++; return; }
    room *rm = x->room;
    if (!rm) { s->st.dropped_scope++; return; }
    const uint64_t now = p2s_now_ms();
    if (now - x->card_window_ms >= 60000u) { x->card_window_ms = now; x->cards_sent = 0; }
    if (x->cards_sent >= P2S_CARDS_PER_MINUTE) { s->st.mail_dropped++; return; }
    x->cards_sent++;
    session *dst[PO_MEMBERS_MAX];
    int n = 0;
    for (int i = 0; i < rm->max; i++)
        if (rm->m[i].s && rm->m[i].s != x) dst[n++] = rm->m[i].s;
    if (!n) return;
    uint8_t b[PO_CARD_MAX + PO_CARD_NOTE_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_EV_CARD);
    po_w_u32(&w, x->user);
    po_w_blob(&w, card, clen);
    po_w_blob(&w, note, nlen);
    if (w.err) return;
    send_many(s, dst, n, PO_CH_CONTROL, b, w.len);
    slog(s, 2, "card: %s -> %d player(s) in room %u (%u + %u bytes)", who(x), n, rm->id, (unsigned)clen, (unsigned)nlen);
}
