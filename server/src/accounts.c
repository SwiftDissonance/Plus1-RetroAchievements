/* Accounts (docs/server-admin.md "Accounts", docs/protocol.md 4.1 and 4.10): the accounts file,
 * the login and sign-up, the account operations, the operator's inbox (admin_inbox) and the
 * commands players with a role type in the game's chat.
 *
 * The password never reaches the server: the game derives keys from it with PBKDF2 (salt and
 * iterations from the server) and answers a fresh challenge (net/crypto.h). The server keeps
 * only the salt, the iterations and the stored key, which is not enough to log in.
 *
 * Files, in the data folder:
 *   accounts.txt   one account per line (tab-separated), rewritten whole on every change (and
 *                  within a minute of a login or logout, for the last-seen times);
 *   admin_inbox/   when the folder exists: *.cmd files of command lines from the operator's own
 *                  program, run as the operator; the answers go to <name>.out.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif

typedef struct account {
    char name[PO_ACCOUNT_MAX + 1];    /* as registered */
    char low[PO_ACCOUNT_MAX + 1];     /* lower case: the key */
    int role;
    uint64_t created_ms, seen_ms;
    char last_ip[48];
    uint32_t iter;
    uint8_t salt[PO_SALT], stored[PO_KEY];
    uint32_t online;                  /* its session while logged in, 0 not */
    int fails;                        /* wrong passwords in the window from fail_ms (not saved) */
    uint64_t fail_ms;
} account;

#define SAVE_DELAY_MS 60000u

static void say(char *out, size_t cap, const char *fmt, ...) {
    if (!out || !cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out, cap, fmt, ap);
    va_end(ap);
}

static void lower(const char *in, char *out, size_t cap) {
    size_t n = 0;
    for (; in && in[n] && n + 1 < cap; n++) out[n] = (char)tolower((unsigned char)in[n]);
    out[n] = '\0';
}

static uint64_t key_of(const char *low) { return po_fnv1a64(low, strlen(low)); }

static void data_path(const p2s_server *s, const char *file, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", s->cfg.data_dir[0] ? s->cfg.data_dir : ".", file);
}

const char *p2s_role_name(int role) {
    return role == P2S_ROLE_MODERATOR ? "moderator" : role == P2S_ROLE_ADMIN ? "admin" : role == P2S_ROLE_OPERATOR ? "operator" : "player";
}

int p2s_role_parse(const char *name) {
    char l[16];
    lower(name, l, sizeof l);
    /* the window's numbers too: 0 admin, 1 moderator, 2 player */
    if (!strcmp(l, "player") || !strcmp(l, "none") || !strcmp(l, "2")) return P2S_ROLE_PLAYER;
    if (!strcmp(l, "moderator") || !strcmp(l, "mod") || !strcmp(l, "1")) return P2S_ROLE_MODERATOR;
    if (!strcmp(l, "admin") || !strcmp(l, "administrator") || !strcmp(l, "0")) return P2S_ROLE_ADMIN;
    return -1;
}

/* ---- The table ---------------------------------------------------------------------------- */

static account *find(p2s_server *s, const char *name) {
    if (!name || !*name || !s->nacct) return NULL;
    char low[PO_ACCOUNT_MAX + 1];
    lower(name, low, sizeof low);
    uint32_t it = 0;
    for (account *a; (a = (account *)idx_next(&s->acct_by_name, key_of(low), &it)) != NULL;)
        if (!strcmp(a->low, low)) return a;
    return NULL;
}

int accounts_exists(p2s_server *s, const char *name) { return find(s, name) != NULL; }
int accounts_role(p2s_server *s, const char *name) { const account *a = find(s, name); return a ? a->role : P2S_ROLE_PLAYER; }

static int reindex(p2s_server *s, uint32_t want) {
    idx n;
    if (idx_init(&n, want)) return -1;
    for (int i = 0; i < s->nacct; i++) idx_put(&n, key_of(s->acct[i]->low), s->acct[i]);
    idx_free(&s->acct_by_name);
    s->acct_by_name = n;
    s->acct_idx_cap = want;
    return 0;
}

static account *add(p2s_server *s, const char *name) {
    if (s->nacct == s->acct_cap) {
        const int cap = s->acct_cap ? s->acct_cap * 2 : 256;
        account **n = (account **)realloc(s->acct, (size_t)cap * sizeof *n);
        if (!n) return NULL;
        s->acct = n;
        s->acct_cap = cap;
    }
    if ((uint32_t)s->nacct + 1 > s->acct_idx_cap && reindex(s, s->acct_idx_cap ? s->acct_idx_cap * 2 : 1024) != 0) return NULL;
    account *a = (account *)calloc(1, sizeof *a);
    if (!a) return NULL;
    snprintf(a->name, sizeof a->name, "%s", name);
    lower(name, a->low, sizeof a->low);
    if (idx_put(&s->acct_by_name, key_of(a->low), a) != 0) { free(a); return NULL; }
    s->acct[s->nacct++] = a;
    return a;
}

static void del(p2s_server *s, account *a) {
    idx_del(&s->acct_by_name, key_of(a->low), a);
    for (int i = 0; i < s->nacct; i++)
        if (s->acct[i] == a) { s->acct[i] = s->acct[--s->nacct]; break; }
    free(a);
}

static void hex(const uint8_t *p, size_t n, char *out) {
    for (size_t i = 0; i < n; i++) snprintf(out + 2 * i, 3, "%02x", p[i]);
}

static int unhex(const char *t, uint8_t *out, size_t n) {
    if (strlen(t) != 2 * n) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(t + 2 * i, "%2x", &v) != 1 || !isxdigit((unsigned char)t[2 * i]) || !isxdigit((unsigned char)t[2 * i + 1])) return -1;
        out[i] = (uint8_t)v;
    }
    return 0;
}

/* ---- accounts.txt ------------------------------------------------------------------------- */

