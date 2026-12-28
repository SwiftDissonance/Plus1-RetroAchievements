/* Plus1_online.ini (oc_client.h): reading it, writing it, and a profile's first one.
 * MIT License (see LICENSE at the repository root). */
#include "oc_client.h"
#include "../private_file.h"

#include <stdio.h>
#include <string.h>

static int hexv(int c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

int oc_ini_read(const char *path, oc_ini *o) {
    memset(o, 0, sizeof *o);
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    char line[700];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '#' || !strchr(line, '=')) continue;
        char *v = strchr(line, '=');
        *v++ = '\0';
        if (!strcmp(line, "server")) snprintf(o->server, sizeof o->server, "%.*s", (int)sizeof o->server - 1, v);
        else if (!strcmp(line, "saved_server") && v[0]) {
            for (int i = 0; i < OC_SAVED_SERVERS; i++)
                if (!o->saved[i].addr[0]) { oc_saved_parse(v, &o->saved[i]); break; }
        }
        else if (!strcmp(line, "name") && v[0]) snprintf(o->name, sizeof o->name, "%.*s", (int)sizeof o->name - 1, v);
        else if (!strcmp(line, "install_id") && strlen(v) == 2 * sizeof o->install) {
            int ok = 1;
            for (size_t i = 0; i < sizeof o->install && ok; i++) {
                const int h = hexv(v[2 * i]), l = hexv(v[2 * i + 1]);
                if (h < 0 || l < 0) ok = 0;
                else o->install[i] = (uint8_t)(h << 4 | l);
            }
            o->have_install = ok;
        }
    }
    fclose(f);
    return 0;
}

int oc_ini_write(const char *path, const oc_ini *o) {
    FILE *f = private_fopen_write(path);   /* it holds passwords: only its owner reads it (Linux) */
    if (!f) return -1;
    fprintf(f, "# PSP2i online (Internet Multi Mode, and Multi Mode through a server)\n");
    fprintf(f, "# server: the address and UDP port of the server to play on, or auto: find a LAN party server on\n"
               "#   this network (auto:<port> for a discovery port other than 29000)\n");
    if (o->server[0]) fprintf(f, "server=%s\n", o->server);
    fprintf(f, "# saved_server: servers used before (SETTINGS > NETWORK picks from them), newest first:\n"
               "#   address|name|account|password (the account's password, kept here as hex: keep this file private)\n");
    for (int i = 0; i < OC_SAVED_SERVERS; i++)
        if (o->saved[i].addr[0]) { char line[600]; oc_saved_format(&o->saved[i], line, sizeof line); fprintf(f, "saved_server=%s\n", line); }
    fprintf(f, "# name: your online id on the server (3-16 of A-Z a-z 0-9 - _); players see your character's name\n");
    fprintf(f, "name=%s\n", o->name[0] ? o->name : "Player");
    fprintf(f, "# install_id: this PC's identity on servers (keep it; deleting it makes you a new player)\n");
    fprintf(f, "install_id=");
    for (size_t i = 0; i < sizeof o->install; i++) fprintf(f, "%02x", o->install[i]);
    fprintf(f, "\n");
    const int bad = ferror(f);
    return fclose(f) == 0 && !bad ? 0 : -1;
}

static int there(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fclose(f);
    return 1;
}

int oc_ini_seed(const char *profile, const char *game, int owner, const uint8_t new_install[16]) {
    char p[700];
    oc_ini o;
    snprintf(p, sizeof p, "%s/%s", profile, OC_INI);
    if (there(p)) return 0;
    snprintf(p, sizeof p, "%s/%s", game, OC_INI);
    if (oc_ini_read(p, &o) != 0) {   /* not started since the file was renamed: its old name, left as it is */
        snprintf(p, sizeof p, "%s/%s", game, OC_INI_OLD);
        if (oc_ini_read(p, &o) != 0) return 0;
    }
    if (!owner) {
        o.name[0] = '\0';
        for (int i = 0; i < OC_SAVED_SERVERS; i++) {
            memset(o.saved[i].account, 0, sizeof o.saved[i].account);
            memset(o.saved[i].password, 0, sizeof o.saved[i].password);
        }
    }
    if (!owner || !o.have_install) memcpy(o.install, new_install, sizeof o.install);
    snprintf(p, sizeof p, "%s/%s", profile, OC_INI);
    return oc_ini_write(p, &o) == 0 ? 1 : -1;
}
