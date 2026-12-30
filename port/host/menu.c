
#include "menu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int plugin_at(const menu_state *m, int idx);
static int plugin_count(const menu_state *m);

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

int menu_render_scale_rows(int rs) { return rs == RS_1080P ? 1080 : rs == RS_720P ? 720 : 272; }
const char *menu_render_scale_name(int rs) { return rs == RS_1080P ? "1080P" : rs == RS_720P ? "720P" : "NATIVE"; }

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
           P_TRIANGLE = 0x1000, P_CIRCLE = 0x2000, P_CROSS = 0x4000, P_SQUARE = 0x8000, P_SELECT = 0x0001 };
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
    return m;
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

static int is_password(int item) { return item == MENU_NET_PASSWORD || item == MENU_RA_PASSWORD; }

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
#define NET_AUTO_LABEL "AUTO (FIND ON LAN)"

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
        int k = 0;
        while (k < 2 && ORDER[k] != m->fps) k++;
        m->fps = ORDER[(k + (dir < 0 ? 2 : 1)) % 3];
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
    return item >= MENU_PAD_FIRST ? MENU_PAGE_PAD : item >= MENU_KEY_FIRST ? MENU_PAGE_KEYS : item >= MENU_PLUGIN_FIRST ? MENU_PAGE_PLUGINS
         : item >= MENU_FRAME_RATE ? MENU_PAGE_GRAPHICS : item >= MENU_TEST_TICKS ? MENU_PAGE_TESTS
         : item >= MENU_RS_ON ? MENU_PAGE_CONTROLS : MENU_PAGE_MAIN;
}

static int g_plugin_mode;

static int page_item(int page) {
    return page == MENU_PAGE_RA ? MENU_RA : page == MENU_PAGE_RA_LIST ? MENU_RA_LIST : page == MENU_PAGE_HUD ? MENU_HUD : page == MENU_PAGE_AUDIO ? MENU_AUDIO : page == MENU_PAGE_NETWORK ? MENU_NETWORK : page == MENU_PAGE_TESTS ? MENU_TESTS : page == MENU_PAGE_GRAPHICS ? MENU_GRAPHICS
         : page == MENU_PAGE_PLUGINS ? (g_plugin_mode ? MENU_PLUGIN_SETTINGS : MENU_PLUGINS)
         : page == MENU_PAGE_KEYS ? MENU_KEYS : page == MENU_PAGE_PAD ? MENU_PAD : MENU_CONTROLS;
}
static int parent_page(int page) { return page == MENU_PAGE_RA_LIST ? MENU_PAGE_RA : page == MENU_PAGE_KEYS || page == MENU_PAGE_PAD ? MENU_PAGE_CONTROLS : MENU_PAGE_MAIN; }

static int opens_page(int item) {
    return item == MENU_RA ? MENU_PAGE_RA : item == MENU_RA_LIST ? MENU_PAGE_RA_LIST : item == MENU_HUD ? MENU_PAGE_HUD : item == MENU_AUDIO ? MENU_PAGE_AUDIO : item == MENU_NETWORK ? MENU_PAGE_NETWORK : item == MENU_CONTROLS ? MENU_PAGE_CONTROLS : item == MENU_TESTS ? MENU_PAGE_TESTS
         : item == MENU_GRAPHICS ? MENU_PAGE_GRAPHICS
         : item == MENU_PLUGINS || item == MENU_PLUGIN_SETTINGS ? MENU_PAGE_PLUGINS
         : item == MENU_KEYS ? MENU_PAGE_KEYS : item == MENU_PAD ? MENU_PAGE_PAD : -1;
}

static int is_back(int item) {
    return item == MENU_RA_BACK || item == MENU_RA_LIST_BACK || item == MENU_HUD_BACK || item == MENU_AUDIO_BACK || item == MENU_NETWORK_BACK || item == MENU_CONTROLS_BACK || item == MENU_TESTS_BACK || item == MENU_GRAPHICS_BACK
        || item == MENU_PLUGINS_BACK || item == MENU_KEYS_BACK || item == MENU_PAD_BACK;
}

static int is_plugin_row(int item) { return item >= MENU_PLUGIN_FIRST && item < MENU_PLUGINS_BACK; }

static int plugin_count(const menu_state *m) {
    if (!m->plugin_mode) return m->plugin_n;
    int n = 0;
    for (int k = 0; k < m->plugin_n; k++) n += m->plugin_has_settings && m->plugin_has_settings(k);
    return n;
}

