/* RetroAchievements in casual mode (achievements.h). MIT License (see LICENSE at the repository root). */
#include "achievements.h"

#include "badges.h"
#include "notice.h"
#include "plus1_version.h"
#include "ui.h"

#include <rl_achievements.h>
#include <rl_retroachievements.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
static uint64_t now_ms(void) { return GetTickCount64(); }
static void nap(void) { Sleep(10); }
#else
#  include <time.h>
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}
static void nap(void) { const struct timespec t = { 0, 10000000 }; nanosleep(&t, NULL); }
#endif

/* The name RetroAchievements knows this program by (its User-Agent). This is a fork with its own name, so
 * that its requests are never taken for the original project's. */
#define CLIENT_NAME "InfinityPlus1-RA"

#define RGB_UNLOCK 0x80FF80u
#define RGB_INFO   0x80D0FFu
#define RGB_BAD    0xFF9040u

#define PSP_OWN_RAM 0x02000000u   /* the PSP-1000's 32 MB; what is above is the port's own (extram.c) */
#define CHALLENGES 4
#define POPS 8
#define POP_MS 6500u

/* The SDK's own requests (its rl_ra_http.c; WinHTTP, or the system's libcurl): the pictures go the same way. */
void rl__ra_http_builtin(const char *url, const char *post_data, const char *content_type,
                         const char *user_agent, rl_ra_http_done_fn done, void *token, void *ud);
static rl_ra_http_fn g_fetch = rl__ra_http_builtin;
void ach_fetch_with(rl_ra_http_fn fetch) { g_fetch = fetch; }

typedef struct { char title[80], desc[200], progress[24], badge[200]; unsigned points; int unlocked; } ach_row;

static struct {
    int      on;                  /* rl_ra_enable took it */
    int      have_iso;
    int      pause;
    void   (*log)(const char *fmt, ...);
    ach_row *row;
    int      n, cap, unlocked, dirty;
    int      typed;               /* the sign-in in flight was typed on the page (not the remembered one) */
    int      waiting;             /* the remembered sign-in had no connection: the SDK tries it again every minute */
    char     last_bad[200];       /* the last failure shown: the retries, one a minute, do not repeat it */
    uint64_t unlock_at;
    struct { char title[100], text[200], badge[200]; unsigned points; } pop[POPS];   /* unlocks to show, one after another */
    int      pops;
    uint64_t pop_at;              /* since when the first one shows */
    char     progress[64];
    struct { uint32_t id; char title[64]; } challenge[CHALLENGES];
} A;

/* ---- small helpers ------------------------------------------------------- */

uint32_t ach_read(uint32_t address, uint8_t *buffer, uint32_t n, void *ud) {
    (void)ud;
    if (!psp_mem.ram || address >= PSP_OWN_RAM || n > PSP_OWN_RAM - address) return 0;
    memcpy(buffer, psp_mem.ram + address, n);
    return n;
}

void ach_version(const char *release, char *out, size_t cap) {
    while (*release && !(*release >= '0' && *release <= '9')) release++;
    snprintf(out, cap, "%s", *release ? release : "0");
}

/* The overlay's font is ASCII: the usual typographic characters as their plain ones, one '?' for any other. */
void ach_ascii(const char *s, char *out, size_t cap) {
    static const struct { const char *u, *a; } T[] = {
        { "\xE2\x80\x98", "'" }, { "\xE2\x80\x99", "'" }, { "\xE2\x80\x9C", "\"" }, { "\xE2\x80\x9D", "\"" },
        { "\xE2\x80\x93", "-" }, { "\xE2\x80\x94", "-" }, { "\xE2\x80\xA6", "..." }, { "\xC2\xA0", " " },
        { "\xC3\xA9", "e" }, { "\xE2\x98\x85", "*" }, { "\xE2\x98\x86", "*" } };
    size_t n = 0;
    if (!cap) return;
    while (*s && n + 1 < cap) {
        const unsigned char c = (unsigned char)*s;
        if (c < 0x80) { out[n++] = c < 0x20 || c == 0x7F ? ' ' : (char)c; s++; continue; }
        const char *a = "?";
        size_t len = 1;
        while (((unsigned char)s[len] & 0xC0) == 0x80) len++;
        for (size_t i = 0; i < sizeof T / sizeof T[0]; i++)
            if (strlen(T[i].u) == len && !memcmp(s, T[i].u, len)) a = T[i].a;
        while (*a && n + 1 < cap) out[n++] = *a++;
        s += len;
    }
    out[n] = '\0';
}

