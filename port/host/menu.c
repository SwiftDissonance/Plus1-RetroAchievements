
#include "menu.h"
#include "icons.h"
#include "update.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define plugin_at    menu_plugin_at
#define plugin_count menu_plugin_count
#define is_password  menu_is_password
#define opens_page   menu_opens_page

#define REPEAT_DELAY 20
#define REPEAT_EVERY  6

void menu_init(menu_state *m, int fps, int show_fps) {
    memset(m, 0, sizeof *m);
    m->fps = fps >= 120 ? 120 : fps == 60 || fps == FPS_60_EXPERIMENTAL ? 60 : 30;
    m->show_fps = show_fps != 0;
    m->pc_typing = 1;
    m->res = RES_DEFAULT;
    for (int k = 0; k < VOL_N; k++) m->vol[k] = VOL_STEPS;
    m->att = ATT_DEFAULT;
    m->touch_alpha = TOUCH_ALPHA_DEFAULT;
    m->rs_on = 1;
    m->gpu_vertex = 1;
    m->fps_fixes = 1;
    m->d3d_scale = m->d3d_scale_now = 1;
    m->crop = 1;
    m->bubbles = 100;
    m->hud_size = 100;
    m->multipliers = 1;
    m->timer = 1;
    key_binds_default(&m->keys);
    pad_binds_default(&m->pad);
    menu_hide(m, MENU_D3D_SCALE);              /* shown by the Windows host while Direct3D 11 runs */
    menu_hide(m, MENU_FXAA);                   /* shown by the Windows host when its window output can do it */
    menu_hide(m, MENU_CROP);                   /* the same */
    menu_hide(m, MENU_TEX_SCALE);              /* shown by the Windows host with Direct3D 11 or OpenGL */
    menu_hide(m, MENU_AUTO_HDR);               /* the same */
    menu_hide(m, MENU_TOUCH_COLOR);
    menu_hide(m, MENU_EN_VOICES);              /* shown by the host when english_voices/ is there */
    menu_hide(m, MENU_TOUCH_ALPHA);
    menu_hide(m, MENU_UPDATE);                 /* shown by the host in a build that can update itself */
    menu_hide(m, MENU_PLUGINS);                /* both shown by the host with plugins_menu=on in Plus1.ini */
    menu_hide(m, MENU_PLUGIN_SETTINGS);
}

void menu_hide(menu_state *m, int item) { if (item >= 0 && item < MENU_ITEMS) m->hidden[item] = 1; }
void menu_hide_none(menu_state *m) { memset(m->hidden, 0, sizeof m->hidden); }
int  menu_is_hidden(const menu_state *m, int item) { return item >= 0 && item < MENU_ITEMS && m->hidden[item]; }


int menu_ini_switch(const char *line, const char *key, int *v) {
    const size_t n = strlen(key);
    if (strncmp(line, key, n)) return 0;
    *v = !strncmp(line + n, "on", 2);
    return 1;
}

/* SPEECH BUBBLES and HUD SIZE: a list of sizes, the largest first. */
static const int BUBBLE_PCT[] = { 100, 90, 80, 70, 60, 50, 40, 30, 25, 20 };
static const int HUD_PCT[] = { 100, 95, 90, 85, 80, 75, 70, 65, 60, 55, 50 };
enum { BUBBLE_PCT_N = sizeof BUBBLE_PCT / sizeof BUBBLE_PCT[0], HUD_PCT_N = sizeof HUD_PCT / sizeof HUD_PCT[0] };

static int size_at(const int *sizes, int n, int pct) {
    int best = 0;
    for (int i = 1; i < n; i++)
        if (abs(sizes[i] - pct) < abs(sizes[best] - pct)) best = i;
    return best;
}

static int size_parse(const int *sizes, int n, const char *s) {
    const int pct = atoi(s);
    return pct <= 0 || pct > 100 ? 100 : sizes[size_at(sizes, n, pct)];
}

static int size_step(const int *sizes, int n, int pct, int dir) {
    const int i = size_at(sizes, n, pct);
    if (dir > 0) return sizes[i > 0 ? i - 1 : 0];
    if (dir < 0) return sizes[i < n - 1 ? i + 1 : i];
    return sizes[(i + 1) % n];
}

int menu_bubbles_parse(const char *s) { return size_parse(BUBBLE_PCT, BUBBLE_PCT_N, s); }
int menu_bubbles_step(int pct, int dir) { return size_step(BUBBLE_PCT, BUBBLE_PCT_N, pct, dir); }
int menu_hud_parse(const char *s) { return size_parse(HUD_PCT, HUD_PCT_N, s); }
int menu_hud_step(int pct, int dir) { return size_step(HUD_PCT, HUD_PCT_N, pct, dir); }

static const char *const TOUCH_NAMES[TOUCH_COLORS] = { "DEFAULT", "WHITE", "BLACK", "YELLOW", "CYAN", "PINK" };

const char *menu_touch_color_name(int c) { return c >= 0 && c < TOUCH_COLORS ? TOUCH_NAMES[c] : "?"; }

int menu_touch_color_parse(const char *s) {
    for (int i = 0; i < TOUCH_COLORS; i++) {
        const char *a = TOUCH_NAMES[i], *b = s;
        while (*a && *b && (*a == *b || *a + 32 == *b)) { a++; b++; }
        if (!*a && (!*b || *b == '\r' || *b == '\n' || *b == ' ')) return i;
    }
    return -1;
}

static const struct { const char *name; int w, h; } RES[RES_MODES] = {
    { "960X544",   960,  544 }, { "1280X720", 1280,  720 }, { "1920X1080", 1920, 1080 },
    { "2560X1440", 2560, 1440 }, { "3840X2160", 3840, 2160 }, { "FULLSCREEN", 0, 0 },
};

static const struct { int rows; const char *name, *key; } RENDER_SCALE[RS_CHOICES] = {
    { 272, "NATIVE", "native" }, { 720, "720P", "720p" }, { 1080, "1080P", "1080p" }, { 1440, "1440P", "1440p" }, { 2160, "4K", "4k" },
};
static int scale_at(int rs) { return rs < 0 || rs >= RS_CHOICES ? RS_NATIVE : rs; }
int menu_render_scale_rows(int rs) { return RENDER_SCALE[scale_at(rs)].rows; }
const char *menu_render_scale_name(int rs) { return RENDER_SCALE[scale_at(rs)].name; }
const char *menu_render_scale_key(int rs) { return RENDER_SCALE[scale_at(rs)].key; }
int menu_render_scale_parse(const char *s) {
    for (int i = 1; i < RS_CHOICES; i++) if (!strncmp(s, RENDER_SCALE[i].key, strlen(RENDER_SCALE[i].key) - 1)) return i;
    return RS_NATIVE;
}

const char *menu_res_name(int mode) { return mode >= 0 && mode < RES_MODES ? RES[mode].name : "?"; }

int menu_res_size(int mode, int *w, int *h) {
    if (mode < 0 || mode >= RES_MODES || !RES[mode].w) { *w = *h = 0; return 0; }
    *w = RES[mode].w; *h = RES[mode].h;
    return 1;
}

int menu_res_parse(const char *s) {
    for (int i = 0; i < RES_MODES; i++) {
        const char *a = RES[i].name, *b = s;
        while (*a && *b && (*a == *b || (*a >= 'A' && *a <= 'Z' && *a + 32 == *b))) { a++; b++; }
        if (!*a && (!*b || *b == '\r' || *b == '\n' || *b == ' ')) return i;
    }
    return -1;
}

const char *menu_ren_key(int r) { return r == REN_GL ? "opengl" : r == REN_SOFTWARE ? "software" : "d3d11"; }

int menu_ren_parse(const char *s) {
    static const struct { const char *k; int r; } K[] = {
        { "d3d11", REN_D3D11 }, { "opengl", REN_GL }, { "gl", REN_GL }, { "software", REN_SOFTWARE } };
    for (size_t i = 0; i < sizeof K / sizeof K[0]; i++) {
        const char *a = K[i].k, *b = s;
        while (*a && *b && (*a == *b || *a - 32 == *b)) { a++; b++; }
        if (!*a && (!*b || *b == '\r' || *b == '\n' || *b == ' ')) return K[i].r;
    }
    return -1;
}

