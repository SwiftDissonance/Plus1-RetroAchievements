/* The web panel (docs/server-admin.md "Web panel"): the server
 * window's pages in a browser, served by this small HTTP/1.1 server inside the library.
 *
 * It runs on the server's own thread, in p2s_service(): non-blocking sockets, a few connections,
 * a deadline for every request and answer, and size limits on both, so a slow or stalled browser
 * can never hold the game server up. One request per connection (Connection: close).
 *
 * What it serves: the page (web_assets.c, built in from server/web/), and a JSON API over the
 * same operations the console and the window use. Changes go through p2s_command_as() with the
 * account's role and "<account> (web)" as who asks, so a moderator can do here exactly what their
 * chat commands allow, and every change is in the audit log.
 *
 * Security: login with an account (moderator or admin); a session cookie (HttpOnly,
 * SameSite=Strict) tied to the address; a CSRF token on every change; wrong passwords count
 * against the game logins' limits; only GET and POST, only our routes, nothing read from disk;
 * the Host header must be an address or localhost (no DNS rebinding); a strict CSP.
 *
 * MIT License (see LICENSE at the repository root). */
#include "internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET wsock;
#define WBAD INVALID_SOCKET
#define wclose closesocket
#define WOULDBLOCK() (WSAGetLastError() == WSAEWOULDBLOCK)
#define SEND_FLAGS 0
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int wsock;
#define WBAD (-1)
#define wclose close
#define WOULDBLOCK() (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
#define SEND_FLAGS MSG_NOSIGNAL
#endif

#define WEB_CONNS      16                   /* connections at once; more wait in the OS's queue */
#define WEB_SESSIONS   32                   /* logged-in browsers */
#define WEB_HEAD_MAX   4096                 /* the request line and headers */
#define WEB_BODY_MAX   65536                /* a form (a player text: 16 KB, encoded) */
#define WEB_REQ_MAX    (WEB_HEAD_MAX + WEB_BODY_MAX)
#define WEB_RESP_MAX   (4u * 1024 * 1024)   /* an answer */
#define WEB_READ_MS    5000u                /* a whole request must arrive within this */
#define WEB_SEND_MS    10000u               /* and its answer must be taken within this */
#define WEB_IDLE_MS    (30u * 60 * 1000)    /* a session unused this long ends */
#define WEB_LIFE_MS    (12u * 3600 * 1000)  /* and every session ends after this */
#define WEB_PLAYERS    4000                 /* the most players listed */
#define COOKIE         "p2sweb"

extern const unsigned char web_index_html[], web_app_js[], web_app_css[];
extern const size_t web_index_html_len, web_app_js_len, web_app_css_len;

typedef struct {
    wsock fd;
    uint32_t ip;
    uint64_t t0;
    size_t nin, nout, sent;
    char *out;
    char in[WEB_REQ_MAX + 1];
} web_conn;

typedef struct {
    char token[65], csrf[65];
    char name[PO_ACCOUNT_MAX + 1];
    uint32_t ip;
    uint64_t made, used;
} web_sess;

struct web {
    wsock lfd;
    web_conn c[WEB_CONNS];
    web_sess ss[WEB_SESSIONS];
};

/* ---- a growing buffer ---------------------------------------------------------------------- */

typedef struct { char *p; size_t n, cap; int bad; } buf;

static void b_add(buf *b, const void *data, size_t n) {
    if (b->bad) return;
    if (b->n + n + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap < b->n + n + 1) cap *= 2;
        if (cap > WEB_RESP_MAX + 4096) { b->bad = 1; return; }
        char *p = (char *)realloc(b->p, cap);
        if (!p) { b->bad = 1; return; }
        b->p = p;
        b->cap = cap;
    }
    memcpy(b->p + b->n, data, n);
    b->n += n;
    b->p[b->n] = '\0';
}
static void b_str(buf *b, const char *s) { b_add(b, s, strlen(s)); }
static void b_fmt(buf *b, const char *fmt, ...) {
    char t[512];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(t, sizeof t, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    b_add(b, t, (size_t)n < sizeof t ? (size_t)n : sizeof t - 1);
}
/* a JSON string, quotes included; '<' and '>' escaped too (never markup) */
static void b_json(buf *b, const char *s) {
    b_add(b, "\"", 1);
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') { char e[2] = { '\\', (char)*p }; b_add(b, e, 2); }
        else if (*p < 0x20 || *p == 0x7f || *p == '<' || *p == '>' || *p == '&') b_fmt(b, "\\u%04x", *p);
        else b_add(b, p, 1);
    }
    b_add(b, "\"", 1);
}

/* ---- the request ----------------------------------------------------------------------------- */

static const char *find_crlf2(const char *p, size_t n) {
    for (size_t i = 0; i + 3 < n; i++)
        if (p[i] == '\r' && p[i + 1] == '\n' && p[i + 2] == '\r' && p[i + 3] == '\n') return p + i;
    return NULL;
}

/* the value of header `name` (any case) in the header block [h, end): its length, or -1 when it
 * is missing; -2 when it appears twice */
static int header(const char *h, const char *end, const char *name, char *out, size_t cap) {
    const size_t nl = strlen(name);
    int found = -1;
    const char *line = h;
    while (line < end) {
        const char *eol = line;
        while (eol < end && *eol != '\r') eol++;
        if ((size_t)(eol - line) > nl && line[nl] == ':') {
            size_t i = 0;
            while (i < nl && tolower((unsigned char)line[i]) == tolower((unsigned char)name[i])) i++;
            if (i == nl) {
                if (found >= 0) return -2;
                const char *v = line + nl + 1, *ve = eol;
                while (v < ve && (*v == ' ' || *v == '\t')) v++;
                while (ve > v && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
                size_t n = (size_t)(ve - v);
                if (n >= cap) n = cap - 1;
                memcpy(out, v, n);
                out[n] = '\0';
                found = (int)n;
            }
        }
        line = eol + 2;
    }
    return found;
}

long web_request_len(const char *p, size_t n) {
    const char *e = find_crlf2(p, n < WEB_HEAD_MAX ? n : WEB_HEAD_MAX);
    if (!e) return n >= WEB_HEAD_MAX ? -431 : 0;
    const char *h = memchr(p, '\n', (size_t)(e - p));
    h = h ? h + 1 : e;
    char v[32];
    if (header(h, e + 2, "Transfer-Encoding", v, sizeof v) != -1) return -501;
    const int cl = header(h, e + 2, "Content-Length", v, sizeof v);
    if (cl == -2) return -400;
    long body = 0;
    if (cl >= 0) {
        if (cl == 0 || cl > 9) return -400;
        for (int i = 0; i < cl; i++) if (!isdigit((unsigned char)v[i])) return -400;
        body = strtol(v, NULL, 10);
        if (body > WEB_BODY_MAX) return -413;
    }
    const long total = (long)(e + 4 - p) + body;
    return (long)n >= total ? total : 0;
}

/* one field of a form (application/x-www-form-urlencoded), decoded: 0, -1 when it is missing, or -2
 * when it is too long or has control characters */
static int form(const char *body, const char *name, char *out, size_t cap) {
    const size_t nl = strlen(name);
    for (const char *p = body; p && *p; p = strchr(p, '&') ? strchr(p, '&') + 1 : NULL) {
        if (strncmp(p, name, nl) || p[nl] != '=') continue;
        size_t o = 0;
        for (const char *q = p + nl + 1; *q && *q != '&'; q++) {
            int c = (unsigned char)*q;
            if (c == '+') c = ' ';
            else if (c == '%') {
                if (!isxdigit((unsigned char)q[1]) || !isxdigit((unsigned char)q[2])) return -2;
                char hx[3] = { q[1], q[2], 0 };
                c = (int)strtol(hx, NULL, 16);
                q += 2;
            }
            if (c < 0x20 || c == 0x7f || o + 1 >= cap) return -2;
            out[o++] = (char)c;
        }
        out[o] = '\0';
        return 0;
    }
    return -1;
}

/* ---- the answer ------------------------------------------------------------------------------ */

static const char *reason_of(int status) {
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Content Too Large";
    case 415: return "Unsupported Media Type";
    case 429: return "Too Many Requests";
    case 431: return "Request Header Fields Too Large";
    case 501: return "Not Implemented";
    case 503: return "Service Unavailable";
    default: return "Error";
    }
}

