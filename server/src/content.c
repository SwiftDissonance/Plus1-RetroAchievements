/* What the server shows players: the Terms of Use and Notices texts, and the lobby screens'
 * picture (screens.c). Files are checked every second; a change reaches every player at once.
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define TEXT_MAX 16384u

static int file_stat(const char *path, long long *mtime, long long *size) {
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(path, &st) != 0) return -1;
#else
    struct stat st;
    if (stat(path, &st) != 0) return -1;
#endif
    *mtime = (long long)st.st_mtime;
    *size = (long long)st.st_size;
    return 0;
}

/* Cut UTF-8 text at `max` bytes, on a character boundary. */
static uint32_t utf8_cut(const uint8_t *p, uint32_t n, uint32_t max) {
    if (n <= max) return n;
    n = max;
    while (n > 0 && (p[n] & 0xC0) == 0x80) n--;
    return n;
}

static void set_item(content_item *it, const uint8_t *data, uint32_t len) {
    free(it->data);
    it->data = (uint8_t *)malloc(len ? len : 1);
    it->len = it->data ? len : 0;
    if (it->data && len) memcpy(it->data, data, len);
    it->version = po_fnv1a32(it->data, it->len) | 1u;
}

static int load_text(p2s_server *s, content_item *it, const char *file, const char *fallback, int force) {
    char path[P2S_PATH_MAX + 32];
    snprintf(path, sizeof path, "%s/%s", s->cfg.data_dir, file);
    long long mtime = 0, size = 0;
    const int present = file_stat(path, &mtime, &size) == 0;
    if (!force && present == it->present && mtime == it->mtime && size == it->size && it->data) return 0;
    it->present = present;
    it->mtime = mtime;
    it->size = size;
    const uint32_t before = it->version;
    if (!present) {
        set_item(it, (const uint8_t *)fallback, (uint32_t)strlen(fallback));
    } else {
        FILE *f = fopen(path, "rb");
        uint8_t *buf = (uint8_t *)malloc(TEXT_MAX + 4);
        size_t n = 0;
        if (f && buf) n = fread(buf, 1, TEXT_MAX + 4, f);
        if (f) fclose(f);
        if (!buf) return 0;
        uint32_t off = n >= 3 && buf[0] == 0xEF && buf[1] == 0xBB && buf[2] == 0xBF ? 3 : 0;
        uint32_t len = (uint32_t)n - off;
        if (len > TEXT_MAX) {
            slog(s, 1, "%s is longer than %u bytes: the rest is cut", path, TEXT_MAX);
            len = utf8_cut(buf + off, len, TEXT_MAX);
        }
        set_item(it, buf + off, len);
        free(buf);
    }
    if (it->version != before) {
        slog(s, before ? 0 : 2, "%s %s (%u bytes)", file, !present ? "is missing: a default text is used" : before ? "changed" : "loaded", it->len);
        return 1;
    }
    return 0;
}

static void announce(p2s_server *s, int kind, uint32_t version) {
    uint8_t b[16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_CONTENT_CHANGED);
    po_w_u8(&w, (uint32_t)kind);
    po_w_u32(&w, version);
    for (int i = 0; i < s->nsessions; i++)
        if (s->sessions[i].state == S_READY) send_w(s, &s->sessions[i], PO_CH_CONTROL, &w);
    sevent(s, P2S_EV_CONTENT, NULL, 0, kind, kind == PO_CONTENT_TERMS ? "terms" : kind == PO_CONTENT_NOTICES ? "notices" : "screens");
}

void content_check(p2s_server *s, int force) {
    char terms[200], notices[200];
    snprintf(terms, sizeof terms, "Terms of Use\n\nWelcome to %s.\nPlay fair and be kind to other players.\n", s->cfg.server_name);
    snprintf(notices, sizeof notices, "Notices\n\nWelcome to %s.\n", s->cfg.server_name);
    if (load_text(s, &s->terms, "terms.txt", terms, force)) announce(s, PO_CONTENT_TERMS, s->terms.version);
    if (load_text(s, &s->notices, "notices.txt", notices, force)) announce(s, PO_CONTENT_NOTICES, s->notices.version);
    screens_check(s, force);
}

void screens_announce(p2s_server *s) { announce(s, PO_CONTENT_FRAME, s->screens.version); }

static void send_parts(p2s_server *s, session *x, uint32_t req, int kind, uint32_t id, const content_item *it) {
    uint32_t off = 0;
    do {
        const uint32_t n = it->len - off < PO_CONTENT_PART ? it->len - off : PO_CONTENT_PART;
        po_w w;
        po_w_init(&w, s->buf, sizeof s->buf);
        po_w_u8(&w, PO_CONTENT_PART_M);
        po_w_u32(&w, req);
        po_w_u8(&w, (uint32_t)kind);
        po_w_u32(&w, id);
        po_w_u32(&w, it->version);
        po_w_u32(&w, it->len);
        po_w_u32(&w, off);
        po_w_blob(&w, it->data ? it->data + off : NULL, n);
        if (send_w(s, x, PO_CH_BULK, &w) != 0) return;
        off += n;
    } while (off < it->len);
}

void content_handle(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    const uint32_t kind = po_r_u8(r);
    const uint32_t id = po_r_u32(r);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    if (kind == PO_CONTENT_TERMS) send_parts(s, x, req, (int)kind, id, &s->terms);
    else if (kind == PO_CONTENT_NOTICES) send_parts(s, x, req, (int)kind, id, &s->notices);
    else if (kind == PO_CONTENT_SCREENS) {
        /* The list (rotation, more frames) is for later: empty. */
        static const content_item none = { NULL, 0, 1, 0, 0, 0 };
        send_parts(s, x, req, (int)kind, id, &none);
    } else if (kind == PO_CONTENT_FRAME && id == 0) {
        /* The lobby screens' picture: a GIM, or empty (no pictures: the game's own board). */
        send_parts(s, x, req, (int)kind, id, &s->screens);
    } else send_result(s, x, req, PO_CONTENT_GET, PO_E_NOT_FOUND);
}

void content_free(p2s_server *s) {
    free(s->terms.data);
    free(s->notices.data);
    free(s->screens.data);
    s->terms.data = s->notices.data = s->screens.data = NULL;
    s->screens.len = 0;
    s->screens_loaded = 0;
}
