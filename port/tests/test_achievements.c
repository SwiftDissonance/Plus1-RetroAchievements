/* RetroAchievements (host/achievements.c) against a pretend server: the game known by its disc image, the
 * PSP's memory at RetroAchievements' addresses, casual unlocks, the pause for plugins, the settings page.
 * MIT License (see LICENSE at the repository root). */
#include "achievements.h"
#include "badges.h"

#include <rl_retroachievements.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_fail, g_run;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

#define ISO "test_achievements.iso"
#define DISC_MD5 "382d29b67c8949aea5f449f9ccdbc02f"   /* of the made-up PARAM.SFO and EBOOT.BIN below */

/* ---- a disc image with only what identifies it ---- */
static uint8_t g_iso[2048 * 30];
static void both32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) { p[i] = (uint8_t)(v >> 8 * i); p[7 - i] = (uint8_t)(v >> 8 * i); } }
static uint8_t *dir_entry(uint8_t *p, const char *name, int nlen, uint32_t sector, uint32_t size, int dir) {
    const int len = (33 + nlen + 1) & ~1;
    p[0] = (uint8_t)len;
    both32(p + 2, sector);
    both32(p + 10, size);
    p[25] = dir ? 2 : 0;
    p[28] = p[31] = 1;
    p[32] = (uint8_t)nlen;
    memcpy(p + 33, name, (size_t)nlen);
    return p + len;
}
static uint8_t *dir_start(uint32_t sector, uint32_t parent) {
    uint8_t *p = dir_entry(g_iso + 2048 * sector, "\0", 1, sector, 2048, 1);
    return dir_entry(p, "\1", 1, parent, 2048, 1);
}
static int make_iso(void) {
    uint8_t *v = g_iso + 2048 * 16;
    v[0] = 1; memcpy(v + 1, "CD001", 5); v[6] = 1;
    both32(v + 80, 30);
    v[128 + 1] = v[128 + 2] = 8;
    dir_entry(v + 156, "\0", 1, 18, 2048, 1);
    v[2048] = 255; memcpy(v + 2049, "CD001", 5);
    dir_entry(dir_start(18, 18), "PSP_GAME", 8, 19, 2048, 1);
    uint8_t *p = dir_entry(dir_start(19, 18), "PARAM.SFO", 9, 21, 300, 0);
    dir_entry(p, "SYSDIR", 6, 20, 2048, 1);
    dir_entry(dir_start(20, 19), "EBOOT.BIN", 9, 22, 5000, 0);
    memset(g_iso + 2048 * 21, 'S', 300);
    for (int i = 0; i < 5000; i++) g_iso[2048 * 22 + i] = (uint8_t)(i * 7);
    FILE *f = fopen(ISO, "wb");
    if (!f) return 0;
    const int ok = fwrite(g_iso, 1, sizeof g_iso, f) == sizeof g_iso;
    return fclose(f) == 0 && ok;
}

/* ---- the server ---- */
static char g_ua[320];
static int g_requests, g_sets, g_awards, g_hardcore, g_last_award;
static int has(const char *s, const char *part) { return s && strstr(s, part) != NULL; }
#define ACH(id, title, desc, mem, pts) "{\"ID\":" #id ",\"Title\":\"" title "\",\"Description\":\"" desc "\",\"Flags\":3,\"Points\":" #pts \
    ",\"MemAddr\":\"" mem "\",\"Author\":\"A\",\"BadgeName\":\"1\",\"Created\":1,\"Modified\":1}"