static void save(p2s_server *s) {
    char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
    data_path(s, "accounts.txt", path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) { admin_make_data_dir(s); f = fopen(tmp, "wb"); }
    if (!f) { slog(s, 1, "the accounts cannot be saved to %s (%s)", path, strerror(errno)); return; }
    fprintf(f, "# InfinityPlus1 server accounts (docs/server-admin.md \"Accounts\"). Back this file up. The server\n"
               "# rewrites it: change accounts with the console, the window or the admin_inbox folder, not here.\n"
               "# One account per line, tab-separated: name, role, made (ms since 1970), last seen (ms, 0 never),\n"
               "# last address, login key (scram-sha256$iterations$salt$stored key: no password is kept)\n");
    for (int i = 0; i < s->nacct; i++) {
        const account *a = s->acct[i];
        char salt[2 * PO_SALT + 1], key[2 * PO_KEY + 1];
        hex(a->salt, PO_SALT, salt);
        hex(a->stored, PO_KEY, key);
        fprintf(f, "%s\t%s\t%llu\t%llu\t%s\tscram-sha256$%u$%s$%s\n", a->name, p2s_role_name(a->role),
                (unsigned long long)a->created_ms, (unsigned long long)a->seen_ms, a->last_ip[0] ? a->last_ip : "-", a->iter, salt, key);
    }
    const int bad = ferror(f);
    fclose(f);
    if (bad) { slog(s, 1, "the accounts could not be written to %s", tmp); remove(tmp); return; }
#ifdef _WIN32
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        slog(s, 1, "the accounts could not be saved to %s (error %lu)", path, (unsigned long)GetLastError());
        remove(tmp);
        return;
    }
#else
    if (rename(tmp, path) != 0) { slog(s, 1, "the accounts could not be saved to %s (%s)", path, strerror(errno)); remove(tmp); return; }
#endif
    s->acct_dirty = 0;
}

static void load(p2s_server *s) {
    char path[P2S_PATH_MAX + 32];
    data_path(s, "accounts.txt", path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[600];
    int ln = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        ln++;
        char *l = line;
        if (ln == 1 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) l += 3;
        l[strcspn(l, "\r\n")] = '\0';
        if (!*l || *l == '#') continue;
        char *fl[6];
        int n = 0;
        fl[n++] = l;
        for (char *p = l; *p && n < 6; p++) if (*p == '\t') { *p = '\0'; fl[n++] = p + 1; }
        unsigned iter = 0;
        char salt[64] = "", key[128] = "";
        account tmp;
        memset(&tmp, 0, sizeof tmp);
        const int role = n >= 2 ? p2s_role_parse(fl[1]) : -1;
        if (n < 6 || !po_account_name_ok(fl[0]) || role < 0 || find(s, fl[0]) ||
            sscanf(fl[5], "scram-sha256$%u$%63[0-9a-fA-F]$%127[0-9a-fA-F]", &iter, salt, key) != 3 ||
            iter < PO_ITER_MIN || iter > PO_ITER_MAX || unhex(salt, tmp.salt, PO_SALT) || unhex(key, tmp.stored, PO_KEY)) {
            slog(s, 1, "%s line %d: not an account (skipped)", path, ln);
            bad++;
            continue;
        }
        account *a = add(s, fl[0]);
        if (!a) break;
        a->role = role;
        a->created_ms = strtoull(fl[2], NULL, 10);
        a->seen_ms = strtoull(fl[3], NULL, 10);
        snprintf(a->last_ip, sizeof a->last_ip, "%s", strcmp(fl[4], "-") ? fl[4] : "");
        a->iter = iter;
        memcpy(a->salt, tmp.salt, PO_SALT);
        memcpy(a->stored, tmp.stored, PO_KEY);
    }
    fclose(f);
    slog(s, 0, "accounts: %d from %s%s", s->nacct, path, bad ? " (some lines skipped)" : "");
}

int accounts_init(p2s_server *s) {
    if (reindex(s, 1024) != 0) return -1;
    load(s);
    return 0;
}

void accounts_free(p2s_server *s) {
    if (s->acct_dirty) save(s);
    for (int i = 0; i < s->nacct; i++) free(s->acct[i]);
    free(s->acct);
    s->acct = NULL;
    s->nacct = s->acct_cap = 0;
    idx_free(&s->acct_by_name);
    s->acct_idx_cap = 0;
}

/* ---- The handshake ------------------------------------------------------------------------- */

static void wait_text(uint64_t ms, char *out, size_t cap) { admin_span(ms, out, cap); }