uint32_t menu_inputs_from_psp(uint32_t psp, uint8_t ax, uint8_t ay) {
    enum { P_START = 0x0008, P_UP = 0x0010, P_RIGHT = 0x0020, P_DOWN = 0x0040, P_LEFT = 0x0080,
           P_L = 0x0100, P_R = 0x0200, P_TRIANGLE = 0x1000, P_CIRCLE = 0x2000, P_CROSS = 0x4000, P_SQUARE = 0x8000, P_SELECT = 0x0001 };
    uint32_t m = 0;
    if ((psp & P_UP) || ay < 64)     m |= MI_UP;
    if ((psp & P_DOWN) || ay > 192)  m |= MI_DOWN;
    if ((psp & P_LEFT) || ax < 64)   m |= MI_LEFT;
    if ((psp & P_RIGHT) || ax > 192) m |= MI_RIGHT;
    if (psp & (P_CIRCLE | P_START))  m |= MI_CONFIRM;
    if (psp & P_CROSS)               m |= MI_BACK;
    if (psp & P_TRIANGLE)            m |= MI_ALT;
    if (psp & P_SQUARE)              m |= MI_SQUARE;
    if (psp & P_SELECT)              m |= MI_SELECT;
    if (psp & P_L)                   m |= MI_L;
    if (psp & P_R)                   m |= MI_R;
    return m;
}

void menu_stick(int *dir, uint8_t *ax, uint8_t *ay) {
    enum { PUSH = 76, HOLD = 44, TURN = 24 };
    const int x = (int)*ax - 128, y = (int)*ay - 128, to[5] = { 0, -y, y, -x, x };   /* up, down, left, right */
    int most = 1;
    for (int i = 2; i < 5; i++) if (to[i] > to[most]) most = i;
    if (*dir && (to[*dir] < HOLD || to[most] > to[*dir] + TURN)) *dir = 0;
    if (!*dir && to[most] >= PUSH) *dir = most;
    *ax = *dir == 3 ? 0 : *dir == 4 ? 255 : 128;
    *ay = *dir == 1 ? 0 : *dir == 2 ? 255 : 128;
}

float menu_rs_speed(const menu_state *m) { return 1.0f + 0.25f * (float)m->rs_step; }
float menu_rs_speed_y(const menu_state *m) { return 1.0f + 0.25f * (float)m->rs_step_y; }

int menu_deadzone_pct(const menu_state *m) { return 5 * m->deadzone; }
void menu_set_deadzone_pct(menu_state *m, int pct) {
    const int k = (pct + 2) / 5;
    m->deadzone = k < 0 ? 0 : k >= MENU_DZ_STEPS ? MENU_DZ_STEPS - 1 : k;
}

void menu_key_done(menu_state *m) { m->key_wait = 0; }

static int is_binding(int item) { return item >= MENU_KEY_FIRST && item < MENU_KEY_FIRST + KB_N; }
static int is_pad_row(int item) { return item >= MENU_PAD_FIRST && item < MENU_PAD_FIRST + PADR_N; }

#define PAD_MSG_STEPS 240

int menu_key_take(menu_state *m, unsigned vk) {
    const int row = m->key_wait - MENU_KEY_FIRST;
    m->key_wait = 0;
    if (key_bind_set(&m->keys, row, m->key_col, vk)) return MFX_KEYS;
    m->key_msg = PAD_MSG_STEPS;
    return 0;
}

void menu_pad_cancel(menu_state *m) { m->pad_wait = 0; }

int menu_pad_step(menu_state *m, uint32_t raw, uint32_t *taken) {
    *taken = 0;
    if (m->pad_msg > 0) m->pad_msg--;
    if (!m->open || !m->pad_wait) return 0;
    if (!m->pad_wait_free) {               /* the confirm press itself is not taken */
        if (!raw) { m->pad_wait_free = 1; m->pad_wait_n = 0; return 0; }
    } else if (raw) {
        int i = PADI_NONE + 1;
        while (i < PADI_N - 1 && !(raw & PADI_BIT(i))) i++;
        const int row = m->pad_wait - MENU_PAD_FIRST;
        m->pad_wait = 0;
        *taken = raw;
        if (pad_bind_set(&m->pad, row, m->pad_col, i)) return MFX_PAD;
        m->pad_msg = PAD_MSG_STEPS;
        return 0;
    }
    if (++m->pad_wait_n >= MENU_PAD_WAIT) m->pad_wait = 0;
    return 0;
}

static int rs_step_of(float speed) {
    const int k = (int)((speed - 1.0f) / 0.25f + 0.5f);
    return k < 0 ? 0 : k >= MENU_RS_STEPS ? MENU_RS_STEPS - 1 : k;
}

void menu_set_rs_speed(menu_state *m, float speed) { m->rs_step = rs_step_of(speed); }
void menu_set_rs_speed_y(menu_state *m, float speed) { m->rs_step_y = rs_step_of(speed); }

static int step_rs(int *step, int dir) {
    const int old = *step;
    if (dir < 0)      { if (*step > 0) (*step)--; }
    else if (dir > 0) { if (*step < MENU_RS_STEPS - 1) (*step)++; }
    else              *step = (*step + 1) % MENU_RS_STEPS;
    return *step != old ? MFX_RS_SPEED : 0;
}

/* ---- SETTINGS > NETWORK: the text items and their editor ---------------------------------- */

int is_password(int item) { return item == MENU_NET_PASSWORD || item == MENU_RA_PASSWORD; }

static int is_net_text(int item) {
    return item == MENU_RA_USER || item == MENU_RA_PASSWORD || item == MENU_NET_SERVER || item == MENU_NET_HOST_PORT || item == MENU_NET_JOIN || item == MENU_NET_ACCOUNT || item == MENU_NET_PASSWORD;
}

static char *net_field(menu_state *m, int item, size_t *cap) {
    switch (item) {
    case MENU_NET_SERVER:    *cap = sizeof m->net_server; return m->net_server;
    case MENU_NET_HOST_PORT: *cap = sizeof m->net_port;   return m->net_port;
    case MENU_NET_JOIN:      *cap = sizeof m->net_join;   return m->net_join;
    case MENU_NET_ACCOUNT:   *cap = sizeof m->net_account; return m->net_account;
    case MENU_NET_PASSWORD:  *cap = sizeof m->net_password; return m->net_password;
    case MENU_RA_USER:       *cap = sizeof m->ra_user;     return m->ra_user;
    case MENU_RA_PASSWORD:   *cap = sizeof m->ra_password; return m->ra_password;
    case MENU_NET_SAVED:     *cap = sizeof m->net_saved_name[0]; return m->net_saved_name[m->net_saved_sel];   /* its name */
    default:                 *cap = 0;                    return NULL;
    }
}

/* What up/down steps through: a port is digits; an address also letters and . : - [ ] */
static const char *net_chars(int item) {
    if (item == MENU_NET_ACCOUNT || item == MENU_RA_USER) return "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
    if (is_password(item)) return "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.!?@#$%&*+=/:;,'()[] ";
    return item == MENU_NET_HOST_PORT ? "0123456789" : item == MENU_NET_SAVED ? "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-' "
         : "0123456789.:abcdefghijklmnopqrstuvwxyz-[]";
}

static int net_typable(int item, int c) {
    if (item == MENU_NET_HOST_PORT) return c >= '0' && c <= '9';
    if (item == MENU_NET_SAVED) return c >= ' ' && c < 127 && c != '|';   /* a name: spaces too */
    if (item == MENU_NET_ACCOUNT) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    if (is_password(item)) return c >= ' ' && c < 127;   /* any printable character, spaces too */
    return c > ' ' && c < 127;
}

int menu_editing(const menu_state *m) { return m->open && m->net_edit != 0; }

static void edit_start(menu_state *m, int item) {
    size_t cap;
    const char *f = net_field(m, item, &cap);
    if (!f) return;
    snprintf(m->net_buf, sizeof m->net_buf, "%s", f);
    m->net_caret = (int)strlen(m->net_buf);
    m->net_edit = item;
    m->net_show_pw = 0;
}

/* Keeps the text if it is valid (a port 1-65535, a server not empty); either way the edit ends. */
static int edit_commit(menu_state *m) {
    const int item = m->net_edit;
    m->net_edit = 0;
    size_t cap;
    char *f = net_field(m, item, &cap);
    if (!f) return 0;
    if (item == MENU_NET_HOST_PORT) {
        const long p = strtol(m->net_buf, NULL, 10);
        if (!m->net_buf[0] || p < 1 || p > 65535) return 0;
        snprintf(m->net_buf, sizeof m->net_buf, "%ld", p);
    }
    if (item == MENU_NET_SERVER && !m->net_buf[0]) return 0;
    if (item == MENU_NET_SAVED) {             /* a name: trailing spaces off; empty clears it */
        for (size_t n = strlen(m->net_buf); n && m->net_buf[n - 1] == ' '; n--) m->net_buf[n - 1] = '\0';
    }
    if (!strcmp(f, m->net_buf)) return 0;
    snprintf(f, cap, "%s", m->net_buf);
    if (item == MENU_RA_PASSWORD) memset(m->net_buf, 0, sizeof m->net_buf);
    m->net_changed = item;
    if (item == MENU_NET_SAVED) {
        m->net_action = NET_ACT_NAME;
        snprintf(m->net_target, sizeof m->net_target, "%s", m->net_saved[m->net_saved_sel]);
    }
    return MFX_NETWORK;
}