static const uint8_t PICTURE[] = {   /* a PNG, 64 x 64: red at the left, blue at the right */
    137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 64, 0, 0, 0, 64,
    1, 3, 0, 0, 0, 144, 167, 227, 157, 0, 0, 0, 6, 80, 76, 84, 69, 200, 40, 40, 40, 40, 200, 50,
    87, 53, 114, 0, 0, 0, 26, 73, 68, 65, 84, 120, 218, 99, 100, 96, 96, 96, 248, 207, 192, 192, 192, 196,
    0, 5, 163, 140, 81, 6, 241, 12, 0, 203, 35, 1, 127, 152, 24, 205, 73, 0, 0, 0, 0, 73, 69, 78,
    68, 174, 66, 96, 130,
};
static int g_pictures, g_unsent, g_bad_picture, g_missing;
static char g_picture_url[8][120];
static void pictures(const char *url, const char *post, const char *ctype, const char *ua, rl_ra_http_done_fn done, void *token, void *ud) {
    (void)ctype; (void)ud;
    CHECK(!post && !strncmp(ua, "InfinityPlus1-RA/", 17));
    snprintf(g_picture_url[g_pictures % 8], sizeof g_picture_url[0], "%s", url);
    g_pictures++;
    if (g_unsent) done(token, -1, NULL, 0);
    else if (g_missing) done(token, 404, "gone", 4);
    else if (g_bad_picture) done(token, 200, "<html>", 6);
    else done(token, 200, (const char *)PICTURE, sizeof PICTURE);
}
static int there(const char *path) { FILE *f = fopen(path, "rb"); if (f) fclose(f); return f != NULL; }

/* The pictures by themselves (badges.c). */
static void test_badges(void) {
    char n[80];
    const char *const U = "https://media.example/Badge/77.png";
    CHECK(badge_file("https://media.retroachievements.org/Badge/12345_lock.png", n, sizeof n) && !strcmp(n, "12345_lock.png"));
    CHECK(!badge_file("https://x/a/../../evil.exe", n, sizeof n) && !badge_file("https://x/..%2Fa.png", n, sizeof n) && !badge_file("https://x/a\\b.png", n, sizeof n));
    CHECK(!badge_file("file:///etc/a.png", n, sizeof n) && !badge_file("https://x/.png", n, sizeof n) && !badge_file("https://x/a.png?b=1", n, sizeof n) && !badge_file("", n, sizeof n));
    remove("ra_badges/77.png");
    badge_init(".", pictures, NULL, "InfinityPlus1-RA/1");
    CHECK(!badge_get("") && !badge_get(NULL) && !badge_get("file:///a.png") && badge_step() == 0 && g_pictures == 0);
    CHECK(!badge_get(U) && g_pictures == 0);                 /* asked for with the frame, not at once */
    CHECK(badge_step() == 0 && g_pictures == 1 && badge_step() == 1);
    const uint32_t *px = badge_get(U);
    CHECK(px && px[0] == 0xFFC82828u && px[63] == 0xFF2828C8u && there("ra_badges/77.png"));
    badge_shutdown();
    badge_init(".", pictures, NULL, "InfinityPlus1-RA/1");
    CHECK(badge_get(U) && badge_step() == 1 && g_pictures == 1);   /* from the folder: not asked for again */
    badge_shutdown();
    FILE *f = fopen("ra_badges/77.png", "wb");                      /* broken on the disk: fetched again */
    if (f) { fputs("junk", f); fclose(f); }
    badge_init(".", pictures, NULL, "InfinityPlus1-RA/1");
    CHECK(!badge_get(U)); badge_step(); badge_step();
    CHECK(badge_get(U) && g_pictures == 2);
    badge_shutdown();
    remove("ra_badges/77.png");
    for (int k = 0; k < 3; k++) {                                   /* not a picture, not there, no connection */
        g_bad_picture = k == 0; g_missing = k == 1; g_unsent = k == 2;
        g_pictures = 0;
        badge_init(".", pictures, NULL, "InfinityPlus1-RA/1");
        for (int i = 0; i < 20; i++) { CHECK(!badge_get(U)); badge_step(); }
        CHECK(g_pictures == 1 && !there("ra_badges/77.png"));       /* not again and again */
        badge_shutdown();
    }
    g_bad_picture = g_missing = g_unsent = g_pictures = 0;
    badge_init(".", pictures, NULL, "InfinityPlus1-RA/1");
    badge_get(U); badge_step(); badge_shutdown();                   /* an answer after the end is dropped */
    badge_init(".", pictures, NULL, "InfinityPlus1-RA/1");
    CHECK(badge_step() == 0);
    badge_shutdown();
    remove("ra_badges/77.png");
    g_pictures = 0;
}

