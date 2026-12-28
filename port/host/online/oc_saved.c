/* A saved server's line in Plus1_online.ini (oc_client.h):
 *   saved_server=<address>|<name>|<account>|<password, as hex>
 * Older lines have only the first one or two fields. The password is kept (hex only so that any
 * character fits the line, not to hide it: the README says it is kept in this file).
 * MIT License (see LICENSE at the repository root). */
#include "oc_client.h"
#include "proto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int hexv(int c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* The next field (up to '|' or the end) into out; returns what follows it, or NULL at the end. */
static const char *field(const char *p, char *out, size_t cap) {
    size_t n = 0;
    for (; *p && *p != '|'; p++) if (n + 1 < cap) out[n++] = *p;
    if (cap) out[n] = '\0';
    return *p == '|' ? p + 1 : NULL;
}

void oc_saved_parse(const char *v, oc_saved_entry *e) {
    memset(e, 0, sizeof *e);
    const char *p = field(v ? v : "", e->addr, sizeof e->addr);
    if (p) p = field(p, e->name, sizeof e->name);
    if (p) p = field(p, e->account, sizeof e->account);
    if (p) {
        char hex[2 * OC_PASSWORD + 2];
        field(p, hex, sizeof hex);
        size_t n = 0;
        for (size_t i = 0; hex[i] && hex[i + 1] && n + 1 < sizeof e->password; i += 2) {
            const int h = hexv(hex[i]), l = hexv(hex[i + 1]);
            if (h < 0 || l < 0) { n = 0; break; }
            e->password[n++] = (char)(h << 4 | l);
        }
        e->password[n] = '\0';
    }
}

void oc_saved_format(const oc_saved_entry *e, char *out, size_t cap) {
    char hex[2 * OC_PASSWORD + 1] = "";
    for (size_t i = 0; e->password[i] && i < OC_PASSWORD - 1; i++) snprintf(hex + 2 * i, 3, "%02x", (unsigned char)e->password[i]);
    if (e->account[0] || e->password[0]) snprintf(out, cap, "%s|%s|%s|%s", e->addr, e->name, e->account, hex);
    else if (e->name[0]) snprintf(out, cap, "%s|%s", e->addr, e->name);
    else snprintf(out, cap, "%s", e->addr);
}

int oc_server_is_auto(const char *v, int *disc_port) {
    if (!v) return 0;
    while (*v == ' ') v++;
    static const char A[] = "auto";
    for (int i = 0; i < 4; i++) if ((v[i] | 0x20) != A[i]) return 0;
    v += 4;
    int port = PO_DISC_PORT;
    if (*v == ':') {
        char *end;
        const long p = strtol(v + 1, &end, 10);
        if (end == v + 1 || p < 1 || p > 65535) return 0;
        port = (int)p;
        v = end;
    }
    while (*v == ' ') v++;
    if (*v) return 0;   /* "autos.example.net" is an address */
    if (disc_port) *disc_port = port;
    return 1;
}

void oc_server_auto_text(int disc_port, char *out, size_t cap) {
    if (disc_port == PO_DISC_PORT || disc_port <= 0) snprintf(out, cap, "auto");
    else snprintf(out, cap, "auto:%d", disc_port);
}