static int edit_limit(const menu_state *m) {
    return m->net_edit == MENU_NET_HOST_PORT ? 5 : m->net_edit == MENU_NET_SAVED ? NET_NAME - 1 : m->net_edit == MENU_NET_ACCOUNT ? NET_ACCOUNT - 1 : NET_TEXT - 1;
}

static void edit_insert(menu_state *m, char c) {
    const int n = (int)strlen(m->net_buf);
    if (n >= edit_limit(m)) return;
    memmove(m->net_buf + m->net_caret + 1, m->net_buf + m->net_caret, (size_t)(n - m->net_caret + 1));
    m->net_buf[m->net_caret++] = c;
}

static void edit_delete(menu_state *m, int at) {
    const int n = (int)strlen(m->net_buf);
    if (at < 0 || at >= n) return;
    memmove(m->net_buf + at, m->net_buf + at + 1, (size_t)(n - at));
    if (m->net_caret > at) m->net_caret--;
}

int menu_char(menu_state *m, int c) {
    if (!menu_editing(m)) return 0;
    const int n = (int)strlen(m->net_buf);
    switch (c) {
    case MENU_CH_ENTER:     return edit_commit(m);
    case MENU_CH_ESCAPE:    m->net_edit = 0; return 0;
    case MENU_CH_TAB:       if (is_password(m->net_edit)) m->net_show_pw = !m->net_show_pw; return 0;
    case MENU_CH_BACKSPACE: edit_delete(m, m->net_caret - 1); return 0;
    case MENU_CH_DELETE:    edit_delete(m, m->net_caret); return 0;
    case MENU_CH_LEFT:      if (m->net_caret > 0) m->net_caret--; return 0;
    case MENU_CH_RIGHT:     if (m->net_caret < n) m->net_caret++; return 0;
    case MENU_CH_HOME:      m->net_caret = 0; return 0;
    case MENU_CH_END:       m->net_caret = n; return 0;
    default:
        if (net_typable(m->net_edit, c)) edit_insert(m, (char)c);
        return 0;
    }
}

/* The pad while editing: up/down change the character at the caret (at the end they add one),
   left/right move, triangle deletes, circle keeps, cross cancels. */
static int edit_pad(menu_state *m, uint32_t press) {
    if (press & MI_CONFIRM) return edit_commit(m);
    if (press & MI_BACK) { m->net_edit = 0; return 0; }
    if ((press & MI_SQUARE) && is_password(m->net_edit)) { m->net_show_pw = !m->net_show_pw; return 0; }
    if (press & MI_ALT) {
        const int n = (int)strlen(m->net_buf);
        edit_delete(m, m->net_caret < n ? m->net_caret : n - 1);
        return 0;
    }
    if (press & MI_LEFT)  return menu_char(m, MENU_CH_LEFT);
    if (press & MI_RIGHT) return menu_char(m, MENU_CH_RIGHT);
    if (press & (MI_UP | MI_DOWN)) {
        const char *set = net_chars(m->net_edit);
        const int k = (int)strlen(set), n = (int)strlen(m->net_buf);
        if (m->net_caret >= n) {
            if (n >= edit_limit(m)) return 0;
            m->net_buf[n] = (press & MI_UP) ? set[0] : set[k - 1];
            m->net_buf[n + 1] = '\0';
        } else {
            const char *at = strchr(set, m->net_buf[m->net_caret]);
            const int i = at ? (int)(at - set) : 0;
            m->net_buf[m->net_caret] = set[(i + ((press & MI_UP) ? 1 : k - 1)) % k];
        }
    }
    return 0;
}

static int net_saved_n(const menu_state *m) {
    int n = 0;
    while (n < NET_SAVED && m->net_saved[n][0]) n++;
    return n;
}

/* "auto" or "auto:<port>", any case: the game looks for a server on this network (LAN party;
   online/oc_saved.c reads it the same way). */
static int net_is_auto(const char *s) {
    static const char A[] = "auto";
    for (int i = 0; i < 4; i++) if ((s[i] | 0x20) != A[i]) return 0;
    return s[4] == '\0' || s[4] == ':';
}

/* SAVED SERVERS steps through the saved servers and, when none of them is "auto", one more
   choice after them: AUTO (FIND ON LAN). */
static int net_pick_n(const menu_state *m) {
    const int n = net_saved_n(m);
    for (int i = 0; i < n; i++) if (net_is_auto(m->net_saved[i])) return n;
    return n + 1;
}
static int net_pick_virtual(const menu_state *m, int i) { return i >= net_saved_n(m); }
static const char *net_pick_addr(const menu_state *m, int i) { return net_pick_virtual(m, i) ? "auto" : m->net_saved[i]; }
int menu_saved_pick(const menu_state *m, int *extra, const char **addr) {
    const int k = m->net_saved_sel < net_pick_n(m) ? m->net_saved_sel : 0;
    *extra = net_pick_virtual(m, k);
    *addr = net_pick_addr(m, k);
    return k;
}

/* The host part of "host:port", "[v6]:port" or a bare host. */
static void host_of(const char *addr, char *out, size_t cap) {
    if (addr[0] == '[') {
        const char *e = strchr(addr, ']');
        snprintf(out, cap, "%.*s", e ? (int)(e - addr - 1) : (int)strlen(addr + 1), addr + 1);
        return;
    }
    const char *c = strchr(addr, ':');
    if (c && !strchr(c + 1, ':')) snprintf(out, cap, "%.*s", (int)(c - addr), addr);
    else snprintf(out, cap, "%s", addr);
}

/* SAVED SERVERS' own buttons: triangle copies the address to JOIN ADDRESS, square names it,
   select (twice) deletes it. Returns 0 when the press is not one of them, else 1 with *fx set. */
static int saved_buttons(menu_state *m, uint32_t press, int *fx) {
    *fx = 0;
    if (m->net_confirm && (press & ~MI_SELECT)) {   /* anything else: not deleted */
        m->net_confirm = 0;
        return !(press & MI_TOGGLE);
    }
    if (m->sel != MENU_NET_SAVED || !(press & (MI_ALT | MI_SQUARE | MI_SELECT))) return 0;
    const int n = net_pick_n(m);
    if (m->net_saved_sel >= n) m->net_saved_sel = 0;
    if (net_pick_virtual(m, m->net_saved_sel)) return 1;   /* AUTO (FIND ON LAN): nothing saved to name or delete */
    const char *addr = m->net_saved[m->net_saved_sel];
    if (press & MI_SELECT) {
        if (!m->net_confirm) { m->net_confirm = 1; return 1; }
        m->net_confirm = 0;
        snprintf(m->net_target, sizeof m->net_target, "%s", addr);
        m->net_action = NET_ACT_DELETE;
        m->net_changed = MENU_NET_SAVED;
        *fx = MFX_NETWORK;
        return 1;
    }
    if (press & MI_SQUARE) { edit_start(m, MENU_NET_SAVED); return 1; }
    if (net_is_auto(addr)) return 1;   /* not an address to join */
    char h[NET_TEXT];
    host_of(addr, h, sizeof h);
    if (!strcmp(h, m->net_join)) return 1;
    snprintf(m->net_join, sizeof m->net_join, "%s", h);
    m->net_changed = MENU_NET_JOIN;
    *fx = MFX_NETWORK;
    return 1;
}

