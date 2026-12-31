/* The updater (host/update.c) against a pretend GitHub: no internet, no real setup.
 * MIT License (see LICENSE at the repository root). */
#include "update.h"
#include "crypto.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  include <windows.h>
#  define nap() Sleep(5)
#else
#  include <time.h>
static void nap(void) { const struct timespec t = { 0, 5000000 }; nanosleep(&t, NULL); }
#endif

static int g_run, g_fail;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define REPO "https://github.com/SwiftDissonance/Plus1-RetroAchievements/releases/download/"
#ifdef _WIN32
#  define SETUP "InfinityPlus1_Setup.exe"
#  define OTHER "InfinityPlus1-Setup-linux.sh"
#else
#  define SETUP "InfinityPlus1-Setup-linux.sh"
#  define OTHER "InfinityPlus1_Setup.exe"
#endif
#define SIZE 200000
static uint8_t g_setup[SIZE];
static char g_sha[65];
static volatile int g_asked, g_status = 200, g_cut, g_changed, g_more;
static char g_json[8192];

static const char *release(const char *tag, const char *url, const char *digest, const char *extra) {
    static char def[400], dig[80];
    snprintf(def, sizeof def, REPO "%s/" SETUP, tag);
    snprintf(dig, sizeof dig, "sha256:%s", g_sha);
    snprintf(g_json, sizeof g_json,
        "{\"tag_name\":\"%s\",%s\"body\":\"An intro.\\r\\n\\r\\n## New in this version\\r\\n- **Bold** and [a link](https://x.y/z) here\\r\\n* `Two`\\r\\n\\r\\n## Installing\\r\\n- not this\","
        "\"assets\":[{\"name\":\"" OTHER "\",\"size\":1},{\"name\":\"" SETUP "\",\"size\":%d,\"digest\":\"%s\",\"browser_download_url\":\"%s\"}]}",
        tag, extra ? extra : "", SIZE, digest ? digest : dig, url ? url : def);
    return g_json;
}

static int fetch(const char *url, const char *ua, update_sink sink, void *ud) {
    g_asked++;
    CHECK(!strncmp(ua, "InfinityPlus1-RA/Plus2-RA", 25));
    if (g_status != 200) return g_status;
    if (strstr(url, "api.github.com")) return sink(ud, g_json, strlen(g_json)) ? 200 : 200;
    CHECK(!strncmp(url, REPO, strlen(REPO)));
    for (int at = 0; at < (g_cut ? SIZE / 2 : SIZE); at += 10000) {
        uint8_t part[10000];
        memcpy(part, g_setup + at, sizeof part);
        if (g_changed && at == 50000) part[7] ^= 1;
        if (!sink(ud, part, sizeof part)) return 200;
    }
    if (g_more) sink(ud, "more", 4);
    return 200;
}

static update_info I;
static int g_found;
static int settle(void) {      /* until the thread is through */
    for (int i = 0; i < 1000; i++) {
        g_found += update_step(&I);
        if (I.state != UP_CHECKING && I.state != UP_LOADING) { nap(); return I.state; }
        nap();
    }
    return -1;
}
static int there(const char *p) { FILE *f = fopen(p, "rb"); if (f) fclose(f); return f != NULL; }
#define EXE "./update/" SETUP

static void test_reading(void) {
    static update_release r;
    CHECK(update_number("Plus2-RA12") == 12 && update_number("Plus2") == 0 && update_number("Plus3-RA1") == 1 && update_number("") == 0 && update_number(NULL) == 0 && update_number("x-RA-3") == 0);
    CHECK(update_parse(release("Plus2-RA3", NULL, NULL, NULL), &r) && !strcmp(r.tag, "Plus2-RA3") && r.size == SIZE && !strcmp(r.url, REPO "Plus2-RA3/" SETUP));
    CHECK(!strcmp(r.notes, "Bold and a link here\nTwo"));
    CHECK(!update_parse(release("Plus2-RA3", "https://example.com/" SETUP, NULL, NULL), &r));          /* from somewhere else */
    CHECK(!update_parse(release("Plus2-RA3", REPO "Plus2-RA2/" SETUP, NULL, NULL), &r));                /* another release's */
    CHECK(!update_parse(release("Plus2-RA3", NULL, "", NULL), &r) && !update_parse(release("Plus2-RA3", NULL, "sha256:12", NULL), &r) && !update_parse(release("Plus2-RA3", NULL, "md5:00", NULL), &r));
    CHECK(!update_parse(release("Plus2-RA3", NULL, NULL, "\"draft\":true,"), &r) && !update_parse(release("Plus2-RA3", NULL, NULL, "\"prerelease\":true,"), &r));
    CHECK(!update_parse(release("Plus3", NULL, NULL, NULL), &r) && !update_parse(release("a/../b-RA3", NULL, NULL, NULL), &r));
    CHECK(!update_parse("", &r) && !update_parse("{}", &r) && !update_parse("[1,2", &r) && !update_parse("{\"tag_name\":5,\"assets\":7}", &r));
    static char big[7000], json[8000];
    memset(big, 'a', sizeof big - 1);
    snprintf(json, sizeof json, "{\"tag_name\":\"Plus2-RA3\",\"body\":\"%s\",\"assets\":[{\"name\":\"" SETUP "\",\"size\":5,\"digest\":\"sha256:%s\",\"browser_download_url\":\"" REPO "Plus2-RA3/" SETUP "\"}]}", big, g_sha);
    CHECK(update_parse(json, &r) && strlen(r.notes) < UPDATE_NOTES);
}