static int g_offline;
static void server(const char *url, const char *post, const char *ctype, const char *ua, rl_ra_http_done_fn done, void *token, void *ud) {
    static char set[8192], award[160];
    const char *body = "{\"Success\":true}";
    int status = 200;
    (void)url; (void)ctype; (void)ud;
    g_requests++;
    if (g_offline) { done(token, -1, NULL, 0); return; }
    snprintf(g_ua, sizeof g_ua, "%s", ua);
    if (has(post, "r=login2")) {
        if (has(post, "p=right") || has(post, "t=TOK123")) body = "{\"Success\":true,\"User\":\"Player\",\"Token\":\"TOK123\",\"Score\":0,\"SoftcoreScore\":0,\"Messages\":0}";
        else { status = 401; body = "{\"Success\":false,\"Error\":\"Invalid user/password\",\"Status\":401,\"Code\":\"invalid_credentials\"}"; }
    } else if (has(post, "r=achievementsets")) {
        g_sets++;
        if (has(post, "m=" DISC_MD5)) {
            size_t n = (size_t)snprintf(set, sizeof set, "{\"Success\":true,\"GameId\":18762,\"Title\":\"PSP2i\",\"ConsoleId\":41,\"ImageIconUrl\":\"\","
                "\"RichPresenceGameId\":18762,\"RichPresencePatch\":\"\",\"Sets\":[{\"AchievementSetId\":1,\"GameId\":18762,\"Title\":null,\"Type\":\"core\",\"ImageIconUrl\":\"\",\"Achievements\":["
                ACH(1, "It\xE2\x80\x99s a start", "Reach level 3", "0xH800010=3", 5) ","
                ACH(2, "While paused", "Not with a plugin", "0xH800011=7", 10) ","
                ACH(3, "Pointers", "Through a pointer", "I:0xX800020&33554431_0xH000004=9", 25));
            for (int i = 4; i <= 20; i++)
                n += (size_t)snprintf(set + n, sizeof set - n, "," "{\"ID\":%d,\"Title\":\"Filler %d\",\"Description\":\"Never\",\"Flags\":3,\"Points\":1,"
                    "\"MemAddr\":\"0xH800030=99\",\"Author\":\"A\",\"BadgeName\":\"1\",\"Created\":1,\"Modified\":1}", i, i);
            snprintf(set + n, sizeof set - n, "],\"Leaderboards\":[]}]}");
            body = set;
        } else { status = 404; body = "{\"Success\":false,\"Error\":\"Unknown game\",\"Code\":\"not_found\",\"Status\":404}"; }
    } else if (has(post, "r=startsession")) body = "{\"Success\":true,\"Unlocks\":[],\"HardcoreUnlocks\":[]}";
    else if (has(post, "r=awardachievement")) {
        g_awards++;
        if (!has(post, "h=0")) g_hardcore++;
        g_last_award = atoi(strstr(post, "a=") + 2);
        for (const char *p = post; (p = strstr(p, "a=")) != NULL; p++) if (p > post && p[-1] == '&') g_last_award = atoi(p + 2);
        snprintf(award, sizeof award, "{\"Success\":true,\"Score\":0,\"SoftcoreScore\":5,\"AchievementID\":%d,\"AchievementsRemaining\":9}", g_last_award);
        body = award;
    }
    done(token, status, body, strlen(body));
}

static void frames(int n) { while (n-- > 0) { ach_vblank(); ach_badges(); } }
static void press(menu_state *m, uint32_t b) {
    if (menu_update(m, b, 0) & MFX_NETWORK) ach_from_menu(m);
    menu_update(m, 0, 0);
    ach_to_menu(m);
}
static void type(menu_state *m, const char *s) {
    press(m, MI_CONFIRM);
    CHECK(menu_editing(m));
    for (; *s; s++) menu_char(m, *s);
    if (menu_char(m, MENU_CH_ENTER) & MFX_NETWORK) ach_from_menu(m);
}