static int change(menu_state *m, int dir) {
    switch (m->sel) {
    case MENU_NET_SERVER: case MENU_NET_HOST_PORT: case MENU_NET_JOIN: case MENU_NET_ACCOUNT: case MENU_NET_PASSWORD:
    case MENU_RA_USER: case MENU_RA_PASSWORD:
        if (dir == 0) edit_start(m, m->sel);
        return 0;
    case MENU_RA_SIGN:
        if (dir) return 0;
        m->net_changed = MENU_RA_SIGN;
        return MFX_NETWORK;
    case MENU_UPD_GO:
        if (dir || m->upd_state == UP_CHECKING || m->upd_state == UP_LOADING || m->upd_state == UP_OFF) return 0;
        if (m->upd_state == UP_READY && m->confirm != MENU_UPD_GO) { m->confirm = MENU_UPD_GO; return 0; }   /* it closes the game: asks first */
        m->confirm = 0;
        m->net_changed = MENU_UPD_GO;
        return MFX_NETWORK;
    case MENU_UPD_AUTO:
        m->upd_auto = !m->upd_auto;
        m->net_changed = MENU_UPD_AUTO;
        return MFX_NETWORK;
    case MENU_NET_SAVED: {                     /* left/right pick one, accept uses it */
        const int n = net_pick_n(m);
        if (m->net_saved_sel >= n) m->net_saved_sel = 0;
        if (dir) { m->net_saved_sel = (m->net_saved_sel + (dir < 0 ? n - 1 : 1)) % n; return 0; }
        const char *addr = net_pick_addr(m, m->net_saved_sel);
        if (!strcmp(m->net_server, addr)) return 0;
        snprintf(m->net_server, sizeof m->net_server, "%s", addr);
        m->net_changed = MENU_NET_SERVER;
        return MFX_NETWORK;
    }
    case MENU_FRAME_RATE: {
        static const int ORDER[3] = { 30, 60, 120 };
        const int n = m->fps120 ? 3 : 2;
        int k = 0;
        while (k < n - 1 && ORDER[k] != m->fps) k++;
        m->fps = ORDER[(k + (dir < 0 ? n - 1 : 1)) % n];
        return MFX_FPS_CHANGED;
    }
    case MENU_INTERP:      m->interp = !m->interp; return MFX_INTERP;
    case MENU_FPS_FIXES:   m->fps_fixes = m->fps_fixes == 1 ? 0 : m->fps_fixes == 0 ? 3 : m->fps_fixes >= 3 && m->fps_fixes < 6 ? m->fps_fixes + 1 : 1; return MFX_FPS_FIXES;
    case MENU_FPS_COUNTER: m->show_fps = !m->show_fps;      return MFX_SHOW_FPS;
    case MENU_LOAD_MODELS: m->load_models = !m->load_models; return MFX_LOAD_MODELS;
    case MENU_RENDERER:    m->renderer = (m->renderer + 1) % REN_MENU_CHOICES; return MFX_RENDERER;
    case MENU_RENDER_SCALE: m->render_scale = (m->render_scale + (dir < 0 ? RS_CHOICES - 1 : 1)) % RS_CHOICES; return MFX_RENDER_SCALE;
    case MENU_D3D_SCALE:
        m->d3d_scale = dir < 0 ? (m->d3d_scale <= 1 ? D3D_SCALE_MAX : m->d3d_scale - 1) : (m->d3d_scale >= D3D_SCALE_MAX ? 1 : m->d3d_scale + 1);
        return MFX_RENDER_SCALE;
    case MENU_FXAA:        m->fxaa = !m->fxaa; return MFX_RENDER_SCALE;
    case MENU_CROP:        m->crop = !m->crop; return MFX_RENDER_SCALE;
    case MENU_TEX_SCALE:   m->tex_scale = !m->tex_scale; return MFX_RENDER_SCALE;
    case MENU_BUBBLES: {
        const int old = m->bubbles;
        m->bubbles = menu_bubbles_step(old, dir);
        return m->bubbles != old ? MFX_RENDER_SCALE : 0;
    }
    case MENU_HUD_SIZE: {
        const int old = m->hud_size;
        m->hud_size = menu_hud_step(old, dir);
        return m->hud_size != old ? MFX_RENDER_SCALE : 0;
    }
    case MENU_HIDE_HUD:    m->hide_hud = !m->hide_hud; return 0;   /* the caller looks at it every frame */
    case MENU_MULTIPLIERS: m->multipliers = !m->multipliers; return MFX_RENDER_SCALE;
    case MENU_TIMER:       m->timer = !m->timer; return MFX_RENDER_SCALE;
    case MENU_AUTO_HDR:    m->auto_hdr = !m->auto_hdr; return MFX_RENDER_SCALE;
    case MENU_MASTER_VOL: case MENU_MUSIC_VOL: case MENU_VOICE_VOL: case MENU_MOVIE_VOL: case MENU_SFX_VOL: {
        int *v = &m->vol[m->sel - MENU_MASTER_VOL];
        const int old = *v;
        if (dir < 0)      { if (*v > 0) (*v)--; }
        else if (dir > 0) { if (*v < VOL_STEPS) (*v)++; }
        else              *v = (*v + 1) % (VOL_STEPS + 1);
        return *v != old ? MFX_AUDIO : 0;
    }
    case MENU_ATTENUATION:
        m->att = (m->att + (dir < 0 ? ATT_MODES - 1 : 1)) % ATT_MODES;
        return MFX_AUDIO;
    case MENU_EN_VOICES:                       /* nothing to switch without english_voices/ */
        if (!m->en_voices_have) return 0;
        m->en_voices = !m->en_voices;
        return MFX_VOICES;
    case MENU_SWAP_OC:     m->swap_oc = !m->swap_oc; return MFX_SWAP_OC;
    case MENU_PROMPTS:     m->prompts = (m->prompts + (dir < 0 ? PROMPTS_N - 1 : 1)) % PROMPTS_N; return MFX_SWAP_OC;
    case MENU_RS_ON:       m->rs_on = !m->rs_on; return MFX_RS_ON;
    case MENU_MOUSE_CAM:   m->mouse_cam = !m->mouse_cam; return MFX_MOUSE_CAM;
    case MENU_PC_TYPING:   m->pc_typing = !m->pc_typing; return MFX_MOUSE_CAM;   /* MFX_MOUSE_CAM: a CONTROLS toggle (no bit is free) */
    case MENU_LOCKON:      m->lockon = !m->lockon; return MFX_MOUSE_CAM;         /* the same: a CONTROLS toggle */
    case MENU_PAD_RESET:
        if (dir) return 0;
        pad_binds_default(&m->pad);
        return MFX_PAD;
    case MENU_PSN_MISSIONS: m->psn_missions = !m->psn_missions; return MFX_PSN_MISSIONS;
    case MENU_KEYS_RESET:
        if (dir) return 0;
        key_binds_default(&m->keys);
        return MFX_KEYS;
    case MENU_DRAW_DIST:   m->draw_dist = !m->draw_dist; return MFX_DRAW_DIST;
    case MENU_VERTEX_WORK: m->gpu_vertex = !m->gpu_vertex; return MFX_VERTEX;
    case MENU_TEST_TICKS:  m->test_ticks = !m->test_ticks; return MFX_TESTS;
    case MENU_TEST_LOGIC:  m->test_logic = !m->test_logic; return MFX_TESTS;
    case MENU_TOUCH_COLOR:
        m->touch_color = (m->touch_color + (dir < 0 ? TOUCH_COLORS - 1 : 1)) % TOUCH_COLORS;
        return MFX_TOUCH;
    case MENU_TOUCH_ALPHA: {
        const int old = m->touch_alpha;
        if (dir < 0)      { if (m->touch_alpha > TOUCH_ALPHA_MIN) m->touch_alpha--; }
        else if (dir > 0) { if (m->touch_alpha < 10) m->touch_alpha++; }
        else              m->touch_alpha = m->touch_alpha >= 10 ? TOUCH_ALPHA_MIN : m->touch_alpha + 1;
        return m->touch_alpha != old ? MFX_TOUCH : 0;
    }
    case MENU_FONT:
        if (m->font_n < 2) return 0;
        m->font = (m->font + (dir < 0 ? m->font_n - 1 : 1)) % m->font_n;
        return MFX_FONT;
    case MENU_RESOLUTION:
        m->res = (m->res + (dir < 0 ? RES_MODES - 1 : 1)) % RES_MODES;
        return MFX_RES_CHANGED;
    case MENU_DEADZONE: {
        const int old = m->deadzone;
        if (dir < 0)      { if (m->deadzone > 0) m->deadzone--; }
        else if (dir > 0) { if (m->deadzone < MENU_DZ_STEPS - 1) m->deadzone++; }
        else              m->deadzone = (m->deadzone + 1) % MENU_DZ_STEPS;
        return m->deadzone != old ? MFX_DEADZONE : 0;
    }
    case MENU_RS_SPEED:   return step_rs(&m->rs_step, dir);
    case MENU_RS_SPEED_Y: return step_rs(&m->rs_step_y, dir);
    default:
        if (m->sel >= MENU_PLUGIN_FIRST && m->sel < MENU_PLUGINS_BACK) {
            const int k = plugin_at(m, m->plugin_first + m->sel - MENU_PLUGIN_FIRST);
            if (k < 0 || k >= m->plugin_n) return 0;
            if (m->plugin_mode && dir != 0) return 0;
            if (dir == 0 && m->plugin_has_settings && m->plugin_has_settings(k)) {
                m->plugin_settings = k;
                m->open = 0;
                return MFX_CLOSED | MFX_PLUGIN_PAGE;
            }
            m->plugin_changed = k;
            return MFX_PLUGINS;
        }
        if (is_binding(m->sel)) {
            if (dir) { m->key_col = dir > 0; return 0; }
            m->key_wait = m->sel;
            m->key_msg = 0;
            return MFX_KEY_WAIT;
        }
        if (is_pad_row(m->sel)) {
            if (dir) { m->pad_col = dir > 0; return 0; }
            m->pad_wait = m->sel;
            m->pad_wait_free = m->pad_wait_n = m->pad_msg = 0;
        }
        return 0;
    }
}