static char *respond(int status, const char *type, const void *body, size_t n, const char *extra, size_t *out_len) {
    buf b = { 0 };
    b_fmt(&b, "HTTP/1.1 %d %s\r\n", status, reason_of(status));
    b_fmt(&b, "Content-Type: %s\r\nContent-Length: %zu\r\n", type, n);
    b_str(&b, "Connection: close\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n"
              "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
              "Content-Security-Policy: default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
              "img-src 'self'; form-action 'self'; frame-ancestors 'none'; base-uri 'none'\r\n");
    if (status == 405) b_str(&b, "Allow: GET, POST\r\n");
    if (extra) b_str(&b, extra);
    b_str(&b, "\r\n");
    b_add(&b, body, n);
    if (b.bad) { free(b.p); return NULL; }
    *out_len = b.n;
    return b.p;
}

static char *json_answer(int status, buf *j, const char *extra, size_t *out_len) {
    char *r = j->bad ? respond(503, "application/json", "{\"ok\":false,\"text\":\"The answer is too large.\"}", 46, NULL, out_len)
                     : respond(status, "application/json; charset=utf-8", j->p ? j->p : "{}", j->p ? j->n : 2, extra, out_len);
    free(j->p);
    return r;
}

static char *msg_answer(int status, int ok, const char *text, size_t *out_len) {
    buf j = { 0 };
    b_fmt(&j, "{\"ok\":%s,\"text\":", ok ? "true" : "false");
    b_json(&j, text);
    b_str(&j, "}");
    return json_answer(status, &j, NULL, out_len);
}

/* ---- sessions -------------------------------------------------------------------------------- */

static int same_secret(const char *a, const char *b) {   /* constant time for equal lengths */
    const size_t n = strlen(a);
    if (n != strlen(b) || !n) return 0;
    unsigned char d = 0;
    for (size_t i = 0; i < n; i++) d |= (unsigned char)(a[i] ^ b[i]);
    return d == 0;
}