/* The SDK takes UTF-8 paths; on Windows ours are in the system's code page. */
static void path_utf8(const char *path, char *out, size_t cap) {
#ifdef _WIN32
    wchar_t w[1024];
    if (MultiByteToWideChar(CP_ACP, 0, path, -1, w, 1024) &&
        WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL)) return;
#endif
    snprintf(out, cap, "%s", path);
}

/* ---- the achievement list ------------------------------------------------ */

static void list_one(const rl_ra_achievement_t *a, void *ud) {
    (void)ud;
    if (A.n == A.cap) {
        const int cap = A.cap ? A.cap * 2 : 128;
        ach_row *p = (ach_row *)realloc(A.row, sizeof *p * (size_t)cap);
        if (!p) return;
        A.row = p;
        A.cap = cap;
    }
    ach_row *r = &A.row[A.n++];
    ach_ascii(a->title, r->title, sizeof r->title);
    ach_ascii(a->description, r->desc, sizeof r->desc);
    ach_ascii(a->progress, r->progress, sizeof r->progress);
    snprintf(r->badge, sizeof r->badge, "%s", a->image_url ? a->image_url : "");
    r->points = a->points;
    r->unlocked = a->unlocked;
    A.unlocked += a->unlocked != 0;
}

void ach_list_refresh(void) {
    A.n = A.unlocked = A.dirty = 0;
    if (A.on) rl_ra_list(list_one, NULL);
}

static int menu_row(int i, menu_ra_row *out) {
    if (i < 0 || i >= A.n) return 0;
    out->title = A.row[i].title;
    out->desc = A.row[i].desc;
    out->progress = A.row[i].progress;
    out->points = A.row[i].points;
    out->unlocked = A.row[i].unlocked;
    out->id = i;
    return 1;
}

static const uint32_t *menu_badge(int id) { return id >= 0 && id < A.n ? badge_get(A.row[id].badge) : NULL; }
int ach_badges(void) { return badge_step(); }

/* ---- messages ------------------------------------------------------------ */

static void say(const char *text, unsigned ms, uint32_t rgb) {
    char line[256];
    snprintf(line, sizeof line, "RetroAchievements: %s", text);
    notice_post_rgb(line, ms, rgb);
}

static void say_bad(const char *text) {
    if (!strcmp(text, A.last_bad)) return;
    snprintf(A.last_bad, sizeof A.last_bad, "%s", text);
    say(text, 8000, RGB_BAD);
}

static void overlay_clear(void) {
    A.progress[0] = '\0';
    memset(A.challenge, 0, sizeof A.challenge);
}

static void on_notice(const rl_ra_notice_t *n, void *ud) {
    char title[100], text[200], line[256];
    (void)ud;
    ach_ascii(n->title, title, sizeof title);
    ach_ascii(n->text, text, sizeof text);
    if (A.log && n->kind != RL_RA_NOTICE_PROGRESS && n->kind != RL_RA_NOTICE_PROGRESS_HIDE)
        A.log("[achievements] %d: %s%s%s", n->kind, title, text[0] ? ": " : "", text);
    switch (n->kind) {
    case RL_RA_NOTICE_SIGNED_IN:
        A.typed = A.waiting = 0;
        A.last_bad[0] = '\0';
        say(text, 4000, RGB_INFO);
        if (!A.have_iso) say_bad("the game runs without a disc image, so it cannot be identified");
        break;
    case RL_RA_NOTICE_GAME_READY:
        A.last_bad[0] = '\0';
        A.dirty = 1;
        say(text, 6000, RGB_INFO);
        break;
    case RL_RA_NOTICE_UNLOCK:
        A.dirty = 1;
        A.unlock_at = now_ms();
        if (A.pops == POPS) {      /* more at once than anyone could read: as a message */
            snprintf(line, sizeof line, "unlocked %s (%u): %s", title, (unsigned)n->points, text);
            say(line, 8000, RGB_UNLOCK);
            break;
        }
        snprintf(A.pop[A.pops].title, sizeof A.pop[0].title, "%s", title);
        snprintf(A.pop[A.pops].text, sizeof A.pop[0].text, "%s", text);
        snprintf(A.pop[A.pops].badge, sizeof A.pop[0].badge, "%s", n->image_url ? n->image_url : "");
        badge_get(A.pop[A.pops].badge);      /* asked for now, to be there when it slides in */
        A.pop[A.pops].points = n->points;
        if (!A.pops++) A.pop_at = now_ms();
        break;
    case RL_RA_NOTICE_COMPLETED:
        say(title, 12000, RGB_UNLOCK);
        break;
    case RL_RA_NOTICE_PROGRESS:
        snprintf(A.progress, sizeof A.progress, "%.16s %.44s", text, title);
        break;
    case RL_RA_NOTICE_PROGRESS_HIDE:
        A.progress[0] = '\0';
        break;
    case RL_RA_NOTICE_CHALLENGE_SHOW:
        for (int i = 0; i < CHALLENGES; i++)
            if (!A.challenge[i].id) {
                A.challenge[i].id = n->id;
                snprintf(A.challenge[i].title, sizeof A.challenge[i].title, "%.60s", title);
                break;
            }
        break;
    case RL_RA_NOTICE_CHALLENGE_HIDE:
        for (int i = 0; i < CHALLENGES; i++) if (A.challenge[i].id == n->id) A.challenge[i].id = 0;
        break;
    case RL_RA_NOTICE_RECONNECTED:
        A.last_bad[0] = '\0';
        say(text, 4000, RGB_INFO);
        break;
    case RL_RA_NOTICE_SIGN_IN_FAILED:
        if (!A.typed) A.waiting = 1;
        A.typed = 0;
        say_bad(text);
        break;
    case RL_RA_NOTICE_SIGN_IN_AGAIN:
        A.waiting = 0;
        say_bad(text);
        break;
    default:   /* an unknown copy, a server error, offline */
        say_bad(text);
        break;
    }
}