int menu_page_of(int item) {
    if (item >= MENU_HUD_SIZE && item <= MENU_HUD_BACK) return MENU_PAGE_HUD;
    if (item >= MENU_MASTER_VOL && item <= MENU_AUDIO_BACK) return MENU_PAGE_AUDIO;
    if (item >= MENU_NET_SERVER && item <= MENU_NETWORK_BACK) return MENU_PAGE_NETWORK;
    if (item >= MENU_RA_USER && item <= MENU_RA_BACK) return MENU_PAGE_RA;
    if (item >= MENU_RA_FIRST && item <= MENU_RA_LIST_BACK) return MENU_PAGE_RA_LIST;
    if (item >= MENU_UPD_GO && item <= MENU_UPD_BACK) return MENU_PAGE_UPDATE;
    return item >= MENU_PAD_FIRST ? MENU_PAGE_PAD : item >= MENU_KEY_FIRST ? MENU_PAGE_KEYS : item >= MENU_PLUGIN_FIRST ? MENU_PAGE_PLUGINS
         : item >= MENU_FRAME_RATE ? MENU_PAGE_GRAPHICS : item >= MENU_TEST_TICKS ? MENU_PAGE_TESTS
         : item >= MENU_RS_ON ? MENU_PAGE_CONTROLS : MENU_PAGE_MAIN;
}

int menu_page_item(const menu_state *m, int page) {
    return page == MENU_PAGE_UPDATE ? MENU_UPDATE : page == MENU_PAGE_RA ? MENU_RA : page == MENU_PAGE_RA_LIST ? MENU_RA_LIST : page == MENU_PAGE_HUD ? MENU_HUD : page == MENU_PAGE_AUDIO ? MENU_AUDIO : page == MENU_PAGE_NETWORK ? MENU_NETWORK : page == MENU_PAGE_TESTS ? MENU_TESTS : page == MENU_PAGE_GRAPHICS ? MENU_GRAPHICS
         : page == MENU_PAGE_PLUGINS ? (m->plugin_mode ? MENU_PLUGIN_SETTINGS : MENU_PLUGINS)
         : page == MENU_PAGE_KEYS ? MENU_KEYS : page == MENU_PAGE_PAD ? MENU_PAD : MENU_CONTROLS;
}
static int parent_page(int page) { return page == MENU_PAGE_RA_LIST ? MENU_PAGE_RA : page == MENU_PAGE_KEYS || page == MENU_PAGE_PAD ? MENU_PAGE_CONTROLS : MENU_PAGE_MAIN; }

int opens_page(int item) {
    return item == MENU_UPDATE ? MENU_PAGE_UPDATE : item == MENU_RA ? MENU_PAGE_RA : item == MENU_RA_LIST ? MENU_PAGE_RA_LIST : item == MENU_HUD ? MENU_PAGE_HUD : item == MENU_AUDIO ? MENU_PAGE_AUDIO : item == MENU_NETWORK ? MENU_PAGE_NETWORK : item == MENU_CONTROLS ? MENU_PAGE_CONTROLS : item == MENU_TESTS ? MENU_PAGE_TESTS
         : item == MENU_GRAPHICS ? MENU_PAGE_GRAPHICS
         : item == MENU_PLUGINS || item == MENU_PLUGIN_SETTINGS ? MENU_PAGE_PLUGINS
         : item == MENU_KEYS ? MENU_PAGE_KEYS : item == MENU_PAD ? MENU_PAGE_PAD : -1;
}

static int is_back(int item) {
    return item == MENU_UPD_BACK || item == MENU_RA_BACK || item == MENU_RA_LIST_BACK || item == MENU_HUD_BACK || item == MENU_AUDIO_BACK || item == MENU_NETWORK_BACK || item == MENU_CONTROLS_BACK || item == MENU_TESTS_BACK || item == MENU_GRAPHICS_BACK
        || item == MENU_PLUGINS_BACK || item == MENU_KEYS_BACK || item == MENU_PAD_BACK;
}

static int is_plugin_row(int item) { return item >= MENU_PLUGIN_FIRST && item < MENU_PLUGINS_BACK; }

int plugin_count(const menu_state *m) {
    if (!m->plugin_mode) return m->plugin_n;
    int n = 0;
    for (int k = 0; k < m->plugin_n; k++) n += m->plugin_has_settings && m->plugin_has_settings(k);
    return n;
}

int plugin_at(const menu_state *m, int idx) {
    if (!m->plugin_mode) return idx;
    for (int k = 0; k < m->plugin_n; k++)
        if (m->plugin_has_settings && m->plugin_has_settings(k) && idx-- == 0) return k;
    return -1;
}

static int plugin_rows(const menu_state *m) {
    const int n = plugin_count(m);
    return n <= 0 ? 1 : n < MENU_PLUGIN_ROWS ? n : MENU_PLUGIN_ROWS;
}

static int is_ra_row(int item) { return item >= MENU_RA_FIRST && item < MENU_RA_LIST_BACK; }

static int ra_in_tab(int tab, const menu_ra_row *a) { return tab == RA_ALL || (tab == RA_UNLOCKED) == (a->unlocked != 0); }
int menu_ra_count(const menu_state *m, int tab) {
    menu_ra_row a;
    int n = 0;
    if (tab == RA_ALL) return m->ra_n;
    for (int k = 0; k < m->ra_n && m->ra_row; k++) n += m->ra_row(k, &a) && ra_in_tab(tab, &a);
    return n;
}
/* The unlocked ones first, then the locked ones, each in RetroAchievements' order. */
int menu_ra_at(const menu_state *m, int i, menu_ra_row *out) {
    for (int locked = 0; i >= 0 && locked < 2; locked++)
        for (int k = 0; k < m->ra_n && m->ra_row; k++)
            if (m->ra_row(k, out) && (out->unlocked == 0) == locked && ra_in_tab(m->ra_tab, out) && i-- == 0) return 1;
    return 0;
}
static int ra_rows(const menu_state *m) {
    const int n = menu_ra_count(m, m->ra_tab);
    return n <= 0 ? 1 : n < MENU_RA_ROWS ? n : MENU_RA_ROWS;
}

static int shown(const menu_state *m, int item) {
    if (item == MENU_RA_LIST_BACK) return 0;           /* only marks the end: Cross goes back */
    if (is_ra_row(item) && item - MENU_RA_FIRST >= ra_rows(m)) return 0;
    if (is_plugin_row(item) && item - MENU_PLUGIN_FIRST >= plugin_rows(m)) return 0;
    return !m->hidden[item] && menu_page_of(item) == m->page;
}

static void open_page(menu_state *m, int item) {
    if (item == MENU_RA_LIST) m->ra_first = m->ra_tab = 0;
    if (item == MENU_PLUGINS || item == MENU_PLUGIN_SETTINGS) {
        m->plugin_mode = item == MENU_PLUGIN_SETTINGS;
        m->plugin_first = 0;
    }
}

static void go_page(menu_state *m, int page, int sel) {
    m->page = page;
    m->hold = 0;
    if (sel >= 0) { m->sel = sel; return; }
    m->sel = 0;
    while (m->sel < MENU_ITEMS - 1 && !shown(m, m->sel)) m->sel++;
}

static void ra_tab_set(menu_state *m, int tab) {
    m->ra_tab = tab;
    m->ra_first = 0;
    m->sel = MENU_RA_FIRST;
}

