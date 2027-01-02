/* The updater (update.h). MIT License (see LICENSE at the repository root). */
#include "update.h"

#include "crypto.h"
#include <cJSON.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPO      "SwiftDissonance/Plus1-RetroAchievements"      /* another fork: its own */
#define LATEST    "https://api.github.com/repos/" REPO "/releases/latest"
#define FILES     "https://github.com/" REPO "/releases/download/"
#ifdef _WIN32
#  define SETUP   "InfinityPlus1_Setup.exe"
#elif defined(__ANDROID__)
#  define SETUP   "InfinityPlus1-Android.apk"
#else
#  define SETUP   "InfinityPlus1-Setup-linux.sh"
#endif
#define MAX_JSON  (512u * 1024u)
#define MAX_SETUP (1024ull * 1024ull * 1024ull)

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <winhttp.h>
#  include <direct.h>
static SRWLOCK g_lock = SRWLOCK_INIT;
#  define LOCK()   AcquireSRWLockExclusive(&g_lock)
#  define UNLOCK() ReleaseSRWLockExclusive(&g_lock)
#  define make_dir(p) (void)_mkdir(p)
#  define drop_dir(p) (void)_rmdir(p)
static void nap(int ms) { Sleep((DWORD)ms); }
#else
#  include <dlfcn.h>
#  include <pthread.h>
#  include <sys/stat.h>
#  include <time.h>
#  include <unistd.h>
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
#  define LOCK()   pthread_mutex_lock(&g_lock)
#  define UNLOCK() pthread_mutex_unlock(&g_lock)
#  define make_dir(p) (void)!mkdir(p, 0755)
#  define drop_dir(p) (void)!rmdir(p)
static void nap(int ms) { const struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, NULL); }
#endif

static struct {
    char dir[1000], ua[64];
    update_fetch fetch;
    void (*log)(const char *fmt, ...);
    /* under the lock: */
    update_info info;
    update_release rel;
    int busy, found, stop, wait_ms, as_old;
} U;

/* ---- reading a release ---------------------------------------------------- */

const char *update_setup_name = SETUP;

int update_number(const char *v) {
    const char *p = v ? strstr(v, "-RA") : NULL;
    if (!p) return 0;
    const int n = atoi(p + 3);
    return n > 0 && n < 1000000 ? n : 0;
}

/* The "## New ..." part of the release's text, else its start, as plain lines. */
static void plain_notes(const char *md, char *out, size_t cap) {
    const char *p = strstr(md, "## New");
    size_t n = 0;
    if (p) { p += strcspn(p, "\n"); } else p = md;
    while (*p && n + 2 < cap) {
        while (*p == '\r' || *p == '\n') p++;
        if (!strncmp(p, "## ", 3)) break;
        while (*p == ' ' || *p == '#' || ((*p == '-' || *p == '*') && p[1] == ' ')) p++;
        if (!*p || *p == '\n' || *p == '\r') continue;
        for (; *p && *p != '\n' && *p != '\r' && n + 2 < cap; p++) {
            if (*p == '*' || *p == '`' || *p == '[') continue;
            if (*p == ']' && p[1] == '(') { const char *e = strchr(p, ')'); if (e) { p = e; continue; } }
            out[n++] = (unsigned char)*p < 0x20 ? ' ' : *p;
        }
        while (*p && *p != '\n') p++;
        out[n++] = '\n';
    }
    while (n && (out[n - 1] == '\n' || ((unsigned char)out[n - 1] & 0xC0) == 0x80 || (unsigned char)out[n - 1] >= 0xC0)) n--;   /* no half letter at the cut */
    out[n] = '\0';
}

static int hex32(const char *s, uint8_t out[32]) {
    if (strlen(s) != 64) return 0;
    for (int i = 0; i < 64; i++) {
        const char c = s[i];
        const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (v < 0) return 0;
        out[i / 2] = (uint8_t)(i & 1 ? out[i / 2] | v : v << 4);
    }
    return 1;
}