static void on_log(const char *line, void *ud) {
    (void)ud;
    if (A.log) A.log("[achievements] %s", line);
}

/* The first of the unlocks to show: slides in at the top right, stays, slides out; then the next one. */
static void pop_draw(const ui *u) {
    const uint64_t t = now_ms() - A.pop_at;
    if (t >= POP_MS) {
        memmove(A.pop, A.pop + 1, sizeof A.pop - sizeof A.pop[0]);
        A.pops--;
        A.pop_at = now_ms();
        return;
    }
    const float w = 212.0f, h = 38.0f, part = t < 250 ? (float)t / 250.0f : t > POP_MS - 250 ? (float)(POP_MS - t) / 250.0f : 1.0f;
    const float x = 480.0f - (w + 10.0f) * part * (2.0f - part), y = 10.0f;
    char line[40];
    ui_panel(u, x, y, w, h);
    ui_badge_picture(u, x + 20.0f, y + h / 2, 13.5f, 1, badge_get(A.pop[0].badge), BADGE_SIZE);
    ui_text(u, UI_BOLD, 7.2f, x + 40.0f, y + 5.4f, "Achievement unlocked", UI_CYAN);
    snprintf(line, sizeof line, "%u pts", A.pop[0].points);
    ui_text_right(u, UI_BOLD, 7.6f, x + w - 11.0f, y + 5.2f, line, UI_AMBER);
    ui_text_cut(u, UI_BOLD, 9.4f, x + 40.0f, y + 14.6f, w - 51.0f, A.pop[0].title, UI_WHITE);
    ui_text_cut(u, UI_REGULAR, 7.6f, x + 40.0f, y + 26.4f, w - 51.0f, A.pop[0].text, UI_DIM);
}

static void line_draw(const ui *u, float *y, const char *text, uint32_t c) {
    const float w = ui_width(UI_BOLD, 7.8f, text) + 14.0f;
    ui_box(u, 6.0f, *y - 12.0f, w, 12.0f, 0, 3.5f, 0, 3.5f, 0xD0123158u, 0xD0081A36u, UI_EDGE_LO, 0.5f);
    ui_text(u, UI_BOLD, 7.8f, 13.0f, *y - 8.8f, text, c);
    *y -= 14.0f;
}

static int lines_shown(int hud) {
    if (!A.on || A.pause || !hud) return 0;
    for (int i = 0; i < CHALLENGES; i++) if (A.challenge[i].id) return 1;
    return A.progress[0] != 0;
}

int ach_drawing(int hud) { return A.pops > 0 ? 2 : lines_shown(hud); }

void ach_draw(menu_image *im, int hud) {
    const ui u = ui_on(im);
    float y = 266.0f;
    if (lines_shown(hud)) {
        if (A.progress[0]) line_draw(&u, &y, A.progress, UI_WHITE);
        for (int i = 0; i < CHALLENGES; i++) {
            if (!A.challenge[i].id) continue;
            char line[72];
            snprintf(line, sizeof line, "Challenge: %.60s", A.challenge[i].title);
            line_draw(&u, &y, line, UI_AMBER);
        }
    }
    if (A.pops) pop_draw(&u);
}

/* ---- running it ---------------------------------------------------------- */