/* L and R: the category before or after this one. */
static void next_category(menu_state *m, int dir) {
    int at = m->page;
    while (parent_page(at) != MENU_PAGE_MAIN) at = parent_page(at);
    int item = menu_page_item(m, at);
    do item = (item + dir + MENU_ITEMS) % MENU_ITEMS;
    while (m->hidden[item] || menu_page_of(item) != MENU_PAGE_MAIN || opens_page(item) < 0);
    open_page(m, item);
    go_page(m, opens_page(item), -1);
}

/* RESTART GAME and QUIT GAME ask first: what is not saved in the game would be lost. */
static int leave_game(menu_state *m) {
    if (m->confirm != m->sel) { m->confirm = m->sel; return 0; }
    m->confirm = 0;
    m->open = 0;
    return MFX_CLOSED | MFX_QUIT | (m->sel == MENU_RESTART ? MFX_RESTART : 0);
}

void menu_ra_signed_in(menu_state *m, int in) {
    if (m->page == MENU_PAGE_RA_LIST) {            /* the list can get shorter (another account) */
        const int n = menu_ra_count(m, m->ra_tab), rows = ra_rows(m);
        if (m->ra_first > n - rows) m->ra_first = n > rows ? n - rows : 0;
        if (is_ra_row(m->sel) && !shown(m, m->sel)) m->sel = MENU_RA_FIRST;
    }
    if (in == m->ra_in) return;
    m->ra_in = in;
    m->hidden[MENU_RA_USER] = m->hidden[MENU_RA_PASSWORD] = in != 0;
    if (!in) return;
    if (m->net_edit == MENU_RA_USER || m->net_edit == MENU_RA_PASSWORD) m->net_edit = 0;
    if (m->sel == MENU_RA_USER || m->sel == MENU_RA_PASSWORD) m->sel = MENU_RA_SIGN;
}

static int update(menu_state *m, uint32_t held, uint32_t latched) {
    uint32_t press = (held & ~m->prev) | latched;
    m->prev = held;
    int fx = 0;

    if (!m->open) {
        m->key_wait = m->key_msg = 0;
        m->pad_wait = m->pad_msg = 0;
        m->net_edit = 0;
        m->net_confirm = 0;
        m->confirm = 0;
        if (press & MI_TOGGLE) { m->open = 1; go_page(m, MENU_PAGE_MAIN, -1); fx |= MFX_OPENED; }
        return fx;
    }
    if (m->key_msg > 0) m->key_msg--;
    if (m->key_wait) {
        if (press & (MI_BACK | MI_TOGGLE)) m->key_wait = 0;
        return fx;
    }
    if (m->pad_wait) return fx;            /* every button can be bound: only menu_pad_step and Esc end it */
    if (m->net_edit) {
        if (press & MI_TOGGLE) { m->net_edit = 0; m->open = 0; return fx | MFX_CLOSED; }
        return fx | edit_pad(m, press);
    }
    {
        int r;
        if (saved_buttons(m, press, &r)) return fx | r;
    }
    if (press & MI_TOGGLE) { m->open = 0; return fx | MFX_CLOSED; }
    if (m->confirm && (press & ~MI_CONFIRM)) {      /* anything but Circle again: the game goes on */
        m->confirm = 0;
        if (press & MI_BACK) return fx;
    }
    if ((press & (MI_L | MI_R)) && m->page != MENU_PAGE_MAIN) { next_category(m, press & MI_L ? -1 : 1); return fx; }
    if (press & MI_BACK) {
        if (m->page != MENU_PAGE_MAIN) { go_page(m, parent_page(m->page), menu_page_item(m, m->page)); return fx; }
        m->open = 0;
        return fx | MFX_CLOSED;
    }

    /* a thumb that rolls off up or down changes nothing */
    if (held & (MI_UP | MI_DOWN)) press &= ~(uint32_t)(MI_LEFT | MI_RIGHT);
    const int rate = m->rate > 1 ? m->rate : 1;
    if ((held & (MI_LEFT | MI_RIGHT)) && !(held & (MI_UP | MI_DOWN)) && menu_slider(m, m->sel, NULL)) {
        if (++m->hold_x > REPEAT_DELAY * rate && (m->hold_x - REPEAT_DELAY * rate) % (REPEAT_EVERY * rate) == 0) press |= held & (MI_LEFT | MI_RIGHT);
    } else m->hold_x = 0;

    int step = 0;
    if (press & MI_UP) step = -1;
    else if (press & MI_DOWN) step = 1;
    if (held & (MI_UP | MI_DOWN)) {
        if (++m->hold > REPEAT_DELAY * rate && (m->hold - REPEAT_DELAY * rate) % (REPEAT_EVERY * rate) == 0)
            step = (held & MI_UP) ? -1 : 1;
    } else {
        m->hold = 0;
    }
    if (step && m->page == MENU_PAGE_PLUGINS && is_plugin_row(m->sel)) {
        const int row = m->sel - MENU_PLUGIN_FIRST, rows = plugin_rows(m);
        if (step > 0 && row == rows - 1 && m->plugin_first + rows < plugin_count(m)) { m->plugin_first++; step = 0; }
        else if (step < 0 && row == 0 && m->plugin_first > 0) { m->plugin_first--; step = 0; }
    }
    if (step && is_ra_row(m->sel)) {               /* the same, and round at the ends */
        const int row = m->sel - MENU_RA_FIRST, rows = ra_rows(m), n = menu_ra_count(m, m->ra_tab);
        if (step > 0 && row == rows - 1) { if (m->ra_first + rows < n) m->ra_first++; else { m->ra_first = 0; m->sel = MENU_RA_FIRST; } }
        else if (step < 0 && row == 0) { if (m->ra_first > 0) m->ra_first--; else { m->ra_first = n > rows ? n - rows : 0; m->sel = MENU_RA_FIRST + rows - 1; } }
        else m->sel += step;
        step = 0;
    }
    if (is_ra_row(m->sel) && (press & (MI_LEFT | MI_RIGHT))) {
        ra_tab_set(m, (m->ra_tab + (press & MI_LEFT ? RA_TABS - 1 : 1)) % RA_TABS);
        return fx;
    }
    if (step)
        do m->sel = (m->sel + step + MENU_ITEMS) % MENU_ITEMS;
        while (!shown(m, m->sel));

    if ((press & MI_ALT) && is_binding(m->sel)) {   /* triangle: the picked key to none */
        const int row = m->sel - MENU_KEY_FIRST;
        if (!m->keys.vk[row][m->key_col]) return fx;
        if (key_bind_clear(&m->keys, row, m->key_col)) { m->key_msg = 0; return fx | MFX_KEYS; }
        m->key_msg = PAD_MSG_STEPS;
        return fx;
    }
    if ((press & MI_ALT) && is_pad_row(m->sel)) {   /* triangle: the picked input to none */
        const int row = m->sel - MENU_PAD_FIRST;
        if (!m->pad.in[row][m->pad_col]) return fx;
        if (pad_bind_clear(&m->pad, row, m->pad_col)) { m->pad_msg = 0; return fx | MFX_PAD; }
        m->pad_msg = PAD_MSG_STEPS;
        return fx;
    }

    if (press & (MI_LEFT | MI_RIGHT | MI_CONFIRM)) {
        if (m->sel == MENU_CLOSE) {
            if (press & MI_CONFIRM) { m->open = 0; fx |= MFX_CLOSED; }
        } else if (m->sel == MENU_QUIT || m->sel == MENU_RESTART) {
            if (press & MI_CONFIRM) fx |= leave_game(m);
        } else if (m->sel == MENU_EXTRACT_MODELS) {
            if (press & MI_CONFIRM) fx |= MFX_EXTRACT;
        } else if (opens_page(m->sel) >= 0) {
            if (press & (MI_CONFIRM | MI_RIGHT)) { open_page(m, m->sel); go_page(m, opens_page(m->sel), -1); }
        } else if (is_back(m->sel)) {
            if (press & (MI_CONFIRM | MI_LEFT)) go_page(m, parent_page(m->page), menu_page_item(m, m->page));
        } else {
            fx |= change(m, (press & MI_LEFT) ? -1 : (press & MI_RIGHT) ? 1 : 0);
        }
    }
    return fx;
}

/* ---- the layout (menu.h) --------------------------------------------------- */