static int plugin_at(const menu_state *m, int idx) {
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
static int ra_rows(const menu_state *m) { return m->ra_n <= 0 ? 1 : m->ra_n < MENU_RA_ROWS ? m->ra_n : MENU_RA_ROWS; }

static int shown(const menu_state *m, int item) {
    if (is_ra_row(item) && item - MENU_RA_FIRST >= ra_rows(m)) return 0;
    if (is_plugin_row(item) && item - MENU_PLUGIN_FIRST >= plugin_rows(m)) return 0;
    return !m->hidden[item] && menu_page_of(item) == m->page;
}

static void open_page(menu_state *m, int item) {
    if (item == MENU_RA_LIST) m->ra_first = 0;
    if (item == MENU_PLUGINS || item == MENU_PLUGIN_SETTINGS) {
        m->plugin_mode = item == MENU_PLUGIN_SETTINGS;
        g_plugin_mode = m->plugin_mode;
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

void menu_ra_signed_in(menu_state *m, int in) {
    if (m->page == MENU_PAGE_RA_LIST) {            /* the list can get shorter (another account) */
        if (m->ra_first > m->ra_n - ra_rows(m)) m->ra_first = m->ra_n > ra_rows(m) ? m->ra_n - ra_rows(m) : 0;
        if (is_ra_row(m->sel) && !shown(m, m->sel)) m->sel = MENU_RA_FIRST;
    }
    if (in == m->ra_in) return;
    m->ra_in = in;
    m->hidden[MENU_RA_USER] = m->hidden[MENU_RA_PASSWORD] = in != 0;
    if (!in) return;
    if (m->net_edit == MENU_RA_USER || m->net_edit == MENU_RA_PASSWORD) m->net_edit = 0;
    if (m->sel == MENU_RA_USER || m->sel == MENU_RA_PASSWORD) m->sel = MENU_RA_SIGN;
}

int menu_update(menu_state *m, uint32_t held, uint32_t latched) {
    const uint32_t press = (held & ~m->prev) | latched;
    m->prev = held;
    int fx = 0;

    if (!m->open) {
        m->key_wait = m->key_msg = 0;
        m->pad_wait = m->pad_msg = 0;
        m->net_edit = 0;
        m->net_confirm = 0;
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
    if (press & MI_BACK) {
        if (m->page != MENU_PAGE_MAIN) { go_page(m, parent_page(m->page), page_item(m->page)); return fx; }
        m->open = 0;
        return fx | MFX_CLOSED;
    }

    int step = 0;
    if (press & MI_UP) step = -1;
    else if (press & MI_DOWN) step = 1;
    if (held & (MI_UP | MI_DOWN)) {
        if (++m->hold > REPEAT_DELAY && (m->hold - REPEAT_DELAY) % REPEAT_EVERY == 0)
            step = (held & MI_UP) ? -1 : 1;
    } else {
        m->hold = 0;
    }
    if (step && m->page == MENU_PAGE_PLUGINS && is_plugin_row(m->sel)) {
        const int row = m->sel - MENU_PLUGIN_FIRST, rows = plugin_rows(m);
        if (step > 0 && row == rows - 1 && m->plugin_first + rows < plugin_count(m)) { m->plugin_first++; step = 0; }
        else if (step < 0 && row == 0 && m->plugin_first > 0) { m->plugin_first--; step = 0; }
    }
    if (step && is_ra_row(m->sel)) {               /* the same: the list scrolls under the selection */
        const int row = m->sel - MENU_RA_FIRST, rows = ra_rows(m);
        if (step > 0 && row == rows - 1 && m->ra_first + rows < m->ra_n) { m->ra_first++; step = 0; }
        else if (step < 0 && row == 0 && m->ra_first > 0) { m->ra_first--; step = 0; }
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
        } else if (m->sel == MENU_QUIT) {
            if (press & MI_CONFIRM) { m->open = 0; fx |= MFX_CLOSED | MFX_QUIT; }
        } else if (m->sel == MENU_RESTART) {
            if (press & MI_CONFIRM) { m->open = 0; fx |= MFX_CLOSED | MFX_QUIT | MFX_RESTART; }
        } else if (m->sel == MENU_EXTRACT_MODELS) {
            if (press & MI_CONFIRM) fx |= MFX_EXTRACT;
        } else if (opens_page(m->sel) >= 0) {
            if (press & (MI_CONFIRM | MI_RIGHT)) { open_page(m, m->sel); go_page(m, opens_page(m->sel), -1); }
        } else if (is_back(m->sel)) {
            if (press & (MI_CONFIRM | MI_LEFT)) go_page(m, parent_page(m->page), page_item(m->page));
        } else {
            fx |= change(m, (press & MI_LEFT) ? -1 : (press & MI_RIGHT) ? 1 : 0);
        }
    }
    return fx;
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


static void put(menu_image *img, int x, int y, uint32_t rgb) {
    if (x >= 0 && y >= 0 && x < img->w && y < img->h) img->px[y * img->w + x] = 0xFF000000u | rgb;
}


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

static void frame(menu_image *img, int x, int y, int w, int h, uint32_t rgb) {
    for (int i = x; i < x + w; i++) { put(img, i, y, rgb); put(img, i, y + h - 1, rgb); }
    for (int j = y; j < y + h; j++) { put(img, x, j, rgb); put(img, x + w - 1, j, rgb); }
}

#define WHITE  0xFFFFFFu
#define GREY   0xA0A0A0u
#define YELLOW 0xFFD040u
#define ORANGE 0xFF9040u

static int shown_items(const menu_state *m) {
    int n = 0;
    for (int i = 0; i < MENU_ITEMS; i++) n += shown(m, i);
    return n;
}
#define BOX_W 288
#define ROW_H (CELL_H + 2)
#define ROWS_Y (8 + CELL_H + 8)
#define VALUE_X 130
#define KEYS_SAVED (2 * CELL_H + 6)
#define COL2 80      /* CONTROLLER and KEYBOARD/MOUSE: the second input's column, from VALUE_X */

void menu_box(const menu_state *m, int w, int h, int *x, int *y, int *bw, int *bh) {
    *bw = BOX_W;
    *bh = 261 + ROW_H * (shown_items(m) - 16) - (m->page == MENU_PAGE_KEYS ? KEYS_SAVED : 0);
    *x = (w - *bw) / 2;
    *y = (h - *bh) / 2;
}

static int is_editor(int item) {
    return item == MENU_KEYS_RESET || is_binding(item) || item == MENU_PAD_RESET || is_pad_row(item);
}

int menu_touch(menu_state *m, int w, int h, int x, int y) {
    if (!m->open) return 0;
    if (m->key_wait) { m->key_wait = 0; return 0; }
    if (m->pad_wait) { m->pad_wait = 0; return 0; }
    if (m->net_edit) return edit_commit(m);     /* a tap anywhere ends the edit, keeping the text */
    int x0, y0, bw, bh;
    menu_box(m, w, h, &x0, &y0, &bw, &bh);
    if (x < x0 || x >= x0 + bw || y < y0 || y >= y0 + bh) {
        if (m->page != MENU_PAGE_MAIN) { go_page(m, parent_page(m->page), page_item(m->page)); return 0; }
        m->open = 0;
        return MFX_CLOSED;
    }
    const int row = (y - (y0 + ROWS_Y - 1)) / ROW_H;
    if (y < y0 + ROWS_Y - 1 || row < 0) return 0;
    int item = -1;
    for (int i = 0, r = 0; i < MENU_ITEMS; i++) {
        if (!shown(m, i)) continue;
        if (r++ == row) { item = i; break; }
    }
    if (item < 0) return 0;
    m->sel = item;
    if (item == MENU_CLOSE) { m->open = 0; return MFX_CLOSED; }
    if (item == MENU_QUIT) { m->open = 0; return MFX_CLOSED | MFX_QUIT; }
    if (item == MENU_RESTART) { m->open = 0; return MFX_CLOSED | MFX_QUIT | MFX_RESTART; }
    if (item == MENU_EXTRACT_MODELS) return MFX_EXTRACT;
    if (opens_page(item) >= 0) { open_page(m, item); go_page(m, opens_page(item), -1); return 0; }
    if (is_back(item)) { go_page(m, parent_page(m->page), page_item(m->page)); return 0; }
    if (is_pad_row(item)) m->pad_col = x >= x0 + VALUE_X + COL2 - CELL_W;
    if (is_binding(item)) m->key_col = x >= x0 + VALUE_X + COL2 - CELL_W;
    if (is_editor(item) || is_net_text(item) || item == MENU_RA_SIGN) return change(m, 0);
    return change(m, x < x0 + VALUE_X + 30 ? -1 : 1);
}

/* " / L3" for the close hint: SETTINGS MENU's first input that closes the open menu too (pad_menu_held). */
static void close_button(const menu_state *m, char *out, size_t cap) {
    out[0] = '\0';
    for (int c = 0; c < 2; c++) {
        const int i = m->pad.in[PADR_MENU][c];
        uint32_t block = 0;
        if (!i || !pad_menu_held(&m->pad, PADI_BIT(i), 1, &block)) continue;
        snprintf(out, cap, " / %s", pad_input_name(i, m->pad_ps));
        return;
    }
}

/* A CONTROLLER or KEYBOARD/MOUSE row's two inputs, the picked one in brackets on the selected row. */
static void draw_input_row(const menu_state *m, menu_image *img, int item, int x, int y, uint32_t col) {
    const int pad = is_pad_row(item);
    for (int c = 0; c < 2; c++, x += COL2) {
        const int picked = item == m->sel && c == (pad ? m->pad_col : m->key_col), wait = picked && item == (pad ? m->pad_wait : m->key_wait);
        char kn[24] = "";
        if (!pad) key_name(m->keys.vk[item - MENU_KEY_FIRST][c], kn, sizeof kn);
        const char *name = wait ? "PRESS..." : pad ? pad_input_name(m->pad.in[item - MENU_PAD_FIRST][c], m->pad_ps) : kn[0] ? kn : "NONE";
        const uint32_t cc = wait ? ORANGE : picked ? YELLOW : item == m->sel ? WHITE : col;
        menu_text(img, x, y, name, cc);
        if (!picked) continue;
        menu_text(img, x - CELL_W, y, "[", cc);
        menu_text(img, x + menu_text_width(name), y, "]", cc);
    }
}

/* The key a hint names for a row: its first, else its second. */
static void row_key_name(const menu_state *m, int row, char *out, size_t cap) {
    const unsigned *k = m->keys.vk[row];
    key_name(k[0] ? k[0] : k[1], out, cap);
    if (!out[0]) snprintf(out, cap, "NONE");
}

void menu_draw(const menu_state *m, menu_image *img, int game_fps, const char *hotkey) {
    if (!m->open) return;
    char line[96];
    int x0, y0, bw, bh;
    menu_box(m, img->w, img->h, &x0, &y0, &bw, &bh);
    shade(img, x0, y0, bw, bh);
    frame(img, x0, y0, bw, bh, GREY);

    int y = y0 + 8;
    char plugins_title[64];
    const char *ptitle = m->plugin_mode ? "SETTINGS > PLUGIN SETTINGS" : "SETTINGS > PLUGINS";
    const int pcount = plugin_count(m);
    if (pcount > plugin_rows(m))
        snprintf(plugins_title, sizeof plugins_title, "%s (%d-%d OF %d)", ptitle, m->plugin_first + 1,
                 m->plugin_first + plugin_rows(m), pcount);
    else snprintf(plugins_title, sizeof plugins_title, "%s", ptitle);
    char ra_title[64] = "RETROACHIEVEMENTS > ACHIEVEMENTS";
    if (m->ra_n > MENU_RA_ROWS)
        snprintf(ra_title, sizeof ra_title, "ACHIEVEMENTS (%d-%d OF %d)", m->ra_first + 1, m->ra_first + ra_rows(m), m->ra_n);
    menu_text(img, x0 + 10, y, m->page == MENU_PAGE_AUDIO ? "SETTINGS > AUDIO"
                             : m->page == MENU_PAGE_HUD ? "SETTINGS > HUD"
                             : m->page == MENU_PAGE_NETWORK ? "SETTINGS > NETWORK"
                             : m->page == MENU_PAGE_RA ? "SETTINGS > RETROACHIEVEMENTS"
                             : m->page == MENU_PAGE_RA_LIST ? ra_title
                             : m->page == MENU_PAGE_CONTROLS ? "SETTINGS > CONTROLS"
                             : m->page == MENU_PAGE_KEYS ? "SETTINGS > CONTROLS > KEYBOARD/MOUSE"
                             : m->page == MENU_PAGE_PAD ? "SETTINGS > CONTROLS > CONTROLLER"
                             : m->page == MENU_PAGE_TESTS ? "SETTINGS > TESTS (60 / 120 FPS)"
                             : m->page == MENU_PAGE_GRAPHICS ? "SETTINGS > GRAPHICS"
                             : m->page == MENU_PAGE_PLUGINS ? plugins_title : "SETTINGS", WHITE);
    y += CELL_H + 8;

    static const char *const NAMES[MENU_ITEMS] = {
        [MENU_GRAPHICS] = "GRAPHICS", [MENU_HUD] = "HUD", [MENU_HUD_BACK] = "BACK", [MENU_AUDIO] = "AUDIO", [MENU_AUDIO_BACK] = "BACK", [MENU_MASTER_VOL] = "MASTER VOLUME",
        [MENU_MUSIC_VOL] = "MUSIC VOLUME", [MENU_VOICE_VOL] = "VOICES VOLUME", [MENU_MOVIE_VOL] = "MOVIES VOLUME", [MENU_SFX_VOL] = "SFX VOLUME", [MENU_ATTENUATION] = "ATTENUATION",
        [MENU_NETWORK] = "NETWORK", [MENU_NET_SERVER] = "INTERNET SERVER", [MENU_NET_SAVED] = "SAVED SERVERS",
        [MENU_NET_ACCOUNT] = "ACCOUNT", [MENU_NET_PASSWORD] = "PASSWORD",
        [MENU_NET_HOST_PORT] = "HOST PORT", [MENU_NET_JOIN] = "JOIN ADDRESS",
        [MENU_NETWORK_BACK] = "BACK",
        [MENU_RA] = "RETROACHIEVEMENTS", [MENU_RA_USER] = "USER NAME", [MENU_RA_PASSWORD] = "PASSWORD", [MENU_RA_SIGN] = "SIGN IN",
        [MENU_RA_LIST] = "ACHIEVEMENTS", [MENU_RA_BACK] = "BACK", [MENU_RA_LIST_BACK] = "BACK",
        [MENU_EN_VOICES] = "ENGLISH VOICES",
        [MENU_FONT] = "FONT", [MENU_CONTROLS] = "CONTROLS", [MENU_TESTS] = "TESTS", [MENU_EXTRACT_MODELS] = "EXTRACT MODELS", [MENU_LOAD_MODELS] = "LOAD MODELS", [MENU_PLUGINS] = "PLUGINS", [MENU_PLUGIN_SETTINGS] = "PLUGIN SETTINGS", [MENU_RESTART] = "RESTART GAME", [MENU_QUIT] = "QUIT GAME", [MENU_CLOSE] = "CLOSE",
        [MENU_PSN_MISSIONS] = "AD HOC PSN MISSIONS", [MENU_PLUGINS_BACK] = "BACK",
        [MENU_RS_ON] = "RIGHT STICK", [MENU_RS_SPEED] = "SENSITIVITY X", [MENU_RS_SPEED_Y] = "SENSITIVITY Y", [MENU_DEADZONE] = "STICK DEADZONE",
        [MENU_MOUSE_CAM] = "MOUSE CAMERA", [MENU_KEYS] = "KEYBOARD/MOUSE", [MENU_SWAP_OC] = "CIRCLE/CROSS", [MENU_PC_TYPING] = "KEYBOARD TYPING", [MENU_LOCKON] = "ENHANCED LOCK ON",
        [MENU_PAD] = "CONTROLLER",
        [MENU_TOUCH_COLOR] = "TOUCH COLOR", [MENU_TOUCH_ALPHA] = "TOUCH OPACITY", [MENU_CONTROLS_BACK] = "BACK",
        [MENU_TEST_TICKS] = "TICK PACING", [MENU_TEST_LOGIC] = "30 HZ LOGIC", [MENU_TESTS_BACK] = "BACK",
        [MENU_FRAME_RATE] = "FRAME RATE", [MENU_FPS_FIXES] = "FPS FIXES", [MENU_FPS_COUNTER] = "FPS COUNTER", [MENU_RESOLUTION] = "RESOLUTION",
        [MENU_RENDER_SCALE] = "RENDER SCALE", [MENU_D3D_SCALE] = "D3D11 SCALE", [MENU_FXAA] = "FXAA", [MENU_CROP] = "CROP TO 16:9", [MENU_TEX_SCALE] = "TEXTURE SCALING", [MENU_AUTO_HDR] = "AUTO HDR", [MENU_RENDERER] = "RENDERER", [MENU_DRAW_DIST] = "DRAW DISTANCE", [MENU_VERTEX_WORK] = "VERTEX WORK", [MENU_INTERP] = "INTERPOLATION", [MENU_BUBBLES] = "SPEECH BUBBLES", [MENU_HUD_SIZE] = "HUD SIZE", [MENU_HIDE_HUD] = "HIDE HUD", [MENU_MULTIPLIERS] = "MULTIPLIER TEXT", [MENU_TIMER] = "TIMER",
        [MENU_GRAPHICS_BACK] = "BACK",
        [MENU_KEY_FIRST + KB_UP] = "UP", [MENU_KEY_FIRST + KB_DOWN] = "DOWN", [MENU_KEY_FIRST + KB_LEFT] = "LEFT",
        [MENU_KEY_FIRST + KB_RIGHT] = "RIGHT", [MENU_KEY_FIRST + KB_TRIANGLE] = "TRIANGLE",
        [MENU_KEY_FIRST + KB_CIRCLE] = "CIRCLE", [MENU_KEY_FIRST + KB_CROSS] = "CROSS",
        [MENU_KEY_FIRST + KB_SQUARE] = "SQUARE", [MENU_KEY_FIRST + KB_L] = "L", [MENU_KEY_FIRST + KB_R] = "R",
        [MENU_KEY_FIRST + KB_START] = "START", [MENU_KEY_FIRST + KB_SELECT] = "SELECT",
        [MENU_KEY_FIRST + KB_STICK_UP] = "STICK UP", [MENU_KEY_FIRST + KB_STICK_DOWN] = "STICK DOWN",
        [MENU_KEY_FIRST + KB_STICK_LEFT] = "STICK LEFT", [MENU_KEY_FIRST + KB_STICK_RIGHT] = "STICK RIGHT",
        [MENU_KEY_FIRST + KB_FIRST_PERSON] = "FIRST PERSON",
        [MENU_KEYS_RESET] = "DEFAULT KEYS", [MENU_KEYS_BACK] = "BACK",
        [MENU_PAD_FIRST + PADR_UP] = "UP", [MENU_PAD_FIRST + PADR_DOWN] = "DOWN", [MENU_PAD_FIRST + PADR_LEFT] = "LEFT",
        [MENU_PAD_FIRST + PADR_RIGHT] = "RIGHT", [MENU_PAD_FIRST + PADR_TRIANGLE] = "TRIANGLE",
        [MENU_PAD_FIRST + PADR_CIRCLE] = "CIRCLE", [MENU_PAD_FIRST + PADR_CROSS] = "CROSS",
        [MENU_PAD_FIRST + PADR_SQUARE] = "SQUARE", [MENU_PAD_FIRST + PADR_L] = "L", [MENU_PAD_FIRST + PADR_R] = "R",
        [MENU_PAD_FIRST + PADR_START] = "START", [MENU_PAD_FIRST + PADR_SELECT] = "SELECT",
        [MENU_PAD_FIRST + PADR_FIRST_PERSON] = "FIRST PERSON", [MENU_PAD_FIRST + PADR_MENU] = "SETTINGS MENU",
        [MENU_PAD_RESET] = "DEFAULT BUTTONS", [MENU_PAD_BACK] = "BACK" };
    char closes[24];
    close_button(m, closes, sizeof closes);
    char vol[VOL_N][16], att[24];
    for (int k = 0; k < VOL_N; k++) snprintf(vol[k], sizeof vol[k], "< %d%% >", m->vol[k] * 10);
    snprintf(att, sizeof att, "%s", m->att == ATT_OFF ? "< OFF >" : "< ON >");
    char ren[32];
    snprintf(ren, sizeof ren, "< %s >%s", m->renderer == REN_GL ? "OPENGL" : "D3D11", m->renderer != m->renderer_now ? " RESTART" : "");
    char res[24];
    snprintf(res, sizeof res, "< %s >", menu_res_name(m->res));

    char rsc[32];
    snprintf(rsc, sizeof rsc, "< %s >%s", menu_render_scale_name(m->render_scale),
             m->render_scale != m->render_scale_now ? " RESTART" : "");
    char dsc[32];
    snprintf(dsc, sizeof dsc, "< %dX >%s", m->d3d_scale, m->d3d_scale != m->d3d_scale_now ? " RESTART" : "");
    char hdr[32];
    snprintf(hdr, sizeof hdr, "< %s >%s", m->auto_hdr ? "ON" : "OFF", m->auto_hdr != m->auto_hdr_now ? " RESTART" : "");
    char tsc[32];
    snprintf(tsc, sizeof tsc, "< %s >%s", m->tex_scale ? "ON" : "OFF", m->tex_scale != m->tex_scale_now ? " RESTART" : "");
    char bub[16], hud[16];
    snprintf(bub, sizeof bub, "< %d%% >", m->bubbles);
    snprintf(hud, sizeof hud, "< %d%% >", m->hud_size);
    char rs[24], rsy[24];
    snprintf(rs, sizeof rs, "< %.2fX >", (double)menu_rs_speed(m));
    snprintf(rsy, sizeof rsy, "< %.2fX >", (double)menu_rs_speed_y(m));
    char font[32];
    if (m->font_n > 1) snprintf(font, sizeof font, "< %.18s >", m->font_name);
    else snprintf(font, sizeof font, "%.24s", m->font_name[0] ? m->font_name : "NONE");
    char tcol[24], talpha[24];
    snprintf(tcol, sizeof tcol, "< %s >", menu_touch_color_name(m->touch_color));
    snprintf(talpha, sizeof talpha, "< %d%% >", m->touch_alpha * 10);
    /* NETWORK: an address too long for the value column shows its end */
    enum { NET_COLS = (BOX_W - VALUE_X - 8) / CELL_W };
    char nsrv[NET_COLS + 1], njoin[NET_COLS + 1], nport[16], nsaved[NET_COLS + 1], nedit[NET_COLS + 1], nacct[NET_COLS + 1], npw[NET_COLS + 1];
    int edit_from = 0;
    {
        const char *src[3] = { m->net_server, m->net_join, NULL };
        char *dst[3] = { nsrv, njoin, NULL };
        for (int k = 0; src[k]; k++) {
            const int n = (int)strlen(src[k]);
            if (n <= NET_COLS) snprintf(dst[k], NET_COLS + 1, "%s", src[k]);
            else snprintf(dst[k], NET_COLS + 1, "..%s", src[k] + n - (NET_COLS - 2));
        }
        if (!m->net_join[0]) snprintf(njoin, sizeof njoin, "(ASKED)");
        if (!strcmp(m->net_server, "auto")) snprintf(nsrv, sizeof nsrv, NET_AUTO_LABEL);
        snprintf(nport, sizeof nport, "%s", m->net_port);
        const int np = net_pick_n(m), k = m->net_saved_sel < np ? m->net_saved_sel : 0;
        if (m->net_confirm) snprintf(nsaved, sizeof nsaved, "SELECT AGAIN: DELETE");
        else {
            const char *sv = net_pick_virtual(m, k) ? NET_AUTO_LABEL
                           : m->net_saved_name[k][0] ? m->net_saved_name[k]
                           : !strcmp(m->net_saved[k], "auto") ? NET_AUTO_LABEL : m->net_saved[k];
            const int n = (int)strlen(sv);
            if (n <= NET_COLS - 4) snprintf(nsaved, sizeof nsaved, "< %s >", sv);
            else snprintf(nsaved, sizeof nsaved, "< ..%s >", sv + n - (NET_COLS - 6));
        }
        const int n = (int)strlen(m->net_buf);
        if (m->net_caret >= NET_COLS) edit_from = m->net_caret - (NET_COLS - 1);
        snprintf(nedit, sizeof nedit, "%.*s", NET_COLS, m->net_buf + (edit_from < n ? edit_from : n));
        if (is_password(m->net_edit) && !m->net_show_pw)   /* masked while typing too, unless shown */
            for (char *c = nedit; *c; c++) *c = '*';
        snprintf(nacct, sizeof nacct, "%s", m->net_account[0] ? m->net_account : "(NONE: A GUEST)");
        const int pn = (int)strlen(m->net_password);
        if (!pn) snprintf(npw, sizeof npw, "(NONE)");
        else { memset(npw, '*', (size_t)(pn < NET_COLS ? pn : NET_COLS)); npw[pn < NET_COLS ? pn : NET_COLS] = '\0'; }
    }
    char ruser[NET_COLS + 1], rpw[NET_COLS + 1];
    snprintf(ruser, sizeof ruser, "%.*s", NET_COLS, m->ra_user[0] ? m->ra_user : "(NONE)");
    snprintf(rpw, sizeof rpw, "%.*s", (int)strlen(m->ra_password), "************************");
    if (!m->ra_password[0]) snprintf(rpw, sizeof rpw, "(NONE)");
    char dz[16];
    if (m->deadzone) snprintf(dz, sizeof dz, "< %d%% >", menu_deadzone_pct(m));
    else snprintf(dz, sizeof dz, "< DEFAULT >");
    for (int i = 0; i < MENU_ITEMS; i++) {
        if (!shown(m, i)) continue;
        const uint32_t col = (m->key_wait && i == m->key_wait) || (m->pad_wait && i == m->pad_wait) ? ORANGE : i == m->sel ? YELLOW : WHITE;
        if (i == m->sel) menu_text(img, x0 + 10, y, ">", col);
        if (is_ra_row(i)) {                               /* an achievement: the whole width, its points at the right */
            menu_ra_row a;
            if (m->ra_n > 0 && m->ra_row && m->ra_row(m->ra_first + i - MENU_RA_FIRST, &a)) {
                snprintf(line, sizeof line, "%s %.34s", a.unlocked ? "[X]" : "[ ]", a.title);
                menu_text(img, x0 + 22, y, line, i == m->sel ? col : a.unlocked ? 0x80FF80u : WHITE);
                snprintf(line, sizeof line, "%u", a.points);
                menu_text(img, x0 + bw - 10 - menu_text_width(line), y, line, col);
            } else menu_text(img, x0 + 22, y, m->ra_in ? "NO ACHIEVEMENTS TO SHOW" : "SIGN IN TO SEE THEM", col);
            y += ROW_H;
            continue;
        }
        char pname[24];
        const int pk = is_plugin_row(i) ? plugin_at(m, m->plugin_first + i - MENU_PLUGIN_FIRST) : -1;
        if (is_plugin_row(i)) snprintf(pname, sizeof pname, "%.18s", !pcount ? (m->plugin_mode ? "NO PLUGIN SETTINGS" : "NO PLUGINS") : pk >= 0 && m->plugin_label ? m->plugin_label(pk) : "?");
        menu_text(img, x0 + 22, y, is_plugin_row(i) ? pname : i == MENU_RA_SIGN && m->ra_in ? "SIGN OUT" : NAMES[i], col);
        const char *v = i == MENU_FRAME_RATE ? (m->fps == 120 ? (m->interp ? "< 120 FPS >" : "< 120 FPS EXPERIMENTAL >")
                                                : m->fps == 60 ? "< 60 FPS >" : "< 30 FPS >")
                      : i == MENU_INTERP ? (m->interp ? "< ON >" : "< OFF >")
                      : i == MENU_BUBBLES ? bub
                      : i == MENU_HUD_SIZE ? hud
                      : i == MENU_HIDE_HUD ? (m->hide_hud ? "< ON >" : "< OFF >")
                      : i == MENU_MULTIPLIERS ? (m->multipliers ? "< ON >" : "< OFF >")
                      : i == MENU_TIMER ? (m->timer ? "< ON >" : "< OFF >")
                      : i == MENU_FPS_FIXES ? (m->fps_fixes == 1 ? "< ON >" : m->fps_fixes == 3 ? "< TIMING ONLY >" : m->fps_fixes == 4 ? "< NO ARRIVAL >" : m->fps_fixes == 5 ? "< NO SITES >" : m->fps_fixes == 6 ? "< NO PERIOD >" : "< OFF >")
                      : i == MENU_FPS_COUNTER ? (m->show_fps ? "< ON >" : "< OFF >")
                      : i == MENU_DRAW_DIST ? (m->draw_dist ? "< FAR >" : "< NORMAL >")
                      : i == MENU_VERTEX_WORK ? (m->gpu_vertex ? "< GPU >" : "< CPU >")
                      : i == MENU_EXTRACT_MODELS ? m->model_note
                      : i == MENU_LOAD_MODELS ? (m->load_models ? "< ON >" : "< OFF >")
                      : m->net_edit && i == m->net_edit ? nedit
                      : i == MENU_NET_SERVER ? nsrv : i == MENU_NET_JOIN ? njoin : i == MENU_NET_HOST_PORT ? nport
                      : i == MENU_NET_SAVED ? nsaved : i == MENU_NET_ACCOUNT ? nacct : i == MENU_NET_PASSWORD ? npw
                      : i == MENU_RA_USER ? ruser : i == MENU_RA_PASSWORD ? rpw : i == MENU_RA_SIGN ? m->ra_who : i == MENU_RA_LIST ? m->ra_state
                      : i == MENU_GRAPHICS || i == MENU_HUD || i == MENU_AUDIO || i == MENU_NETWORK || i == MENU_RA || i == MENU_PLUGINS || i == MENU_PLUGIN_SETTINGS ? ">"
                      : is_plugin_row(i) ? (pk >= 0 && pk < m->plugin_n ? (m->plugin_mode ? ">" : m->plugin_enabled && m->plugin_enabled(pk) ? "< ON >" : "< OFF >") : "")
                      : i == MENU_TEST_TICKS ? (m->test_ticks ? "< ON >" : "< OFF >")
                      : i == MENU_TEST_LOGIC ? (m->test_logic ? "< ON >" : "< OFF >")
                      : i == MENU_RS_ON ? (m->rs_on ? "< ON >" : "< OFF >") : i == MENU_CONTROLS || i == MENU_TESTS || i == MENU_KEYS || i == MENU_PAD ? ">"
                      : i == MENU_RS_SPEED ? rs : i == MENU_RS_SPEED_Y ? rsy
                      : i == MENU_RESOLUTION ? res : i == MENU_RENDERER ? ren : i == MENU_RENDER_SCALE ? rsc : i == MENU_D3D_SCALE ? dsc : i == MENU_FXAA ? (m->fxaa ? "< ON >" : "< OFF >")
                      : i == MENU_CROP ? (m->crop ? "< ON >" : "< OFF >") : i == MENU_TEX_SCALE ? tsc : i == MENU_AUTO_HDR ? hdr
                      : i >= MENU_MASTER_VOL && i <= MENU_SFX_VOL ? vol[i - MENU_MASTER_VOL]
                      : i == MENU_ATTENUATION ? att : i == MENU_FONT ? font
                      : i == MENU_EN_VOICES ? (!m->en_voices_have ? "NOT INSTALLED" : m->en_voices ? "< ON >" : "< OFF >")
                      : i == MENU_SWAP_OC ? (m->swap_oc ? "< SWAPPED >" : "< NORMAL >")
                      : i == MENU_DEADZONE ? dz : i == MENU_MOUSE_CAM ? (m->mouse_cam ? "< ON >" : "< OFF >")
                      : i == MENU_PC_TYPING ? (m->pc_typing ? "< ON >" : "< OFF >")
                      : i == MENU_LOCKON ? (m->lockon ? "< ON >" : "< OFF >")

                      : i == MENU_PSN_MISSIONS ? (m->psn_missions ? "< ON >" : "< OFF >")
                      : i == MENU_TOUCH_COLOR ? tcol : i == MENU_TOUCH_ALPHA ? talpha : "";
        if (is_pad_row(i) || is_binding(i)) draw_input_row(m, img, i, x0 + VALUE_X, y, col);
        else {                                             /* a long name (AD HOC PSN MISSIONS) pushes its value right */
            const int after = is_plugin_row(i) ? 0 : 22 + menu_text_width(NAMES[i]) + CELL_W;
            menu_text(img, x0 + (after > VALUE_X ? after : VALUE_X), y, v, m->net_edit && i == m->net_edit ? ORANGE : col);
        }
        if (m->net_edit && i == m->net_edit)
            menu_text(img, x0 + VALUE_X + (m->net_caret - edit_from) * CELL_W, y + 2, "_", YELLOW);
        y += ROW_H;
    }
    y += 4;
    if (m->page == MENU_PAGE_KEYS) {
        menu_text(img, x0 + 10, y, m->key_wait ? "PRESS A KEY OR MOUSE BUTTON   ESC: CANCEL"
                                               : "LEFT/RIGHT: 1ST OR 2ND   TRIANGLE: CLEAR", m->key_wait ? ORANGE : GREY);
        y += CELL_H + 2;
        snprintf(line, sizeof line, "%s%s: CLOSE   ACCEPT: CHANGE", hotkey ? hotkey : "F1", closes);
        menu_text(img, x0 + 10, y, m->key_msg ? "UP, DOWN AND CIRCLE NEED AT LEAST ONE KEY" : line, m->key_msg ? ORANGE : GREY);
        return;
    }
    if (m->page == MENU_PAGE_PAD) {
        if (m->pad_wait) snprintf(line, sizeof line, "PRESS A CONTROLLER BUTTON   ESC: CANCEL");
        else snprintf(line, sizeof line, "LEFT/RIGHT: 1ST OR 2ND   %s: CLEAR", pad_input_name(PADI_TRIANGLE, m->pad_ps));
        menu_text(img, x0 + 10, y, line, m->pad_wait ? ORANGE : GREY);
        y += CELL_H + 2;
        menu_text(img, x0 + 10, y, m->pad_wait ? "AFTER 5 SECONDS NOTHING CHANGES"
                                 : m->pad_msg ? "SETTINGS MENU NEEDS AT LEAST ONE BUTTON"
                                 : m->sel == MENU_PAD_FIRST + PADR_FIRST_PERSON ? "AS LOCK-ON + D-PAD, WHERE THE GAME ALLOWS"
                                 : m->sel == MENU_PAD_FIRST + PADR_MENU ? "OPENS AND CLOSES THIS MENU"
                                 : "THIS MENU KEEPS THE CONTROLLER'S OWN BUTTONS", m->pad_wait || m->pad_msg ? ORANGE : GREY);
        y += CELL_H + 4;
    } else
    if (m->page == MENU_PAGE_NETWORK && !m->net_edit && m->sel == MENU_NET_SAVED &&
        net_pick_virtual(m, m->net_saved_sel < net_pick_n(m) ? m->net_saved_sel : 0)) {
        menu_text(img, x0 + 10, y, "CIRCLE: USE  THE GAME LOOKS FOR A SERVER", GREY);
        y += CELL_H + 2;
        menu_text(img, x0 + 10, y, "ON THIS NETWORK (A LAN PARTY SERVER)", GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_NETWORK && !m->net_edit && m->sel == MENU_NET_SAVED) {
        menu_text(img, x0 + 10, y, "CIRCLE: USE  TRIANGLE: TO JOIN  SQUARE: NAME", GREY);
        y += CELL_H + 2;
        const int ns = net_saved_n(m), k = m->net_saved_sel < ns ? m->net_saved_sel : 0;
        const char *sv = ns && m->net_saved_name[k][0] ? m->net_saved[k] : "";
        const int n = (int)strlen(sv), room = 44 - 16;
        snprintf(line, sizeof line, "SELECT: DELETE  %s%s", n > room ? ".." : "", n > room ? sv + n - (room - 2) : sv);
        menu_text(img, x0 + 10, y, line, m->net_confirm ? ORANGE : GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_NETWORK) {
        const int acct = m->sel == MENU_NET_ACCOUNT || m->sel == MENU_NET_PASSWORD;
        menu_text(img, x0 + 10, y, m->net_edit == MENU_NET_PASSWORD ? "UP/DOWN: CHANGE  SQUARE/TAB: SHOW"
                                 : m->net_edit ? "UP/DOWN: CHANGE  L/R: MOVE  TRIANGLE: DELETE"
                                 : acct ? "YOUR ACCOUNT ON THE INTERNET SERVER ABOVE"
                                        : "CHANGES COUNT THE NEXT TIME YOU ENTER", m->net_edit ? ORANGE : GREY);
        y += CELL_H + 2;
        menu_text(img, x0 + 10, y, m->net_edit ? "OR TYPE.  ENTER: OK  ESC: CANCEL"
                                 : acct ? "EMPTY: A GUEST (IF THE SERVER LETS GUESTS IN)"
                                        : "INTERNET-MULTI MODE OR MULTI MODE", m->net_edit ? ORANGE : GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_RA) {
        menu_text(img, x0 + 10, y, !m->net_edit ? "POWERED BY RETROACHIEVEMENTS"
                                 : is_password(m->net_edit) ? "UP/DOWN: CHANGE  SQUARE/TAB: SHOW"
                                                            : "UP/DOWN: CHANGE  L/R: MOVE  TRIANGLE: DELETE", m->net_edit ? ORANGE : GREY);
        y += CELL_H + 2;
        menu_text(img, x0 + 10, y, m->net_edit ? "OR TYPE.  ENTER: OK  ESC: CANCEL" : "(RETROACHIEVEMENTS.ORG)  CASUAL MODE", m->net_edit ? ORANGE : GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_RA_LIST) {            /* the picked one's description, on two lines */
        menu_ra_row a;
        const int cols = (BOX_W - 20) / CELL_W;
        char d[256] = "";
        if (is_ra_row(m->sel) && m->ra_n > 0 && m->ra_row && m->ra_row(m->ra_first + m->sel - MENU_RA_FIRST, &a))
            snprintf(d, sizeof d, "%.24s%s%.200s", a.progress, a.progress[0] ? "  " : "", a.desc);
        int n = (int)strlen(d);
        if (n > cols) { n = cols; while (n > cols / 2 && d[n] != ' ') n--; }
        snprintf(line, sizeof line, "%.*s", n, d);
        menu_text(img, x0 + 10, y, line, GREY);
        y += CELL_H + 2;
        const char *rest = d + n + (d[n] == ' ');
        snprintf(line, sizeof line, (int)strlen(rest) > cols ? "%.*s.." : "%.*s", (int)strlen(rest) > cols ? cols - 2 : cols, rest);
        menu_text(img, x0 + 10, y, line, GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_HUD && m->sel == MENU_HIDE_HUD) {
        menu_text(img, x0 + 10, y, "FOR A CLEAN PICTURE. SHOWN AT EVERY START", GREY);
        y += CELL_H + 2;
        if (!hotkey || strcmp(hotkey, "F4")) menu_text(img, x0 + 10, y, "F4 ON THE KEYBOARD SWITCHES IT TOO", GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_CONTROLS && m->sel == MENU_SWAP_OC) {
        menu_text(img, x0 + 10, y, "SWAPS THE CONTROLLER'S CIRCLE AND CROSS", GREY);
        y += CELL_H + 2;
        menu_text(img, x0 + 10, y, "KEYBOARD KEYS STAY AS BOUND", GREY);
        y += CELL_H + 4;
    } else if (m->page == MENU_PAGE_CONTROLS && m->sel == MENU_LOCKON) {
        menu_text(img, x0 + 10, y, "RELEASE WHILE LOCKED: THE LOCK STAYS", GREY);
        y += CELL_H + 2;
        menu_text(img, x0 + 10, y, "NEEDS THE GAME LOCK-ON OPTION ON HOLD", ORANGE);
        y += CELL_H + 4;
    } else {
    if (game_fps > 0) snprintf(line, sizeof line, "GAME TIMING NOW: %d FPS", game_fps);
    else              snprintf(line, sizeof line, "GAME TIMING NOW: NOT SET YET");
    menu_text(img, x0 + 10, y, line, GREY);
    y += CELL_H + 2;
    if (m->fps == 120 || (m->fps == 60 && m->interp)) {
        if (m->interp) snprintf(line, sizeof line, "%d FPS: THE GAME AT %d, BLENDED FRAMES BETWEEN", m->fps, m->fps / 2);
        else           snprintf(line, sizeof line, "%d FPS EXPERIMENTAL: THE GAME RUNS AT %d", m->fps, m->fps);
        menu_text(img, x0 + 10, y, line, ORANGE);
    }
    y += CELL_H + 4;
    }
    char ck[24], xk[24];
    row_key_name(m, KB_CIRCLE, ck, sizeof ck);
    row_key_name(m, KB_CROSS, xk, sizeof xk);
    /* the controller's button follows CIRCLE/CROSS; the keyboard key stays as bound */
    const int names = m->page != MENU_PAGE_PAD || m->pad_ps;   /* CONTROLLER names the controller's own buttons */
    snprintf(line, sizeof line, "%s/%.8s: ACCEPT  %s/%.8s: BACK", pad_input_name(m->swap_oc ? PADI_CROSS : PADI_CIRCLE, names), ck,
             pad_input_name(m->swap_oc ? PADI_CIRCLE : PADI_CROSS, names), xk);
    menu_text(img, x0 + 10, y, line, GREY);
    y += CELL_H + 2;
    snprintf(line, sizeof line, "%s%s: CLOSE   D-PAD / ARROWS: MOVE", hotkey ? hotkey : "F1", closes);
    menu_text(img, x0 + 10, y, line, GREY);
}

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