void ach_init(const char *profile_dir, const char *iso, void (*log)(const char *fmt, ...)) {
    char path[2100], version[24];
    A.log = log;
    A.have_iso = iso && iso[0];
    ach_version(PLUS1_VERSION, version, sizeof version);
    rl_ach_init("psp", ach_read, NULL);
    rl_ra_on_notice(on_notice, NULL);
    rl_ra_on_log(on_log, NULL);
    path_utf8(profile_dir, path, sizeof path);
    rl_ra_set_data_dir(path);
    A.on = rl_ra_enable(CLIENT_NAME, version);
    if (!A.on) {
        if (log) log("[achievements] not available (on Linux: is libcurl installed?)");
        return;
    }
    if (log) log("[achievements] ready as %s", rl_ra_user_agent());
    badge_init(profile_dir, g_fetch, NULL, rl_ra_user_agent());
    if (A.have_iso) {   /* read only once the player is signed in */
        path_utf8(iso, path, sizeof path);
        rl_ra_load_game_file(path);
    }
}

void ach_pause(int why) {
    if (why == A.pause) return;
    /* What changed meanwhile must not count: every rule has to be false once more before it can fire. */
    if (!why) rl_ra_reset();
    rl_ra_hold(why != ACH_PAUSE_NONE);
    A.pause = why;
    overlay_clear();
    if (A.log) A.log("[achievements] %s", why == ACH_PAUSE_PLUGINS ? "paused: a plugin is on"
                                        : why == ACH_PAUSE_RATES ? "paused: the server's rates are not the game's own" : "checked again");
    if (why && rl_ra_status() == RL_RA_ACTIVE)
        say(why == ACH_PAUSE_PLUGINS ? "paused while a plugin is on" : "paused while this server's rates are not the game's own", 6000, RGB_INFO);
}

void ach_vblank(void) {
    if (!A.on) return;
    rl_ach_frame();
    if (A.dirty) ach_list_refresh();
}

void ach_reboot(void) {
    rl_ra_reset();
    overlay_clear();
}

void ach_shutdown(void) {
    if (A.on && A.unlock_at)   /* an unlock from just now: a moment to reach the server */
        while (now_ms() - A.unlock_at < 2000) { rl_ra_idle(); nap(); }
    rl_ach_shutdown();
    badge_shutdown();
    free(A.row);
    memset(&A, 0, sizeof A);
}

/* ---- the settings page --------------------------------------------------- */

void ach_to_menu(menu_state *m) {
    const int st = rl_ra_status();
    const int in = st == RL_RA_SIGNED_IN || st == RL_RA_LOADING || st == RL_RA_ACTIVE || st == RL_RA_NO_GAME;
    menu_ra_signed_in(m, in);
    m->ra_n = st == RL_RA_ACTIVE ? A.n : 0;
    m->ra_row = menu_row;
    m->ra_badge = menu_badge;
    if (in) {
        char user[40];
        ach_ascii(rl_ra_user(), user, sizeof user);
        snprintf(m->ra_who, sizeof m->ra_who, "%.24s", user);
    } else snprintf(m->ra_who, sizeof m->ra_who, "%s", st == RL_RA_OFF ? "Not available" : st == RL_RA_SIGNING_IN ? "Signing in..."
                                                            : A.waiting ? "Saved; no connection yet" : "");
    if (st == RL_RA_ACTIVE && A.pause) snprintf(m->ra_state, sizeof m->ra_state, "%s", A.pause == ACH_PAUSE_PLUGINS ? "Paused: plugin on" : "Paused: server rates");
    else if (st == RL_RA_ACTIVE) snprintf(m->ra_state, sizeof m->ra_state, "%d of %d", A.unlocked, A.n);
    else snprintf(m->ra_state, sizeof m->ra_state, "%s", st == RL_RA_LOADING ? "Loading..." : st == RL_RA_NO_GAME ? "None for this disc"
                                                        : in && !A.have_iso ? "No disc image" : in ? "Waiting..." : "");
}

void ach_from_menu(menu_state *m) {
    if (m->net_changed != MENU_RA_SIGN || !A.on) return;
    if (m->ra_in) {
        rl_ra_logout();
        A.waiting = 0;
        overlay_clear();
        ach_list_refresh();
    } else {
        A.last_bad[0] = '\0';
        A.typed = 1;
        if (m->ra_user[0] && m->ra_password[0]) A.waiting = 0;   /* else nothing is sent, and the remembered one goes on */
        rl_ra_login(m->ra_user, m->ra_password);
    }
    memset(m->ra_password, 0, sizeof m->ra_password);   /* never kept */
    ach_to_menu(m);
}