static const char *section(int item) {
    if (item >= MENU_FRAME_RATE && item <= MENU_FPS_COUNTER) return "Frame rate";
    if (item == MENU_RESOLUTION || item == MENU_CROP) return "Window";
    if (item >= MENU_RENDER_SCALE && item <= MENU_AUTO_HDR) return "Picture quality";
    if (item >= MENU_RENDERER && item <= MENU_INTERP) return "Renderer";
    if (item == MENU_EXTRACT_MODELS || item == MENU_LOAD_MODELS) return "Models";
    if (item >= MENU_RS_ON && item <= MENU_MOUSE_CAM) return "Camera and sticks";
    if (item >= MENU_KEYS && item <= MENU_LOCKON) return "Buttons and keys";
    if (item == MENU_TOUCH_COLOR || item == MENU_TOUCH_ALPHA) return "Touch controls";
    if (item >= MENU_NET_SERVER && item <= MENU_NET_SAVED) return "Internet Multi Mode";
    if (item >= MENU_NET_HOST_PORT && item <= MENU_PSN_MISSIONS) return "Multi Mode with friends";
    if (item >= MENU_MASTER_VOL && item <= MENU_SFX_VOL) return "Volume";
    if (item == MENU_ATTENUATION || item == MENU_EN_VOICES) return "Sound";
    return NULL;
}

int menu_layout(const menu_state *m, menu_line *out) {
    const char *was = NULL;
    int n = 0;
    for (int i = 0; i < MENU_ITEMS; i++) {
        if (!shown(m, i)) continue;
        const char *head = section(i);
        if (head && (!was || strcmp(head, was)) && n < MENU_MAX_LINES) { out[n].item = -1; out[n++].head = head; }
        was = head;
        if (n < MENU_MAX_LINES) { out[n].item = i; out[n++].head = NULL; }
    }
    return n;
}

int menu_view(const menu_state *m) {
    menu_line l[MENU_MAX_LINES];
    const int n = menu_layout(m, l);
    int v = m->view, at = 0;
    if (n <= MENU_LINES) return 0;
    while (at < n && l[at].item != m->sel) at++;
    if (at < n) {
        const int top = at && l[at - 1].item < 0 ? at - 1 : at;   /* with its heading */
        if (v > top) v = top;
        if (v < at - MENU_LINES + 1) v = at - MENU_LINES + 1;
    }
    return v < 0 ? 0 : v > n - MENU_LINES ? n - MENU_LINES : v;
}

int menu_right(const menu_state *m, menu_state *out) {
    *out = *m;
    if (m->page != MENU_PAGE_MAIN || opens_page(m->sel) < 0) return 0;
    open_page(out, m->sel);
    go_page(out, opens_page(m->sel), -1);
    out->view = 0;
    return 1;
}

static float main_row_h(const menu_state *m) {
    int n = 0;
    for (int i = 0; i < MENU_ITEMS; i++) n += !m->hidden[i] && menu_page_of(i) == MENU_PAGE_MAIN;
    const float h = (MENU_BODY_H - 10.0f) / (float)(n ? n : 1);
    return h > 16.0f ? 16.0f : h;
}

int menu_item_rect(const menu_state *m, int item, float *x, float *y, float *w, float *h) {
    if (item < 0 || item >= MENU_ITEMS || m->hidden[item]) return 0;
    if (menu_page_of(item) == MENU_PAGE_MAIN) {
        int at = 0;
        for (int i = 0; i < item; i++) at += !m->hidden[i] && menu_page_of(i) == MENU_PAGE_MAIN;
        *h = main_row_h(m);
        *x = MENU_LEFT_X + 3.0f; *w = MENU_LEFT_W - 6.0f;
        *y = MENU_BODY_Y + 5.0f + (float)at * *h;
        return 1;
    }
    if (!shown(m, item)) return 0;
    *x = MENU_RIGHT_X + 4.0f; *w = MENU_RIGHT_W - 14.0f;
    if (is_ra_row(item)) {
        *h = MENU_CARD_H;
        *y = MENU_CARDS_Y + (float)(item - MENU_RA_FIRST) * MENU_CARD_H;
        return 1;
    }
    menu_line l[MENU_MAX_LINES];
    const int n = menu_layout(m, l), v = menu_view(m);
    for (int i = v; i < n && i < v + MENU_LINES; i++)
        if (l[i].item == item) { *h = MENU_ROW_H; *y = MENU_ROWS_Y + (float)(i - v) * MENU_ROW_H; return 1; }
    return 0;
}

int menu_slider(const menu_state *m, int item, float *at) {
    float v;
    if (item >= MENU_MASTER_VOL && item <= MENU_SFX_VOL) v = (float)m->vol[item - MENU_MASTER_VOL] / VOL_STEPS;
    else if (item == MENU_HUD_SIZE)    v = (float)(m->hud_size - 50) / 50.0f;
    else if (item == MENU_BUBBLES)     v = (float)(m->bubbles - 20) / 80.0f;
    else if (item == MENU_RS_SPEED)    v = (float)m->rs_step / (MENU_RS_STEPS - 1);
    else if (item == MENU_RS_SPEED_Y)  v = (float)m->rs_step_y / (MENU_RS_STEPS - 1);
    else if (item == MENU_DEADZONE)    v = (float)m->deadzone / (MENU_DZ_STEPS - 1);
    else if (item == MENU_TOUCH_ALPHA) v = (float)(m->touch_alpha - TOUCH_ALPHA_MIN) / (10 - TOUCH_ALPHA_MIN);
    else return 0;
    if (at) *at = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    return 1;
}

static const char *const PROMPTS[PROMPTS_N] = { "auto", "xbox", "playstation", "nintendo", "steamdeck", "keyboard" };
const char *menu_prompts_key(int p) { return PROMPTS[p < 0 || p >= PROMPTS_N ? 0 : p]; }
int menu_prompts_parse(const char *s) {
    for (int i = 1; i < PROMPTS_N; i++) if (!strncmp(s, PROMPTS[i], strlen(PROMPTS[i]))) return i;
    return PROMPTS_AUTO;
}
int menu_prompts_kind(int p, int in_use) {
    switch (p) {
    case PROMPTS_XBOX:   return in_use == IC_XBOX360 ? IC_XBOX360 : IC_XBOX;
    case PROMPTS_PS:     return IC_IS_PS(in_use) ? in_use : IC_PS5;
    case PROMPTS_SWITCH: return IC_SWITCH;
    case PROMPTS_DECK:   return IC_DECK;
    case PROMPTS_KEYS:   return IC_KEYS;
    default:             return in_use;
    }
}

int menu_kind(const menu_state *m, int item) {
    if (menu_slider(m, item, NULL)) return MK_SLIDER;
    if (is_binding(item) || is_pad_row(item)) return MK_INPUTS;
    if (is_net_text(item)) return MK_TEXT;
    if (opens_page(item) >= 0) return MK_PAGE;
    if (is_plugin_row(item)) return menu_plugin_count(m) <= 0 ? MK_NONE : m->plugin_mode ? MK_PAGE : MK_SWITCH;
    switch (item) {
    case MENU_HIDE_HUD: case MENU_MULTIPLIERS: case MENU_TIMER: case MENU_ATTENUATION: case MENU_PSN_MISSIONS: case MENU_RS_ON:
    case MENU_MOUSE_CAM: case MENU_PC_TYPING: case MENU_LOCKON: case MENU_TEST_TICKS: case MENU_TEST_LOGIC: case MENU_FPS_COUNTER:
    case MENU_CROP: case MENU_FXAA: case MENU_TEX_SCALE: case MENU_AUTO_HDR: case MENU_INTERP: case MENU_LOAD_MODELS: case MENU_UPD_AUTO:
        return MK_SWITCH;
    case MENU_EN_VOICES: return m->en_voices_have ? MK_SWITCH : MK_NONE;
    case MENU_FONT: return m->font_n > 1 ? MK_CHOICE : MK_NONE;
    case MENU_FRAME_RATE: case MENU_FPS_FIXES: case MENU_RESOLUTION: case MENU_RENDER_SCALE: case MENU_D3D_SCALE: case MENU_RENDERER:
    case MENU_DRAW_DIST: case MENU_VERTEX_WORK: case MENU_NET_SAVED: case MENU_SWAP_OC: case MENU_PROMPTS: case MENU_TOUCH_COLOR:
        return MK_CHOICE;
    default: return MK_ACTION;
    }
}

void menu_box(const menu_state *m, int w, int h, int *x, int *y, int *bw, int *bh) {
    (void)m;
    *x = *y = 0;
    *bw = w; *bh = h;
}

int menu_update(menu_state *m, uint32_t held, uint32_t latched) {
    const int fx = update(m, held, latched);
    m->view = menu_view(m);
    return fx;
}

/* ---- the mouse and the touch screen ---------------------------------------- */

