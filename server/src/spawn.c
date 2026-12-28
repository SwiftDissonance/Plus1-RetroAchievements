/* The item spawner (docs/protocol.md 4.12; docs/server-admin.md
 * "Dropping an item"): an admin drops an item at a player's feet. The player's game makes it with
 * the game's own drop code (port/host/online/online_drops.c) and answers DROP_RESULT; the answer
 * goes to the log, the audit log, the window (an admin event) and, for a chat command, back to
 * the admin's screen.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DROP_WAIT_MS 10000u   /* no answer by then: "no answer from the game" */

int p2s_item_code_parse(const char *text, uint32_t *code) {
    if (!text) return -1;
    while (*text == ' ') text++;
    if (text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) text += 2;
    size_t n = 0;
    uint32_t v = 0;
    for (; isxdigit((unsigned char)text[n]); n++) {
        const char c = text[n];
        v = v << 4 | (uint32_t)(c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10);
    }
    if (n != 8 || (text[n] && text[n] != ' ')) return -1;
    *code = v;
    return 0;
}

void p2s_item_code_text(uint32_t code, char out[9]) { snprintf(out, 9, "%08X", code); }

/* ---- The item names: items.txt in the data folder (infinityplus1-gamedata items). A line:
 * code TAB category TAB name [TAB visiphone]; # comments. A bad line is skipped; no file: codes. */

void spawn_free(p2s_server *s) {
    free(s->items);
    s->items = NULL;
    s->nitems = 0;
}

static int by_code(const void *a, const void *b) {
    const uint32_t x = ((const struct p2s_item_row *)a)->code, y = ((const struct p2s_item_row *)b)->code;
    return x < y ? -1 : x > y;
}

void spawn_load_items(p2s_server *s) {
    char path[P2S_PATH_MAX + 32];
    snprintf(path, sizeof path, "%s/items.txt", s->cfg.data_dir[0] ? s->cfg.data_dir : ".");
    FILE *f = fopen(path, "rb");
    spawn_free(s);
    if (!f) return;
    int cap = 0, bad = 0;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '#' || line[0] == '\r' || line[0] == '\n') continue;
        char *tab1 = strchr(line, '\t'), *tab2 = tab1 ? strchr(tab1 + 1, '\t') : NULL;
        uint32_t code;
        if (!tab1 || !tab2 || (*tab1 = 0, p2s_item_code_parse(line, &code) != 0)) { bad++; continue; }
        *tab2 = 0;
        char *name = tab2 + 1, *tab3 = strchr(name, '\t');
        int visi = 0;
        if (tab3) { *tab3 = 0; visi = !strncmp(tab3 + 1, "visiphone", 9); }
        for (char *e = name + strlen(name); e > name && (e[-1] == '\r' || e[-1] == '\n'); ) *--e = 0;
        if (!name[0]) { bad++; continue; }
        if (s->nitems == cap) {
            cap = cap ? cap * 2 : 1024;
            struct p2s_item_row *n = realloc(s->items, (size_t)cap * sizeof *n);
            if (!n) break;
            s->items = n;
        }
        struct p2s_item_row *r = &s->items[s->nitems++];
        r->code = code;
        r->visiphone = (uint8_t)visi;
        snprintf(r->category, sizeof r->category, "%s", tab1 + 1);
        snprintf(r->name, sizeof r->name, "%s", name);
    }
    fclose(f);
    if (s->nitems) qsort(s->items, (size_t)s->nitems, sizeof *s->items, by_code);
    slog(s, bad ? 1 : 0, "items.txt: %d item names%s", s->nitems, bad ? " (some lines could not be read: skipped)" : "");
}

const char *p2s_item_name(p2s_server *s, uint32_t code) {
    if (!s || !s->nitems) return NULL;
    struct p2s_item_row key;
    key.code = code;
    const struct p2s_item_row *r = bsearch(&key, s->items, (size_t)s->nitems, sizeof *s->items, by_code);
    if (!r && (code >> 24) != 1) {   /* not a weapon: the last byte is no part of the name */
        for (int i = 0; i < s->nitems; i++) if ((s->items[i].code & 0xFFFFFF00u) == (code & 0xFFFFFF00u)) return s->items[i].name;
    }
    return r ? r->name : NULL;
}

static int has_text(const char *hay, const char *needle) {
    const size_t n = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0;
        while (k < n && p[k] && tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) k++;
        if (k == n) return 1;
    }
    return !n;
}