static void start(const char *version) {
    update_shutdown();
    update_init(".", version, fetch, NULL);
    g_asked = g_found = g_cut = g_changed = g_more = 0;
    g_status = 200;
}

/* --live <GitHub's answer in a file>: the real GitHub through this system's own requests (the Setup
 * workflow runs it). As a version before the newest release it also downloads that release's setup and checks it. A build
 * machine is often over GitHub's limit for questions (403, 429): then the answer comes from the file. */
static const char *g_answer;
static int live_fetch(const char *url, const char *ua, update_sink sink, void *ud) {
    const int status = update_system_fetch()(url, ua, sink, ud);
    fprintf(stderr, "live: %s: %d\n", url, status);
    if ((status != 403 && status != 429) || !strstr(url, "api.github.com") || !g_answer) return status;
    static char json[400000];
    FILE *f = fopen(g_answer, "rb");
    const size_t n = f ? fread(json, 1, sizeof json, f) : 0;
    if (f) fclose(f);
    fprintf(stderr, "live: over the limit; the answer from the file (%u bytes)\n", (unsigned)n);
    return n && sink(ud, json, n) ? 200 : -1;
}
static int live(void) {
    if (!update_system_fetch()) { fprintf(stderr, "live: no requests of its own on this system\n"); return 1; }
    update_init(".", "Plus2-RA1", live_fetch, NULL);
    update_as_old();
    update_check(0);
    for (int step = 0; step < 2; step++) {
        do { nap(); update_step(&I); } while (I.state == UP_CHECKING || I.state == UP_LOADING);
        fprintf(stderr, "live: state %d, newest \"%s\" %s\n", I.state, I.next, I.why);
        if (I.state != UP_FOUND) break;
        update_download();
    }
    const int ok = I.state == UP_READY && update_ready();
    remove(EXE);
    fprintf(stderr, "live: %s\n", ok ? "ok" : "FAILED");
    return !ok;
}

int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "--live")) { g_answer = argc > 2 ? argv[2] : NULL; return live(); }
    uint8_t sha[32];
    for (int i = 0; i < SIZE; i++) g_setup[i] = (uint8_t)(i * 7 + i / 251);
    po_sha256_once(g_setup, SIZE, sha);
    for (int i = 0; i < 32; i++) snprintf(g_sha + 2 * i, 3, "%02x", sha[i]);
    test_reading();

    start("Plus2");                                          /* a build that is no release of this fork: never asks */
    update_check(0); update_download();
    CHECK(settle() == UP_OFF && g_asked == 0);

    release("Plus2-RA3", NULL, NULL, NULL);
    start("Plus2-RA3");
    CHECK(settle() == UP_IDLE && g_asked == 0);              /* nothing by itself */
    update_download();
    CHECK(settle() == UP_IDLE && g_asked == 0);              /* nothing known to download */
    update_check(0);
    CHECK(settle() == UP_LATEST && !g_found && g_asked == 1);
    start("Plus2-RA4");                                      /* newer than the newest: not back */
    update_check(0);
    CHECK(settle() == UP_LATEST && !g_found);

    start("Plus2-RA3");                                      /* update_test=on: this version again, never an older one */
    update_as_old();
    update_check(0);
    CHECK(settle() == UP_FOUND && g_found == 1);
    start("Plus2-RA4");
    update_as_old();
    update_check(0);
    CHECK(settle() == UP_LATEST && !g_found);

    start("Plus2-RA2");
    update_check(0); update_check(0);                        /* twice at once is once */
    CHECK(settle() == UP_FOUND && g_found == 1 && g_asked == 1 && !strcmp(I.next, "Plus2-RA3") && !strcmp(I.now, "Plus2-RA2") && !strncmp(I.notes, "Bold", 4));
    CHECK(!there(EXE) && !update_ready());
    for (int k = 0; k < 4; k++) {                            /* cut off, changed, too long, no answer: thrown away */
        g_cut = k == 0; g_changed = k == 1; g_more = k == 2; g_status = k == 3 ? -1 : 200;
        update_download();
        CHECK(settle() == UP_FAILED && I.retry == UP_LOADING && I.why[0] && !there(EXE) && !there(EXE ".part") && !update_ready());
    }
    g_cut = g_changed = g_more = 0; g_status = 200;
    update_download();
    CHECK(settle() == UP_READY && I.percent == 100 && there(EXE) && !there(EXE ".part"));
    const char *p = update_ready();
    CHECK(p && !strcmp(p, EXE) && update_ready());
    FILE *f = fopen(EXE, "r+b");                             /* changed on the disk afterwards: not started */
    if (f) { fseek(f, 1234, SEEK_SET); fputc(g_setup[1234] ^ 1, f); fclose(f); }
    CHECK(!update_ready() && settle() == UP_FAILED && !there(EXE));
    update_download();
    CHECK(settle() == UP_READY);

    start("Plus2-RA3");                                      /* updated: the next start tidies up */
    CHECK(!there(EXE));
    static const int BAD[] = { -1, 403, 404, 500 };
    for (int k = 0; k < 4; k++) {
        g_status = BAD[k];
        update_check(0);
        CHECK(settle() == UP_FAILED && I.retry == UP_CHECKING && !g_found);
    }
    g_status = 200;
    update_check(100000);                                    /* closed while it waits: soon over, nothing asked */
    const int asked = g_asked;
    update_shutdown();
    CHECK(g_asked == asked);
    fprintf(stderr, "test_update: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