static const char *text_of(const cJSON *o, const char *key) {
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

int update_parse(const char *json, update_release *out) {
    memset(out, 0, sizeof *out);
    cJSON *j = cJSON_Parse(json);
    int ok = 0;
    const char *tag = text_of(j, "tag_name");
    if (j && update_number(tag) && strlen(tag) < sizeof out->tag && strspn(tag, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_") == strlen(tag) &&
        !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "draft")) && !cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j, "prerelease"))) {
        const cJSON *a;
        cJSON_ArrayForEach(a, cJSON_GetObjectItemCaseSensitive(j, "assets")) {
            const char *url = text_of(a, "browser_download_url"), *sha = text_of(a, "digest");
            const cJSON *size = cJSON_GetObjectItemCaseSensitive(a, "size");
            char want[300];
            if (strcmp(text_of(a, "name"), update_setup_name)) continue;
            snprintf(want, sizeof want, "%s%s/%s", FILES, tag, update_setup_name);     /* only from this fork's own releases */
            if (strcmp(url, want) || strncmp(sha, "sha256:", 7) || !hex32(sha + 7, out->sha)) break;
            if (!cJSON_IsNumber(size) || size->valuedouble < 1.0 || size->valuedouble > (double)MAX_SETUP) break;
            out->size = (uint64_t)size->valuedouble;
            snprintf(out->tag, sizeof out->tag, "%s", tag);
            snprintf(out->url, sizeof out->url, "%s", url);
            plain_notes(text_of(j, "body"), out->notes, sizeof out->notes);
            ok = 1;
            break;
        }
    }
    cJSON_Delete(j);
    return ok;
}

/* ---- the thread ------------------------------------------------------------ */

static int stopped(void) { LOCK(); const int s = U.stop; UNLOCK(); return s; }

static void failed(const char *why, int retry) {
    LOCK();
    U.info.state = UP_FAILED;
    U.info.retry = retry;
    snprintf(U.info.why, sizeof U.info.why, "%s", why);
    UNLOCK();
}

static void path_of(const char *name, char *out, size_t cap) { snprintf(out, cap, "%s/update%s%s", U.dir, name[0] ? "/" : "", name); }

static void clean(void) {     /* what an update left */
    char p[1100];
    path_of(SETUP ".part", p, sizeof p); remove(p);
    path_of(SETUP, p, sizeof p); remove(p);
    path_of("", p, sizeof p); drop_dir(p);
}

typedef struct { char *p; size_t n; } text_body;
static int text_sink(void *ud, const void *p, size_t n) {
    text_body *b = (text_body *)ud;
    if (n > MAX_JSON - b->n || stopped()) return 0;
    memcpy(b->p + b->n, p, n);
    b->n += n;
    return 1;
}

static void check(void) {
    text_body b = { (char *)malloc(MAX_JSON + 1), 0 };
    static update_release r;
    if (!b.p) { failed("Not enough memory.", UP_CHECKING); return; }
    clean();
    const int status = U.fetch(LATEST, U.ua, text_sink, &b);
    b.p[b.n] = '\0';
    const int ok = status == 200 && update_parse(b.p, &r);
    free(b.p);
    if (!ok) {
        char why[120];
        if (status <= 0) snprintf(why, sizeof why, "GitHub could not be reached. Check the internet connection.");
        else if (status == 200) snprintf(why, sizeof why, "The newest release has no setup this game can use.");
        else if (status == 403 || status == 429) snprintf(why, sizeof why, "GitHub was asked too often from this connection. Try again in an hour.");
        else snprintf(why, sizeof why, "GitHub did not answer as expected (%d). Try again later.", status);
        failed(why, UP_CHECKING);
        return;
    }
    LOCK();
    U.rel = r;
    snprintf(U.info.next, sizeof U.info.next, "%s", r.tag);
    snprintf(U.info.notes, sizeof U.info.notes, "%s", r.notes);
    const int next = update_number(r.tag), now = update_number(U.info.now), newer = next > now || (U.as_old && next == now);
    U.info.state = newer ? UP_FOUND : UP_LATEST;
    U.found = newer;
    UNLOCK();
}