static int new_secret(char out[65]) {
    uint8_t r[32];
    if (po_random(r, sizeof r) != 0) return -1;
    for (int i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", r[i]);
    return 0;
}

static void ip_str(uint32_t ip, char *out, size_t cap) {
    snprintf(out, cap, "%u.%u.%u.%u", ip >> 24, ip >> 16 & 255, ip >> 8 & 255, ip & 255);
}

static void by_of(const web_sess *w, char *by, size_t cap) { snprintf(by, cap, "%s (web)", w->name); }

/* the session of this request's cookie, still valid, with its account's current role; NULL none */
static web_sess *session_of(p2s_server *s, uint32_t ip, const char *cookie, int *role) {
    struct web *wb = s->web;
    char tok[80] = "";
    for (const char *p = cookie; p && *p;) {
        while (*p == ' ' || *p == ';') p++;
        if (!strncmp(p, COOKIE "=", sizeof COOKIE)) {
            const char *v = p + sizeof COOKIE;
            size_t n = strcspn(v, "; ");
            if (n < sizeof tok) { memcpy(tok, v, n); tok[n] = '\0'; }
            break;
        }
        p = strchr(p, ';');
    }
    if (strlen(tok) != 64) return NULL;
    const uint64_t now = p2s_now_ms();
    for (int i = 0; i < WEB_SESSIONS; i++) {
        web_sess *w = &wb->ss[i];
        if (!w->token[0] || !same_secret(w->token, tok)) continue;
        uint32_t ban;
        uint64_t until;
        const int r = accounts_exists(s, w->name) ? accounts_role(s, w->name) : P2S_ROLE_PLAYER;
        if (w->ip != ip || now - w->used > WEB_IDLE_MS || now - w->made > WEB_LIFE_MS || r < P2S_ROLE_MODERATOR ||
            admin_account_ban_of(s, w->name, &ban, &until)) {
            memset(w, 0, sizeof *w);       /* ended: expired, another address, demoted, removed or banned */
            return NULL;
        }
        w->used = now;
        *role = r;
        return w;
    }
    return NULL;
}

static web_sess *session_new(p2s_server *s, uint32_t ip, const char *name) {
    struct web *wb = s->web;
    const uint64_t now = p2s_now_ms();
    web_sess *w = NULL;
    for (int i = 0; i < WEB_SESSIONS; i++) {
        web_sess *x = &wb->ss[i];
        if (x->token[0] && (now - x->used > WEB_IDLE_MS || now - x->made > WEB_LIFE_MS)) memset(x, 0, sizeof *x);
        if (!x->token[0]) { if (!w) w = x; }
    }
    if (!w) {                              /* all in use: the one unused longest makes room */
        w = &wb->ss[0];
        for (int i = 1; i < WEB_SESSIONS; i++) if (wb->ss[i].used < w->used) w = &wb->ss[i];
    }
    memset(w, 0, sizeof *w);
    if (new_secret(w->token) || new_secret(w->csrf)) { memset(w, 0, sizeof *w); return NULL; }
    snprintf(w->name, sizeof w->name, "%s", name);
    w->ip = ip;
    w->made = w->used = now;
    return w;
}

/* ---- the API --------------------------------------------------------------------------------- */

static const char *role_text(int role) { return p2s_role_name(role); }

static void me_json(buf *j, const web_sess *w, int role) {
    b_str(j, "{\"ok\":true,\"name\":");
    b_json(j, w->name);
    b_str(j, ",\"role\":");
    b_json(j, role_text(role));
    b_str(j, ",\"csrf\":");
    b_json(j, w->csrf);
    b_str(j, "}");
}

static char *api_login(p2s_server *s, uint32_t ip, const char *body, size_t *out_len) {
    char name[64], pw[128], who[PO_ACCOUNT_MAX + 1], why[200], ipt[24], by[40];
    ip_str(ip, ipt, sizeof ipt);
    if (form(body, "name", name, sizeof name) || form(body, "password", pw, sizeof pw) || !name[0] || !pw[0])
        return msg_answer(400, 0, "Type the account's name and password.", out_len);
    int role = 0;
    const int rc = accounts_web_login(s, ip, name, pw, who, sizeof who, &role, why, sizeof why);
    memset(pw, 0, sizeof pw);
    if (rc != 0) {
        snprintf(by, sizeof by, "%.16s (web)", name);
        admin_audit(s, by, "web login", name, 0, ipt);
        slog(s, 0, "web panel: login refused for \"%s\" from %s: %s", name, ipt, why);
        return msg_answer(401, 0, why, out_len);
    }
    snprintf(by, sizeof by, "%s (web)", who);
    if (role < P2S_ROLE_MODERATOR) {
        admin_audit(s, by, "web login", who, 0, "not a moderator or admin");
        return msg_answer(403, 0, "The web panel is for moderators and admins: this account is a player.", out_len);
    }
    web_sess *w = session_new(s, ip, who);
    if (!w) return msg_answer(503, 0, "The server could not start a session.", out_len);
    admin_audit(s, by, "web login", who, 1, ipt);
    slog(s, 0, "web panel: %s (%s) logged in from %s", who, role_text(role), ipt);
    char cookie[160];
    snprintf(cookie, sizeof cookie, "Set-Cookie: " COOKIE "=%s; Path=/; HttpOnly; SameSite=Strict\r\n", w->token);
    buf j = { 0 };
    me_json(&j, w, role);
    return json_answer(200, &j, cookie, out_len);
}

static char *api_status(p2s_server *s, size_t *out_len) {
    p2s_status st;
    p2s_get_status(s, &st);
    buf j = { 0 };
    b_str(&j, "{\"ok\":true,\"name\":");
    b_json(&j, s->cfg.server_name);
    b_fmt(&j, ",\"port\":%u,\"players\":%d,\"max_players\":%d,\"connections\":%d", s->cfg.port, st.players, st.max_players,
          st.connections);
    b_fmt(&j, ",\"lan\":%s,\"discovery_port\":%d,\"lan_answers\":%llu", s->cfg.lan ? "true" : "false", st.lan_port,
          (unsigned long long)st.lan_answers);
    b_fmt(&j, ",\"rooms\":[%d,%d,%d],\"up_s\":%llu", st.rooms[0], st.rooms[1], st.rooms[2],
          (unsigned long long)((st.now_ms - st.started_ms) / 1000));
    b_fmt(&j, ",\"cpu_s\":%.1f,\"memory_mb\":%.1f", st.cpu_s, (double)st.mem_bytes / (1024.0 * 1024.0));
    b_fmt(&j, ",\"msgs_in\":%llu,\"msgs_out\":%llu,\"bytes_in\":%llu,\"bytes_out\":%llu", (unsigned long long)st.msgs_in,
          (unsigned long long)st.msgs_out, (unsigned long long)st.bytes_in, (unsigned long long)st.bytes_out);
    b_fmt(&j, ",\"refused_limit\":%llu,\"limited\":%llu,\"flood_kicks\":%llu,\"cooldowns\":%llu,\"chat_dropped\":%llu",
          (unsigned long long)st.refused_limit, (unsigned long long)st.limited, (unsigned long long)st.flood_kicks,
          (unsigned long long)st.cooldowns, (unsigned long long)st.chat_dropped);
    b_fmt(&j, ",\"logins\":%llu,\"login_fails\":%llu,\"mute_dropped\":%llu}", (unsigned long long)st.logins,
          (unsigned long long)st.login_fails, (unsigned long long)st.mute_dropped);
    return json_answer(200, &j, NULL, out_len);
}

static char *api_players(p2s_server *s, size_t *out_len) {
    p2s_player *pl = (p2s_player *)calloc(WEB_PLAYERS, sizeof *pl);
    if (!pl) return msg_answer(503, 0, "Out of memory.", out_len);
    const int n = p2s_players(s, pl, WEB_PLAYERS);
    const uint64_t now = p2s_now_ms();
    buf j = { 0 };
    b_str(&j, "{\"ok\":true,\"players\":[");
    for (int i = 0; i < n; i++) {
        const p2s_player *p = &pl[i];
        b_fmt(&j, "%s{\"session\":%u,\"name\":", i ? "," : "", p->session);
        b_json(&j, p->name[0] ? p->name : p->online_id);
        b_str(&j, ",\"account\":");
        b_json(&j, p->account);
        b_str(&j, ",\"role\":");
        b_json(&j, role_text(p->role));
        b_str(&j, ",\"addr\":");
        b_json(&j, p->ip);
        b_fmt(&j, ",\"ping\":%u,\"online_s\":%llu,\"room\":%u,\"muted\":%s,\"muted_s\":%llu}", p->ping_ms,
              (unsigned long long)(p->online_ms / 1000), p->room, p->muted ? "true" : "false",
              (unsigned long long)(p->muted && p->muted_until_ms > now ? (p->muted_until_ms - now) / 1000 : 0));
    }
    b_str(&j, "]}");
    free(pl);
    return json_answer(200, &j, NULL, out_len);
}

static int digits(const char *t, size_t max) {
    const size_t n = strlen(t);
    if (!n || n > max) return 0;
    for (size_t i = 0; i < n; i++) if (!isdigit((unsigned char)t[i])) return 0;
    return 1;
}

/* a time as the chat commands take it: "" (the default), perm, a number of minutes, or 30m 2h 7d */
static int time_ok(const char *t) {
    if (!t[0] || !strcmp(t, "perm")) return 1;
    const size_t n = strlen(t);
    if (n > 6) return 0;
    if (strchr("mhd", t[n - 1])) { char d[8]; memcpy(d, t, n - 1); d[n - 1] = '\0'; return digits(d, 5); }
    return digits(t, 6);
}

/* kick, ban, mute, unmute: a command line with the session's role, as the chat commands */
static char *api_action(p2s_server *s, const web_sess *w, int role, const char *what, const char *body, size_t *out_len) {
    char sid[16], reason[128] = "", t[16] = "", kind[16] = "", line[256], by[40];
    if (form(body, "session", sid, sizeof sid) || !digits(sid, 10))
        return msg_answer(400, 0, "Which player? (their session number)", out_len);
    if (form(body, "reason", reason, sizeof reason) == -2) return msg_answer(400, 0, "The reason is too long.", out_len);
    if (form(body, "time", t, sizeof t) == -2) return msg_answer(400, 0, "Not a time.", out_len);
    if (form(body, "kind", kind, sizeof kind) == -2) return msg_answer(400, 0, "Not a kind of ban.", out_len);
    if (!time_ok(t)) return msg_answer(400, 0, "Not a time: a number of minutes, 30m, 2h, 7d, or perm.", out_len);
    if (kind[0] && strcmp(kind, "device") && strcmp(kind, "ip") && strcmp(kind, "account"))
        return msg_answer(400, 0, "Not a kind of ban: account, device or ip.", out_len);
    if (!strcmp(what, "kick")) snprintf(line, sizeof line, "kick %s %s", sid, reason);
    else if (!strcmp(what, "ban"))
        snprintf(line, sizeof line, "ban %s %s%s%s %s", sid, !strcmp(kind, "account") ? "" : kind,
                 kind[0] && strcmp(kind, "account") ? " " : "", t[0] ? t : "perm", reason);
    else if (!strcmp(what, "mute")) snprintf(line, sizeof line, "mute %s %s %s", sid, t[0] ? t : "perm", reason);
    else snprintf(line, sizeof line, "unmute %s", sid);
    by_of(w, by, sizeof by);
    static char out[8192];
    out[0] = '\0';
    const int rc = p2s_command_as(s, by, role, line, out, sizeof out);
    size_t n = strlen(out);
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    return msg_answer(200, rc == 0, out, out_len);
}

/* ---- the window's other pages (docs/server-admin.md "Web panel") ------------------------------
 *
 * Each page reads through the same library functions the server window uses, and changes go
 * through them too (or through the chat command that wraps them), with "<account> (web)" as who
 * asks. Who may: the role of the chat command that does the same (admin_command_need); the pages
 * with no command (Player texts, Protection) are for admins. What only the operator may do in
 * chat (making admins, the accounts settings, /reload) stays the operator's here. */

#define OPERATOR_ONLY "Only the server's operator can change this (console or window)."

static char *not_allowed(int need, const char *what, size_t *out_len) {
    char t[200];
    snprintf(t, sizeof t, "Not allowed: %s is for a%s %s.", what, need == P2S_ROLE_ADMIN || need == P2S_ROLE_OPERATOR ? "n" : "",
             need == P2S_ROLE_OPERATOR ? "operator" : p2s_role_name(need));
    return msg_answer(403, 0, t, out_len);
}
#define NEED_CMD(cmd) do { const int need_ = admin_command_need(cmd); if (role < need_) return not_allowed(need_, "/" cmd, out_len); } while (0)
#define NEED_ADMIN(what) do { if (role < P2S_ROLE_ADMIN) return not_allowed(P2S_ROLE_ADMIN, what, out_len); } while (0)

/* a command line with the session's role; its answer as {ok, text} */
static char *run_cmd(p2s_server *s, const web_sess *w, int role, const char *line, size_t *out_len) {
    char by[40];
    by_of(w, by, sizeof by);
    static char out[16384];
    out[0] = '\0';
    const int rc = p2s_command_as(s, by, role, line, out, sizeof out);
    size_t n = strlen(out);
    while (n && (out[n - 1] == '\n' || out[n - 1] == '\r')) out[--n] = '\0';
    return msg_answer(200, rc == 0, out, out_len);
}
/* a library operation's answer (0 ok) as {ok, text} */
static char *done(int rc, const char *out, size_t *out_len) { return msg_answer(200, rc == 0, out, out_len); }

/* a word for a command line: letters, digits and . / _ - : only */
static int word_ok(const char *t, size_t max) {
    const size_t n = strlen(t);
    if (!n || n > max) return 0;
    for (size_t i = 0; i < n; i++)
        if (!isalnum((unsigned char)t[i]) && !strchr("./_-:", t[i])) return 0;
    return 1;
}
static int hex64(const char *t) {
    if (strlen(t) != 64) return 0;
    for (int i = 0; i < 64; i++) if (!isxdigit((unsigned char)t[i])) return 0;
    return 1;
}

static void j_kv(buf *j, const char *k, const char *v, int first) {
    if (!first) b_str(j, ",");
    b_json(j, k);
    b_str(j, ":");
    b_json(j, v);
}

/* Player texts: the files the server reads (content.c checks them every second) */
static void text_path(p2s_server *s, int which, char *out, size_t cap) {
    snprintf(out, cap, "%s/%s", s->cfg.data_dir, which ? "terms.txt" : "notices.txt");
}
#define TEXT_LIMIT 16384

static void read_text(p2s_server *s, int which, buf *j) {
    char path[P2S_PATH_MAX + 32];
    text_path(s, which, path, sizeof path);
    static char t[TEXT_LIMIT + 1];
    size_t n = 0;
    FILE *f = fopen(path, "rb");
    if (f) { n = fread(t, 1, TEXT_LIMIT, f); fclose(f); }
    t[n] = '\0';
    for (size_t i = 0; i < n; i++) if (!t[i]) t[i] = ' ';
    b_json(j, t);
}

static char *api_pages(p2s_server *s, const web_sess *w, int role, int post, const char *p, const char *query, const char *body,
                       size_t *out_len) {
    char by[40], out[1024], a[256], b[256], c[256], d[256];
    by_of(w, by, sizeof by);
    out[0] = '\0';
    buf j = { 0 };

    /* ---- Rates (/rates: admins) ---- */
    if (!post && !strcmp(p, "rates")) {
        NEED_CMD("rates");
        p2s_rates live, saved;
        p2s_rates_get(s, &live, &saved);
        b_str(&j, "{\"ok\":true,\"rates\":[");
        for (int i = 0; i < P2S_RATES; i++) {
            b_str(&j, i ? ",{" : "{");
            j_kv(&j, "key", p2s_rate_name(i), 1);
            j_kv(&j, "label", p2s_rate_label(i), 0);
            b_fmt(&j, ",\"live\":%.3f,\"saved\":%.3f}", live.v[i], saved.v[i]);
        }
        b_str(&j, "]}");
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "rates_set")) {
        NEED_CMD("rates");
        p2s_rates r;
        p2s_rates_get(s, &r, NULL);
        for (int i = 0; i < P2S_RATES; i++) {
            if (form(body, p2s_rate_name(i), a, sizeof a) || !a[0]) continue;
            if (p2s_rate_parse(a, &r.v[i]) != 0) {
                snprintf(out, sizeof out, "%s: \"%.40s\" is not a rate (0 to 100: 2, 1.5, x2, 150%%).", p2s_rate_label(i), a);
                return msg_answer(400, 0, out, out_len);
            }
        }
        return done(p2s_rates_set(s, by, &r, out, sizeof out), out, out_len);
    }
    if (post && !strcmp(p, "rates_save")) { NEED_CMD("rates"); return done(p2s_rates_save(s, by, out, sizeof out), out, out_len); }
    if (post && !strcmp(p, "rates_revert")) { NEED_CMD("rates"); return done(p2s_rates_revert(s, by, out, sizeof out), out, out_len); }

    /* ---- Announce (/announce: moderators) ---- */
    if (post && (!strcmp(p, "announce") || !strcmp(p, "announce_preview"))) {
        NEED_CMD("announce");
        char text[512];
        uint32_t rgb = 0xFFD040u, ms = 0;
        if (form(body, "text", text, sizeof text) || !text[0]) return msg_answer(400, 0, "Type the announcement.", out_len);
        if (!form(body, "colour", a, sizeof a) && a[0] && p2s_colour(a, &rgb) != 0)
            return msg_answer(400, 0, "Not a colour: white yellow orange red pink purple blue cyan green grey, or #RRGGBB.", out_len);
        if (!strcmp(p, "announce")) return done(p2s_announce(s, by, text, rgb, out, sizeof out), out, out_len);
        char ascii[600];
        const int n = p2s_announce_preview(text, ascii, sizeof ascii, &ms);
        b_str(&j, "{\"ok\":true");
        j_kv(&j, "ascii", ascii, 0);
        b_fmt(&j, ",\"bytes\":%d,\"max\":%d,\"seconds\":%.1f,\"rgb\":\"#%06X\"}", n, P2S_ANNOUNCE_MAX, ms / 1000.0, (unsigned)rgb);
        return json_answer(200, &j, NULL, out_len);
    }

    /* ---- Item spawner (/items, /drop: admins) ---- */
    if (!post && !strcmp(p, "items")) {
        NEED_CMD("items");
        if (form(query, "q", a, sizeof a)) a[0] = '\0';
        p2s_item *it = (p2s_item *)calloc(4000, sizeof *it);
        if (!it) return msg_answer(503, 0, "Out of memory.", out_len);
        const int total = p2s_items(s, a, it, 4000);
        const int n = total < 500 ? total : 500;
        b_fmt(&j, "{\"ok\":true,\"total\":%d,\"items\":[", total);
        for (int i = 0; i < n; i++) {
            char code[9];
            p2s_item_code_text(it[i].code, code);
            b_str(&j, i ? ",{" : "{");
            j_kv(&j, "code", code, 1);
            j_kv(&j, "category", it[i].category, 0);
            j_kv(&j, "name", it[i].name, 0);
            b_fmt(&j, ",\"visiphone\":%s}", it[i].visiphone ? "true" : "false");
        }
        b_str(&j, "]}");
        free(it);
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "drop")) {
        NEED_CMD("drop");
        uint32_t code = 0;
        if (form(body, "session", a, sizeof a) || !digits(a, 10)) return msg_answer(400, 0, "Which player? (their session number)", out_len);
        if (form(body, "code", b, sizeof b) || p2s_item_code_parse(b, &code) != 0) return msg_answer(400, 0, "Not an item code (8 hex digits).", out_len);
        return done(p2s_drop(s, by, (uint32_t)strtoul(a, NULL, 10), code, out, sizeof out), out, out_len);
    }

    /* ---- Drop tables (/droptable: admins) ---- */
    if (!post && !strcmp(p, "droptables")) {
        NEED_CMD("droptable");
        p2s_droptable *t = (p2s_droptable *)calloc(1024, sizeof *t);
        if (!t) return msg_answer(503, 0, "Out of memory.", out_len);
        int n = p2s_droptables(s, t, 1024);
        if (n > 1024) n = 1024;
        b_str(&j, "{\"ok\":true,\"tables\":[");
        for (int i = 0; i < n; i++) {
            b_fmt(&j, "%s{\"index\":%d", i ? "," : "", t[i].index);
            j_kv(&j, "area", t[i].area, 0);
            j_kv(&j, "slot", t[i].slot, 0);
            j_kv(&j, "missions", t[i].missions, 0);
            b_fmt(&j, ",\"enemies\":%d,\"area_items\":%d,\"objects\":%d,\"changed\":%d}", t[i].enemies, t[i].area_items, t[i].objects, t[i].changed);
        }
        b_str(&j, "]}");
        free(t);
        return json_answer(200, &j, NULL, out_len);
    }
    if (!post && !strcmp(p, "droprows")) {
        NEED_CMD("droptable");
        if (form(query, "table", a, sizeof a) || !digits(a, 5) || form(query, "kind", b, sizeof b) || !digits(b, 1))
            return msg_answer(400, 0, "Which table and kind?", out_len);
        p2s_droprow *r = (p2s_droprow *)calloc(512, sizeof *r);
        if (!r) return msg_answer(503, 0, "Out of memory.", out_len);
        int n = p2s_droptable_rows(s, atoi(a), atoi(b), r, 512);
        if (n < 0) { free(r); return msg_answer(404, 0, "No such table.", out_len); }
        if (n > 512) n = 512;
        b_str(&j, "{\"ok\":true,\"rows\":[");
        for (int i = 0; i < n; i++) {
            b_fmt(&j, "%s{\"row\":%d,\"changed\":%s", i ? "," : "", r[i].row, r[i].changed ? "true" : "false");
            j_kv(&j, "name", r[i].name, 0);
            j_kv(&j, "what", r[i].what, 0);
            j_kv(&j, "line", r[i].line, 0);
            b_str(&j, "}");
        }
        b_str(&j, "]}");
        free(r);
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "droptable_set")) {
        NEED_CMD("droptable");
        char spec[1200];
        if (form(body, "spec", spec, sizeof spec) || !spec[0]) return msg_answer(400, 0, "Type the change, as /droptable set takes it.", out_len);
        return done(p2s_droptable_set(s, by, spec, out, sizeof out), out, out_len);
    }
    if (post && !strcmp(p, "droptable_reset")) {
        NEED_CMD("droptable");
        if (form(body, "tables", a, sizeof a) || !a[0]) return msg_answer(400, 0, "Which tables? (numbers, 12-15, or all)", out_len);
        return done(p2s_droptable_reset(s, by, a, out, sizeof out), out, out_len);
    }
    if (post && !strcmp(p, "droptables_save")) { NEED_CMD("droptable"); return done(p2s_droptables_save(s, by, out, sizeof out), out, out_len); }
    if (post && !strcmp(p, "droptables_revert")) { NEED_CMD("droptable"); return done(p2s_droptables_revert(s, by, out, sizeof out), out, out_len); }
    if (!post && !strcmp(p, "gamedata")) {
        NEED_CMD("gamedata");
        static char last[600];
        uint32_t seq = 0;
        const int busy = p2s_gamedata_state(s, &seq, last, sizeof last);
        b_fmt(&j, "{\"ok\":true,\"have\":%d,\"busy\":%s,\"seq\":%u", p2s_gamedata_have(s), busy ? "true" : "false", seq);
        j_kv(&j, "last", last, 0);
        j_kv(&j, "disc", s->cfg.disc, 0);
        b_str(&j, "}");
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "gamedata_make")) {   /* Make game data from disc; 2: they are there, ask first */
        NEED_CMD("gamedata");
        const int over = !form(body, "overwrite", a, sizeof a) && !strcmp(a, "1");
        static char msg[1200];
        const int rc = p2s_gamedata_make(s, by, over, msg, sizeof msg);
        b_fmt(&j, "{\"ok\":%s,\"started\":%s,\"exists\":%s,\"text\":", rc == 1 ? "true" : "false", rc == 1 ? "true" : "false", rc == 2 ? "true" : "false");
        b_json(&j, msg);
        b_str(&j, "}");
        return json_answer(200, &j, NULL, out_len);
    }

    /* ---- Player texts (no command: admins) ---- */
    if (!post && !strcmp(p, "texts")) {
        NEED_ADMIN("Player texts");
        b_fmt(&j, "{\"ok\":true,\"max\":%d,\"notices\":", TEXT_LIMIT);
        read_text(s, 0, &j);
        b_str(&j, ",\"terms\":");
        read_text(s, 1, &j);
        b_str(&j, "}");
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "text_set")) {
        NEED_ADMIN("Player texts");
        if (form(body, "which", a, sizeof a) || (strcmp(a, "notices") && strcmp(a, "terms"))) return msg_answer(400, 0, "Which text?", out_len);
        /* the text keeps its line breaks: read it raw (form() refuses control characters) */
        const char *v = strstr(body, "text=");
        while (v && v != body && v[-1] != '&') v = strstr(v + 1, "text=");
        if (!v) return msg_answer(400, 0, "No text.", out_len);
        static char t[TEXT_LIMIT + 2];
        size_t n = 0;
        for (const char *q = v + 5; *q && *q != '&'; q++) {
            int ch = (unsigned char)*q;
            if (ch == '+') ch = ' ';
            else if (ch == '%') {
                if (!isxdigit((unsigned char)q[1]) || !isxdigit((unsigned char)q[2])) return msg_answer(400, 0, "A malformed form.", out_len);
                char hx[3] = { q[1], q[2], 0 };
                ch = (int)strtol(hx, NULL, 16);
                q += 2;
            }
            if ((ch < 0x20 && ch != '\n' && ch != '\r' && ch != '\t') || ch == 0x7f) return msg_answer(400, 0, "The text has a control character.", out_len);
            if (n >= TEXT_LIMIT) {
                snprintf(out, sizeof out, "Too long: the game shows at most %d bytes.", TEXT_LIMIT);
                return msg_answer(413, 0, out, out_len);
            }
            t[n++] = (char)ch;
        }
        t[n] = '\0';
        const int which = !strcmp(a, "terms");
        char path[P2S_PATH_MAX + 32], tmp[P2S_PATH_MAX + 40];
        text_path(s, which, path, sizeof path);
        snprintf(tmp, sizeof tmp, "%s.tmp", path);
        FILE *f = fopen(tmp, "wb");
        int ok = f && fwrite(t, 1, n, f) == n;
        if (f && fclose(f) != 0) ok = 0;
        if (ok) { remove(path); ok = rename(tmp, path) == 0; }
        snprintf(b, sizeof b, "%zu bytes", n);
        admin_audit(s, by, "player text", which ? "terms.txt" : "notices.txt", ok, ok ? b : "could not write the file");
        snprintf(out, sizeof out, ok ? "Saved %s (%zu bytes): players get it at their next look (within a second)."
                                     : "Could not write %s.", which ? "the Terms of Use" : "the Notices", n);
        return msg_answer(200, ok, out, out_len);
    }

    /* ---- Bans (/bans, /ban, /unban: moderators) ---- */
    if (!post && !strcmp(p, "bans")) {
        NEED_CMD("bans");
        p2s_ban_entry *e = (p2s_ban_entry *)calloc(2000, sizeof *e);
        if (!e) return msg_answer(503, 0, "Out of memory.", out_len);
        int n = p2s_bans(s, e, 2000);
        if (n > 2000) n = 2000;
        b_str(&j, "{\"ok\":true,\"bans\":[");
        for (int i = 0; i < n; i++) {
            b_fmt(&j, "%s{\"id\":%u", i ? "," : "", e[i].id);
            j_kv(&j, "kind", e[i].kind == P2S_BAN_IP ? "ip" : e[i].kind == P2S_BAN_ACCOUNT ? "account" : "device", 0);
            j_kv(&j, "target", e[i].target, 0);
            j_kv(&j, "name", e[i].name, 0);
            j_kv(&j, "by", e[i].by, 0);
            j_kv(&j, "reason", e[i].reason, 0);
            b_fmt(&j, ",\"created_ms\":%llu,\"expires_ms\":%llu}", (unsigned long long)e[i].created_ms, (unsigned long long)e[i].expires_ms);
        }
        b_str(&j, "]}");
        free(e);
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "ban_target")) {
        NEED_CMD("ban");
        if (form(body, "kind", a, sizeof a) || (strcmp(a, "device") && strcmp(a, "ip") && strcmp(a, "account")))
            return msg_answer(400, 0, "Ban what: device, ip or account?", out_len);
        if (form(body, "target", b, sizeof b) || !word_ok(b, 64)) return msg_answer(400, 0, "Not a device id, address or account name.", out_len);
        if (form(body, "time", c, sizeof c) == -2 || !time_ok(c)) return msg_answer(400, 0, "Not a time: a number of minutes, 30m, 2h, 7d, or perm.", out_len);
        if (form(body, "reason", d, sizeof d) == -2 || strlen(d) > 127) return msg_answer(400, 0, "The reason is too long.", out_len);
        char line[512];
        snprintf(line, sizeof line, "ban %s %s %s %s", a, b, c[0] ? c : "perm", d);
        return run_cmd(s, w, role, line, out_len);
    }
    if (post && !strcmp(p, "unban")) {
        NEED_CMD("unban");
        if (form(body, "id", a, sizeof a) || !digits(a, 10)) return msg_answer(400, 0, "Which ban? (its number)", out_len);
        char line[64];
        snprintf(line, sizeof line, "unban %s", a);
        return run_cmd(s, w, role, line, out_len);
    }

    /* ---- Audit log (/audit: moderators) ---- */
    if (!post && !strcmp(p, "audit")) {
        NEED_CMD("audit");
        if (form(query, "q", a, sizeof a)) a[0] = '\0';
        int max = 300;
        if (!form(query, "n", b, sizeof b) && digits(b, 4)) max = atoi(b);
        if (max < 1) max = 1;
        if (max > 1000) max = 1000;
        p2s_audit_entry *e = (p2s_audit_entry *)calloc((size_t)max, sizeof *e);
        if (!e) return msg_answer(503, 0, "Out of memory.", out_len);
        const int n = p2s_audit(s, a, e, max);
        b_str(&j, "{\"ok\":true,\"entries\":[");
        for (int i = 0; i < n; i++) {
            b_fmt(&j, "%s{\"ms\":%llu,\"ok\":%s", i ? "," : "", (unsigned long long)e[i].ms, e[i].ok ? "true" : "false");
            j_kv(&j, "by", e[i].by, 0);
            j_kv(&j, "action", e[i].action, 0);
            j_kv(&j, "target", e[i].target, 0);
            j_kv(&j, "detail", e[i].detail, 0);
            b_str(&j, "}");
        }
        b_str(&j, "]}");
        free(e);
        return json_answer(200, &j, NULL, out_len);
    }

    /* ---- Protection (no command: admins) ---- */
    static const char *const PROT[] = { "ip_sessions", "ip_connects_per_minute", "msg_rate", "msg_burst", "relay_rate", "relay_burst",
                                        "flood_drops", "cooldown_s", "chat_lines", "chat_seconds", "exempt_loopback" };
    if (!strcmp(p, "protect") || !strcmp(p, "protect_set")) {
        NEED_ADMIN("Protection");
        p2s_protect pr;
        p2s_protect_get(s, &pr);
        int *v[11] = { &pr.ip_max_sessions, &pr.ip_connects_per_min, &pr.msg_rate, &pr.msg_burst, &pr.relay_rate, &pr.relay_burst,
                       &pr.flood_drops, &pr.cooldown_s, &pr.chat_lines, &pr.chat_seconds, &pr.exempt_loopback };
        if (!post && !strcmp(p, "protect")) {
            b_str(&j, "{\"ok\":true,\"limits\":[");
            for (int i = 0; i < 11; i++) b_fmt(&j, "%s{\"key\":\"%s\",\"value\":%d}", i ? "," : "", PROT[i], *v[i]);
            b_str(&j, "]}");
            return json_answer(200, &j, NULL, out_len);
        }
        if (post && !strcmp(p, "protect_set")) {
            for (int i = 0; i < 11; i++) {
                if (form(body, PROT[i], a, sizeof a) || !a[0]) continue;
                if (!digits(a, 7)) {
                    snprintf(out, sizeof out, "%s: \"%.20s\" is not a whole number (0 turns it off).", PROT[i], a);
                    return msg_answer(400, 0, out, out_len);
                }
                *v[i] = atoi(a);
            }
            return done(p2s_protect_set(s, by, &pr, out, sizeof out), out, out_len);
        }
    }

    /* ---- Accounts (/account: admins; making admins and the settings: the operator's) ---- */
    if (!post && !strcmp(p, "accounts")) {
        NEED_CMD("account");
        if (form(query, "q", a, sizeof a)) a[0] = '\0';
        p2s_account *e = (p2s_account *)calloc(5000, sizeof *e);
        if (!e) return msg_answer(503, 0, "Out of memory.", out_len);
        int total = p2s_accounts(s, a, e, 5000);
        const int n = total < 5000 ? total : 5000;
        p2s_account_settings st;
        p2s_accounts_settings(s, &st);
        b_fmt(&j, "{\"ok\":true,\"total\":%d", total);
        j_kv(&j, "mode", st.mode == P2S_ACCOUNTS_REQUIRED ? "required" : st.mode == P2S_ACCOUNTS_OPTIONAL ? "optional" : "off", 0);
        b_fmt(&j, ",\"signups\":%s,\"fails_ip\":%d,\"fails_account\":%d,\"wait_min\":%d,\"signups_hour\":%d", st.signups ? "true" : "false",
              st.login_fails_ip, st.login_fails_account, st.login_wait_min, st.signups_per_hour);
        j_kv(&j, "settings_note", OPERATOR_ONLY, 0);
        b_str(&j, ",\"accounts\":[");
        for (int i = 0; i < n; i++) {
            b_str(&j, i ? ",{" : "{");
            j_kv(&j, "name", e[i].name, 1);
            j_kv(&j, "role", p2s_role_name(e[i].role), 0);
            j_kv(&j, "last_ip", e[i].last_ip, 0);
            b_fmt(&j, ",\"created_ms\":%llu,\"seen_ms\":%llu,\"online\":%s,\"ban_id\":%u,\"ban_expires_ms\":%llu}",
                  (unsigned long long)e[i].created_ms, (unsigned long long)e[i].seen_ms, e[i].online ? "true" : "false", e[i].ban_id,
                  (unsigned long long)e[i].ban_expires_ms);
        }
        b_str(&j, "]}");
        free(e);
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "account")) {
        NEED_CMD("account");
        char op[16], line[400];
        if (form(body, "op", op, sizeof op)) op[0] = '\0';
        if (form(body, "name", a, sizeof a) || !po_account_name_ok(a)) return msg_answer(400, 0, "Not an account name: 3 to 16 of A-Z a-z 0-9 - _.", out_len);
        if (form(body, "arg", b, sizeof b) == -2) return msg_answer(400, 0, "Too long.", out_len);
        if (!strcmp(op, "create") || !strcmp(op, "password")) {
            if (!po_password_ok(b)) return msg_answer(400, 0, "A password: 6 to 63 characters.", out_len);
            snprintf(line, sizeof line, "account %s %s %s", op, a, b);
            memset(b, 0, sizeof b);
            char *r = run_cmd(s, w, role, line, out_len);
            memset(line, 0, sizeof line);
            return r;
        }
        if (!strcmp(op, "rename")) {
            if (!po_account_name_ok(b)) return msg_answer(400, 0, "Not an account name: 3 to 16 of A-Z a-z 0-9 - _.", out_len);
            snprintf(line, sizeof line, "account rename %s %s", a, b);
        } else if (!strcmp(op, "role")) {
            if (p2s_role_parse(b) < 0) return msg_answer(400, 0, "A role: player, moderator or admin.", out_len);
            snprintf(line, sizeof line, "account role %s %s", a, b);   /* the command refuses admins to all but the operator */
        } else if (!strcmp(op, "remove")) {
            snprintf(line, sizeof line, "account remove %s", a);
        } else if (!strcmp(op, "ban")) {
            if (!time_ok(b)) return msg_answer(400, 0, "Not a time: a number of minutes, 30m, 2h, 7d, or perm.", out_len);
            if (form(body, "reason", c, sizeof c) == -2 || strlen(c) > 127) return msg_answer(400, 0, "The reason is too long.", out_len);
            snprintf(line, sizeof line, "ban account %s %s %s", a, b[0] ? b : "perm", c);
        } else return msg_answer(400, 0, "Not an account operation.", out_len);
        return run_cmd(s, w, role, line, out_len);
    }
    if (post && !strcmp(p, "account_settings")) return msg_answer(403, 0, OPERATOR_ONLY, out_len);

    /* ---- Plugins (/plugins: admins; the setting, and plugins the server has already seen on and
     * off the whitelist: nothing is uploaded or added by hash from the web) ---- */
    if (!post && !strcmp(p, "plugins")) {
        NEED_CMD("plugins");
        p2s_plugin_entry *wl = (p2s_plugin_entry *)calloc(512, sizeof *wl), *seen = (p2s_plugin_entry *)calloc(64, sizeof *seen);
        if (!wl || !seen) { free(wl); free(seen); return msg_answer(503, 0, "Out of memory.", out_len); }
        int nw = p2s_plugins_whitelist(s, wl, 512), ns = p2s_plugins_seen(s, seen, 64);
        if (nw > 512) nw = 512;
        if (ns > 64) ns = 64;
        b_str(&j, "{\"ok\":true");
        j_kv(&j, "mode", p2s_plugins_mode_name(p2s_plugins_get(s)), 0);
        for (int k = 0; k < 2; k++) {
            const p2s_plugin_entry *e = k ? seen : wl;
            const int n = k ? ns : nw;
            b_str(&j, k ? "],\"seen\":[" : ",\"whitelist\":[");
            for (int i = 0; i < n; i++) {
                b_str(&j, i ? ",{" : "{");
                j_kv(&j, "sha256", e[i].sha256, 1);
                j_kv(&j, "name", e[i].name, 0);
                j_kv(&j, "by", e[i].by, 0);
                b_fmt(&j, ",\"when_ms\":%llu,\"allowed\":%s,\"refused\":%s}", (unsigned long long)e[i].when_ms, e[i].allowed ? "true" : "false",
                      e[i].refused ? "true" : "false");
            }
        }
        b_str(&j, "]}");
        free(wl);
        free(seen);
        return json_answer(200, &j, NULL, out_len);
    }
    if (post && !strcmp(p, "plugins_mode")) {
        NEED_CMD("plugins");
        const int m = form(body, "mode", a, sizeof a) ? -1 : p2s_plugins_mode_parse(a);
        if (m < 0) return msg_answer(400, 0, "allow, refuse or whitelist?", out_len);
        return done(p2s_plugins_set(s, by, m, out, sizeof out), out, out_len);
    }
    if (post && (!strcmp(p, "plugin_on") || !strcmp(p, "plugin_off"))) {
        NEED_CMD("plugins");
        if (form(body, "sha256", a, sizeof a) || !hex64(a)) return msg_answer(400, 0, "Which plugin? (its SHA-256)", out_len);
        for (char *q = a; *q; q++) *q = (char)tolower((unsigned char)*q);
        if (!strcmp(p, "plugin_off")) return done(p2s_plugin_remove(s, by, a, out, sizeof out), out, out_len);
        p2s_plugin_entry seen[64];
        int ns = p2s_plugins_seen(s, seen, 64);
        if (ns > 64) ns = 64;
        for (int i = 0; i < ns; i++)
            if (!strcmp(seen[i].sha256, a)) return done(p2s_plugin_allow(s, by, a, seen[i].name, out, sizeof out), out, out_len);
        return msg_answer(400, 0, "Only a plugin the server has seen at a login can be allowed here.", out_len);
    }
    if (post && !strcmp(p, "reload")) return msg_answer(403, 0, OPERATOR_ONLY, out_len);

    return msg_answer(404, 0, "No such page.", out_len);
}