int accounts_hello(p2s_server *s, session *x, const char *name, int *code, char *why, size_t cap) {
    const p2s_config *c = &s->cfg;
    x->account[0] = '\0';
    x->role = P2S_ROLE_PLAYER;
    x->chal_kind = 0;
    if (c->accounts == P2S_ACCOUNTS_OFF) return 0;
    if (!name || !*name) {
        if (c->accounts != P2S_ACCOUNTS_REQUIRED) return 0;
        *code = PO_E_NEED_ACCOUNT;
        say(why, cap, "This server needs an account: set your account name and password for it on Settings > NETWORK, then connect again.");
        return -1;
    }
    if (!po_account_name_ok(name)) {
        *code = PO_E_ACCOUNT_BAD;
        say(why, cap, "\"%s\" is not an account name: 3 to 16 letters, digits, - and _. Change it on Settings > NETWORK.", name);
        return -1;
    }
    if (admin_account_banned(s, name, why, cap)) { *code = PO_E_BANNED; return -1; }
    const uint32_t ip = session_ipv4(x);
    char t[40];
    uint64_t wait = guard_login_wait(s, ip, 0);
    if (wait) {
        wait_text(wait, t, sizeof t);
        *code = PO_E_LIMIT;
        s->st.login_limited++;
        say(why, cap, "Too many wrong passwords from your address: try again in %s.", t);
        return -1;
    }
    const uint64_t now = p2s_now_ms();
    account *a = find(s, name);
    if (a) {
        const uint64_t win = (uint64_t)c->login_wait_min * 60000u;
        if (c->login_fails_account && a->fails >= c->login_fails_account && now - a->fail_ms < win) {
            wait_text(win - (now - a->fail_ms), t, sizeof t);
            *code = PO_E_LIMIT;
            s->st.login_limited++;
            say(why, cap, "Too many wrong passwords for the account %s: try again in %s.", a->name, t);
            return -1;
        }
        x->chal_kind = 1;
        memcpy(x->chal_salt, a->salt, PO_SALT);
        x->chal_iter = a->iter;
        snprintf(x->account, sizeof x->account, "%s", a->name);
    } else {
        if (!c->signups) {
            *code = PO_E_SIGNUPS_OFF;
            say(why, cap, "There is no account \"%s\" on this server, and it takes no sign-ups: ask the server's owner for an account.", name);
            return -1;
        }
        wait = guard_login_wait(s, ip, 1);
        if (wait) {
            wait_text(wait, t, sizeof t);
            *code = PO_E_LIMIT;
            s->st.login_limited++;
            say(why, cap, "Too many new accounts from your address: try again in %s.", t);
            return -1;
        }
        x->chal_kind = 2;
        x->chal_iter = (uint32_t)c->login_iterations;
        if (po_random(x->chal_salt, PO_SALT) != 0) { *code = PO_E_BAD_HELLO; say(why, cap, "The server could not start a login."); return -1; }
        snprintf(x->account, sizeof x->account, "%s", name);
    }
    if (po_random(x->chal_nonce, PO_NONCE) != 0) { *code = PO_E_BAD_HELLO; say(why, cap, "The server could not start a login."); return -1; }
    uint8_t b[128];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_CHALLENGE);
    po_w_u8(&w, (uint32_t)x->chal_kind);
    po_w_str(&w, x->account, PO_ACCOUNT_MAX);
    po_w_bytes(&w, x->chal_salt, PO_SALT);
    po_w_u32(&w, x->chal_iter);
    po_w_bytes(&w, x->chal_nonce, PO_NONCE);
    send_w(s, x, PO_CH_CONTROL, &w);
    return 1;
}

static const char WRONG[] = "Wrong account name or password. (Signing up? That name is taken: pick another on Settings > NETWORK.)";