typedef struct { FILE *f; po_sha256 sha; uint64_t n, want; int bad; } file_body;
static int file_sink(void *ud, const void *p, size_t n) {
    file_body *b = (file_body *)ud;
    if (n > b->want - b->n || fwrite(p, 1, n, b->f) != n) { b->bad = 1; return 0; }
    po_sha256_add(&b->sha, p, n);
    b->n += n;
    LOCK();
    U.info.percent = (int)(b->n * 100 / b->want);
    const int go = !U.stop;
    UNLOCK();
    return go;
}

static void download(void) {
    char part[1100], done[1100], folder[1100];
    file_body b;
    uint8_t sha[32];
    memset(&b, 0, sizeof b);
    LOCK(); const update_release r = U.rel; UNLOCK();
    path_of("", folder, sizeof folder); make_dir(folder);
    path_of(SETUP ".part", part, sizeof part);
    path_of(SETUP, done, sizeof done);
    remove(done);
    b.f = fopen(part, "wb");
    if (!b.f) { failed("The update could not be written to the game's folder.", UP_LOADING); return; }
    b.want = r.size;
    po_sha256_init(&b.sha);
    const int status = U.fetch(r.url, U.ua, file_sink, &b);
    const int closed = fclose(b.f) == 0;
    po_sha256_done(&b.sha, sha);
    if (status == 200 && closed && !b.bad && b.n == r.size && !memcmp(sha, r.sha, 32) && rename(part, done) == 0) {
        LOCK(); U.info.state = UP_READY; UNLOCK();
        return;
    }
    remove(part);
    failed(b.bad || !closed ? "The update could not be saved. Is the disk full?" : status != 200 || b.n != r.size ? "The download was cut off. Try again."
                                                                          : "The download is not what the release says it is. It was deleted.", UP_LOADING);
}

static void work(void) {
    LOCK(); const int loading = U.info.state == UP_LOADING; int wait = U.wait_ms; UNLOCK();
    for (; wait > 0 && !stopped(); wait -= 100) nap(100);
    if (!stopped()) { if (loading) download(); else check(); }
    LOCK(); U.busy = 0; UNLOCK();
}

#ifdef _WIN32
static DWORD WINAPI thread(LPVOID p) { (void)p; work(); return 0; }
static int thread_start(void) { HANDLE t = CreateThread(NULL, 0, thread, NULL, 0, NULL); if (t) CloseHandle(t); return t != NULL; }