static int in_item(const menu_state *m, int item, float x, float y) {
    float ix, iy, iw, ih;
    return menu_item_rect(m, item, &ix, &iy, &iw, &ih) && x >= ix && x < ix + iw && y >= iy && y < iy + ih;
}

static int item_at(const menu_state *m, float x, float y) {
    for (int i = 0; i < MENU_ITEMS; i++) if (in_item(m, i, x, y)) return i;
    return -1;
}

/* The picked item, clicked at x. */
static int press_item(menu_state *m, float x) {
    const int item = m->sel, kind = menu_kind(m, item);
    float at;
    if (item == MENU_CLOSE) { m->open = 0; return MFX_CLOSED; }
    if (item == MENU_QUIT || item == MENU_RESTART) return leave_game(m);
    if (item == MENU_EXTRACT_MODELS) return MFX_EXTRACT;
    if (opens_page(item) >= 0) { open_page(m, item); go_page(m, opens_page(item), -1); return 0; }
    if (is_back(item)) { go_page(m, parent_page(m->page), menu_page_item(m, m->page)); return 0; }
    if (is_ra_row(item)) return 0;
    if (kind == MK_INPUTS) {
        if (is_pad_row(item)) m->pad_col = x >= MENU_COL2_X - 4.0f;
        else m->key_col = x >= MENU_COL2_X - 4.0f;
        return change(m, 0);
    }
    if (menu_slider(m, item, &at)) {
        if (x < MENU_VALUE_X - 6.0f) return 0;
        return change(m, x < MENU_VALUE_X + at * MENU_SLIDER_W ? -1 : 1);
    }
    if (item == MENU_FRAME_RATE) {                     /* straight to the one clicked */
        static const int PLACE[3] = { 30, 60, 120 };
        const int k = x < MENU_VALUE_X - 4.0f ? -1 : (int)((x - MENU_VALUE_X + 4.0f) / MENU_FPS_W);
        if (k < 0 || k > 2 || PLACE[k] == m->fps || (k == 2 && !m->fps120)) return 0;
        m->fps = PLACE[k];
        return MFX_FPS_CHANGED;
    }
    if (kind == MK_CHOICE) {
        if (x < MENU_VALUE_X - 6.0f) return item == MENU_NET_SAVED ? change(m, 0) : 0;   /* a server's name: use it */
        return change(m, x < MENU_VALUE_X + MENU_VALUE_W / 2.0f ? -1 : 1);
    }
    return change(m, is_plugin_row(item) || kind != MK_SWITCH ? 0 : 1);
}

static int touch(menu_state *m, float x, float y) {
    if (!m->open) return 0;
    if (m->key_wait) { m->key_wait = 0; return 0; }
    if (m->pad_wait) { m->pad_wait = 0; return 0; }
    if (m->net_edit) return edit_commit(m);     /* a tap anywhere ends the edit, keeping the text */
    m->net_confirm = 0;
    const int asked = m->confirm;
    m->confirm = 0;
    if (x < MENU_LEFT_X || x >= MENU_RIGHT_X + MENU_RIGHT_W || y < 8.0f || y >= 266.0f) {   /* beside the windows */
        if (m->page != MENU_PAGE_MAIN) { go_page(m, parent_page(m->page), menu_page_item(m, m->page)); return 0; }
        m->open = 0;
        return MFX_CLOSED;
    }
    int item = item_at(m, x, y);
    if (item >= 0 && menu_page_of(item) == MENU_PAGE_MAIN) {     /* a category, from any page */
        if (m->page != MENU_PAGE_MAIN) { m->page = MENU_PAGE_MAIN; m->hold = 0; }
        m->sel = item;
        if (item == asked) m->confirm = asked;
        return item == MENU_FONT ? 0 : press_item(m, x);
    }
    if (m->page == MENU_PAGE_MAIN) {
        if (m->sel == MENU_FONT && x >= MENU_VALUE_X && y >= MENU_ROWS_Y && y < MENU_ROWS_Y + MENU_ROW_H) return press_item(m, x);
        menu_state r;                                            /* the page shown beside them: into it */
        if (!menu_right(m, &r) || (item = item_at(&r, x, y)) < 0) return 0;
        open_page(m, m->sel);
        go_page(m, r.page, item);
        m->view = 0;
        return press_item(m, x);
    }
    if (m->page == MENU_PAGE_RA_LIST && y >= MENU_TABS_Y && y < MENU_TABS_Y + MENU_TAB_H) {
        const int tab = (int)((x - MENU_RIGHT_X - 6.0f) / MENU_TAB_W);
        if (x >= MENU_RIGHT_X + 6.0f && tab < RA_TABS) ra_tab_set(m, tab);
        return 0;
    }
    if (item < 0) return 0;
    m->sel = item;
    if (item == asked) m->confirm = asked;
    return press_item(m, x);
}

int menu_touch(menu_state *m, int w, int h, int x, int y) {
    const int fx = touch(m, (float)x * 480.0f / (float)w, (float)y * 272.0f / (float)h);
    m->view = menu_view(m);
    return fx;
}

void menu_hover(menu_state *m, int w, int h, int x, int y) {
    if (!m->open || m->key_wait || m->pad_wait || m->net_edit || m->net_confirm || m->confirm) return;
    const int item = item_at(m, (float)x * 480.0f / (float)w, (float)y * 272.0f / (float)h);
    if (item < 0 || menu_page_of(item) != m->page) return;
    m->view = menu_view(m);
    m->sel = item;
}

uint32_t menu_filter_game(menu_state *m, uint32_t psp_buttons) {
    if (m->open) { m->game_mask = psp_buttons; return 0; }
    m->game_mask &= psp_buttons;
    return psp_buttons & ~m->game_mask;
}

void fps_meter_init(fps_meter *fm) {
    memset(fm, 0, sizeof *fm);
    fm->value = -1.0;
}

void fps_meter_sample(fps_meter *fm, uint64_t now_us, uint64_t flips) {
    fm->t[fm->head] = now_us;
    fm->f[fm->head] = flips;
    fm->head = (fm->head + 1) % FPS_METER_SAMPLES;
    if (fm->n < FPS_METER_SAMPLES) fm->n++;
    if (fm->n < 2) { fm->refreshed = now_us; return; }
    if (now_us - fm->refreshed < FPS_METER_REFRESH_US) return;
    fm->refreshed = now_us;

    int oldest = (fm->head - 1 + FPS_METER_SAMPLES) % FPS_METER_SAMPLES;
    for (int k = 1; k < fm->n; k++) {
        const int i = (fm->head - 1 - k + 2 * FPS_METER_SAMPLES) % FPS_METER_SAMPLES;
        if (now_us - fm->t[i] > FPS_METER_WINDOW_US) break;
        oldest = i;
    }
    const uint64_t dt = now_us - fm->t[oldest];
    if (dt) fm->value = (double)(flips - fm->f[oldest]) * 1e6 / (double)dt;
}

double fps_meter_value(const fps_meter *fm) { return fm->value; }


#define CELL_W 6
#define CELL_H 9


static void shade(menu_image *img, int x, int y, int w, int h) {
    for (int j = y; j < y + h; j++) {
        if (j < 0 || j >= img->h) continue;
        for (int i = x; i < x + w; i++) {
            if (i < 0 || i >= img->w) continue;
            uint32_t *p = &img->px[j * img->w + i];
            if (img->layer && !(*p >> 24)) *p = 0xC0000000u;
            else *p = 0xFF000000u | ((*p >> 2) & 0x003F3F3Fu);
        }
    }
}

#define WHITE  0xFFFFFFu

void fps_draw(const fps_meter *fm, menu_image *img) { fps_draw_both(fm, NULL, img); }

void fps_draw_both(const fps_meter *fm, const fps_meter *shown, menu_image *img) {
    char line[64];
    const double v = fps_meter_value(fm), s = shown ? fps_meter_value(shown) : -1.0;
    if (v < 0) snprintf(line, sizeof line, "ACTUAL --.- FPS");
    else       snprintf(line, sizeof line, "ACTUAL %4.1f FPS", v);
    if (shown) {
        const size_t n = strlen(line);
        if (s < 0) snprintf(line + n, sizeof line - n, "  INTERPOLATED --.- FPS");
        else       snprintf(line + n, sizeof line - n, "  INTERPOLATED %5.1f FPS", s);
    }
    const int w = menu_text_width(line) + 5, h = CELL_H + 2;
    shade(img, 2, 2, w, h);
    menu_text(img, 5, 4, line, WHITE);
}