int accounts_auth(p2s_server *s, session *x, const uint8_t *data, size_t len, int *code, char *why, size_t cap) {
    po_r r;
    po_r_init(&r, data, len);
    po_r_u8(&r);
    const uint32_t kind = po_r_u8(&r);
    uint8_t cnonce[PO_NONCE], value[PO_KEY];
    po_r_bytes(&r, cnonce, PO_NONCE);
    po_r_bytes(&r, value, PO_KEY);
    const int kind_sent = x->chal_kind;
    x->chal_kind = 0;      /* one answer per challenge: a second AUTH is malformed */
    if (!po_r_done(&r) || !kind_sent || (int)kind != kind_sent) {
        *code = PO_E_BAD_HELLO;
        say(why, cap, "The login was not understood.");
        return -1;
    }
    const uint32_t ip = session_ipv4(x);
    const uint64_t now = p2s_now_ms();
    if (kind == 1) {
        account *a = find(s, x->account);
        if (!a || !po_login_check(a->stored, a->name, x->chal_nonce, cnonce, a->salt, a->iter, value)) {
            if (a) {
                if (!a->fails || now - a->fail_ms >= (uint64_t)s->cfg.login_wait_min * 60000u) { a->fails = 0; a->fail_ms = now; }
                a->fails++;
            }
            guard_login_count(s, ip, 0);
            s->st.login_fails++;
            slog(s, 0, "wrong password for the account %s from %u.%u.%u.%u", x->account, ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
            *code = PO_E_LOGIN;
            say(why, cap, "%s", WRONG);
            return -1;
        }
        a->fails = 0;
        snprintf(x->account, sizeof x->account, "%s", a->name);
        x->role = a->role;
    } else {
        if (find(s, x->account)) { *code = PO_E_LOGIN; say(why, cap, "%s", WRONG); return -1; }
        if (!s->cfg.signups) {
            *code = PO_E_SIGNUPS_OFF;
            say(why, cap, "This server takes no sign-ups: ask the server's owner for an account.");
            return -1;
        }
        account *a = add(s, x->account);
        if (!a) { *code = PO_E_BAD_HELLO; say(why, cap, "The server could not make the account."); return -1; }
        a->role = P2S_ROLE_PLAYER;
        a->created_ms = now;
        a->iter = x->chal_iter;
        memcpy(a->salt, x->chal_salt, PO_SALT);
        memcpy(a->stored, value, PO_KEY);
        save(s);
        guard_login_count(s, ip, 1);
        s->st.signups++;
        x->role = P2S_ROLE_PLAYER;
        char ipt[24];
        snprintf(ipt, sizeof ipt, "from %u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
        admin_audit(s, a->name, "sign-up", a->name, 1, ipt);
    }
    memset(x->chal_nonce, 0, sizeof x->chal_nonce);
    s->st.logins++;
    return 0;
}

void accounts_login_done(p2s_server *s, session *x) {
    account *a = find(s, x->account);
    if (!a) return;
    a->online = x->sid;
    a->seen_ms = p2s_now_ms();
    admin_ip_only(x, a->last_ip, sizeof a->last_ip);
    if (!s->acct_dirty) s->acct_save_due = a->seen_ms + SAVE_DELAY_MS;
    s->acct_dirty = 1;
}

void accounts_logout(p2s_server *s, session *x) {
    account *a = x->account[0] ? find(s, x->account) : NULL;
    if (!a || a->online != x->sid) return;
    a->online = 0;
    a->seen_ms = p2s_now_ms();
    if (!s->acct_dirty) s->acct_save_due = a->seen_ms + SAVE_DELAY_MS;
    s->acct_dirty = 1;
}

/* ---- Operations ---------------------------------------------------------------------------- */

static session *online_session(p2s_server *s, const account *a) {
    if (!a->online) return NULL;
    for (int i = 0; i < s->nsessions; i++)
        if (s->sessions[i].state == S_READY && s->sessions[i].sid == a->online) return &s->sessions[i];
    return NULL;
}

static int cmp_name(const void *x, const void *y) { return strcmp((*(account *const *)x)->low, (*(account *const *)y)->low); }

int p2s_accounts(p2s_server *s, const char *filter, p2s_account *out, int max) {
    char f[PO_ACCOUNT_MAX + 1];
    lower(filter ? filter : "", f, sizeof f);
    account **m = s->nacct ? (account **)malloc((size_t)s->nacct * sizeof *m) : NULL;
    int n = 0;
    for (int i = 0; i < s->nacct && m; i++) if (!f[0] || strstr(s->acct[i]->low, f)) m[n++] = s->acct[i];
    if (m) qsort(m, (size_t)n, sizeof *m, cmp_name);
    for (int i = 0; i < n && out && i < max; i++) {
        const account *a = m[i];
        p2s_account *o = &out[i];
        memset(o, 0, sizeof *o);
        snprintf(o->name, sizeof o->name, "%s", a->name);
        o->role = a->role;
        o->created_ms = a->created_ms;
        o->seen_ms = a->seen_ms;
        snprintf(o->last_ip, sizeof o->last_ip, "%s", a->last_ip);
        o->online = online_session(s, a) != NULL;
        o->session = o->online ? a->online : 0;
        admin_account_ban_of(s, a->low, &o->ban_id, &o->ban_expires_ms);
    }
    free(m);
    return n;
}

static int bad_name(p2s_server *s, const char *by, const char *action, const char *name, char *out, size_t cap) {
    say(out, cap, "\"%s\" is not an account name: 3 to 16 letters, digits, - and _.", name ? name : "");
    admin_audit(s, by, action, name ? name : "", 0, "not a valid name");
    return -1;
}

static account *must_find(p2s_server *s, const char *by, const char *action, const char *name, char *out, size_t cap) {
    account *a = find(s, name);
    if (!a) {
        say(out, cap, "There is no account \"%s\".", name ? name : "");
        admin_audit(s, by, action, name ? name : "", 0, "no such account");
    }
    return a;
}

static int set_password(p2s_server *s, account *a, const char *password) {
    if (po_random(a->salt, PO_SALT) != 0) return -1;
    a->iter = (uint32_t)s->cfg.login_iterations;
    uint8_t ck[PO_KEY];
    po_login_keys(password, a->salt, a->iter, ck, a->stored);
    memset(ck, 0, sizeof ck);
    return 0;
}

int p2s_account_create(p2s_server *s, const char *by, const char *name, const char *password, int role, char *out, size_t cap) {
    if (!po_account_name_ok(name)) return bad_name(s, by, "account made", name, out, cap);
    if (!po_password_ok(password)) {
        say(out, cap, "The password must be 6 to 63 characters (letters, digits, spaces and the usual symbols).");
        admin_audit(s, by, "account made", name, 0, "the password is not valid");
        return -1;
    }
    if (role < P2S_ROLE_PLAYER || role > P2S_ROLE_ADMIN) role = P2S_ROLE_PLAYER;
    if (find(s, name)) {
        say(out, cap, "The account \"%s\" exists already.", find(s, name)->name);
        admin_audit(s, by, "account made", name, 0, "the name is taken");
        return -1;
    }
    account *a = add(s, name);
    if (!a || set_password(s, a, password) != 0) {
        if (a) del(s, a);
        say(out, cap, "The account could not be made (out of memory, or no random bytes).");
        admin_audit(s, by, "account made", name, 0, "failed");
        return -1;
    }
    a->role = role;
    a->created_ms = p2s_now_ms();
    save(s);
    say(out, cap, "Account %s made (%s).", a->name, p2s_role_name(role));
    admin_audit(s, by, "account made", a->name, 1, p2s_role_name(role));
    return 0;
}

int p2s_account_remove(p2s_server *s, const char *by, const char *name, char *out, size_t cap) {
    account *a = must_find(s, by, "account removed", name, out, cap);
    if (!a) return -1;
    char n[PO_ACCOUNT_MAX + 1], low[PO_ACCOUNT_MAX + 1];
    snprintf(n, sizeof n, "%s", a->name);
    snprintf(low, sizeof low, "%s", a->low);
    session *x = online_session(s, a);
    a->online = 0;
    del(s, a);
    save(s);
    if (x) session_drop(s, x, PO_E_KICKED, "Your account was removed from this server.", PO_CAUSE_KICK, "account removed");
    admin_unban_account(s, by, low);
    say(out, cap, "Account %s removed%s.", n, x ? " (it was online: disconnected)" : "");
    admin_audit(s, by, "account removed", n, 1, x ? "was online" : "");
    return 0;
}

int p2s_account_password(p2s_server *s, const char *by, const char *name, const char *password, char *out, size_t cap) {
    account *a = must_find(s, by, "password reset", name, out, cap);
    if (!a) return -1;
    if (!po_password_ok(password)) {
        say(out, cap, "The password must be 6 to 63 characters (letters, digits, spaces and the usual symbols).");
        admin_audit(s, by, "password reset", a->name, 0, "the password is not valid");
        return -1;
    }
    if (set_password(s, a, password) != 0) {
        say(out, cap, "No random bytes for a new salt: not changed.");
        admin_audit(s, by, "password reset", a->name, 0, "failed");
        return -1;
    }
    a->fails = 0;
    save(s);
    say(out, cap, "The password of %s is changed (from its next login).", a->name);
    admin_audit(s, by, "password reset", a->name, 1, "");
    return 0;
}

int p2s_account_rename(p2s_server *s, const char *by, const char *name, const char *new_name, char *out, size_t cap) {
    account *a = must_find(s, by, "account renamed", name, out, cap);
    if (!a) return -1;
    if (!po_account_name_ok(new_name)) return bad_name(s, by, "account renamed", new_name, out, cap);
    const account *other = find(s, new_name);
    if (other && other != a) {
        say(out, cap, "The name %s is taken.", other->name);
        admin_audit(s, by, "account renamed", a->name, 0, "the new name is taken");
        return -1;
    }
    uint32_t ban;
    uint64_t ends;
    if (admin_account_ban_of(s, a->low, &ban, &ends)) {
        say(out, cap, "%s is banned (ban %u): lift the ban first, then rename it.", a->name, ban);
        admin_audit(s, by, "account renamed", a->name, 0, "banned");
        return -1;
    }
    char old[PO_ACCOUNT_MAX + 1];
    snprintf(old, sizeof old, "%s", a->name);
    session *x = online_session(s, a);
    idx_del(&s->acct_by_name, key_of(a->low), a);
    snprintf(a->name, sizeof a->name, "%s", new_name);
    lower(new_name, a->low, sizeof a->low);
    idx_put(&s->acct_by_name, key_of(a->low), a);
    a->online = 0;
    save(s);
    char text[120];
    snprintf(text, sizeof text, "Your account is now called %s: log in with that name.", a->name);
    if (x) session_drop(s, x, PO_E_KICKED, text, PO_CAUSE_KICK, "account renamed");
    say(out, cap, "Account %s is now %s%s.", old, a->name, x ? " (it was online: disconnected)" : "");
    admin_audit(s, by, "account renamed", old, 1, a->name);
    return 0;
}

int p2s_account_role(p2s_server *s, const char *by, const char *name, int role, char *out, size_t cap) {
    account *a = must_find(s, by, "role", name, out, cap);
    if (!a) return -1;
    if (role < P2S_ROLE_PLAYER || role > P2S_ROLE_ADMIN) {
        say(out, cap, "Roles: player, moderator, admin.");
        admin_audit(s, by, "role", a->name, 0, "not a role");
        return -1;
    }
    const int was = a->role;
    a->role = role;
    session *x = online_session(s, a);
    if (x) x->role = role;
    save(s);
    say(out, cap, "%s is a%s %s now (was %s).", a->name, role == P2S_ROLE_ADMIN ? "n" : "", p2s_role_name(role), p2s_role_name(was));
    char d[40];
    snprintf(d, sizeof d, "%s (was %s)", p2s_role_name(role), p2s_role_name(was));
    admin_audit(s, by, "role", a->name, 1, d);
    return 0;
}

int p2s_ban_account(p2s_server *s, const char *by, const char *name, uint32_t seconds, const char *reason, char *out, size_t cap) {
    return admin_ban_account(s, by, name, seconds, reason, out, cap);
}

void p2s_accounts_settings(p2s_server *s, p2s_account_settings *o) {
    o->mode = s->cfg.accounts;
    o->signups = s->cfg.signups;
    o->login_fails_ip = s->cfg.login_fails_ip;
    o->login_fails_account = s->cfg.login_fails_account;
    o->login_wait_min = s->cfg.login_wait_min;
    o->signups_per_hour = s->cfg.signups_per_hour;
}

static const char *mode_name(int m) { return m == P2S_ACCOUNTS_REQUIRED ? "required" : m == P2S_ACCOUNTS_OPTIONAL ? "optional" : "off"; }

static void settings_text(const p2s_config *c, char *t, size_t cap) {
    snprintf(t, cap, "accounts %s, sign-ups %s; wrong passwords: %d per address, %d per account, then a %d min wait; "
                     "sign-ups: %d per address an hour (0 = no limit)",
             mode_name(c->accounts), c->signups ? "on" : "off", c->login_fails_ip, c->login_fails_account, c->login_wait_min,
             c->signups_per_hour);
}

int p2s_accounts_configure(p2s_server *s, const char *by, const p2s_account_settings *in, char *out, size_t cap) {
    if (!in || in->mode < P2S_ACCOUNTS_OFF || in->mode > P2S_ACCOUNTS_REQUIRED) {
        say(out, cap, "Accounts: off, optional or required.");
        admin_audit(s, by, "accounts mode", "live", 0, "not a mode");
        return -1;
    }
    p2s_config c = s->cfg;
    c.accounts = in->mode;
    c.signups = in->signups ? 1 : 0;
    c.login_fails_ip = in->login_fails_ip;
    c.login_fails_account = in->login_fails_account;
    c.login_wait_min = in->login_wait_min;
    c.signups_per_hour = in->signups_per_hour;
    p2s_config_check(&c);
    s->cfg = c;
    char t[260];
    settings_text(&c, t, sizeof t);
    say(out, cap, "Live for the next logins: %s.", t);
    admin_audit(s, by, "accounts mode", "live", 1, t);
    return 0;
}

/* ---- /account ... --------------------------------------------------------------------------- */

static const char *word(const char *p, char *w, size_t cap) {
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while (*p && *p != ' ' && *p != '\t') { if (n + 1 < cap) w[n++] = *p; p++; }
    w[n] = '\0';
    if (*p) p++;           /* one separator: what follows is the rest, as typed (a password may start with a space) */
    return p;
}

static int is(const char *w, const char *name) {
    char l[24];
    lower(w, l, sizeof l);
    return !strcmp(l, name);
}

static void when(uint64_t ms, char *out, size_t cap) {
    if (!ms) { snprintf(out, cap, "never"); return; }
    const uint64_t now = p2s_now_ms();
    char t[32];
    admin_span(now > ms ? now - ms : 0, t, sizeof t);
    snprintf(out, cap, "%s ago", t);
}

/* Only the operator touches an admin's account, or makes admins; an admin manages players and
 * moderators. 0 allowed, else -1 with why. */
static int may_manage(p2s_server *s, int role, const char *name, const char *by, const char *action, char *out, size_t cap) {
    if (role >= P2S_ROLE_OPERATOR) return 0;
    if (role < P2S_ROLE_ADMIN || accounts_role(s, name) >= P2S_ROLE_ADMIN) {
        say(out, cap, "Not allowed: %s.", role < P2S_ROLE_ADMIN ? "accounts are an admin's work" : "only the server's operator manages admins");
        admin_audit(s, by, action, name, 0, "not allowed");
        return -1;
    }
    return 0;
}

static const char ACCOUNT_HELP[] =
    "Accounts (docs/server-admin.md):\n"
    "  /account list [search]                 the accounts, with role, last seen and bans\n"
    "  /account info <name>                   one account\n"
    "  /account create <name> <password>      make one (the password is the rest of the line)\n"
    "  /account password <name> <password>    give it a new password\n"
    "  /account rename <name> <new name>      a new name (disconnects it if online)\n"
    "  /account role <name> <role>             its role: 0 admin, 1 moderator, 2 player (or the word);\n"
    "                                         admins: the operator only\n"
    "  /account remove <name>                 remove it (and its bans)\n"
    "  /ban account <name> [time] [reason]    ban it on any PC; /unban <number> lifts it\n"
    "  /account settings                      the mode, sign-ups and limits\n"
    "  /account mode <off|optional|required>  live for the next logins (operator; not saved)\n"
    "  /account signups <on|off>              live for the next logins (operator; not saved)\n"
    "  /account limits <per address> <per account> <wait min> <sign-ups per hour>  wrong-password and sign-up limits (operator)";

int accounts_command(p2s_server *s, const char *by, int role, int brief, const char *args, char *out, size_t cap) {
    char sub[24], name[64];
    const char *rest = word(args, sub, sizeof sub);
    if (out && cap) out[0] = '\0';
    if (role < P2S_ROLE_ADMIN) { say(out, cap, "Not allowed: accounts are an admin's work."); return 1; }
    if (!sub[0] || is(sub, "list") || is(sub, "search")) {
        word(rest, name, sizeof name);
        const int show = brief ? 5 : 200;
        p2s_account *l = (p2s_account *)malloc((size_t)show * sizeof *l);
        const int n = l ? p2s_accounts(s, name, l, show) : 0;
        say(out, cap, "%d account%s%s%s%s (accounts are %s)%s", n, n == 1 ? "" : "s", name[0] ? " matching \"" : "", name,
            name[0] ? "\"" : "", mode_name(s->cfg.accounts), brief && n ? ":" : "");
        for (int i = 0; i < n && i < show && l; i++) {
            char seen[40];
            when(l[i].seen_ms, seen, sizeof seen);
            const size_t u = strlen(out);
            if (brief) snprintf(out + u, cap - u, " %s%s%s%s", l[i].name, l[i].role ? " (" : "", l[i].role ? p2s_role_name(l[i].role) : "",
                                l[i].role ? ")" : "");
            else snprintf(out + u, cap - u, "\n  %-16s %-9s %s, last seen %s%s%s%s", l[i].name, p2s_role_name(l[i].role),
                          l[i].online ? "ONLINE" : "offline", seen, l[i].last_ip[0] ? " from " : "", l[i].last_ip,
                          l[i].ban_id ? "  BANNED" : "");
        }
        if (n > show) { const size_t u = strlen(out); snprintf(out + u, cap - u, brief ? " ..." : "\n  ... and %d more (search to narrow)", n - show); }
        free(l);
        return 0;
    }
    if (is(sub, "info")) {
        word(rest, name, sizeof name);
        const account *a = find(s, name);
        if (!a) { say(out, cap, "There is no account \"%s\".", name); return 1; }
        p2s_account o;
        p2s_accounts(s, a->name, &o, 1);
        char made[40], seen[40];
        when(a->created_ms, made, sizeof made);
        when(a->seen_ms, seen, sizeof seen);
        say(out, cap, "%s: %s, made %s, last seen %s%s%s, %s%s", a->name, p2s_role_name(a->role), made, seen,
            a->last_ip[0] ? " from " : "", a->last_ip, o.online ? "online now" : "offline", o.ban_id ? ", banned" : "");
        return 0;
    }
    if (is(sub, "create") || is(sub, "add") || is(sub, "new")) {
        const char *pw = word(rest, name, sizeof name);
        if (!name[0] || !*pw) { say(out, cap, "/account create <name> <password>"); return 1; }
        return p2s_account_create(s, by, name, pw, P2S_ROLE_PLAYER, out, cap) ? 1 : 0;
    }
    if (is(sub, "password") || is(sub, "passwd")) {
        const char *pw = word(rest, name, sizeof name);
        if (!name[0] || !*pw) { say(out, cap, "/account password <name> <new password>"); return 1; }
        if (may_manage(s, role, name, by, "password reset", out, cap)) return 1;
        return p2s_account_password(s, by, name, pw, out, cap) ? 1 : 0;
    }
    if (is(sub, "remove") || is(sub, "delete")) {
        word(rest, name, sizeof name);
        if (!name[0]) { say(out, cap, "/account remove <name>"); return 1; }
        if (may_manage(s, role, name, by, "account removed", out, cap)) return 1;
        return p2s_account_remove(s, by, name, out, cap) ? 1 : 0;
    }
    if (is(sub, "rename")) {
        char to[64];
        word(word(rest, name, sizeof name), to, sizeof to);
        if (!name[0] || !to[0]) { say(out, cap, "/account rename <name> <new name>"); return 1; }
        if (may_manage(s, role, name, by, "account renamed", out, cap)) return 1;
        return p2s_account_rename(s, by, name, to, out, cap) ? 1 : 0;
    }
    if (is(sub, "role")) {
        char r[24];
        word(word(rest, name, sizeof name), r, sizeof r);
        const int want = p2s_role_parse(r);
        if (!name[0] || want < 0) { say(out, cap, "/account role <name> <0 admin, 1 moderator, 2 player>"); return 1; }
        if (may_manage(s, role, name, by, "role", out, cap)) return 1;
        if (want >= P2S_ROLE_ADMIN && role < P2S_ROLE_OPERATOR) {
            say(out, cap, "Not allowed: only the server's operator makes admins.");
            admin_audit(s, by, "role", name, 0, "not allowed");
            return 1;
        }
        return p2s_account_role(s, by, name, want, out, cap) ? 1 : 0;
    }
    if (is(sub, "settings")) {
        char t[260];
        settings_text(&s->cfg, t, sizeof t);
        say(out, cap, "%s; %d accounts.", t, s->nacct);
        return 0;
    }
    if (is(sub, "mode") || is(sub, "signups") || is(sub, "limits")) {
        if (role < P2S_ROLE_OPERATOR) { say(out, cap, "Not allowed: the accounts settings are the server's operator's."); return 1; }
        p2s_account_settings st;
        p2s_accounts_settings(s, &st);
        char v[24];
        const char *p = word(rest, v, sizeof v);
        if (is(sub, "mode")) {
            st.mode = is(v, "off") ? P2S_ACCOUNTS_OFF : is(v, "optional") ? P2S_ACCOUNTS_OPTIONAL : is(v, "required") ? P2S_ACCOUNTS_REQUIRED : -1;
            if (st.mode < 0) { say(out, cap, "/account mode <off|optional|required>"); return 1; }
        } else if (is(sub, "signups")) {
            if (!is(v, "on") && !is(v, "off")) { say(out, cap, "/account signups <on|off>"); return 1; }
            st.signups = is(v, "on");
        } else {
            int n[4];
            if (sscanf(rest, "%d %d %d %d", &n[0], &n[1], &n[2], &n[3]) != 4) {
                say(out, cap, "/account limits <wrong passwords per address> <per account> <wait minutes> <sign-ups per address an hour>");
                return 1;
            }
            (void)p;
            st.login_fails_ip = n[0]; st.login_fails_account = n[1]; st.login_wait_min = n[2]; st.signups_per_hour = n[3];
        }
        return p2s_accounts_configure(s, by, &st, out, cap) ? 1 : 0;
    }
    if (is(sub, "help") || is(sub, "?")) { say(out, cap, "%s", ACCOUNT_HELP); return 0; }
    say(out, cap, "Unknown: /account %s (/account help lists them).", sub);
    return 1;
}

/* ---- Commands from the game's chat (docs/protocol.md 4.10) -------------------------------- */

/* For the audit log: a password typed after create/password is not kept. */
static void masked(const char *line, char *out, size_t cap) {
    char w1[24], w2[24], w3[64];
    const char *p = line;
    while (*p == ' ' || *p == '/') p++;
    const char *after2 = word(word(p, w1, sizeof w1), w2, sizeof w2);
    if ((is(w1, "account") || is(w1, "accounts")) && (is(w2, "create") || is(w2, "add") || is(w2, "new") || is(w2, "password") || is(w2, "passwd"))) {
        word(after2, w3, sizeof w3);
        snprintf(out, cap, "/%s %s %s ***", w1, w2, w3);
    } else snprintf(out, cap, "%s", line);
}

/* The answer as one line for the game's screen: line breaks become " | ", runs of spaces one. */
static void one_line(const char *in, char *out, size_t cap) {
    size_t n = 0;
    int space = 0;
    for (const char *p = in; *p && n + 4 < cap; p++) {
        if (*p == '\n') {
            while (n && out[n - 1] == ' ') n--;
            if (n) { out[n++] = ' '; out[n++] = '|'; out[n++] = ' '; }
            space = 1;
            continue;
        }
        if (*p == ' ' || *p == '\t' || *p == '\r') { if (!space && n) out[n++] = ' '; space = 1; continue; }
        if ((unsigned char)*p < 0x20 || (unsigned char)*p > 0x7E) continue;
        out[n++] = *p;
        space = 0;
    }
    out[n] = '\0';
    if (strlen(in) > n && n + 4 >= cap && cap > 8) snprintf(out + cap - 5, 5, "...");
}

void accounts_chat_command(p2s_server *s, session *x, po_r *r) {
    const uint32_t req = po_r_u32(r);
    char line[PO_COMMAND_MAX + 1];
    po_r_str(r, line, PO_COMMAND_MAX);
    if (!po_r_done(r)) { s->st.dropped_bad++; return; }
    for (char *p = line; *p; p++) if ((unsigned char)*p < 0x20) *p = ' ';
    const int role = x->account[0] ? accounts_role(s, x->account) : P2S_ROLE_PLAYER;
    x->role = role;
    char by[32], out[8192], reply[PO_TEXT_MAX + 1], mask[PO_COMMAND_MAX + 40];
    snprintf(by, sizeof by, "%s (in game)", x->account[0] ? x->account : x->online_id);
    masked(line, mask, sizeof mask);
    int rc;
    if (role < P2S_ROLE_MODERATOR) {
        const char *p = line;
        while (*p == ' ' || *p == '/') p++;
        char w[16];
        word(p, w, sizeof w);
        snprintf(out, sizeof out, "%s", is(w, "help") || !w[0] ? "No commands for you here: they need a moderator or admin account."
                                                                : "Not allowed: commands need a moderator or admin account.");
        slog(s, 0, "%s typed \"%s\": not allowed (no role)", who(x), mask);
        rc = 1;
    } else {
        const uint32_t sid = x->sid;
        s->cmd_sid = sid;
        rc = admin_command_role(s, by, role, 1, line, out, sizeof out);
        s->cmd_sid = 0;
        one_line(out, reply, 160);
        admin_audit(s, by, "command", mask, !rc, reply);
        if (x->state != S_READY || x->sid != sid) return;   /* the command ended this session (a ban of oneself) */
    }
    one_line(out, reply, sizeof reply);
    uint8_t b[PO_TEXT_MAX + 16];
    po_w w;
    po_w_init(&w, b, sizeof b);
    po_w_u8(&w, PO_COMMAND_REPLY);
    po_w_u32(&w, req);
    po_w_u8(&w, rc ? 0 : 1);
    po_w_str(&w, reply, PO_TEXT_MAX);
    send_w(s, x, PO_CH_CONTROL, &w);
}

/* ---- The operator's inbox (docs/server-admin.md "Your own program") ------------------------ */

static void run_inbox_file(p2s_server *s, const char *dir, const char *file) {
    char path[P2S_PATH_MAX + 300], outp[P2S_PATH_MAX + 300], tmp[P2S_PATH_MAX + 310];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    snprintf(outp, sizeof outp, "%s/%.*s.out", dir, (int)(strlen(file) - 4), file);
    snprintf(tmp, sizeof tmp, "%s.tmp", outp);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    FILE *o = fopen(tmp, "wb");
    char line[1100], out[8192];
    int n = 0;
    while (fgets(line, sizeof line, f) && n < 1000) {
        char *l = line;
        if (n == 0 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF) l += 3;
        l[strcspn(l, "\r\n")] = '\0';
        while (*l == ' ' || *l == '\t') l++;
        if (!*l || *l == '#') continue;
        n++;
        const int rc = admin_command_role(s, "program", P2S_ROLE_OPERATOR, 0, l, out, sizeof out);
        if (o) {
            for (char *p = out; *p; p++) if (*p == '\n') *p = '\t';   /* one answer per line */
            fprintf(o, "%s\t%s\n", rc ? "failed" : "ok", out);
        }
    }
    fclose(f);
    remove(path);              /* the command lines (a password among them) do not stay */
    if (o) {
        fclose(o);
        remove(outp);
        if (rename(tmp, outp) != 0) slog(s, 1, "admin_inbox: %s could not be written", outp);
    }
    slog(s, 0, "admin_inbox: %s: %d command%s run", file, n, n == 1 ? "" : "s");
}

static void inbox(p2s_server *s) {
    char dir[P2S_PATH_MAX + 32];
    data_path(s, "admin_inbox", dir, sizeof dir);
    char names[16][260];
    int n = 0;
#ifdef _WIN32
    char pat[P2S_PATH_MAX + 40];
    snprintf(pat, sizeof pat, "%s/*.cmd", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && strlen(fd.cFileName) < sizeof names[0]) snprintf(names[n++], sizeof names[0], "%s", fd.cFileName);
    } while (n < 16 && FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return;
    for (struct dirent *e; n < 16 && (e = readdir(d)) != NULL;) {
        const size_t l = strlen(e->d_name);
        if (l > 4 && l < sizeof names[0] && !strcmp(e->d_name + l - 4, ".cmd")) snprintf(names[n++], sizeof names[0], "%s", e->d_name);
    }
    closedir(d);
#endif
    for (int i = 0; i < n; i++) {
        const size_t l = strlen(names[i]);
        if (l > 4 && !strcmp(names[i] + l - 4, ".cmd")) run_inbox_file(s, dir, names[i]);
    }
}

void accounts_housekeeping(p2s_server *s, uint64_t now) {
    if (s->acct_dirty && now >= s->acct_save_due) save(s);
    if (now >= s->next_inbox) {
        s->next_inbox = now + 1000;
        inbox(s);
    }
}

/* ---- The web panel's login (web.c) ------------------------------------------------------------
 *
 * The panel's browser sends the password itself (to this PC or the LAN, docs/server-admin.md
 * "Web panel"); the check derives the stored key from it as the game would and compares. Wrong
 * passwords count against the same limits as the game's logins: per address (the guard) and per
 * account. */
int accounts_web_login(p2s_server *s, uint32_t ip, const char *name, const char *password, char *who, size_t whocap,
                       int *role, char *why, size_t cap) {
    const p2s_config *c = &s->cfg;
    char t[40];
    uint64_t wait = guard_login_wait(s, ip, 0);
    if (wait) {
        wait_text(wait, t, sizeof t);
        s->st.login_limited++;
        say(why, cap, "Too many wrong passwords from your address: try again in %s.", t);
        return -1;
    }
    const uint64_t now = p2s_now_ms();
    const uint64_t win = (uint64_t)c->login_wait_min * 60000u;
    account *a = po_account_name_ok(name) ? find(s, name) : NULL;
    if (a && c->login_fails_account && a->fails >= c->login_fails_account && now - a->fail_ms < win) {
        wait_text(win - (now - a->fail_ms), t, sizeof t);
        s->st.login_limited++;
        say(why, cap, "Too many wrong passwords for the account %s: try again in %s.", a->name, t);
        return -1;
    }
    uint8_t ck[PO_KEY], sk[PO_KEY], salt[PO_SALT] = { 0 };
    int same = 0;
    if (a) {
        po_login_keys(password, a->salt, a->iter, ck, sk);
        uint8_t d = 0;
        for (int i = 0; i < PO_KEY; i++) d |= (uint8_t)(sk[i] ^ a->stored[i]);
        same = d == 0;
    } else {
        po_login_keys(password, salt, (uint32_t)c->login_iterations, ck, sk);   /* the same time as a real check */
    }
    memset(ck, 0, sizeof ck);
    if (!same) {
        if (a) {
            if (!a->fails || now - a->fail_ms >= win) { a->fails = 0; a->fail_ms = now; }
            a->fails++;
        }
        guard_login_count(s, ip, 0);
        s->st.login_fails++;
        say(why, cap, "Wrong account name or password.");
        return -1;
    }
    a->fails = 0;
    snprintf(who, whocap, "%s", a->name);
    *role = a->role;
    return 0;
}