/* WinHTTP follows GitHub's redirect to its file server by itself, and never from https to http. */
static int windows_fetch(const char *url, const char *user_agent, update_sink sink, void *ud) {
    wchar_t wurl[400], wua[80], host[128], path[600];
    URL_COMPONENTS uc;
    HINTERNET s = NULL, c = NULL, r = NULL;
    int status = -1;
    if (!MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 400) || !MultiByteToWideChar(CP_UTF8, 0, user_agent, -1, wua, 80)) return -1;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    uc.lpszHostName = host; uc.dwHostNameLength = 128;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 600;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc) || uc.nScheme != INTERNET_SCHEME_HTTPS) return -1;
    s = WinHttpOpen(wua, 4 /* WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY */, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) s = WinHttpOpen(wua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (s) WinHttpSetTimeouts(s, 15000, 15000, 30000, 30000);
    if (s) c = WinHttpConnect(s, host, uc.nPort, 0);
    if (c) r = WinHttpOpenRequest(c, L"GET", path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    DWORD code = 0, size = sizeof code;
    if (r && WinHttpSendRequest(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(r, NULL) &&
        WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX)) {
        static char buf[65536];               /* one request at a time */
        DWORD got = 0;
        status = (int)code;
        while (code == 200) {
            if (!WinHttpReadData(r, buf, sizeof buf, &got)) { status = -1; break; }
            if (!got || !sink(ud, buf, got)) break;
        }
    }
    if (r) WinHttpCloseHandle(r);
    if (c) WinHttpCloseHandle(c);
    if (s) WinHttpCloseHandle(s);
    return status;
}
#else
#ifdef __ANDROID__
#include "android.h"
#undef main
static int linux_fetch(const char *url, const char *user_agent, update_sink sink, void *ud) { return android_http(url, NULL, NULL, user_agent, sink, ud); }
static int linux_fetch_ready(void) { return 1; }
#else
/* libcurl, as the achievements use it (rl_ra_http.c loads it and makes it ready, once for both). The option numbers are
 * curl.h's, the same since they were added. */
int rl__ra_http_builtin_usable(void);
static struct {
    void *(*init)(void);
    int   (*setopt)(void *, int, ...);
    int   (*perform)(void *);
    int   (*getinfo)(void *, int, ...);
    void  (*cleanup)(void *);
} C;
typedef struct { void *h; update_sink sink; void *ud; int stopped; } curl_body;
static long curl_status(void *h) { long code = 0; C.getinfo(h, 0x200002 /* RESPONSE_CODE */, &code); return code; }
static size_t curl_part(char *p, size_t size, size_t n, void *ud) {
    curl_body *b = (curl_body *)ud;
    if (curl_status(b->h) == 200 && !b->sink(b->ud, p, size * n)) { b->stopped = 1; return 0; }
    return size * n;
}
static int linux_fetch(const char *url, const char *user_agent, update_sink sink, void *ud) {
    curl_body b = { C.init(), sink, ud, 0 };
    if (!b.h) return -1;
    C.setopt(b.h, 10002 /* URL */, url);
    C.setopt(b.h, 10018 /* USERAGENT */, user_agent);
    C.setopt(b.h, 181 /* PROTOCOLS */, 2L);                 /* https only, */
    C.setopt(b.h, 182 /* REDIR_PROTOCOLS */, 2L);           /* also where GitHub sends us on */
    C.setopt(b.h, 52 /* FOLLOWLOCATION */, 1L);
    C.setopt(b.h, 68 /* MAXREDIRS */, 5L);
    C.setopt(b.h, 99 /* NOSIGNAL */, 1L);
    C.setopt(b.h, 78 /* CONNECTTIMEOUT */, 15L);
    C.setopt(b.h, 19 /* LOW_SPEED_LIMIT */, 1L);            /* nothing for 30 seconds: cut off */
    C.setopt(b.h, 20 /* LOW_SPEED_TIME */, 30L);
    C.setopt(b.h, 20011 /* WRITEFUNCTION */, curl_part);
    C.setopt(b.h, 10001 /* WRITEDATA */, (void *)&b);
    const int rc = C.perform(b.h);
    const long code = curl_status(b.h);
    C.cleanup(b.h);
    return (rc == 0 || b.stopped) && code > 0 ? (int)code : -1;
}
static int linux_fetch_ready(void) {
    static const char *const NAMES[] = { "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl-nss.so.4", "libcurl.so" };
    void *lib = NULL;
    if (C.init) return 1;
    if (!rl__ra_http_builtin_usable()) return 0;
    for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0] && !lib; i++) lib = dlopen(NAMES[i], RTLD_NOW | RTLD_LOCAL);
    if (!lib) return 0;
    *(void **)&C.setopt = dlsym(lib, "curl_easy_setopt");
    *(void **)&C.perform = dlsym(lib, "curl_easy_perform");
    *(void **)&C.getinfo = dlsym(lib, "curl_easy_getinfo");
    *(void **)&C.cleanup = dlsym(lib, "curl_easy_cleanup");
    if (!C.setopt || !C.perform || !C.getinfo || !C.cleanup) return 0;
    *(void **)&C.init = dlsym(lib, "curl_easy_init");
    return C.init != NULL;
}