/* ---- routing ----------------------------------------------------------------------------- */

/* the Host header: an address or localhost, with or without a port (a name could be another
 * site's, pointed at this PC: DNS rebinding) */
static int host_ok(const char *h) {
    char t[80];
    snprintf(t, sizeof t, "%s", h);
    if (t[0] == '[') return strchr(t, ']') != NULL;         /* an IPv6 literal */
    char *colon = strchr(t, ':');
    if (colon) { if (!digits(colon + 1, 5)) return 0; *colon = '\0'; }
    if (!strcmp(t, "localhost")) return 1;
    struct in_addr a;
    return inet_pton(AF_INET, t, &a) == 1;
}

char *web_handle(p2s_server *s, uint32_t ip, const char *req, size_t len, size_t *out_len) {
    *out_len = 0;
    const long whole = web_request_len(req, len);
    if (whole < 0) return msg_answer((int)-whole, 0, "The request was refused.", out_len);
    if (whole == 0) return msg_answer(400, 0, "The request is not complete.", out_len);
    const char *end = find_crlf2(req, (size_t)whole);
    /* the request line: METHOD SP /path SP HTTP/1.x */
    const char *eol = memchr(req, '\r', (size_t)(end - req) + 1);
    char rl[300];
    const size_t rn = (size_t)(eol - req);
    if (rn >= sizeof rl) return msg_answer(431, 0, "The address is too long.", out_len);
    memcpy(rl, req, rn);
    rl[rn] = '\0';
    char method[8], path[256], ver[16];
    if (sscanf(rl, "%7s %255s %15s", method, path, ver) != 3 || strncmp(ver, "HTTP/1.", 7) || path[0] != '/')
        return msg_answer(400, 0, "Not an HTTP request.", out_len);
    for (const char *p = rl; *p; p++) if ((unsigned char)*p < 0x20 || (unsigned char)*p >= 0x7f) return msg_answer(400, 0, "Not an HTTP request.", out_len);
    char query[256] = "";
    char *q = strchr(path, '?');
    if (q) snprintf(query, sizeof query, "%s", q + 1);
    if (q) *q = '\0';
    const int get = !strcmp(method, "GET"), post = !strcmp(method, "POST");
    if (!get && !post) return msg_answer(405, 0, "Only GET and POST.", out_len);
    /* the headers */
    const char *h = eol + 2, *he = end + 2;
    for (const char *l = h; l < he;) {                      /* no folded lines; each one "name: value" */
        const char *le = l;
        while (le < he && *le != '\r') le++;
        if (le > l && (*l == ' ' || *l == '\t' || !memchr(l, ':', (size_t)(le - l)))) return msg_answer(400, 0, "A malformed header.", out_len);
        l = le + 2;
    }
    char host[128], origin[160], cookie[512], ctype[96], csrf[80];
    if (header(h, he, "Host", host, sizeof host) < 0 || !host_ok(host)) return msg_answer(400, 0, "Open the panel by the server's address.", out_len);
    const int has_origin = header(h, he, "Origin", origin, sizeof origin);
    if (has_origin == -2) return msg_answer(400, 0, "A malformed header.", out_len);
    if (header(h, he, "Cookie", cookie, sizeof cookie) < 0) cookie[0] = '\0';
    if (header(h, he, "Content-Type", ctype, sizeof ctype) < 0) ctype[0] = '\0';
    if (header(h, he, "X-CSRF-Token", csrf, sizeof csrf) < 0) csrf[0] = '\0';
    const char *body_p = end + 4;
    static char body[WEB_BODY_MAX + 1];             /* one thread: the server's */
    const size_t bn = (size_t)(req + whole - body_p);
    memcpy(body, body_p, bn);
    body[bn] = '\0';

    /* the page */
    if (get && !strcmp(path, "/")) return respond(200, "text/html; charset=utf-8", web_index_html, web_index_html_len, NULL, out_len);
    if (get && !strcmp(path, "/app.js")) return respond(200, "text/javascript; charset=utf-8", web_app_js, web_app_js_len, NULL, out_len);
    if (get && !strcmp(path, "/app.css")) return respond(200, "text/css; charset=utf-8", web_app_css, web_app_css_len, NULL, out_len);
    if (strncmp(path, "/api/", 5)) return msg_answer(404, 0, "No such page.", out_len);

    /* the API: a change comes from our own page (its Origin, when the browser sends one), as a form */
    if (post) {
        char want[160];
        snprintf(want, sizeof want, "http://%s", host);
        if (has_origin >= 0 && strcmp(origin, want)) return msg_answer(403, 0, "Not from this panel's page.", out_len);
        if (strncmp(ctype, "application/x-www-form-urlencoded", 33)) return msg_answer(415, 0, "Send a form.", out_len);
        if (!strcmp(path, "/api/login")) return api_login(s, ip, body, out_len);
    }
    int role = 0;
    web_sess *w = session_of(s, ip, cookie, &role);
    if (!w) return msg_answer(401, 0, "Log in.", out_len);
    if (post && !same_secret(w->csrf, csrf)) return msg_answer(403, 0, "The page is out of date: reload it.", out_len);
    char by[40];
    by_of(w, by, sizeof by);
    if (get && !strcmp(path, "/api/me")) { buf j = { 0 }; me_json(&j, w, role); return json_answer(200, &j, NULL, out_len); }
    if (post && !strcmp(path, "/api/logout")) {
        admin_audit(s, by, "web logout", w->name, 1, "");
        memset(w, 0, sizeof *w);
        buf j = { 0 };
        b_str(&j, "{\"ok\":true}");
        return json_answer(200, &j, "Set-Cookie: " COOKIE "=; Path=/; HttpOnly; SameSite=Strict; Max-Age=0\r\n", out_len);
    }
    if (get && !strcmp(path, "/api/status")) {
        if (role < P2S_ROLE_ADMIN) return msg_answer(403, 0, "The server's status is for admins (as /status).", out_len);
        return api_status(s, out_len);
    }
    if (get && !strcmp(path, "/api/players")) return api_players(s, out_len);   /* moderators and up, as /players */
    if (post && (!strcmp(path, "/api/kick") || !strcmp(path, "/api/ban") || !strcmp(path, "/api/mute") || !strcmp(path, "/api/unmute")))
        return api_action(s, w, role, path + 5, body, out_len);
    return api_pages(s, w, role, post, path + 5, query, body, out_len);
}