/* PSP2I_MENU_SHOT=<folder>: the pages as pictures, to look at */
static void shot(const menu_state *m, const char *name) {
    enum { W = 960, H = 544 };
    static uint32_t px[W * H];
    menu_image im = { px, W, H, 0 };
    for (int i = 0; i < W * H; i++) px[i] = 0xFF406080u;
    ach_draw(&im, 1);
    menu_draw(m, &im, 60, "F1");
    const char *dir = getenv("PSP2I_MENU_SHOT");
    char path[600];
    if (!dir) return;
    snprintf(path, sizeof path, "%s/%s.ppm", dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6 960 544 255\n");
    for (int i = 0; i < W * H; i++) { fputc(px[i] >> 16 & 255, f); fputc(px[i] >> 8 & 255, f); fputc(px[i] & 255, f); }
    fclose(f);
}

static void test_small(void) {
    char t[64];
    ach_version("Plus2", t, sizeof t);       CHECK(!strcmp(t, "2"));
    ach_version("Plus12.1-b", t, sizeof t);  CHECK(!strcmp(t, "12.1-b"));
    ach_version("Plus", t, sizeof t);        CHECK(!strcmp(t, "0"));
    ach_ascii("It\xE2\x80\x99s \xE2\x88\x9E+1\n", t, sizeof t); CHECK(!strcmp(t, "It's ?+1 "));
    ach_ascii("abc", t, 3);                  CHECK(!strcmp(t, "ab"));
    ach_ascii("\xE2\x80", t, sizeof t);      CHECK(!strcmp(t, "?"));

    uint8_t b[4] = { 0 };
    psp_write32(0x08800010u, 0x04030201u);
    CHECK(ach_read(0x800010u, b, 4, NULL) == 4 && b[0] == 1 && b[3] == 4);
    CHECK(ach_read(0x1FFFFFFu, b, 1, NULL) == 1);
    CHECK(ach_read(0x1FFFFFFu, b, 4, NULL) == 0);      /* past the PSP's 32 MB: the port's own memory */
    CHECK(ach_read(0x2000000u, b, 1, NULL) == 0);
    CHECK(ach_read(0xFFFFFFFFu, b, 4, NULL) == 0);
    psp_write32(0x08800010u, 0);
}

int main(void) {
    menu_state m;
    menu_ra_row r;
    if (psp_mem_init() != 0 || !make_iso()) { fprintf(stderr, "test_achievements: no memory or no " ISO "\n"); return 1; }
    remove("retroachievements.json");
    test_small();
    test_badges();
    remove("ra_badges/1.png"); remove("ra_badges/1_lock.png");

    ach_fetch_with(pictures);
    rl_ra_set_http(server, NULL);
    ach_init(".", ISO, NULL);
    CHECK(rl_ra_status() == RL_RA_SIGNED_OUT);
    frames(200);
    CHECK(g_requests == 0);                             /* nobody signed in: nothing sent */

    menu_init(&m, 60, 0);
    ach_to_menu(&m);
    press(&m, MI_TOGGLE);
    while (m.sel != MENU_RA) press(&m, MI_DOWN);
    press(&m, MI_CONFIRM);
    CHECK(m.page == MENU_PAGE_RA && m.sel == MENU_RA_USER);
    type(&m, "Player");
    press(&m, MI_DOWN);
    type(&m, "wrong!");
    CHECK(!strcmp(m.ra_password, "wrong!") && !strstr(m.net_buf, "wrong"));
    shot(&m, "signin");
    press(&m, MI_DOWN);
    CHECK(m.sel == MENU_RA_SIGN);
    press(&m, MI_CONFIRM);
    CHECK(!m.ra_password[0]);                           /* wiped once used */
    frames(3); ach_to_menu(&m);
    CHECK(rl_ra_status() == RL_RA_SIGNED_OUT && !m.ra_in && g_sets == 0);

    press(&m, MI_UP);
    type(&m, "right");
    press(&m, MI_DOWN);
    press(&m, MI_CONFIRM);
    frames(10); ach_to_menu(&m);
    CHECK(rl_ra_status() == RL_RA_ACTIVE);              /* the disc image's fingerprint was the right one */
    CHECK(m.ra_in && !strcmp(m.ra_who, "Player") && !strcmp(m.ra_state, "0 of 20"));
    CHECK(menu_is_hidden(&m, MENU_RA_USER) && menu_is_hidden(&m, MENU_RA_PASSWORD) && m.sel == MENU_RA_SIGN);
    CHECK(!strncmp(g_ua, "InfinityPlus1-RA/", 17) && g_ua[17] >= '0' && g_ua[17] <= '9');
    {
        char buf[300] = "";
        FILE *f = fopen("retroachievements.json", "rb");
        CHECK(f != NULL);
        if (f) { buf[fread(buf, 1, sizeof buf - 1, f)] = 0; fclose(f); }
        CHECK(strstr(buf, "TOK123") && !strstr(buf, "right"));
    }
    shot(&m, "signedin");

    /* an unlock from the PSP's memory, once, in casual mode */
    psp_write8(0x08800010u, 3);
    frames(5);
    CHECK(g_awards == 1 && g_last_award == 1 && g_hardcore == 0);
    CHECK(g_pictures == 1 && has(g_picture_url[0], "/Badge/1.png") && ach_badges() == 1);   /* its picture; none before */
    CHECK(ach_drawing(1) == 2 && ach_drawing(0) == 2);   /* the unlock slides in, HUD or not */
    if (getenv("PSP2I_MENU_SHOT")) {
        const clock_t t = clock();
        while (clock() - t < CLOCKS_PER_SEC / 2) { }
        const int open = m.open;
        m.open = 0; shot(&m, "unlock"); m.open = open;
    }
    psp_write8(0x08800010u, 0); frames(5);
    psp_write8(0x08800010u, 3); frames(5);
    CHECK(g_awards == 1);

    /* paused: nothing fires, nor for what is so when it goes on; only when it comes about again */
    ach_pause(ACH_PAUSE_PLUGINS);
    psp_write8(0x08800011u, 7);
    frames(10); ach_to_menu(&m);
    CHECK(g_awards == 1 && !strcmp(m.ra_state, "Paused: plugin on"));
    ach_pause(ACH_PAUSE_NONE);
    frames(10);
    CHECK(g_awards == 1);
    psp_write8(0x08800011u, 0); frames(5);
    psp_write8(0x08800011u, 7); frames(5);
    CHECK(g_awards == 2 && g_last_award == 2);

    /* through a pointer; a pointer into the port's own memory does no harm */
    psp_write32(0x08800020u, 0x0A000100u); frames(3);
    psp_write32(0x08800020u, 0x08900000u); psp_write8(0x08900004u, 9); frames(5);
    CHECK(g_awards == 3 && g_last_award == 3);

    /* the list page */
    ach_to_menu(&m);
    CHECK(!strcmp(m.ra_state, "3 of 20"));
    press(&m, MI_DOWN);
    CHECK(m.sel == MENU_RA_LIST);
    press(&m, MI_CONFIRM);
    CHECK(m.page == MENU_PAGE_RA_LIST && m.sel == MENU_RA_FIRST && m.ra_first == 0);
    int own = 0;
    for (int i = 0; m.ra_row(i, &r); i++) own += r.unlocked && !strcmp(r.title, "It's a start") && r.points == 5;
    CHECK(own == 1);
    CHECK(!m.ra_row(-1, &r) && !m.ra_row(20, &r));
    shot(&m, "list");                                   /* drawing the rows asks for the locked ones' picture */
    frames(3);
    CHECK(g_pictures == 2 && has(g_picture_url[1], "/Badge/1_lock.png") && ach_badges() == 2);
    CHECK(menu_ra_at(&m, 0, &r) && m.ra_badge(r.id) && menu_ra_at(&m, 19, &r) && m.ra_badge(r.id) && !m.ra_badge(-1) && !m.ra_badge(20));
    shot(&m, "list");
    for (int i = 0; i < 19; i++) press(&m, MI_DOWN);
    CHECK(m.sel == MENU_RA_FIRST + MENU_RA_ROWS - 1 && m.ra_first == 20 - MENU_RA_ROWS);
    press(&m, MI_DOWN);
    CHECK(m.sel == MENU_RA_FIRST && m.ra_first == 0);   /* round */
    press(&m, MI_UP);
    CHECK(m.sel == MENU_RA_FIRST + MENU_RA_ROWS - 1 && m.ra_first == 20 - MENU_RA_ROWS);
    /* the tabs: all with the unlocked ones first, the unlocked ones, the locked ones */
    m.sel = MENU_RA_FIRST; m.ra_first = 0;
    for (int i = 0; i < 20; i++) CHECK(menu_ra_at(&m, i, &r) && (r.unlocked != 0) == (i < 3));
    CHECK(!menu_ra_at(&m, 20, &r) && !menu_ra_at(&m, -1, &r));
    CHECK(menu_ra_count(&m, RA_ALL) == 20 && menu_ra_count(&m, RA_UNLOCKED) == 3 && menu_ra_count(&m, RA_LOCKED) == 17);
    press(&m, MI_RIGHT);
    CHECK(m.ra_tab == RA_UNLOCKED && m.sel == MENU_RA_FIRST);
    for (int i = 0; i < 3; i++) CHECK(menu_ra_at(&m, i, &r) && r.unlocked);
    CHECK(!menu_ra_at(&m, 3, &r));
    press(&m, MI_DOWN); press(&m, MI_DOWN);
    CHECK(m.sel == MENU_RA_FIRST + 2);
    press(&m, MI_DOWN);
    CHECK(m.sel == MENU_RA_FIRST && m.ra_first == 0);
    shot(&m, "list_unlocked");
    press(&m, MI_RIGHT);
    CHECK(m.ra_tab == RA_LOCKED);
    for (int i = 0; i < 17; i++) CHECK(menu_ra_at(&m, i, &r) && !r.unlocked);
    press(&m, MI_RIGHT);
    CHECK(m.ra_tab == RA_ALL);
    press(&m, MI_LEFT);
    CHECK(m.ra_tab == RA_LOCKED);
    menu_touch(&m, 480, 272, (int)(MENU_RIGHT_X + 6 + MENU_TAB_W + 10), (int)MENU_TABS_Y + 5);
    CHECK(m.ra_tab == RA_UNLOCKED && m.page == MENU_PAGE_RA_LIST);
    press(&m, MI_BACK);
    CHECK(m.page == MENU_PAGE_RA && m.sel == MENU_RA_LIST);

    /* started without a connection: the sign-in is kept, and the page says so */
    ach_shutdown();
    g_offline = 1;
    ach_init(".", ISO, NULL);
    frames(10); ach_to_menu(&m);
    CHECK(rl_ra_status() == RL_RA_SIGNED_OUT && !m.ra_in && !strcmp(m.ra_who, "Saved; no connection yet"));
    while (m.sel != MENU_RA_SIGN) press(&m, MI_UP);
    m.ra_user[0] = '\0';
    press(&m, MI_CONFIRM); frames(3); ach_to_menu(&m);    /* nothing typed: nothing changes */
    CHECK(!strcmp(m.ra_who, "Saved; no connection yet"));
    shot(&m, "offline");
    g_offline = 0;

    /* started again: signed in with the token, the same game; then signed out: forgotten */
    ach_shutdown();
    ach_init(".", ISO, NULL);
    CHECK(rl_ra_status() == RL_RA_SIGNING_IN);
    frames(10); ach_to_menu(&m);
    CHECK(rl_ra_status() == RL_RA_ACTIVE && m.ra_in);
    while (m.sel != MENU_RA_SIGN) press(&m, MI_UP);
    press(&m, MI_CONFIRM);
    CHECK(rl_ra_status() == RL_RA_SIGNED_OUT && !m.ra_in && !menu_is_hidden(&m, MENU_RA_USER) && m.ra_n == 0);
    FILE *f = fopen("retroachievements.json", "rb");
    CHECK(f == NULL);
    if (f) fclose(f);
    ach_shutdown();

    remove("ra_badges/1.png"); remove("ra_badges/1_lock.png"); remove("ra_badges");
    remove("retroachievements.json");
    remove(ISO);
    psp_mem_free();
    fprintf(stderr, "test_achievements: %d checks, %d failed\n", g_run, g_fail);
    return g_fail != 0;
}