#endif

static void *thread(void *p) { (void)p; work(); return NULL; }
static int thread_start(void) {
    pthread_t t;
    if (pthread_create(&t, NULL, thread, NULL) != 0) return 0;
    pthread_detach(t);
    return 1;
}
#endif

/* ---- for the game thread --------------------------------------------------- */

void update_init(const char *dir, const char *version, update_fetch fetch, void (*log)(const char *fmt, ...)) {
    memset(&U, 0, sizeof U);
    if (!fetch) fetch = update_system_fetch();
    snprintf(U.dir, sizeof U.dir, "%s", dir);
    snprintf(U.ua, sizeof U.ua, "InfinityPlus1-RA/%s", version);
    snprintf(U.info.now, sizeof U.info.now, "%s", version);
    U.fetch = fetch;
    U.log = log;
    U.info.state = fetch && update_number(version) ? UP_IDLE : UP_OFF;
    if (U.info.state != UP_OFF) clean();     /* the setup that has just updated this one may still be closing: then with the next check */
}

void update_as_old(void) { LOCK(); U.as_old = 1; UNLOCK(); }

update_fetch update_system_fetch(void) {
#ifdef _WIN32
    return windows_fetch;
#else
    return linux_fetch_ready() ? linux_fetch : NULL;
#endif
}

static void begin(int state, int wait_ms) {
    LOCK();
    const int go = !U.busy && U.info.state != UP_OFF;
    if (go) { U.busy = 1; U.info.state = state; U.info.percent = 0; U.wait_ms = wait_ms; }
    UNLOCK();
    if (go && !thread_start()) { LOCK(); U.busy = 0; UNLOCK(); failed("The update could not be started.", state); }
}

void update_check(int wait_ms) { begin(UP_CHECKING, wait_ms); }
void update_download(void) {
    LOCK(); const int have = U.rel.size != 0; UNLOCK();
    if (have) begin(UP_LOADING, 0);
}

int update_step(update_info *out) {
    static int was = -1;
    LOCK();
    *out = U.info;
    const int found = U.found;
    U.found = 0;
    UNLOCK();
    if (out->state != was && U.log && out->state != UP_OFF) {
        static const char *const S[] = { "off", "idle", "asking GitHub", "this is the newest", "found a newer one", "downloading", "downloaded and checked", "failed" };
        U.log("[update] %s (this is %s, newest %s)%s%s", S[out->state], out->now, out->next[0] ? out->next : "?", out->state == UP_FAILED ? ": " : "", out->state == UP_FAILED ? out->why : "");
    }
    was = out->state;
    return found;
}

const char *update_ready(void) {
    static char path[1100];
    static uint8_t buf[65536];
    po_sha256 c;
    uint8_t sha[32];
    uint64_t n = 0;
    size_t k;
    LOCK(); const int ready = U.info.state == UP_READY; UNLOCK();
    if (!ready) return NULL;
    path_of(SETUP, path, sizeof path);
    FILE *f = fopen(path, "rb");
    po_sha256_init(&c);
    while (f && (k = fread(buf, 1, sizeof buf, f)) > 0) { po_sha256_add(&c, buf, k); n += k; }
    if (f) fclose(f);
    po_sha256_done(&c, sha);
    if (f && n == U.rel.size && !memcmp(sha, U.rel.sha, 32)) return path;
    remove(path);
    failed("The downloaded update was changed or is gone. Download it again.", UP_LOADING);
    return NULL;
}

void update_shutdown(void) {
    LOCK();
    U.stop = 1;
    UNLOCK();
    for (int i = 0; i < 100; i++) {          /* at most a second: a request that hangs ends with the program */
        LOCK(); const int busy = U.busy; UNLOCK();
        if (!busy) return;
        nap(10);
    }
}