int p2s_items(p2s_server *s, const char *filter, p2s_item *out, int max) {
    int n = 0;
    for (int i = 0; s && i < s->nitems; i++) {
        const struct p2s_item_row *r = &s->items[i];
        char code[9];
        p2s_item_code_text(r->code, code);
        if (filter && filter[0] && !has_text(r->name, filter) && !has_text(r->category, filter) && !has_text(code, filter) &&
            !(r->visiphone && has_text("visiphone", filter)))
            continue;
        if (out && n < max) {
            out[n].code = r->code;
            out[n].visiphone = r->visiphone;
            snprintf(out[n].category, sizeof out[n].category, "%s", r->category);
            snprintf(out[n].name, sizeof out[n].name, "%s", r->name);
        }
        n++;
    }
    return n;
}

/* "ITEM (Name)" or "ITEM" */
static void item_text(p2s_server *s, uint32_t code, char *out, size_t cap) {
    const char *nm = p2s_item_name(s, code);
    snprintf(out, cap, nm ? "%08X (%s)" : "%08X", code, nm ? nm : "");
}

int spawn_items_command(p2s_server *s, int brief, const char *rest, char *out, size_t cap) {
    if (!s->nitems) {
        snprintf(out, cap, "No item names: items.txt is not in the data folder (infinityplus1-gamedata items <disc.iso> items.txt; docs/server-admin.md).");
        return 1;
    }
    if (!rest[0]) { snprintf(out, cap, "/items <search>: a name, a category or a code (%d items)", s->nitems); return 1; }
    const int total = p2s_items(s, rest, NULL, 0), show = brief ? 6 : 50;
    p2s_item *it = malloc((size_t)(total < show ? (total ? total : 1) : show) * sizeof *it);
    if (!it) return 1;
    p2s_items(s, rest, it, show);
    size_t o = (size_t)snprintf(out, cap, "%d item%s match \"%s\"%s", total, total == 1 ? "" : "s", rest, total ? ":" : ".");
    for (int i = 0; i < total && i < show && o < cap; i++)
        o += (size_t)snprintf(out + o, cap - o, brief ? " %08X %s;" : "\n  %08X  %-12s %s%s", it[i].code, brief ? it[i].name : it[i].category,
                              brief ? "" : it[i].name, brief ? "" : (it[i].visiphone ? "  (Visiphone)" : ""));
    if (total > show && o < cap) snprintf(out + o, cap - o, brief ? " ..." : "\n  ... %d more: search for more of the name", total - show);
    free(it);
    return 0;
}

static int strcasecmp_ascii(const char *a, const char *b) {
    for (; *a && *b; a++, b++)
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 1;
    return *a != *b;
}

static int has_text(const char *hay, const char *needle);

static session *by_sid(p2s_server *s, uint32_t sid) {
    for (int i = 0; i < s->nsessions; i++)
        if (s->sessions[i].state == S_READY && s->sessions[i].sid == sid) return &s->sessions[i];
    return NULL;
}

/* A line for the admin who typed the command in the game (COMMAND_REPLY with req 0). */
static void tell_admin(p2s_server *s, uint32_t sid, int ok, const char *text) {
    session *a = sid ? by_sid(s, sid) : NULL;
    if (!a) return;
    uint8_t b[PO_TEXT_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_COMMAND_REPLY);
    po_w_u32(&w, 0);
    po_w_u8(&w, ok ? 1 : 0);
    po_w_str(&w, text, PO_TEXT_MAX);
    send_w(s, a, PO_CH_CONTROL, &w);
}

static void finish(p2s_server *s, struct pending_drop *p, int ok, const char *why) {
    char item[64], line[300], target[96];
    item_text(s, p->code, item, sizeof item);
    snprintf(target, sizeof target, "%s, item %s", p->player, item);
    if (ok) snprintf(line, sizeof line, "Dropped item %s at %s's feet.", item, p->player);
    else snprintf(line, sizeof line, "Not dropped (item %s, %s): %s", item, p->player, why);
    slog(s, 0, "drop: %s", line);
    admin_audit(s, p->by, "drop", target, ok, ok ? "dropped" : why);
    tell_admin(s, p->admin_sid, ok, line);
    p->req = 0;
}