/* ---- the sockets ------------------------------------------------------------------------- */

static int nonblocking(wsock fd) {
#ifdef _WIN32
    u_long on = 1;
    return ioctlsocket(fd, FIONBIO, &on) == 0 ? 0 : -1;
#else
    const int f = fcntl(fd, F_GETFL, 0);
    return f < 0 || fcntl(fd, F_SETFL, f | O_NONBLOCK) < 0 ? -1 : 0;
#endif
}

int web_start(p2s_server *s) {
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)s->cfg.web_port);
    const int any = !strcmp(s->cfg.web_bind, "0.0.0.0") || !strcmp(s->cfg.web_bind, "*");
    if (!any && inet_pton(AF_INET, s->cfg.web_bind, &a.sin_addr) != 1) {
        slog(s, 0, "web panel: web_bind = %s is not an IPv4 address of this PC: the panel is off", s->cfg.web_bind);
        return -1;
    }
    struct web *wb = (struct web *)calloc(1, sizeof *wb);
    if (!wb) { slog(s, 0, "web panel: out of memory: the panel is off"); return -1; }
    wb->lfd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    int on = 1;
#ifdef _WIN32
    setsockopt(wb->lfd, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char *)&on, sizeof on);   /* nobody else may take the port */
#else
    setsockopt(wb->lfd, SOL_SOCKET, SO_REUSEADDR, (const char *)&on, sizeof on);