int p2s_drop(p2s_server *s, const char *by, uint32_t session_id, uint32_t code, char *out, size_t cap) {
    char item[64], target[96];
    item_text(s, code, item, sizeof item);
    session *x = by_sid(s, session_id);
    if (!x) {
        snprintf(target, sizeof target, "session %u, item %s", session_id, item);
        if (out && cap) snprintf(out, cap, "Player not found (session %u): /players lists them.", session_id);
        admin_audit(s, by, "drop", target, 0, "player not found");
        return -1;
    }
    snprintf(target, sizeof target, "%s, item %s", x->online_id, item);
    if (!x->room || x->room->cls != PO_CLASS_PARTY) {
        if (out && cap) snprintf(out, cap, "Not dropped: %s is not in a field (only in a party's mission).", x->online_id);
        admin_audit(s, by, "drop", target, 0, "not in a field");
        return -1;
    }
    struct pending_drop *p = NULL;
    for (int i = 0; i < P2S_DROPS_PENDING; i++) if (!s->drops[i].req) { p = &s->drops[i]; break; }
    if (!p) {
        if (out && cap) snprintf(out, cap, "Not dropped: %d drops are already waiting for an answer.", P2S_DROPS_PENDING);
        admin_audit(s, by, "drop", target, 0, "busy");
        return -1;
    }
    if (!++s->next_drop) s->next_drop = 1;
    p->req = s->next_drop;
    p->sid = x->sid;
    p->code = code;
    p->sent_ms = p2s_now_ms();
    p->admin_sid = s->cmd_sid;
    snprintf(p->by, sizeof p->by, "%s", by ? by : "?");
    snprintf(p->player, sizeof p->player, "%s", x->online_id);
    uint8_t b[32];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_DROP);
    po_w_u32(&w, p->req);
    po_w_u8(&w, 0);                       /* flags: none yet */
    po_w_u32(&w, code);
    if (w.err || send_w(s, x, PO_CH_CONTROL, &w) != 0) {
        p->req = 0;
        if (out && cap) snprintf(out, cap, "Not dropped: %s could not be reached.", x->online_id);
        admin_audit(s, by, "drop", target, 0, "could not be reached");
        return -1;
    }
    slog(s, 0, "drop: item %s asked of %s by %s", item, who(x), by ? by : "?");
    if (out && cap) snprintf(out, cap, "Asked %s's game to drop item %s; its answer follows.", x->online_id, item);
    return 0;
}

static const char *result_text(int code) {
    switch (code) {
    case PO_DROP_DONE: return "dropped";
    case PO_DROP_NOT_FIELD: return "not in a field";
    case PO_DROP_BAD_ITEM: return "no such item";
    case PO_DROP_FAILED: return "the game made no item";
    default: return "refused by the game";
    }
}

void spawn_result(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const int code = po_r_u8(r);
    char detail[PO_TEXT_MAX + 1];
    po_r_str(r, detail, PO_TEXT_MAX);
    if (r->err) { s->st.dropped_bad++; return; }
    for (int i = 0; i < P2S_DROPS_PENDING; i++) {
        struct pending_drop *p = &s->drops[i];
        if (!p->req || p->req != req || p->sid != x->sid) continue;
        char why[PO_TEXT_MAX + 40];
        snprintf(why, sizeof why, "%s%s%s", result_text(code), detail[0] ? ": " : "", detail);
        finish(s, p, code == PO_DROP_DONE, why);
        return;
    }
    slog(s, 2, "drop: an answer from %s for no drop asked (%u)", who(x), req);
}

void spawn_housekeeping(p2s_server *s, uint64_t now) {
    for (int i = 0; i < P2S_DROPS_PENDING; i++) {
        struct pending_drop *p = &s->drops[i];
        if (!p->req) continue;
        if (!by_sid(s, p->sid)) finish(s, p, 0, "the player left");
        else if (now - p->sent_ms > DROP_WAIT_MS) finish(s, p, 0, "no answer from the game (an older client?)");
    }
}

/* /drop <session|name> <item code or name> */
int spawn_command(p2s_server *s, const char *by, session *target, const char *code_text, char *out, size_t cap) {
    uint32_t code;
    if (p2s_item_code_parse(code_text, &code) != 0) {
        /* a name: the one item whose name is exactly it, else the one that contains it */
        int exact = -1, part = -1, nparts = 0;
        for (int i = 0; i < s->nitems; i++) {
            if (!strcasecmp_ascii(s->items[i].name, code_text)) { exact = i; break; }
            if (has_text(s->items[i].name, code_text)) { part = i; nparts++; }
        }
        if (exact < 0 && nparts == 1) exact = part;
        if (exact < 0) {
            if (out && cap) {
                if (!s->nitems) snprintf(out, cap, "\"%s\" is not an item code (8 hex digits); names need items.txt (/items).", code_text);
                else if (nparts > 1) snprintf(out, cap, "%d items match \"%s\": /items %s lists them; use the code.", nparts, code_text, code_text);
                else snprintf(out, cap, "No item \"%s\" (/items searches names).", code_text);
            }
            return 1;
        }
        code = s->items[exact].code;
    }
    if (!target) { if (out && cap) snprintf(out, cap, "/drop <session or name> <item code>: /players lists them"); return 1; }
    return p2s_drop(s, by, target->sid, code, out, cap) ? 1 : 0;
}