#endif
    if (wb->lfd == WBAD || nonblocking(wb->lfd) || bind(wb->lfd, (struct sockaddr *)&a, sizeof a) != 0 || listen(wb->lfd, 16) != 0) {
        slog(s, 0, "web panel: cannot use TCP port %d on %s (is another program using it?): the panel is off", s->cfg.web_port,
             s->cfg.web_bind);
        if (wb->lfd != WBAD) wclose(wb->lfd);
        free(wb);
        return -1;
    }
    for (int i = 0; i < WEB_CONNS; i++) wb->c[i].fd = WBAD;
    s->web = wb;
    if (any) slog(s, 0, "web panel: on every address of this PC, TCP port %d (http://<this PC's address>:%d/); log in with a moderator or admin account",
                  s->cfg.web_port, s->cfg.web_port);
    else slog(s, 0, "web panel: http://%s:%d/ (log in with a moderator or admin account)", s->cfg.web_bind, s->cfg.web_port);
    return 0;
}

static void conn_close(web_conn *c) {
    if (c->fd != WBAD) wclose(c->fd);
    free(c->out);
    c->fd = WBAD;
    c->out = NULL;
    c->nin = c->nout = c->sent = 0;
}

void web_service(p2s_server *s) {
    struct web *wb = s->web;
    const uint64_t now = p2s_now_ms();
    for (int k = 0; k < WEB_CONNS; k++) {                   /* new connections, while there is room */
        int slot = -1;
        for (int i = 0; i < WEB_CONNS && slot < 0; i++) if (wb->c[i].fd == WBAD) slot = i;
        if (slot < 0) break;
        struct sockaddr_in a;
        socklen_t al = sizeof a;
        const wsock fd = accept(wb->lfd, (struct sockaddr *)&a, &al);
        if (fd == WBAD) break;
        if (nonblocking(fd)) { wclose(fd); continue; }
        web_conn *c = &wb->c[slot];
        c->fd = fd;
        c->ip = ntohl(a.sin_addr.s_addr);
        c->t0 = now;
        c->nin = c->nout = c->sent = 0;
    }
    for (int i = 0; i < WEB_CONNS; i++) {
        web_conn *c = &wb->c[i];
        if (c->fd == WBAD) continue;
        if (!c->out) {
            if (now - c->t0 > WEB_READ_MS) { conn_close(c); continue; }   /* too slow: dropped */
            const int r = (int)recv(c->fd, c->in + c->nin, (int)(WEB_REQ_MAX - c->nin), 0);
            if (r == 0 || (r < 0 && !WOULDBLOCK())) { conn_close(c); continue; }
            if (r > 0) c->nin += (size_t)r;
            c->in[c->nin] = '\0';
            long whole = web_request_len(c->in, c->nin);
            if (!whole && c->nin >= WEB_REQ_MAX) whole = -413;
            if (!whole) continue;
            c->out = web_handle(s, c->ip, c->in, c->nin, &c->nout);
            if (!c->out) { conn_close(c); continue; }
            c->sent = 0;
            c->t0 = now;
        }
        if (now - c->t0 > WEB_SEND_MS) { conn_close(c); continue; }
        const size_t left = c->nout - c->sent;
        const int r = (int)send(c->fd, c->out + c->sent, (int)(left > 65536 ? 65536 : left), SEND_FLAGS);
        if (r < 0 && !WOULDBLOCK()) { conn_close(c); continue; }
        if (r > 0) c->sent += (size_t)r;
        if (c->sent >= c->nout) {
#ifdef _WIN32
            shutdown(c->fd, SD_SEND);
#else
            shutdown(c->fd, SHUT_WR);
#endif
            conn_close(c);
        }
    }
}

void web_stop(p2s_server *s) {
    struct web *wb = s->web;
    if (!wb) return;
    for (int i = 0; i < WEB_CONNS; i++) if (wb->c[i].fd != WBAD) conn_close(&wb->c[i]);
    wclose(wb->lfd);
    memset(wb->ss, 0, sizeof wb->ss);
    free(wb);
    s->web = NULL;
}

int p2s_web_url(p2s_server *s, char *out, size_t cap) {
    if (cap) out[0] = '\0';
    if (!s || !s->web) return -1;
    const int any = !strcmp(s->cfg.web_bind, "0.0.0.0") || !strcmp(s->cfg.web_bind, "*");
    snprintf(out, cap, "http://%s:%d/", any ? "127.0.0.1" : s->cfg.web_bind, s->cfg.web_port);
    return 0;
}
