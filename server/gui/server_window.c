/* "InfinityPlus1 Server.exe" (its window: the infinity sign, "+1 Server"): the server in a window (Windows only).
 *
 * The console (the server's log and a command line, docked at the bottom, right, top or left)
 * next to pages: the server's settings, the players online, the texts players see on the way in
 * (and the lobby screens' pictures folder), and the pages for what the server will offer later
 * (rates, announcements, the item spawner, drop tables, accounts and bans, the audit log). Light
 * or dark, like Windows' apps or as picked.
 *
 * The server sits behind server_iface.h (server_psp2i.c: the PSP2i server library). It
 * runs on a thread of this program (srvw_run); the window asks for its state once a second,
 * sends it the command line and Kick, and edits the player texts' files. Log lines come in from
 * any thread through a locked buffer (WM_APP_LOG).
 *
 * Started with --behind (by a test script), its question windows never take the front.
 *
 * The window's own settings: Plus1_window.ini in its folder (server\ next to the exe); the server's
 * data folder is server\data in it (srvw_server_dir). */
#define UNICODE
#define _UNICODE
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <process.h>
#include <dbghelp.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <vssym32.h>

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wchar.h>

#include "server_iface.h"

#define WM_APP_LOG   (WM_APP + 1)
#define WM_APP_STATE (WM_APP + 4)     /* wp 1: up; wp 0: the thread ended, lp = srvw_run's result */
#define WM_APP_PAGE  (WM_APP + 5)     /* wp: show that page (from outside too: tests, scripts) */
#define WM_APP_TRAY  (WM_APP + 6)     /* the tray icon: lp = the mouse message */
#define WM_APP_TOTRAY (WM_APP + 7)    /* just minimized: hide in the tray */

#define CLASS_NAME L"PSP2iServerWindow"
#define APP_NAME   L"\x221E+1 Server"      /* the project name */

/* ------------------------------------------------------------------------------------------ */
/* small helpers                                                                              */

static HWND g_wnd;
static HINSTANCE g_inst;
static int g_behind;            /* --behind: started by a script; it never takes the front (WM_ACTIVATE, ask) */
static HWND g_other_fg;         /* --behind: the last window of another program in front */
static void note_other_front(void) {
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    if (fg && pid != GetCurrentProcessId()) g_other_fg = fg;
}
static int g_dpi = 96;
static HFONT g_font, g_bold, g_big, g_mono, g_helpfont;   /* g_helpfont: the Help window's text, 14 pt */
static HWND g_help, g_help_text;   /* the Drop tables page's Help window and its text */
static int g_texth, g_rowh, g_monoh;
static int S(int x) { return MulDiv(x, g_dpi, 96); }

static wchar_t *u8to16(const char *s) {
    if (!s) s = "";
    const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = malloc((size_t)(n > 0 ? n : 1) * sizeof *w);
    if (!w) return NULL;
    if (n <= 0 || !MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n)) w[0] = 0;
    return w;
}
static char *u16to8(const wchar_t *w) {
    if (!w) w = L"";
    const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = malloc((size_t)(n > 0 ? n : 1));
    if (!s) return NULL;
    if (n <= 0 || !WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL)) s[0] = 0;
    return s;
}
static wchar_t *get_text(HWND h) {
    const int n = GetWindowTextLengthW(h);
    wchar_t *w = malloc(((size_t)n + 1) * sizeof *w);
    if (!w) return NULL;
    GetWindowTextW(h, w, n + 1);
    return w;
}
static char *get_text8(HWND h) { wchar_t *w = get_text(h); char *s = u16to8(w); free(w); return s; }
static void set_text8(HWND h, const char *s) { wchar_t *w = u8to16(s); SetWindowTextW(h, w ? w : L""); free(w); }
static void set_textf(HWND h, const wchar_t *fmt, ...) {
    wchar_t b[1024];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(b, 1024, _TRUNCATE, fmt, ap);
    va_end(ap);
    wchar_t cur[1024];
    GetWindowTextW(h, cur, 1024);
    if (wcscmp(cur, b)) SetWindowTextW(h, b);        /* no flicker when nothing changed */
}
/* "\n" -> "\r\n" (for edit controls); the caller frees */
static wchar_t *crlf(const wchar_t *s) {
    size_t n = 0;
    for (const wchar_t *p = s; *p; p++) n += *p == L'\n' ? 2 : 1;
    wchar_t *o = malloc((n + 1) * sizeof *o), *q = o;
    if (!o) return NULL;
    for (const wchar_t *p = s; *p; p++) {
        if (*p == L'\r') continue;
        if (*p == L'\n') *q++ = L'\r';
        *q++ = *p;
    }
    *q = 0;
    return o;
}
/* "\r\n" -> "\n", in place */
static void lf_only(char *s) {
    char *q = s;
    for (char *p = s; *p; p++) if (*p != '\r') *q++ = *p;
    *q = 0;
}
static void one_line(char *s) { for (; *s; s++) if (*s == '\r' || *s == '\n' || *s == '\t') *s = ' '; }

static char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *b = n >= 0 ? malloc((size_t)n + 1) : NULL;
    const size_t got = b ? fread(b, 1, (size_t)n, f) : 0;
    fclose(f);
    if (!b || got != (size_t)n) { free(b); return NULL; }
    b[n] = 0;
    if (len) *len = (size_t)n;
    return b;
}
/* write via path.tmp, then replace (the server never sees half a file) */
static int write_file(const char *path, const char *data, size_t n) {
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    const int ok = fwrite(data, 1, n, f) == n;
    if (fclose(f) != 0 || !ok) { remove(tmp); return -1; }
    if (!MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { remove(tmp); return -1; }
    return 0;
}
static int64_t file_stamp(const char *path) {
    struct _stat64 st;
    return _stat64(path, &st) == 0 ? (int64_t)st.st_mtime * 1000003 + st.st_size : -1;
}

/* ------------------------------------------------------------------------------------------ */
/* controls                                                                                   */

enum { PG_SERVER, PG_PLAYERS, PG_RATES, PG_ANNOUNCE, PG_ITEMS, PG_DROPS, PG_TEXTS, PG_BANS, PG_AUDIT, PG_PROTECT, PG_ACCOUNTS, PG_PLUGINS, PG_COUNT };
static const wchar_t *const PAGE_NAMES[PG_COUNT] = {
    L"Server", L"Players", L"Rates", L"Announce", L"Item spawner", L"Drop tables", L"Player texts", L"Bans", L"Audit log", L"Protection", L"Accounts", L"Plugins" };

/* the pages for what the server offers later: their feature (server_iface.h) and what they do */
static const struct { int page, feature; const wchar_t *what; } LATER[] = {
    { -1, 0, L"" } };   /* none left: every page is built */
#define N_LATER ((int)(sizeof LATER / sizeof *LATER))

enum {
    ID_TAB = 100, ID_STARTSTOP, ID_RESTART,
    ID_DOCK, ID_CLEAR, ID_LOG, ID_CMD, ID_RUN,
    ID_LAN, ID_ONLINE, ID_NAME, ID_PORT, ID_LANPORT, ID_MAXP, ID_BIND, ID_RATELIMIT, ID_AUTOSTART, ID_WEB, ID_WEBBIND, ID_WEBPORT,
    ID_OPENDIR, ID_APPLYRESTART, ID_LOOK,
    ID_PLAYERS, ID_KICK,
    ID_TX_EDIT0, ID_TX_EDIT1, ID_TX_SAVE0, ID_TX_SAVE1, ID_TX_REVERT0, ID_TX_REVERT1, ID_TX_SCREENS,
    /* 129 on: Players' Ban, the Bans, Announce and Audit log pages */
    ID_BAN, ID_BN_LIST, ID_BN_UNBAN, ID_BN_ADD, ID_BN_COUNT, ID_BN_MSG,
    ID_AN_TEXT, ID_AN_COLOUR, ID_AN_HEX, ID_AN_SEND, ID_AN_PREVIEW, ID_AN_COUNT, ID_AN_MSG,
    ID_AU_FILTER, ID_AU_LIST, ID_AU_REFRESH, ID_AU_COUNT, ID_PL_NOTE,
    ID_AN_WHEN, ID_AN_DAILY, ID_AN_SCHED, ID_AN_SLIST, ID_AN_UNSCHED,
    ID_RT_E0, ID_RT_E1, ID_RT_E2, ID_RT_E3, ID_RT_E4, ID_RT_APPLY, ID_RT_SAVE, ID_RT_BACK, ID_RT_MSG,
    ID_PR_E0, ID_PR_E1, ID_PR_E2, ID_PR_E3, ID_PR_E4, ID_PR_E5, ID_PR_E6, ID_PR_E7, ID_PR_E8, ID_PR_E9,
    ID_PR_APPLY, ID_PR_SAVE, ID_PR_BACK, ID_PR_MSG,
    ID_PR_C0, ID_PR_C1, ID_PR_C2, ID_PR_C3, ID_PR_C4, ID_PR_LOOP,
    /* the Accounts page */
    ID_AC_MODE, ID_AC_SIGNUPS, ID_AC_E0, ID_AC_E1, ID_AC_E2, ID_AC_E3, ID_AC_APPLY, ID_AC_SMSG,
    ID_AC_SEARCH, ID_AC_COUNT, ID_AC_LIST, ID_AC_ADD, ID_AC_PASSWORD, ID_AC_ROLE, ID_AC_BAN, ID_AC_REMOVE, ID_AC_MSG,
    /* the Item spawner page */
    ID_IT_PLAYER, ID_IT_CODE, ID_IT_DROP, ID_IT_MSG, ID_IT_LAST, ID_IT_FILTER, ID_IT_LIST, ID_IT_COUNT,
    /* the Drop tables page */
    ID_DT_TABLE, ID_DT_SLOT, ID_DT_KIND, ID_DT_LIST, ID_DT_EDIT, ID_DT_APPLY, ID_DT_SAVE, ID_DT_BACK, ID_DT_RESET, ID_DT_HELP, ID_DT_MSG, ID_DT_MAKE,
    /* the Plugins page */
    ID_PG_MODE, ID_PG_APPLY, ID_PG_LIST, ID_PG_HASH, ID_PG_ALLOW, ID_PG_REMOVE, ID_PG_REFRESH, ID_PG_MSG,
    /* the Players page's Mute (mute) */
    ID_MUTE,
    /* the Server page's "Minimize to the system tray" */
    ID_TRAY,
};
enum { TM_FILES = 1, TM_POLL, TM_AUDIT, TM_ACCOUNTS, TM_ITEMS };

/* label colours (GWLP_USERDATA of a static) */
enum { TONE_NORMAL, TONE_NOTE, TONE_BAD, TONE_GOOD, TONE_WARN };

typedef struct { HWND h; int page; } ctl;   /* page -1: always shown */
static ctl g_ctl[400];
static int g_nctl, g_page;
static HWND g_pagehost;        /* the pages' controls live in it: it clips and scrolls them */
static int g_pscroll[PG_COUNT];  /* how far each page is scrolled */
static void layout_pages(void);

static HWND mk(int page, const wchar_t *cls, const wchar_t *text, DWORD style, DWORD ex, int id) {
    HWND h = CreateWindowExW(ex, cls, text, WS_CHILD | style, 0, 0, 10, 10, page >= 0 ? g_pagehost : g_wnd, (HMENU)(INT_PTR)id, g_inst, NULL);
    SendMessageW(h, WM_SETFONT, (WPARAM)g_font, FALSE);
    if (g_nctl < (int)(sizeof g_ctl / sizeof *g_ctl)) g_ctl[g_nctl++] = (ctl){ h, page };
    if (page < 0) ShowWindow(h, SW_SHOW);
    return h;
}
static HWND label(int page, const wchar_t *text, int tone) {
    HWND h = mk(page, L"STATIC", text, SS_LEFT | SS_CENTERIMAGE | SS_NOPREFIX | SS_ENDELLIPSIS, 0, 0);
    SetWindowLongPtrW(h, GWLP_USERDATA, tone);
    return h;
}
static HWND note(int page, const wchar_t *text, int tone) {   /* wraps */
    HWND h = mk(page, L"STATIC", text, SS_LEFT | SS_NOPREFIX, 0, 0);
    SetWindowLongPtrW(h, GWLP_USERDATA, tone);
    return h;
}
static void set_tone(HWND h, int tone) { SetWindowLongPtrW(h, GWLP_USERDATA, tone); InvalidateRect(h, NULL, TRUE); }
static HWND button(int page, const wchar_t *text, int id) { return mk(page, L"BUTTON", text, WS_TABSTOP | BS_PUSHBUTTON, 0, id); }
static HWND edit(int page, int id, DWORD extra) {
    return mk(page, L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL | extra, WS_EX_CLIENTEDGE, id);
}
static HWND combo(int page, int id) { return mk(page, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST, 0, id); }
enum { BE_READONLY = 1, BE_WRAP = 2 };   /* bigedit: wrap long lines (as the game does with texts) */
static HWND bigedit(int page, int id, int flags) {
    const DWORD across = flags & BE_WRAP ? 0 : WS_HSCROLL | ES_AUTOHSCROLL;
    HWND h = mk(page, L"EDIT", L"", WS_TABSTOP | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | across |
                ES_WANTRETURN | ES_NOHIDESEL | (flags & BE_READONLY ? ES_READONLY : 0), WS_EX_CLIENTEDGE, id);
    SendMessageW(h, EM_SETLIMITTEXT, 0x7FFFFFFE, 0);
    return h;
}
typedef struct { const wchar_t *name; int w; } col;
static HWND listview(int page, int id, const col *c, int n, DWORD extra) {
    HWND h = mk(page, WC_LISTVIEWW, L"", WS_TABSTOP | LVS_REPORT | LVS_SHOWSELALWAYS | LVS_SINGLESEL | extra, WS_EX_CLIENTEDGE, id);
    ListView_SetExtendedListViewStyle(h, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    for (int i = 0; i < n; i++) {
        LVCOLUMNW lc = { LVCF_TEXT | LVCF_WIDTH };
        lc.pszText = (LPWSTR)c[i].name;
        lc.cx = S(c[i].w);
        ListView_InsertColumn(h, i, &lc);
    }
    SetPropW(h, L"cols", (HANDLE)c);
    SetPropW(h, L"ncols", (HANDLE)(INT_PTR)n);
    return h;
}
static void lv_rescale(HWND h) {
    const col *c = (const col *)GetPropW(h, L"cols");
    const int n = (int)(INT_PTR)GetPropW(h, L"ncols");
    for (int i = 0; c && i < n; i++) ListView_SetColumnWidth(h, i, S(c[i].w));
}
static int text_w(const wchar_t *t, HFONT f) {
    HDC dc = GetDC(g_wnd);
    HGDIOBJ old = SelectObject(dc, f ? f : g_font);
    SIZE sz = { 0 };
    GetTextExtentPoint32W(dc, t, (int)wcslen(t), &sz);
    SelectObject(dc, old);
    ReleaseDC(g_wnd, dc);
    return sz.cx;
}
static int lw(HWND h) { wchar_t t[256]; GetWindowTextW(h, t, 256); return text_w(t, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0)) + S(6); }
/* the height a wrapping static needs at width w */
static int wrap_h(HWND h, int w) {
    wchar_t *t = get_text(h);
    HDC dc = GetDC(g_wnd);
    HGDIOBJ old = SelectObject(dc, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0));
    RECT r = { 0, 0, w, 0 };
    DrawTextW(dc, t ? t : L"", -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(g_wnd, dc);
    free(t);
    return r.bottom - r.top;
}

static HDWP g_dwp;
static int g_measure, g_maxy;  /* g_measure: only find how far down the controls go (g_maxy) */
static void place(HWND h, int x, int y, int w, int hh) {
    if (w < 0) w = 0;
    if (hh < 0) hh = 0;
    if (y + hh > g_maxy) g_maxy = y + hh;
    if (g_measure) return;
    if (g_dwp) g_dwp = DeferWindowPos(g_dwp, h, NULL, x, y, w, hh, SWP_NOZORDER | SWP_NOACTIVATE);
    else MoveWindow(h, x, y, w, hh, TRUE);
}
/* a row of controls that wraps */
typedef struct { int x0, x, y, right; } flow;
static void fl_put(flow *f, HWND h, int w, int hh) {
    if (f->x > f->x0 && f->x + w > f->right) { f->x = f->x0; f->y += g_rowh + S(6); }
    place(h, f->x, f->y, w, hh ? hh : g_rowh);
    f->x += w + S(8);
}
/* a label and its control, kept on one row */
static void fl_pair(flow *f, HWND l, HWND c, int cw, int ch) {
    const int w1 = lw(l);
    if (f->x > f->x0 && f->x + w1 + cw > f->right) { f->x = f->x0; f->y += g_rowh + S(6); }
    place(l, f->x, f->y, w1, g_rowh);
    place(c, f->x + w1 + S(2), f->y, cw, ch ? ch : g_rowh);
    f->x += w1 + S(2) + cw + S(14);
}
static void fl_nl(flow *f, int gap) { f->x = f->x0; f->y += g_rowh + gap; }

/* ------------------------------------------------------------------------------------------ */
/* the window's settings (Plus1_window.ini in the data folder)                               */

typedef struct {
    int online;
    wchar_t name[SRVW_NAME_CHARS + 1];
    int game_port, discovery_port, player_limit;
    wchar_t bind_addr[64];
    int packet_limit, autostart;
    int web;                    /* the web panel (docs/server-admin.md "Web panel"): on, its address and TCP port */
    wchar_t web_bind[64];
    int web_port;
} win_settings;

static struct {
    win_settings s;
    int dock;               /* the console: 0 bottom, 1 right, 2 top, 3 left */
    int look;               /* the window's colours: 0 like Windows' apps, 1 dark, 2 light */
    int split_v, split_h;   /* its height (bottom/top) and width (right/left), 96-dpi px */
    int page;
    int tray;               /* minimizing hides the window in the notification area */
    int plugins;            /* the plugin setting the server starts with: 0 allow, 1 refuse, 2 whitelist */
    RECT win; int maximized;
} g_set;

static wchar_t g_ini[MAX_PATH + 40], g_datadir[MAX_PATH], g_srvdir[MAX_PATH + 16];   /* the window's folder; the server's (server\data) */
static srvw_defaults_t g_def;           /* the server's defaults and limits */

static void load_settings(void) {
    win_settings *s = &g_set.s;
    if (GetFileAttributesW(g_ini) == INVALID_FILE_ATTRIBUTES) {     /* a new file: UTF-16 (with its BOM) */
        HANDLE f = CreateFileW(g_ini, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (f != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(f, "\xFF\xFE", 2, &n, NULL); CloseHandle(f); }
    }
    s->online = GetPrivateProfileIntW(L"server", L"online", 0, g_ini) != 0;
    GetPrivateProfileStringW(L"server", L"name", L"InfinityPlus1 Server", s->name, SRVW_NAME_CHARS + 1, g_ini);
    s->game_port = GetPrivateProfileIntW(L"server", L"game_port", g_def.game_port, g_ini);
    s->discovery_port = GetPrivateProfileIntW(L"server", L"discovery_port", g_def.discovery_port, g_ini);
    s->player_limit = GetPrivateProfileIntW(L"server", L"player_limit", g_def.player_limit, g_ini);
    if (s->player_limit < 1 || s->player_limit > g_def.player_limit_max) s->player_limit = g_def.player_limit;
    GetPrivateProfileStringW(L"server", L"bind", L"", s->bind_addr, 64, g_ini);
    s->packet_limit = GetPrivateProfileIntW(L"server", L"packet_limit", g_def.packet_limit, g_ini);
    s->autostart = GetPrivateProfileIntW(L"server", L"start_with_window", 1, g_ini) != 0;
    g_set.tray = GetPrivateProfileIntW(L"server", L"minimize_to_tray", 0, g_ini) != 0;
    s->web = GetPrivateProfileIntW(L"server", L"web_panel", 0, g_ini) != 0;
    GetPrivateProfileStringW(L"server", L"web_bind", L"127.0.0.1", s->web_bind, 64, g_ini);
    s->web_port = GetPrivateProfileIntW(L"server", L"web_port", 29080, g_ini);
    if (s->web_port < 1 || s->web_port > 65535) s->web_port = 29080;
    g_set.plugins = GetPrivateProfileIntW(L"server", L"plugins", 0, g_ini);
    if (g_set.plugins < 0 || g_set.plugins > 2) g_set.plugins = 0;
    g_set.dock = GetPrivateProfileIntW(L"window", L"console", 0, g_ini) & 3;
    g_set.look = GetPrivateProfileIntW(L"window", L"colours", 0, g_ini);
    if (g_set.look < 0 || g_set.look > 2) g_set.look = 0;
    g_set.split_v = GetPrivateProfileIntW(L"window", L"console_height", 200, g_ini);
    g_set.split_h = GetPrivateProfileIntW(L"window", L"console_width", 480, g_ini);
    g_set.page = GetPrivateProfileIntW(L"window", L"page", PG_SERVER, g_ini);
    if (g_set.page < 0 || g_set.page >= PG_COUNT) g_set.page = PG_SERVER;
    g_set.win.left = GetPrivateProfileIntW(L"window", L"x", CW_USEDEFAULT, g_ini);
    g_set.win.top = GetPrivateProfileIntW(L"window", L"y", CW_USEDEFAULT, g_ini);
    g_set.win.right = GetPrivateProfileIntW(L"window", L"width", 0, g_ini);
    g_set.win.bottom = GetPrivateProfileIntW(L"window", L"height", 0, g_ini);
    g_set.maximized = GetPrivateProfileIntW(L"window", L"maximized", 0, g_ini) != 0;
}
static void put_int(const wchar_t *sec, const wchar_t *key, int v) {
    wchar_t b[24];
    swprintf(b, 24, L"%d", v);
    WritePrivateProfileStringW(sec, key, b, g_ini);
}
static void save_settings(void) {
    const win_settings *s = &g_set.s;
    put_int(L"server", L"online", s->online);
    WritePrivateProfileStringW(L"server", L"name", s->name, g_ini);
    put_int(L"server", L"game_port", s->game_port);
    put_int(L"server", L"discovery_port", s->discovery_port);
    put_int(L"server", L"player_limit", s->player_limit);
    WritePrivateProfileStringW(L"server", L"bind", s->bind_addr, g_ini);
    put_int(L"server", L"packet_limit", s->packet_limit);
    put_int(L"server", L"start_with_window", s->autostart);
    put_int(L"server", L"minimize_to_tray", g_set.tray);
    put_int(L"server", L"web_panel", s->web);
    WritePrivateProfileStringW(L"server", L"web_bind", s->web_bind, g_ini);
    put_int(L"server", L"web_port", s->web_port);
    put_int(L"server", L"plugins", g_set.plugins);
    put_int(L"window", L"console", g_set.dock);
    put_int(L"window", L"colours", g_set.look);
    put_int(L"window", L"console_height", g_set.split_v);
    put_int(L"window", L"console_width", g_set.split_h);
    put_int(L"window", L"page", g_page);
    WINDOWPLACEMENT wp = { sizeof wp };
    if (g_wnd && GetWindowPlacement(g_wnd, &wp)) {
        const RECT r = wp.rcNormalPosition;
        put_int(L"window", L"x", r.left);
        put_int(L"window", L"y", r.top);
        put_int(L"window", L"width", MulDiv(r.right - r.left, 96, g_dpi));
        put_int(L"window", L"height", MulDiv(r.bottom - r.top, 96, g_dpi));
        /* minimized (or in the tray): what it goes back to */
        put_int(L"window", L"maximized", wp.showCmd == SW_SHOWMAXIMIZED ||
                (wp.showCmd == SW_SHOWMINIMIZED && (wp.flags & WPF_RESTORETOMAXIMIZED)));
    }
}

/* ------------------------------------------------------------------------------------------ */
/* colours: light or dark (like Windows' apps by default; the Server page can pick one)        */

enum { LOOK_WINDOWS, LOOK_DARK, LOOK_LIGHT };
static int g_dark;
static COLORREF C_BG, C_PANEL, C_TEXT, C_NOTE, C_GOOD, C_BAD, C_WARN, C_LINE, C_ACCENT, C_SPLIT, C_HOVER;
static HBRUSH g_br_bg, g_br_panel;

static int windows_apps_dark(void) {
    DWORD v = 1, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n) == ERROR_SUCCESS && v == 0;
}
static void set_colours(void) {
    if (g_dark) {
        C_BG = RGB(32, 32, 32); C_PANEL = RGB(43, 43, 43); C_TEXT = RGB(232, 232, 232); C_NOTE = RGB(158, 158, 158);
        C_GOOD = RGB(108, 203, 95); C_BAD = RGB(255, 125, 120); C_WARN = RGB(250, 185, 60); C_LINE = RGB(64, 64, 64);
        C_ACCENT = RGB(96, 165, 250); C_SPLIT = RGB(50, 50, 50); C_HOVER = RGB(52, 52, 52);
    } else {
        C_BG = GetSysColor(COLOR_WINDOW); C_PANEL = GetSysColor(COLOR_WINDOW); C_TEXT = GetSysColor(COLOR_WINDOWTEXT);
        C_NOTE = GetSysColor(COLOR_GRAYTEXT); C_GOOD = RGB(16, 128, 48); C_BAD = RGB(196, 32, 32); C_WARN = RGB(176, 96, 0);
        C_LINE = RGB(225, 225, 225); C_ACCENT = RGB(0, 103, 192); C_SPLIT = RGB(235, 235, 235); C_HOVER = RGB(240, 240, 240);
    }
    if (g_br_bg) DeleteObject(g_br_bg);
    if (g_br_panel) DeleteObject(g_br_panel);
    g_br_bg = CreateSolidBrush(C_BG);
    g_br_panel = CreateSolidBrush(C_PANEL);
}
static COLORREF tone_colour(int tone) {
    switch (tone) {
    case TONE_NOTE: return C_NOTE;
    case TONE_BAD: return C_BAD;
    case TONE_GOOD: return C_GOOD;
    case TONE_WARN: return C_WARN;
    default: return C_TEXT;
    }
}
/* the title bar: dark or not (attribute 20 from Windows 10 2004 on, 19 before) */
static void dark_title(HWND h) {
    BOOL d = g_dark;
    if (FAILED(DwmSetWindowAttribute(h, 20, &d, sizeof d))) DwmSetWindowAttribute(h, 19, &d, sizeof d);
}
/* a list's column headings: dark, their text in the text colour (the theme leaves it dark grey) */
static LRESULT CALLBACK lv_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    (void)id; (void)ref;
    if (m == WM_NOTIFY && g_dark && ((NMHDR *)lp)->code == NM_CUSTOMDRAW && ((NMHDR *)lp)->hwndFrom == ListView_GetHeader(h)) {
        NMCUSTOMDRAW *cd = (NMCUSTOMDRAW *)lp;
        if (cd->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
        if (cd->dwDrawStage == CDDS_ITEMPREPAINT) { SetTextColor(cd->hdc, C_TEXT); return CDRF_DODEFAULT; }
    }
    return DefSubclassProc(h, m, wp, lp);
}
/* dark: a quiet 1-pixel frame around the visible multi-line boxes of a parent (they have none) */
static void frame_edits(HWND parent, HDC dc) {
    if (!g_dark) return;
    HBRUSH b = CreateSolidBrush(C_LINE);
    for (HWND c = GetWindow(parent, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) {
        wchar_t cls[16];
        GetClassNameW(c, cls, 16);
        if (_wcsicmp(cls, L"Edit") || !(GetWindowLongPtrW(c, GWL_STYLE) & ES_MULTILINE) || !IsWindowVisible(c)) continue;
        RECT r;
        GetWindowRect(c, &r);
        MapWindowPoints(NULL, parent, (POINT *)&r, 2);
        InflateRect(&r, 1, 1);
        FrameRect(dc, &r, b);
    }
    DeleteObject(b);
}
/* the controls' own dark looks, the ones Windows' Explorer and file dialogs use */
static void theme_control(HWND h) {
    wchar_t cls[32];
    GetClassNameW(h, cls, 32);
    const wchar_t *t;
    if (!_wcsicmp(cls, L"Button")) t = g_dark ? L"DarkMode_Explorer" : NULL;
    else if (!_wcsicmp(cls, L"Edit")) {
        const int multi = (GetWindowLongPtrW(h, GWL_STYLE) & ES_MULTILINE) != 0;
        t = g_dark ? (multi ? L"DarkMode_Explorer" : L"DarkMode_CFD") : NULL;
        if (multi) {   /* dark: no system frame (it is bright); the parent draws a quiet one (frame_edits) */
            const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE), want = g_dark ? ex & ~WS_EX_CLIENTEDGE : ex | WS_EX_CLIENTEDGE;
            if (want != ex) {
                SetWindowLongPtrW(h, GWL_EXSTYLE, want);
                SetWindowPos(h, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
            }
        }
    }
    else if (!_wcsicmp(cls, L"ComboBox")) t = g_dark ? L"DarkMode_CFD" : NULL;
    else if (!_wcsicmp(cls, WC_LISTVIEWW)) {
        t = g_dark ? L"DarkMode_Explorer" : L"Explorer";
        ListView_SetBkColor(h, C_PANEL);
        ListView_SetTextBkColor(h, C_PANEL);
        ListView_SetTextColor(h, C_TEXT);
        HWND hd = ListView_GetHeader(h);
        if (hd) SetWindowTheme(hd, g_dark ? L"DarkMode_ItemsView" : NULL, NULL);
        SetWindowSubclass(h, lv_proc, 1, 0);
    } else return;
    SetWindowTheme(h, t, NULL);
}
/* popup menus (the console's Place menu) follow too: uxtheme's SetPreferredAppMode (#135) and
 * FlushMenuThemes (#136), not documented but widely used; without them the menu stays light */
static void menu_look(void) {
    HMODULE ux = GetModuleHandleW(L"uxtheme.dll");
    if (!ux) return;
    typedef int (WINAPI *mode_fn)(int);
    typedef void (WINAPI *flush_fn)(void);
    mode_fn mode = (mode_fn)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    flush_fn flush = (flush_fn)(void *)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    if (mode) mode(g_dark ? 2 : 3);                 /* force dark / force light */
    if (flush) flush();
}
/* WM_CTLCOLOR*: the same answers for the window, the pages and the question window */
static LRESULT colour_msg(UINT m, WPARAM wp, LPARAM lp, int *done) {
    HDC dc = (HDC)wp;
    HWND c = (HWND)lp;
    *done = 1;
    switch (m) {
    case WM_CTLCOLOREDIT: case WM_CTLCOLORLISTBOX:
        SetTextColor(dc, C_TEXT);
        SetBkColor(dc, C_PANEL);
        return (LRESULT)g_br_panel;
    case WM_CTLCOLORBTN:
        SetBkColor(dc, C_BG);
        return (LRESULT)g_br_bg;
    case WM_CTLCOLORSTATIC: {
        wchar_t cls[16];
        GetClassNameW(c, cls, 16);
        if (!_wcsicmp(cls, L"Edit")) {                 /* read-only (the console) or switched off */
            SetTextColor(dc, IsWindowEnabled(c) ? C_TEXT : C_NOTE);
            SetBkColor(dc, C_PANEL);
            return (LRESULT)g_br_panel;
        }
        SetBkColor(dc, C_BG);
        SetTextColor(dc, tone_colour((int)GetWindowLongPtrW(c, GWLP_USERDATA)));
        return (LRESULT)g_br_bg;
    }
    }
    *done = 0;
    return 0;
}
/* Checkboxes and radio buttons, dark: Windows draws their text black whatever the colours, so the
 * window draws them itself (the box from the dark theme, the text in the text colour). */
static LRESULT draw_check(NMCUSTOMDRAW *cd) {
    if (!g_dark || cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND h = cd->hdr.hwndFrom;
    const LONG_PTR type = GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK;
    const int radio = type == BS_AUTORADIOBUTTON || type == BS_RADIOBUTTON;
    if (!radio && type != BS_AUTOCHECKBOX && type != BS_CHECKBOX) return CDRF_DODEFAULT;
    const int checked = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED, off = !IsWindowEnabled(h);
    const int k = off ? 3 : (cd->uItemState & CDIS_SELECTED) ? 2 : (cd->uItemState & CDIS_HOT) ? 1 : 0;
    const int part = radio ? BP_RADIOBUTTON : BP_CHECKBOX;
    const int state = (radio ? (checked ? RBS_CHECKEDNORMAL : RBS_UNCHECKEDNORMAL) : (checked ? CBS_CHECKEDNORMAL : CBS_UNCHECKEDNORMAL)) + k;
    FillRect(cd->hdc, &cd->rc, g_br_bg);
    HTHEME th = OpenThemeData(h, L"Button");
    SIZE gs = { S(13), S(13) };
    if (th) GetThemePartSize(th, cd->hdc, part, state, NULL, TS_DRAW, &gs);
    RECT g = { cd->rc.left, cd->rc.top + (cd->rc.bottom - cd->rc.top - gs.cy) / 2, 0, 0 };
    g.right = g.left + gs.cx;
    g.bottom = g.top + gs.cy;
    if (th) { DrawThemeBackground(th, cd->hdc, part, state, &g, NULL); CloseThemeData(th); }
    wchar_t t[256];
    GetWindowTextW(h, t, 256);
    RECT tr = { g.right + S(5), cd->rc.top, cd->rc.right, cd->rc.bottom };
    SetBkMode(cd->hdc, TRANSPARENT);
    SetTextColor(cd->hdc, off ? C_NOTE : C_TEXT);
    HGDIOBJ of = SelectObject(cd->hdc, (HFONT)SendMessageW(h, WM_GETFONT, 0, 0));
    DrawTextW(cd->hdc, t, -1, &tr, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
    if ((cd->uItemState & CDIS_FOCUS) && !(SendMessageW(h, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        RECT fr = tr;
        DrawTextW(cd->hdc, t, -1, &fr, DT_SINGLELINE | DT_CALCRECT | DT_NOPREFIX);
        const int th2 = fr.bottom - fr.top;
        fr.top = tr.top + (tr.bottom - tr.top - th2) / 2 - 1;
        fr.bottom = fr.top + th2 + 2;
        fr.left -= 1;
        fr.right += 1;
        SetTextColor(cd->hdc, C_TEXT);
        DrawFocusRect(cd->hdc, &fr);
    }
    SelectObject(cd->hdc, of);
    return CDRF_SKIPDEFAULT;
}
static LRESULT custom_draw(LPARAM lp, int *done) {
    NMHDR *n = (NMHDR *)lp;
    *done = 0;
    if (n->code != NM_CUSTOMDRAW) return 0;
    wchar_t cls[16];
    GetClassNameW(n->hwndFrom, cls, 16);
    if (_wcsicmp(cls, L"Button")) return 0;
    *done = 1;
    return draw_check((NMCUSTOMDRAW *)lp);
}

/* ------------------------------------------------------------------------------------------ */
/* the page tabs: drawn here (the system's tab control has no dark look)                       */

static HWND g_tab;
static RECT g_tab_rc[16];
static int g_tab_hot = -1, g_tab_n;
static const wchar_t *const *g_tab_names;
static void select_page(int p);

/* the tabs' places for width w; the strip's height */
static int tabs_layout(int w) {
    int x = 0, y = 0;
    const int rowh = g_rowh + S(4);
    for (int i = 0; i < g_tab_n; i++) {
        const int tw = text_w(g_tab_names[i], g_bold) + S(26);
        if (x > 0 && x + tw > w) { x = 0; y += rowh; }
        g_tab_rc[i] = (RECT){ x, y, x + tw, y + rowh };
        x += tw;
    }
    return y + rowh + S(2);
}
static int tab_at(int x, int y) {
    POINT p = { x, y };
    for (int i = 0; i < g_tab_n; i++) if (PtInRect(&g_tab_rc[i], p)) return i;
    return -1;
}
static LRESULT CALLBACK tabs_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC wdc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        HDC dc = CreateCompatibleDC(wdc);                /* drawn off screen: no flicker */
        HBITMAP bm = CreateCompatibleBitmap(wdc, cr.right, cr.bottom);
        HGDIOBJ ob = SelectObject(dc, bm);
        FillRect(dc, &cr, g_br_bg);
        HBRUSH line = CreateSolidBrush(C_LINE), accent = CreateSolidBrush(C_ACCENT), hover = CreateSolidBrush(C_HOVER);
        RECT base = { 0, cr.bottom - 1, cr.right, cr.bottom };
        FillRect(dc, &base, line);
        SetBkMode(dc, TRANSPARENT);
        for (int i = 0; i < g_tab_n; i++) {
            RECT r = g_tab_rc[i];
            const int sel = i == g_page;
            if (i == g_tab_hot && !sel) { RECT hr = { r.left + S(2), r.top + S(2), r.right - S(2), r.bottom - S(2) }; FillRect(dc, &hr, hover); }
            HGDIOBJ of = SelectObject(dc, sel ? g_bold : g_font);
            SetTextColor(dc, sel ? C_TEXT : C_NOTE);
            DrawTextW(dc, g_tab_names[i], -1, &r, DT_SINGLELINE | DT_CENTER | DT_VCENTER | DT_NOPREFIX);
            SelectObject(dc, of);
            if (sel) { RECT u = { r.left + S(8), r.bottom - S(3), r.right - S(8), r.bottom }; FillRect(dc, &u, accent); }
        }
        DeleteObject(line); DeleteObject(accent); DeleteObject(hover);
        BitBlt(wdc, 0, 0, cr.right, cr.bottom, dc, 0, 0, SRCCOPY);
        SelectObject(dc, ob);
        DeleteObject(bm);
        DeleteDC(dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_MOUSEMOVE: {
        const int i = tab_at((short)LOWORD(lp), (short)HIWORD(lp));
        if (i != g_tab_hot) {
            g_tab_hot = i;
            InvalidateRect(h, NULL, FALSE);
            TRACKMOUSEEVENT tme = { sizeof tme, TME_LEAVE, h, 0 };
            TrackMouseEvent(&tme);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        g_tab_hot = -1;
        InvalidateRect(h, NULL, FALSE);
        return 0;
    case WM_SETCURSOR:
        if (g_tab_hot >= 0) { SetCursor(LoadCursorW(NULL, IDC_HAND)); return TRUE; }
        break;
    case WM_LBUTTONDOWN: {
        const int i = tab_at((short)LOWORD(lp), (short)HIWORD(lp));
        if (i >= 0) select_page(i);
        return 0;
    }
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ------------------------------------------------------------------------------------------ */
/* the server thread                                                                          */

enum { ST_STOPPED, ST_STARTING, ST_RUNNING, ST_STOPPING, ST_FAILED };
static int g_state = ST_STOPPED;
static HANDLE g_thread;
static volatile int g_quit;
static srvw_config g_cfg;
static win_settings g_run;              /* the settings the running server started with */
static int g_restart, g_closing;
static int g_session_end;                /* Windows is shutting down or signing out: nothing is asked */

/* log lines, from any thread */
static CRITICAL_SECTION g_log_lock;
static char *g_logq;
static size_t g_logq_n, g_logq_cap;
static int g_log_posted;

static void log_raw(const char *text) {
    const size_t n = strlen(text);
    EnterCriticalSection(&g_log_lock);
    if (g_logq_n + n + 1 > g_logq_cap) {
        size_t cap = g_logq_cap ? g_logq_cap : 4096;
        while (g_logq_n + n + 1 > cap) cap *= 2;
        char *b = realloc(g_logq, cap);
        if (b) { g_logq = b; g_logq_cap = cap; }
    }
    if (g_logq_n + n + 1 <= g_logq_cap) { memcpy(g_logq + g_logq_n, text, n); g_logq_n += n; g_logq[g_logq_n] = 0; }
    if (!g_log_posted && g_wnd) { g_log_posted = 1; PostMessageW(g_wnd, WM_APP_LOG, 0, 0); }
    LeaveCriticalSection(&g_log_lock);
}
/* "2026-12-16 14:05:09 " */
static void stamp(char *out, size_t cap) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    snprintf(out, cap, "%04u-%02u-%02u %02u:%02u:%02u ", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}
static void gui_log(const char *line) {
    char ts[40], *b;
    stamp(ts, sizeof ts);
    const size_t n = strlen(ts) + strlen(line) + 2;
    if (!(b = malloc(n))) return;
    snprintf(b, n, "%s%s\n", ts, line);
    log_raw(b);
    free(b);
}
static void gui_logf(const char *fmt, ...) {
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    gui_log(line);
}
/* the server is up (its thread) */
static void on_up(void) { PostMessageW(g_wnd, WM_APP_STATE, 1, 0); }
static unsigned __stdcall server_thread(void *arg) {
    (void)arg;
    const int rc = srvw_run(&g_cfg, &g_quit);
    PostMessageW(g_wnd, WM_APP_STATE, 0, rc);
    return 0;
}

/* ------------------------------------------------------------------------------------------ */
/* the controls, by page                                                                      */

static HWND g_tab, g_status, g_detail, g_startstop, g_restart_btn;
static HWND g_con_label, g_dock, g_clear, g_log, g_cmd, g_run_btn;
/* server */
static HWND g_lan, g_online, g_name, g_port, g_lanport, g_maxp, g_bind, g_ratelimit, g_autostart, g_traybox;
static HWND g_web, g_l_webbind, g_webbind, g_l_webport, g_webport, g_n_web;
static HWND g_l_how, g_l_name, g_n_name, g_l_port, g_l_lanport, g_l_maxp, g_n_maxp, g_l_bind, g_n_bind, g_l_rate, g_n_rate;
static HWND g_n_apply, g_applyrestart, g_l_data, g_opendir, g_l_addr, g_n_net, g_l_look, g_look, g_n_backend;
/* players */
static HWND g_pl_count, g_players, g_kick, g_ban, g_mute, g_pl_note;
/* bans */
static HWND g_bn_count, g_bn_list, g_bn_unban, g_bn_add, g_bn_msg, g_bn_note;
/* announce */
static HWND g_an_title, g_an_note, g_an_l_text, g_an_text, g_an_l_colour, g_an_colour, g_an_hex, g_an_l_preview,
            g_an_count, g_an_preview, g_an_send, g_an_msg, g_an_l_when, g_an_when, g_an_daily, g_an_sched, g_an_slist,
            g_an_unsched, g_an_snote;
static uint32_t g_an_rgb = SRVW_ANNOUNCE_COLOUR;   /* the colour picked, as the preview draws it */
/* item spawner */
static HWND g_it_title, g_it_note, g_it_l_player, g_it_player, g_it_l_code, g_it_code, g_it_drop, g_it_msg, g_it_last;
static HWND g_it_l_filter, g_it_filter, g_it_list, g_it_count;
static HWND g_dt_title, g_dt_note, g_dt_l_table, g_dt_table, g_dt_l_slot, g_dt_slot, g_dt_missions, g_dt_kind, g_dt_list, g_dt_l_edit, g_dt_edit, g_dt_apply, g_dt_save,
    g_dt_back, g_dt_reset, g_dt_help, g_dt_msg, g_dt_make;
static const col DT_COLS[] = { { L"Row", 50 }, { L"Enemy", 150 }, { L"Changed", 70 }, { L"What it drops", 700 } };
static void fetch_items(void);
static void fetch_dt_tables(void);
static const col ITEM_COLS[] = { { L"Code", 90 }, { L"Category", 110 }, { L"Name", 300 }, { L"Visiphone", 80 } };
/* rates */
static HWND g_rt_title, g_rt_note, g_rt_l[SRVW_RATE_COUNT], g_rt_e[SRVW_RATE_COUNT], g_rt_saved[SRVW_RATE_COUNT],
            g_rt_apply, g_rt_save, g_rt_back, g_rt_msg, g_rt_state;
static int g_rt_dirty, g_rt_filling;   /* the boxes were typed in since they were filled */
/* protection */
static HWND g_pr_title, g_pr_note, g_pr_l[SRVW_PROT_COUNT], g_pr_e[SRVW_PROT_COUNT], g_pr_saved[SRVW_PROT_COUNT],
            g_pr_apply, g_pr_save, g_pr_back, g_pr_msg, g_pr_state, g_pr_counts[5];
static int g_pr_dirty, g_pr_filling;
static srvw_protect_t g_prot_saved;     /* the limits in Plus1_window.ini [protection]: the server starts with them */
/* accounts */
static HWND g_pg_title, g_pg_note, g_pg_l_mode, g_pg_mode, g_pg_apply, g_pg_list, g_pg_l_hash, g_pg_hash, g_pg_allow, g_pg_remove, g_pg_refresh, g_pg_msg;
static HWND g_ac_title, g_ac_note, g_ac_l_mode, g_ac_mode, g_ac_signups, g_ac_l[4], g_ac_e[4], g_ac_apply, g_ac_smsg, g_ac_state;
static HWND g_ac_l_search, g_ac_search, g_ac_count, g_ac_list, g_ac_add, g_ac_password, g_ac_role, g_ac_ban, g_ac_remove, g_ac_msg;
static int g_ac_dirty, g_ac_filling;
static srvw_acct_settings_t g_acct_saved;   /* Plus1_window.ini [accounts]: the server starts with them */
static srvw_account_t g_accts[SRVW_ACCOUNTS_MAX];
static int g_naccts = -1, g_accts_total;
static void enable_acct_buttons(void);
static void fetch_accounts(void);
static void show_acct(int refill);
static const col ACCOUNT_COLS[] = { { L"Account", 130 }, { L"Role", 85 }, { L"Online", 60 }, { L"Last seen", 135 },
                                    { L"Last address", 120 }, { L"Made", 135 }, { L"Ban", 200 } };
/* audit log */
static HWND g_au_l_filter, g_au_filter, g_au_count, g_au_refresh, g_au_list;
/* player texts */
static HWND g_tx_note, g_tx_title[2], g_tx_bytes[2], g_tx_edit[2], g_tx_save[2], g_tx_revert[2], g_tx_msg[2];
static HWND g_tx_scr_open, g_tx_scr_note;   /* the lobby screens' folder */
/* the pages for later: a title and what they will do */
static HWND g_later_title[PG_COUNT], g_later_note[PG_COUNT];

static const col PLAYER_COLS[] = { { L"Session", 60 }, { L"Player", 150 }, { L"IP (as the server sees it)", 170 },
                                   { L"Local IP", 110 }, { L"Ping", 60 }, { L"Online", 80 }, { L"Lobby / mission", 160 },
                                   { L"Account", 120 } };
static const col BAN_COLS[] = { { L"No.", 45 }, { L"Banned", 75 }, { L"Device id or address", 250 }, { L"Player", 120 },
                                { L"Ends", 210 }, { L"Reason", 220 }, { L"By", 70 }, { L"Since", 125 } };
static const col AUDIT_COLS[] = { { L"When", 135 }, { L"Who", 70 }, { L"What", 80 }, { L"Result", 60 }, { L"Target", 220 },
                                  { L"Details", 420 } };
/* the announcement's colours: the server's names (srvw_colour), then one typed as #RRGGBB */
static const wchar_t *const AN_COLOURS[] = { L"Yellow", L"White", L"Orange", L"Red", L"Pink", L"Purple", L"Blue",
                                             L"Cyan", L"Green", L"Grey", L"Other (#RRGGBB)" };
#define AN_OTHER 10
static const col SCHED_COLS[] = { { L"When", 230 }, { L"Repeats", 80 }, { L"Colour", 80 }, { L"Message", 520 } };

static WNDPROC g_edit_proc;
static char *g_hist[50];
static int g_nhist, g_hist_pos;

static void run_command(void);
/* single-line edits: Enter presses the button in GWLP_USERDATA; the command line has a history */
static LRESULT CALLBACK enter_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    const int target = (int)GetWindowLongPtrW(h, GWLP_USERDATA);
    if (m == WM_GETDLGCODE && lp && ((MSG *)lp)->message == WM_KEYDOWN && ((MSG *)lp)->wParam == VK_RETURN)
        return DLGC_WANTALLKEYS;
    if (m == WM_KEYDOWN && wp == VK_RETURN) {
        if (target) SendMessageW(g_wnd, WM_COMMAND, MAKEWPARAM(target, BN_CLICKED), 0);
        return 0;
    }
    if (m == WM_CHAR && (wp == L'\r' || wp == L'\n')) return 0;
    if (h == g_cmd && m == WM_KEYDOWN && (wp == VK_UP || wp == VK_DOWN) && g_nhist) {
        g_hist_pos += wp == VK_UP ? -1 : 1;
        if (g_hist_pos < 0) g_hist_pos = 0;
        if (g_hist_pos >= g_nhist) { g_hist_pos = g_nhist; SetWindowTextW(h, L""); return 0; }
        set_text8(h, g_hist[g_hist_pos]);
        SendMessageW(h, EM_SETSEL, 0x7FFFFFFF, 0x7FFFFFFF);
        return 0;
    }
    return CallWindowProcW(g_edit_proc, h, m, wp, lp);
}
static void on_enter(HWND h, int button_id) {
    WNDPROC old = (WNDPROC)SetWindowLongPtrW(h, GWLP_WNDPROC, (LONG_PTR)enter_proc);
    if (!g_edit_proc) g_edit_proc = old;
    SetWindowLongPtrW(h, GWLP_USERDATA, button_id);
}

/* ------------------------------------------------------------------------------------------ */
/* building the window                                                                        */

static void make_fonts(void) {
    if (g_font) DeleteObject(g_font);
    if (g_bold) DeleteObject(g_bold);
    if (g_big) DeleteObject(g_big);
    if (g_mono) DeleteObject(g_mono);
    if (g_helpfont) DeleteObject(g_helpfont);
    NONCLIENTMETRICSW ncm = { sizeof ncm };
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, (UINT)g_dpi);
    LOGFONTW lf = ncm.lfMessageFont;
    g_font = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_BOLD;
    g_bold = CreateFontIndirectW(&lf);
    lf.lfHeight = lf.lfHeight * 4 / 3;
    g_big = CreateFontIndirectW(&lf);
    lf.lfWeight = FW_NORMAL;
    lf.lfHeight = -MulDiv(14, g_dpi, 72);
    g_helpfont = CreateFontIndirectW(&lf);
    if (g_help_text) SendMessageW(g_help_text, WM_SETFONT, (WPARAM)g_helpfont, TRUE);   /* an open Help window: the new size (DPI) */
    LOGFONTW mf = { 0 };
    mf.lfHeight = -MulDiv(9, g_dpi, 72);
    mf.lfCharSet = DEFAULT_CHARSET;
    mf.lfQuality = CLEARTYPE_QUALITY;
    wcscpy_s(mf.lfFaceName, LF_FACESIZE, L"Consolas");
    g_mono = CreateFontIndirectW(&mf);
    HDC dc = GetDC(NULL);
    HGDIOBJ old = SelectObject(dc, g_font);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    g_texth = tm.tmHeight;
    g_rowh = g_texth + S(10);
    dc = GetDC(NULL);
    old = SelectObject(dc, g_mono);
    GetTextMetricsW(dc, &tm);
    SelectObject(dc, old);
    ReleaseDC(NULL, dc);
    g_monoh = tm.tmHeight;
}
static void apply_fonts(void) {
    for (int i = 0; i < g_nctl; i++) SendMessageW(g_ctl[i].h, WM_SETFONT, (WPARAM)g_font, FALSE);
    HWND bold[] = { g_l_how, g_pl_count, g_tx_title[0], g_tx_title[1], g_con_label, g_bn_count, g_an_title, g_an_l_preview };
    for (size_t i = 0; i < sizeof bold / sizeof *bold; i++) SendMessageW(bold[i], WM_SETFONT, (WPARAM)g_bold, FALSE);
    for (int p = 0; p < PG_COUNT; p++) if (g_later_title[p]) SendMessageW(g_later_title[p], WM_SETFONT, (WPARAM)g_bold, FALSE);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)g_big, FALSE);
    HWND mono[] = { g_log, g_cmd };
    for (size_t i = 0; i < sizeof mono / sizeof *mono; i++) SendMessageW(mono[i], WM_SETFONT, (WPARAM)g_mono, FALSE);
    SendMessageW(g_look, CB_SETITEMHEIGHT, (WPARAM)-1, g_rowh - S(6));
    lv_rescale(g_players);
    lv_rescale(g_bn_list);
    lv_rescale(g_au_list);
    lv_rescale(g_an_slist);
    SendMessageW(g_an_colour, CB_SETITEMHEIGHT, (WPARAM)-1, g_rowh - S(6));
}

static void local_addresses(wchar_t *out, size_t cap) {
    out[0] = 0;
    ULONG size = 16384;
    IP_ADAPTER_ADDRESSES *aa = malloc(size);
    ULONG r = aa ? GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, aa, &size) : 1;
    if (r == ERROR_BUFFER_OVERFLOW) {
        free(aa);
        aa = malloc(size);
        r = aa ? GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER, NULL, aa, &size) : 1;
    }
    int n = 0;
    for (IP_ADAPTER_ADDRESSES *a = r == NO_ERROR ? aa : NULL; a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK || a->IfType == IF_TYPE_TUNNEL) continue;
        if (a->FriendlyName && !_wcsnicmp(a->FriendlyName, L"vEthernet", 9)) continue;   /* Hyper-V / WSL: not for players */
        for (IP_ADAPTER_UNICAST_ADDRESS *u = a->FirstUnicastAddress; u; u = u->Next) {
            const struct sockaddr_in *sin = (const struct sockaddr_in *)u->Address.lpSockaddr;
            if (!sin || sin->sin_family != AF_INET) continue;
            const unsigned char *b = (const unsigned char *)&sin->sin_addr;
            if (b[0] == 169 && b[1] == 254) continue;
            wchar_t one[160];
            swprintf(one, 160, L"%ls%u.%u.%u.%u (%ls)", n ? L",  " : L"", b[0], b[1], b[2], b[3], a->FriendlyName ? a->FriendlyName : L"");
            if (wcslen(out) + wcslen(one) + 1 < cap) wcscat_s(out, cap, one);
            n++;
        }
    }
    free(aa);
    if (!n) wcscpy_s(out, cap, L"(none found)");
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp);
static LRESULT CALLBACK pagehost_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_COMMAND: case WM_NOTIFY: case WM_DRAWITEM: case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORBTN: case WM_CTLCOLORLISTBOX:
        return wndproc(g_wnd, m, wp, lp);           /* the controls' messages: handled by the main window */
    case WM_ERASEBKGND: {
        RECT cr;
        GetClientRect(h, &cr);
        FillRect((HDC)wp, &cr, g_br_bg);
        return 1;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        frame_edits(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_VSCROLL: {
        SCROLLINFO si = { sizeof si, SIF_ALL };
        GetScrollInfo(h, SB_VERT, &si);
        int pos = si.nPos;
        switch (LOWORD(wp)) {
        case SB_LINEUP: pos -= S(30); break;
        case SB_LINEDOWN: pos += S(30); break;
        case SB_PAGEUP: pos -= (int)si.nPage; break;
        case SB_PAGEDOWN: pos += (int)si.nPage; break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: pos = si.nTrackPos; break;
        case SB_TOP: pos = 0; break;
        case SB_BOTTOM: pos = si.nMax; break;
        }
        g_pscroll[g_page] = pos;
        layout_pages();
        return 0;
    }
    case WM_MOUSEWHEEL:
        if (GetWindowLongPtrW(h, GWL_STYLE) & WS_VSCROLL) {
            g_pscroll[g_page] -= GET_WHEEL_DELTA_WPARAM(wp) * S(60) / WHEEL_DELTA;
            layout_pages();
            return 0;
        }
        break;
    }
    return DefWindowProcW(h, m, wp, lp);
}

static void create_controls(void) {
    {
        WNDCLASSEXW wc = { sizeof wc };
        wc.lpfnWndProc = pagehost_proc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.lpszClassName = L"PSP2iServerPage";
        RegisterClassExW(&wc);
        wc.lpfnWndProc = tabs_proc;
        wc.lpszClassName = L"PSP2iServerTabs";
        RegisterClassExW(&wc);
    }
    /* header and the console: always shown */
    g_status = label(-1, L"Stopped", TONE_NORMAL);
    g_detail = label(-1, L"", TONE_NOTE);
    g_startstop = button(-1, L"Start", ID_STARTSTOP);
    g_restart_btn = button(-1, L"Restart", ID_RESTART);
    g_tab_names = PAGE_NAMES;
    g_tab_n = PG_COUNT;
    g_tab = mk(-1, L"PSP2iServerTabs", L"", 0, 0, ID_TAB);
    g_pagehost = CreateWindowExW(WS_EX_CONTROLPARENT, L"PSP2iServerPage", L"", WS_CHILD | WS_VISIBLE | WS_CLIPCHILDREN,
                                 0, 0, 10, 10, g_wnd, NULL, g_inst, NULL);
    g_con_label = label(-1, L"Console", TONE_NORMAL);
    g_dock = button(-1, L"", ID_DOCK);
    g_clear = button(-1, L"Clear", ID_CLEAR);
    g_log = bigedit(-1, ID_LOG, BE_READONLY);
    g_cmd = edit(-1, ID_CMD, 0);
    SendMessageW(g_cmd, EM_SETCUEBANNER, TRUE, (LPARAM)L"Type a server command and press Enter");
    g_run_btn = button(-1, L"Run", ID_RUN);
    on_enter(g_cmd, ID_RUN);

    /* Server */
    g_l_how = label(PG_SERVER, L"How players reach the server", TONE_NORMAL);
    g_lan = mk(PG_SERVER, L"BUTTON", L"LAN party: games on your home network find the server by themselves",
               WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, 0, ID_LAN);
    g_online = mk(PG_SERVER, L"BUTTON", L"Online: players on other networks connect to your address (forward the game port on your router)",
                  BS_AUTORADIOBUTTON, 0, ID_ONLINE);
    g_l_name = label(PG_SERVER, L"Server name", TONE_NORMAL);
    g_name = edit(PG_SERVER, ID_NAME, 0);
    SendMessageW(g_name, EM_SETLIMITTEXT, SRVW_NAME_CHARS, 0);
    g_n_name = label(PG_SERVER, L"LAN players see it", TONE_NOTE);
    g_l_port = label(PG_SERVER, L"Game port (UDP)", TONE_NORMAL);
    g_port = edit(PG_SERVER, ID_PORT, ES_NUMBER);
    g_l_lanport = label(PG_SERVER, L"LAN discovery port (UDP)", TONE_NORMAL);
    g_lanport = edit(PG_SERVER, ID_LANPORT, ES_NUMBER);
    g_l_maxp = label(PG_SERVER, L"Max players", TONE_NORMAL);
    g_maxp = edit(PG_SERVER, ID_MAXP, ES_NUMBER);
    {
        wchar_t b[40];
        swprintf(b, 40, L"1 to %d", g_def.player_limit_max);
        g_n_maxp = label(PG_SERVER, b, TONE_NOTE);
    }
    g_l_bind = label(PG_SERVER, L"Listen on address", TONE_NORMAL);
    g_bind = edit(PG_SERVER, ID_BIND, 0);
    g_n_bind = label(PG_SERVER, L"empty: every network address of this PC", TONE_NOTE);
    g_l_rate = label(PG_SERVER, L"Online rate limit", TONE_NORMAL);
    g_ratelimit = edit(PG_SERVER, ID_RATELIMIT, ES_NUMBER);
    g_n_rate = label(PG_SERVER, srvw_has(SRVW_PACKET_LIMIT) ? L"packets per second per player (Online mode)"
                                                             : L"not yet: this server has no rate limit", TONE_NOTE);
    if (!srvw_has(SRVW_LAN)) {                          /* online only: LAN discovery is not there yet */
        SetWindowTextW(g_lan, L"LAN party: not yet (this server has no LAN discovery; LAN players connect to this PC's address)");
        SetWindowTextW(g_n_name, L"players see it");
    }
    g_web = mk(PG_SERVER, L"BUTTON", L"Web panel: these pages in a browser (moderator and admin accounts log in)", WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_WEB);
    g_l_webbind = label(PG_SERVER, L"Web panel address", TONE_NORMAL);
    g_webbind = edit(PG_SERVER, ID_WEBBIND, 0);
    g_l_webport = label(PG_SERVER, L"port (TCP)", TONE_NORMAL);
    g_webport = edit(PG_SERVER, ID_WEBPORT, ES_NUMBER);
    g_n_web = label(PG_SERVER, L"", TONE_NOTE);
    g_traybox = mk(PG_SERVER, L"BUTTON", L"Minimize to the system tray", WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_TRAY);
    g_autostart = mk(PG_SERVER, L"BUTTON", L"Start the server when this window opens", WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_AUTOSTART);
    g_l_look = label(PG_SERVER, L"Window colours", TONE_NORMAL);
    g_look = combo(PG_SERVER, ID_LOOK);
    SendMessageW(g_look, CB_ADDSTRING, 0, (LPARAM)L"Like Windows' apps");
    SendMessageW(g_look, CB_ADDSTRING, 0, (LPARAM)L"Dark");
    SendMessageW(g_look, CB_ADDSTRING, 0, (LPARAM)L"Light");
    g_n_apply = label(PG_SERVER, L"These settings are used when the server starts.", TONE_NOTE);
    g_applyrestart = button(PG_SERVER, L"Restart now to use them", ID_APPLYRESTART);
    g_l_data = label(PG_SERVER, L"", TONE_NOTE);
    g_opendir = button(PG_SERVER, L"Open the data folder", ID_OPENDIR);
    g_l_addr = label(PG_SERVER, L"", TONE_NOTE);
    g_n_net = note(PG_SERVER, L"On your home network nothing else is needed: if Windows asks, allow the server on private "
                              L"networks. Over the internet: pick Online, forward the game port (UDP) on your router to this "
                              L"PC, and give players your public IP address.", TONE_NOTE);
    {
        wchar_t b[300];
        swprintf(b, 300, L"Server behind this window: %ls", srvw_backend());
        g_n_backend = label(PG_SERVER, b, TONE_NOTE);
    }

    /* Players */
    g_pl_count = label(PG_PLAYERS, L"No one is connected.", TONE_NORMAL);
    g_players = listview(PG_PLAYERS, ID_PLAYERS, PLAYER_COLS, 8, 0);
    g_kick = button(PG_PLAYERS, L"Kick...", ID_KICK);
    g_ban = button(PG_PLAYERS, L"Ban...", ID_BAN);
    g_mute = button(PG_PLAYERS, L"Mute...", ID_MUTE);
    g_pl_note = label(PG_PLAYERS, srvw_has(SRVW_KICK) ? L"" : L"Kick: not yet (the server behind this window cannot yet).", TONE_NOTE);
    SetWindowLongPtrW(g_pl_note, GWLP_ID, ID_PL_NOTE);

    /* Bans */
    g_bn_count = label(PG_BANS, L"", TONE_NORMAL);
    SetWindowLongPtrW(g_bn_count, GWLP_ID, ID_BN_COUNT);
    g_bn_list = listview(PG_BANS, ID_BN_LIST, BAN_COLS, 8, 0);
    g_bn_unban = button(PG_BANS, L"Lift the ban", ID_BN_UNBAN);
    g_bn_add = button(PG_BANS, L"Ban a device or address...", ID_BN_ADD);
    g_bn_msg = label(PG_BANS, L"To ban a player who is online: the Players page, Ban...", TONE_NOTE);
    SetWindowLongPtrW(g_bn_msg, GWLP_ID, ID_BN_MSG);
    g_bn_note = note(PG_BANS, L"A device ban refuses one player's PC, from any address (the id is kept in the game's "
                              L"Plus1_online.ini: deleting it makes a new one, so a determined player can get around it). "
                              L"An IP ban refuses everyone at that address: a whole household, a school, an internet café "
                              L"or a mobile network often shares one, and the provider may change it, so it may later hit "
                              L"someone else. Prefer device bans; ban addresses for short times. A banned player sees the "
                              L"reason and the time left. Accounts: not yet.", TONE_NOTE);

    /* Announce */
    g_an_title = label(PG_ANNOUNCE, L"A message to every player online", TONE_NORMAL);
    g_an_note = note(PG_ANNOUNCE, L"Players see it at once at the top of their screen, wherever they are, "
                                  L"for 8 to 14 seconds (longer text, longer). One line of up to 127 characters. "
                                  L"The game's font has plain ASCII only: accented letters lose their accents and other "
                                  L"characters become ?. The preview shows exactly what players will see.", TONE_NOTE);
    g_an_l_text = label(PG_ANNOUNCE, L"Message", TONE_NORMAL);
    g_an_text = edit(PG_ANNOUNCE, ID_AN_TEXT, 0);
    SendMessageW(g_an_text, EM_SETLIMITTEXT, 400, 0);
    SendMessageW(g_an_text, EM_SETCUEBANNER, TRUE, (LPARAM)L"For example: The server restarts in 5 minutes");
    on_enter(g_an_text, ID_AN_SEND);
    g_an_l_colour = label(PG_ANNOUNCE, L"Colour", TONE_NORMAL);
    g_an_colour = combo(PG_ANNOUNCE, ID_AN_COLOUR);
    for (size_t i = 0; i < sizeof AN_COLOURS / sizeof *AN_COLOURS; i++) SendMessageW(g_an_colour, CB_ADDSTRING, 0, (LPARAM)AN_COLOURS[i]);
    SendMessageW(g_an_colour, CB_SETCURSEL, 0, 0);
    g_an_hex = edit(PG_ANNOUNCE, ID_AN_HEX, 0);
    SendMessageW(g_an_hex, EM_SETLIMITTEXT, 7, 0);
    SendMessageW(g_an_hex, EM_SETCUEBANNER, TRUE, (LPARAM)L"#RRGGBB");
    EnableWindow(g_an_hex, FALSE);
    g_an_l_preview = label(PG_ANNOUNCE, L"What players will see", TONE_NORMAL);
    g_an_count = label(PG_ANNOUNCE, L"", TONE_NOTE);
    SetWindowLongPtrW(g_an_count, GWLP_ID, ID_AN_COUNT);
    g_an_preview = mk(PG_ANNOUNCE, L"STATIC", L"", SS_OWNERDRAW, 0, ID_AN_PREVIEW);
    g_an_send = button(PG_ANNOUNCE, L"Send", ID_AN_SEND);
    g_an_msg = label(PG_ANNOUNCE, L"", TONE_NOTE);
    SetWindowLongPtrW(g_an_msg, GWLP_ID, ID_AN_MSG);
    g_an_l_when = label(PG_ANNOUNCE, L"Or send it later, at", TONE_NORMAL);
    g_an_when = edit(PG_ANNOUNCE, ID_AN_WHEN, 0);
    SendMessageW(g_an_when, EM_SETLIMITTEXT, 40, 0);
    SendMessageW(g_an_when, EM_SETCUEBANNER, TRUE, (LPARAM)L"21:30, 2026-12-24 20:00 or +15m");
    on_enter(g_an_when, ID_AN_SCHED);
    g_an_daily = mk(PG_ANNOUNCE, L"BUTTON", L"every day", WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_AN_DAILY);
    g_an_sched = button(PG_ANNOUNCE, L"Schedule", ID_AN_SCHED);
    g_an_slist = listview(PG_ANNOUNCE, ID_AN_SLIST, SCHED_COLS, 4, 0);
    g_an_unsched = button(PG_ANNOUNCE, L"Remove", ID_AN_UNSCHED);
    g_an_snote = label(PG_ANNOUNCE, L"The window sends them while it runs the server; one missed by more than 5 minutes (the server was stopped) is skipped.", TONE_NOTE);

    /* Rates */
    g_rt_title = label(PG_RATES, L"The rates every player on the server gets", TONE_NORMAL);
    g_rt_note = note(PG_RATES, L"1 is the game as made; 2 doubles, 0.5 halves, 0 gives none (each from 0 to 100). "
                               L"Apply makes them live for every player at once. They are kept for the server's next "
                               L"start only when saved: Save these rates. Back to saved undoes what was not saved. "
                               L"Players who leave the server, and everyone offline, play the game as made.", TONE_NOTE);
    {
        static const wchar_t *const RT_NAMES[SRVW_RATE_COUNT] = {
            L"Experience (each kill)", L"Drop rate (enemies)", L"Rare drops", L"Meseta (drops, not shops)",
            L"Type points (a cleared mission)" };
        for (int i = 0; i < SRVW_RATE_COUNT; i++) {
            g_rt_l[i] = label(PG_RATES, RT_NAMES[i], TONE_NORMAL);
            g_rt_e[i] = edit(PG_RATES, ID_RT_E0 + i, 0);
            SendMessageW(g_rt_e[i], EM_SETLIMITTEXT, 12, 0);
            on_enter(g_rt_e[i], ID_RT_APPLY);
            g_rt_saved[i] = label(PG_RATES, L"", TONE_NOTE);
        }
    }
    g_rt_apply = button(PG_RATES, L"Apply", ID_RT_APPLY);
    g_rt_save = button(PG_RATES, L"Save these rates", ID_RT_SAVE);
    g_rt_back = button(PG_RATES, L"Back to saved", ID_RT_BACK);
    g_rt_msg = label(PG_RATES, L"", TONE_NOTE);
    SetWindowLongPtrW(g_rt_msg, GWLP_ID, ID_RT_MSG);
    g_rt_state = label(PG_RATES, L"", TONE_NOTE);

    /* Protection */
    g_pr_title = label(PG_PROTECT, L"Flood and spam protection", TONE_NORMAL);
    g_pr_note = note(PG_PROTECT, L"Limits on what one address and one player can send, so a broken or hostile game cannot crowd out the "
                                 L"others. 0 turns a limit off. The defaults leave a wide margin above normal play. Apply makes them live at "
                                 L"once; they are kept for the server's next start only when saved: Save these limits. Back to saved undoes "
                                 L"what was not saved. A big network flood (DDoS) must be stopped by your host or provider, not here.", TONE_NOTE);
    {
        static const wchar_t *const PR_NAMES[SRVW_PROT_COUNT] = {
            L"Connections open at once from one address", L"New connections from one address per minute",
            L"Messages per player per second", L"Messages allowed in one burst",
            L"Room traffic per player per second", L"Room traffic allowed in one burst",
            L"Drop a player after this many messages over the limit (in 10 s)", L"Cool-down for a dropped player's address (seconds)",
            L"Chat lines per player", L"... within this many seconds" };
        for (int i = 0; i < SRVW_PROT_NUMS; i++) {
            g_pr_l[i] = label(PG_PROTECT, PR_NAMES[i], TONE_NORMAL);
            g_pr_e[i] = edit(PG_PROTECT, ID_PR_E0 + i, 0);
            SendMessageW(g_pr_e[i], EM_SETLIMITTEXT, 9, 0);
            on_enter(g_pr_e[i], ID_PR_APPLY);
            g_pr_saved[i] = label(PG_PROTECT, L"", TONE_NOTE);
        }
        g_pr_e[SRVW_PROT_LOOPBACK] = mk(PG_PROTECT, L"BUTTON", L"Don't limit copies running on this PC (127.x)", WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_PR_LOOP);
        g_pr_saved[SRVW_PROT_LOOPBACK] = label(PG_PROTECT, L"", TONE_NOTE);
        for (int i = 0; i < 5; i++) { g_pr_counts[i] = label(PG_PROTECT, L"", TONE_NORMAL); SetWindowLongPtrW(g_pr_counts[i], GWLP_ID, ID_PR_C0 + i); }
    }
    g_pr_apply = button(PG_PROTECT, L"Apply", ID_PR_APPLY);
    g_pr_save = button(PG_PROTECT, L"Save these limits", ID_PR_SAVE);
    g_pr_back = button(PG_PROTECT, L"Back to saved", ID_PR_BACK);
    g_pr_msg = label(PG_PROTECT, L"", TONE_NOTE);
    SetWindowLongPtrW(g_pr_msg, GWLP_ID, ID_PR_MSG);
    g_pr_state = label(PG_PROTECT, L"", TONE_NOTE);

    /* Audit log */
    g_au_l_filter = label(PG_AUDIT, L"Search", TONE_NORMAL);
    g_au_filter = edit(PG_AUDIT, ID_AU_FILTER, 0);
    SendMessageW(g_au_filter, EM_SETCUEBANNER, TRUE, (LPARAM)L"who, what, a target, a word of the details");
    g_au_count = label(PG_AUDIT, L"", TONE_NOTE);
    SetWindowLongPtrW(g_au_count, GWLP_ID, ID_AU_COUNT);
    g_au_refresh = button(PG_AUDIT, L"Refresh", ID_AU_REFRESH);
    g_au_list = listview(PG_AUDIT, ID_AU_LIST, AUDIT_COLS, 6, 0);

    /* Player texts */
    g_tx_note = note(PG_TEXTS, L"Players see these when they log in to Internet Multi Mode: the Terms of Use first, then the "
                               L"Notices. At most 16384 bytes each: the game shows all of it, wrapping long lines (about 48 "
                               L"characters to a line) and scrolling.", TONE_NOTE);
    const wchar_t *tt[2] = { L"Notices", L"Terms of Use" };
    for (int i = 0; i < 2; i++) {
        g_tx_title[i] = label(PG_TEXTS, tt[i], TONE_NORMAL);
        g_tx_bytes[i] = label(PG_TEXTS, L"", TONE_NOTE);
        g_tx_edit[i] = bigedit(PG_TEXTS, ID_TX_EDIT0 + i, BE_WRAP);
        g_tx_save[i] = button(PG_TEXTS, L"Save", ID_TX_SAVE0 + i);
        g_tx_revert[i] = button(PG_TEXTS, L"Revert", ID_TX_REVERT0 + i);
        g_tx_msg[i] = label(PG_TEXTS, L"", TONE_NOTE);
    }
    g_tx_scr_open = button(PG_TEXTS, L"Open the lobby screens folder", ID_TX_SCREENS);
    g_tx_scr_note = label(PG_TEXTS, srvw_has(SRVW_SCREENS) ? L"The lobby's two big screens: a PNG or JPEG, 2:1 (256 x 128 exactly); left and right folders: one screen each."
                                                           : L"The lobby's big screens: not yet (this server does not show pictures yet).", TONE_NOTE);
    EnableWindow(g_tx_scr_open, srvw_has(SRVW_SCREENS));


    /* Accounts */
    g_ac_title = label(PG_ACCOUNTS, L"Accounts", TONE_NORMAL);
    g_ac_note = note(PG_ACCOUNTS, L"Off: anyone plays. Optional: players with an account log in with it, the others play "
                                  L"as guests. Required: only players with an account. With sign-ups on, the first login with a new "
                                  L"name makes the account; with them off, you make accounts here, at the console (/account) or "
                                  L"from your own program (the data folder's admin_inbox, docs/server-admin.md). Players set their "
                                  L"account and password in the game: Settings > NETWORK. The server keeps only a salted slow hash "
                                  L"of each password (accounts.txt in the data folder: back it up).", TONE_NOTE);
    g_ac_l_mode = label(PG_ACCOUNTS, L"Accounts", TONE_NORMAL);
    g_ac_mode = combo(PG_ACCOUNTS, ID_AC_MODE);
    SendMessageW(g_ac_mode, CB_ADDSTRING, 0, (LPARAM)L"Off");
    SendMessageW(g_ac_mode, CB_ADDSTRING, 0, (LPARAM)L"Optional (guests too)");
    SendMessageW(g_ac_mode, CB_ADDSTRING, 0, (LPARAM)L"Required");
    g_ac_signups = mk(PG_ACCOUNTS, L"BUTTON", L"Sign-ups: a login with a new name makes the account", WS_TABSTOP | BS_AUTOCHECKBOX, 0, ID_AC_SIGNUPS);
    {
        static const wchar_t *const AL[4] = { L"Wrong passwords from one address, then a wait", L"Wrong passwords for one account, then a wait",
                                              L"That wait, minutes", L"Sign-ups from one address in an hour" };
        for (int i = 0; i < 4; i++) {
            g_ac_l[i] = label(PG_ACCOUNTS, AL[i], TONE_NORMAL);
            g_ac_e[i] = edit(PG_ACCOUNTS, ID_AC_E0 + i, ES_NUMBER);
            on_enter(g_ac_e[i], ID_AC_APPLY);
        }
    }
    g_ac_apply = button(PG_ACCOUNTS, L"Apply and save", ID_AC_APPLY);
    g_ac_smsg = label(PG_ACCOUNTS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_ac_smsg, GWLP_ID, ID_AC_SMSG);
    g_ac_state = label(PG_ACCOUNTS, L"", TONE_NOTE);
    g_ac_l_search = label(PG_ACCOUNTS, L"Search", TONE_NORMAL);
    g_ac_search = edit(PG_ACCOUNTS, ID_AC_SEARCH, 0);
    SendMessageW(g_ac_search, EM_SETCUEBANNER, TRUE, (LPARAM)L"part of a name");
    g_ac_count = label(PG_ACCOUNTS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_ac_count, GWLP_ID, ID_AC_COUNT);
    g_ac_list = listview(PG_ACCOUNTS, ID_AC_LIST, ACCOUNT_COLS, 7, 0);
    g_ac_add = button(PG_ACCOUNTS, L"Add...", ID_AC_ADD);
    g_ac_password = button(PG_ACCOUNTS, L"New password...", ID_AC_PASSWORD);
    g_ac_role = button(PG_ACCOUNTS, L"Role...", ID_AC_ROLE);
    g_ac_ban = button(PG_ACCOUNTS, L"Ban...", ID_AC_BAN);
    g_ac_remove = button(PG_ACCOUNTS, L"Remove...", ID_AC_REMOVE);
    g_ac_msg = label(PG_ACCOUNTS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_ac_msg, GWLP_ID, ID_AC_MSG);

    /* Plugins */
    g_pg_title = label(PG_PLUGINS, L"The game's plugins (.wasm) at login", TONE_NORMAL);
    g_pg_note = note(PG_PLUGINS, L"Plugins are code that can change any part of the game, so they can cheat. The game reports "
                                 L"each plugin's name and file hash (SHA-256) when it connects. Allow: every game plays. "
                                 L"Refuse: a game with any plugin is turned away, and the player reads which plugin to turn off. "
                                 L"Whitelist: only the plugins listed here. Texture packs, models and voices are not plugins: "
                                 L"they are always fine. A modified game can lie about its plugins, so this stops casual use, "
                                 L"not a determined cheater. Every change is in the Audit log.", TONE_NOTE);
    g_pg_l_mode = label(PG_PLUGINS, L"Setting", TONE_NORMAL);
    g_pg_mode = combo(PG_PLUGINS, ID_PG_MODE);
    SendMessageW(g_pg_mode, CB_ADDSTRING, 0, (LPARAM)L"Allow every plugin");
    SendMessageW(g_pg_mode, CB_ADDSTRING, 0, (LPARAM)L"Refuse games with plugins");
    SendMessageW(g_pg_mode, CB_ADDSTRING, 0, (LPARAM)L"Only the whitelist");
    SendMessageW(g_pg_mode, CB_SETCURSEL, (WPARAM)g_set.plugins, 0);
    g_pg_apply = button(PG_PLUGINS, L"Apply and save", ID_PG_APPLY);
    g_pg_list = bigedit(PG_PLUGINS, ID_PG_LIST, BE_READONLY);
    g_pg_l_hash = label(PG_PLUGINS, L"SHA-256, or a number from \"Seen at logins\"", TONE_NORMAL);
    g_pg_hash = edit(PG_PLUGINS, ID_PG_HASH, 0);
    g_pg_allow = button(PG_PLUGINS, L"Allow", ID_PG_ALLOW);
    g_pg_remove = button(PG_PLUGINS, L"Remove from the whitelist", ID_PG_REMOVE);
    g_pg_refresh = button(PG_PLUGINS, L"Refresh", ID_PG_REFRESH);
    g_pg_msg = label(PG_PLUGINS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_pg_msg, GWLP_ID, ID_PG_MSG);

    /* Item spawner */
    g_it_title = label(PG_ITEMS, L"Drop an item at a player's feet", TONE_NORMAL);
    g_it_note = note(PG_ITEMS, L"The player must be in a mission (a party's field). Their game makes the item with its own "
                               L"drop code, so it is a normal item, and the party sees it. Item codes are 8 hex digits "
                               L"(the item's 4 bytes); the named list comes from the game's data (docs/server-admin.md). "
                               L"The game's answer shows below and in the Audit log.", TONE_NOTE);
    g_it_l_player = label(PG_ITEMS, L"Player", TONE_NORMAL);
    g_it_player = combo(PG_ITEMS, ID_IT_PLAYER);
    g_it_l_code = label(PG_ITEMS, L"Item code", TONE_NORMAL);
    g_it_code = edit(PG_ITEMS, ID_IT_CODE, 0);
    g_it_drop = button(PG_ITEMS, L"Drop", ID_IT_DROP);
    g_it_msg = label(PG_ITEMS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_it_msg, GWLP_ID, ID_IT_MSG);
    g_it_last = label(PG_ITEMS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_it_last, GWLP_ID, ID_IT_LAST);
    g_it_l_filter = label(PG_ITEMS, L"Find", TONE_NORMAL);
    g_it_filter = edit(PG_ITEMS, ID_IT_FILTER, 0);
    g_it_count = label(PG_ITEMS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_it_count, GWLP_ID, ID_IT_COUNT);
    g_it_list = listview(PG_ITEMS, ID_IT_LIST, ITEM_COLS, 4, 0);

    /* Drop tables */
    g_dt_title = label(PG_DROPS, L"What enemies, areas and boxes drop", TONE_NORMAL);
    g_dt_note = note(PG_DROPS, L"The game picks a table by the area (its missions share one), the player's level and type. Pick an area, who it is for "
                               L"and a kind, then a row in the list: "
                               L"its values show in the Row box (double-click a row to edit it there); change them and Apply (live for every player at once), then Save these tables "
                               L"(droptables.txt; the server starts with them). Chances are out of 50,000. An enemy's three kinds (own item, area "
                               L"item, meseta) are tried in that order, each with its own roll. In the area's list and in boxes the numbers are running totals: "
                               L"an item's chance is its number minus the one before it (What it drops shows each as a percentage). Needs the game's data from your disc "
                               L"(docs/server-admin.md).", TONE_NOTE);
    g_dt_l_table = label(PG_DROPS, L"Area", TONE_NORMAL);
    g_dt_table = combo(PG_DROPS, ID_DT_TABLE);
    g_dt_missions = note(PG_DROPS, L"", TONE_NOTE);
    g_dt_l_slot = label(PG_DROPS, L"For", TONE_NORMAL);
    g_dt_slot = combo(PG_DROPS, ID_DT_SLOT);
    g_dt_kind = combo(PG_DROPS, ID_DT_KIND);
    {
        static const wchar_t *const K[4] = { L"Enemies' drops", L"Enemies' own items", L"The area's item list", L"Breakable objects" };
        for (int i = 0; i < 4; i++) SendMessageW(g_dt_kind, CB_ADDSTRING, 0, (LPARAM)K[i]);
        SendMessageW(g_dt_kind, CB_SETCURSEL, 0, 0);
    }
    g_dt_list = listview(PG_DROPS, ID_DT_LIST, DT_COLS, 4, 0);
    g_dt_l_edit = label(PG_DROPS, L"Row", TONE_NORMAL);
    g_dt_edit = edit(PG_DROPS, ID_DT_EDIT, 0);
    g_dt_apply = button(PG_DROPS, L"Apply", ID_DT_APPLY);
    g_dt_save = button(PG_DROPS, L"Save these tables", ID_DT_SAVE);
    g_dt_back = button(PG_DROPS, L"Back to saved", ID_DT_BACK);
    g_dt_reset = button(PG_DROPS, L"Reset this table", ID_DT_RESET);
    g_dt_help = button(PG_DROPS, L"Help: writing rows", ID_DT_HELP);
    g_dt_make = button(PG_DROPS, L"Make game data from disc...", ID_DT_MAKE);
    g_dt_msg = label(PG_DROPS, L"", TONE_NOTE);
    SetWindowLongPtrW(g_dt_msg, GWLP_ID, ID_DT_MSG);

    /* the pages for later */
    for (int i = 0; i < N_LATER; i++) {
        const int p = LATER[i].page;
        if (p < 0) continue;
        g_later_title[p] = label(p, srvw_has(LATER[i].feature) ? L"" : L"Not yet", TONE_NORMAL);
        g_later_note[p] = note(p, LATER[i].what, TONE_NOTE);
    }
}

static void layout(void);
static const wchar_t *const DOCKS[4] = { L"at the bottom", L"on the right", L"at the top", L"on the left" };
static void update_dock_button(void) {
    wchar_t b[64];
    swprintf(b, 64, L"Place: %ls  \u25BE", DOCKS[g_set.dock & 3]);
    SetWindowTextW(g_dock, b);
}
static void dock_menu(void) {
    HMENU m = CreatePopupMenu();
    for (int i = 0; i < 4; i++) AppendMenuW(m, MF_STRING | (i == g_set.dock ? MF_CHECKED : 0), 1 + i, DOCKS[i]);
    RECT r;
    GetWindowRect(g_dock, &r);
    const int pick = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, r.left, r.bottom, 0, g_wnd, NULL);
    DestroyMenu(m);
    if (pick >= 1 && pick <= 4 && pick - 1 != g_set.dock) {
        g_set.dock = pick - 1;
        update_dock_button();
        layout();
    }
}
static void settings_to_controls(void) {
    const win_settings *s = &g_set.s;
    const int online = s->online || !srvw_has(SRVW_LAN);
    SendMessageW(online ? g_online : g_lan, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(online ? g_lan : g_online, BM_SETCHECK, BST_UNCHECKED, 0);
    SetWindowTextW(g_name, s->name);
    set_textf(g_port, L"%d", s->game_port);
    set_textf(g_lanport, L"%d", s->discovery_port);
    set_textf(g_maxp, L"%d", s->player_limit);
    SetWindowTextW(g_bind, s->bind_addr);
    set_textf(g_ratelimit, L"%d", s->packet_limit);
    SendMessageW(g_traybox, BM_SETCHECK, g_set.tray ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_autostart, BM_SETCHECK, s->autostart ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_web, BM_SETCHECK, s->web ? BST_CHECKED : BST_UNCHECKED, 0);
    SetWindowTextW(g_webbind, s->web_bind);
    set_textf(g_webport, L"%d", s->web_port);
    update_dock_button();
    SendMessageW(g_look, CB_SETCURSEL, g_set.look, 0);
}
static int num_of(HWND h, int lo, int hi, int *out) {
    wchar_t b[32];
    GetWindowTextW(h, b, 32);
    wchar_t *e;
    const long v = wcstol(b, &e, 10);
    if (!b[0] || *e || v < lo || v > hi) return 0;
    *out = (int)v;
    return 1;
}
/* the controls -> s; 0 and a message if something is wrong */
static int controls_to_settings(win_settings *s, wchar_t *err, size_t cap) {
    *s = g_set.s;
    s->online = !srvw_has(SRVW_LAN) || SendMessageW(g_online, BM_GETCHECK, 0, 0) == BST_CHECKED;
    GetWindowTextW(g_name, s->name, SRVW_NAME_CHARS + 1);
    GetWindowTextW(g_bind, s->bind_addr, 64);
    s->autostart = SendMessageW(g_autostart, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (!num_of(g_port, 1, 65535, &s->game_port)) { wcscpy_s(err, cap, L"The game port must be a number from 1 to 65535."); return 0; }
    if (!num_of(g_lanport, 1, 65535, &s->discovery_port)) { wcscpy_s(err, cap, L"The LAN discovery port must be a number from 1 to 65535."); return 0; }
    if (!s->online && s->game_port == s->discovery_port) { wcscpy_s(err, cap, L"The game port and the LAN discovery port must differ."); return 0; }
    if (!num_of(g_maxp, 1, g_def.player_limit_max, &s->player_limit)) {
        swprintf(err, cap, L"Max players must be a number from 1 to %d.", g_def.player_limit_max);
        return 0;
    }
    if (!num_of(g_ratelimit, 1, 100000, &s->packet_limit)) { wcscpy_s(err, cap, L"The rate limit must be a number from 1 to 100000."); return 0; }
    s->web = SendMessageW(g_web, BM_GETCHECK, 0, 0) == BST_CHECKED;
    GetWindowTextW(g_webbind, s->web_bind, 64);
    if (!s->web_bind[0]) wcscpy_s(s->web_bind, 64, L"127.0.0.1");
    if (!num_of(g_webport, 1, 65535, &s->web_port)) { wcscpy_s(err, cap, L"The web panel's port must be a number from 1 to 65535."); return 0; }
    return 1;
}
static int same_settings(const win_settings *a, const win_settings *b) {
    return a->online == b->online && !wcscmp(a->name, b->name) && a->game_port == b->game_port &&
           a->discovery_port == b->discovery_port && a->player_limit == b->player_limit &&
           !wcscmp(a->bind_addr, b->bind_addr) && a->packet_limit == b->packet_limit &&
           a->web == b->web && !wcscmp(a->web_bind, b->web_bind) && a->web_port == b->web_port;
}

/* ------------------------------------------------------------------------------------------ */
/* layout                                                                                     */

static RECT g_split;           /* the bar between the pages and the console */
static int g_header_h;
static void layout_page(int page, int x, int y, int w, int h);
static int preview_h(int w);

/* the shown page in the page host: a scroll bar when it is taller than the room it has */
static void layout_pages(void) {
    if (!g_pagehost) return;
    RECT wr;
    GetWindowRect(g_pagehost, &wr);
    const int W = wr.right - wr.left, H = wr.bottom - wr.top, sb = GetSystemMetricsForDpi(SM_CXVSCROLL, (UINT)g_dpi);
    g_measure = 1;
    g_maxy = 0;
    layout_page(g_page, 0, 0, W, H);
    int content = g_maxy + S(10);
    const int bar = content > H;
    if (bar) { g_maxy = 0; layout_page(g_page, 0, 0, W - sb, H); content = g_maxy + S(10); }
    g_measure = 0;
    int *sc = &g_pscroll[g_page];
    if (!bar || *sc < 0) *sc = 0;
    if (bar && *sc > content - H) *sc = content - H;
    ShowScrollBar(g_pagehost, SB_VERT, bar);
    if (bar) {
        SCROLLINFO si = { sizeof si, SIF_RANGE | SIF_PAGE | SIF_POS };
        si.nMax = content - 1;
        si.nPage = (UINT)H;
        si.nPos = *sc;
        SetScrollInfo(g_pagehost, SB_VERT, &si, TRUE);
    }
    g_dwp = BeginDeferWindowPos(48);
    layout_page(g_page, 0, -*sc, W - (bar ? sb : 0), H);
    EndDeferWindowPos(g_dwp);
    g_dwp = NULL;
    InvalidateRect(g_pagehost, NULL, TRUE);
}

/* the least height of the pages whose lists fill the rest (below it they scroll) */
static const int PAGE_MIN_H[PG_COUNT] = { 0, 200, 0, 0, 0, 0, 250, 300, 220, 0, 420, 320 };

static void layout_page(int page, int x, int y, int w, int h) {
    if (h < S(PAGE_MIN_H[page])) h = S(PAGE_MIN_H[page]);
    const int m = S(12), x0 = x + m, right = x + w - m, bottom = y + h - S(10);
    const int cw = right - x0;
    flow f = { x0, x0, y + S(10), right };
    switch (page) {
    case PG_SERVER: {
        fl_put(&f, g_l_how, cw, 0); fl_nl(&f, 0);
        place(g_lan, x0 + S(4), f.y, cw - S(4), g_rowh); f.y += g_rowh;
        place(g_online, x0 + S(4), f.y, cw - S(4), g_rowh); f.y += g_rowh + S(10);
        const int lwid = S(170);
        place(g_l_name, x0, f.y, lwid, g_rowh); place(g_name, x0 + lwid, f.y, S(240), g_rowh);
        place(g_n_name, x0 + lwid + S(250), f.y, right - (x0 + lwid + S(250)), g_rowh); f.y += g_rowh + S(6);
        place(g_l_port, x0, f.y, lwid, g_rowh); place(g_port, x0 + lwid, f.y, S(70), g_rowh);
        { int lx = x0 + lwid + S(90), l2 = lw(g_l_lanport);
          place(g_l_lanport, lx, f.y, l2, g_rowh); place(g_lanport, lx + l2 + S(4), f.y, S(70), g_rowh); }
        f.y += g_rowh + S(6);
        place(g_l_maxp, x0, f.y, lwid, g_rowh); place(g_maxp, x0 + lwid, f.y, S(50), g_rowh);
        place(g_n_maxp, x0 + lwid + S(60), f.y, S(200), g_rowh); f.y += g_rowh + S(6);
        place(g_l_bind, x0, f.y, lwid, g_rowh); place(g_bind, x0 + lwid, f.y, S(150), g_rowh);
        place(g_n_bind, x0 + lwid + S(160), f.y, right - (x0 + lwid + S(160)), g_rowh); f.y += g_rowh + S(6);
        place(g_l_rate, x0, f.y, lwid, g_rowh); place(g_ratelimit, x0 + lwid, f.y, S(70), g_rowh);
        place(g_n_rate, x0 + lwid + S(80), f.y, right - (x0 + lwid + S(80)), g_rowh); f.y += g_rowh + S(12);
        place(g_web, x0, f.y, cw, g_rowh); f.y += g_rowh + S(4);
        { const int l2 = lw(g_l_webport), px = x0 + lwid + S(160), nx = px + l2 + S(84);
          place(g_l_webbind, x0, f.y, lwid, g_rowh); place(g_webbind, x0 + lwid, f.y, S(150), g_rowh);
          place(g_l_webport, px, f.y, l2, g_rowh); place(g_webport, px + l2 + S(4), f.y, S(70), g_rowh);
          place(g_n_web, nx, f.y, right - nx, g_rowh); }
        f.y += g_rowh + S(12);
        place(g_traybox, x0, f.y, cw, g_rowh); f.y += g_rowh;
        place(g_autostart, x0, f.y, cw, g_rowh); f.y += g_rowh + S(8);
        place(g_l_look, x0, f.y, lwid, g_rowh); place(g_look, x0 + lwid, f.y, S(200), S(200));
        f.y += g_rowh + S(12);
        { const int bw = lw(g_applyrestart) + S(24), nw = lw(g_n_apply);
          place(g_n_apply, x0, f.y, nw, g_rowh); place(g_applyrestart, x0 + nw + S(8), f.y, bw, g_rowh); }
        f.y += g_rowh + S(14);
        { const int bw = lw(g_opendir) + S(24);
          place(g_l_data, x0, f.y, cw - bw - S(8), g_rowh); place(g_opendir, right - bw, f.y, bw, g_rowh); }
        f.y += g_rowh + S(2);
        place(g_l_addr, x0, f.y, cw, g_rowh); f.y += g_rowh + S(4);
        { const int nh = wrap_h(g_n_net, cw); place(g_n_net, x0, f.y, cw, nh); f.y += nh + S(8); }
        place(g_n_backend, x0, f.y, cw, g_rowh);
        break;
    }
    case PG_PLAYERS: {
        place(g_pl_count, x0, f.y, cw, g_rowh);
        const int by = bottom - g_rowh;
        place(g_players, x0, f.y + g_rowh + S(6), cw, by - S(8) - (f.y + g_rowh + S(6)));
        const int kw = lw(g_kick) + S(30), bw = lw(g_ban) + S(30), mw = S(90);
        place(g_kick, x0, by, kw, g_rowh);
        place(g_ban, x0 + kw + S(8), by, bw, g_rowh);
        place(g_mute, x0 + kw + bw + S(16), by, mw, g_rowh);
        place(g_pl_note, x0 + kw + bw + mw + S(26), by, cw - kw - bw - mw - S(26), g_rowh);
        break;
    }
    case PG_BANS: {
        place(g_bn_count, x0, f.y, cw, g_rowh);
        const int nh = wrap_h(g_bn_note, cw), ny = bottom - nh, by = ny - S(10) - g_rowh;
        place(g_bn_list, x0, f.y + g_rowh + S(6), cw, by - S(8) - (f.y + g_rowh + S(6)));
        const int uw = lw(g_bn_unban) + S(30), aw = lw(g_bn_add) + S(30);
        place(g_bn_unban, x0, by, uw, g_rowh);
        place(g_bn_add, x0 + uw + S(8), by, aw, g_rowh);
        place(g_bn_msg, x0 + uw + aw + S(18), by, cw - uw - aw - S(18), g_rowh);
        place(g_bn_note, x0, ny, cw, nh);
        break;
    }
    case PG_ANNOUNCE: {
        place(g_an_title, x0, f.y, cw, g_rowh); f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_an_note, cw); place(g_an_note, x0, f.y, cw, nh); f.y += nh + S(12); }
        const int lwid = S(80);
        place(g_an_l_text, x0, f.y, lwid, g_rowh); place(g_an_text, x0 + lwid, f.y, cw - lwid, g_rowh); f.y += g_rowh + S(8);
        place(g_an_l_colour, x0, f.y, lwid, g_rowh); place(g_an_colour, x0 + lwid, f.y, S(170), S(300));
        place(g_an_hex, x0 + lwid + S(180), f.y, S(90), g_rowh); f.y += g_rowh + S(14);
        { const int pw = lw(g_an_l_preview);
          place(g_an_l_preview, x0, f.y, pw, g_rowh); place(g_an_count, x0 + pw + S(10), f.y, cw - pw - S(10), g_rowh); }
        f.y += g_rowh + S(2);
        {   /* the preview: as tall as its text wrapped (the game shows one line; the window, all of it) */
            const int ph = preview_h(cw);
            place(g_an_preview, x0, f.y, cw, ph); f.y += ph + S(12);
        }
        { const int sw = lw(g_an_send) + S(50);
          place(g_an_send, x0, f.y, sw, g_rowh); place(g_an_msg, x0 + sw + S(10), f.y, cw - sw - S(10), g_rowh); }
        f.y += g_rowh + S(18);
        { const int l1 = lw(g_an_l_when), dw = lw(g_an_daily) + S(30), bw = lw(g_an_sched) + S(30);
          place(g_an_l_when, x0, f.y, l1, g_rowh); place(g_an_when, x0 + l1 + S(6), f.y, S(220), g_rowh);
          place(g_an_daily, x0 + l1 + S(236), f.y, dw, g_rowh); place(g_an_sched, x0 + l1 + S(244) + dw, f.y, bw, g_rowh); }
        f.y += g_rowh + S(8);
        place(g_an_slist, x0, f.y, cw, S(150)); f.y += S(150) + S(8);
        { const int rw = lw(g_an_unsched) + S(30);
          place(g_an_unsched, x0, f.y, rw, g_rowh); place(g_an_snote, x0 + rw + S(10), f.y, cw - rw - S(10), g_rowh); }
        break;
    }
    case PG_DROPS: {
        { const int mw = lw(g_dt_make) + S(30);
          place(g_dt_title, x0, f.y, cw - mw - S(8), g_rowh); place(g_dt_make, right - mw, f.y, mw, g_rowh); }
        f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_dt_note, cw); place(g_dt_note, x0, f.y, cw, nh); f.y += nh + S(10); }
        place(g_dt_l_table, x0, f.y, S(60), g_rowh); place(g_dt_table, x0 + S(60), f.y, cw - S(60), S(440)); f.y += g_rowh + S(4);
        { const int mh = wrap_h(g_dt_missions, cw - S(60)); place(g_dt_missions, x0 + S(60), f.y, cw - S(60), mh); f.y += mh + S(6); }
        place(g_dt_l_slot, x0, f.y, S(60), g_rowh); place(g_dt_slot, x0 + S(60), f.y, S(360), S(400));
        place(g_dt_kind, x0 + S(430), f.y, S(220), S(200)); f.y += g_rowh + S(8);
        /* the row being edited and its buttons above the list, so they are in view without scrolling */
        place(g_dt_l_edit, x0, f.y, S(60), g_rowh); place(g_dt_edit, x0 + S(60), f.y, cw - S(60), g_rowh); f.y += g_rowh + S(8);
        { const int aw = lw(g_dt_apply) + S(40), sw = lw(g_dt_save) + S(30), bw = lw(g_dt_back) + S(30), rw = lw(g_dt_reset) + S(30);
          place(g_dt_apply, x0, f.y, aw, g_rowh); place(g_dt_save, x0 + aw + S(8), f.y, sw, g_rowh);
          place(g_dt_back, x0 + aw + sw + S(16), f.y, bw, g_rowh); place(g_dt_reset, x0 + aw + sw + bw + S(24), f.y, rw, g_rowh);
          place(g_dt_help, x0 + aw + sw + bw + rw + S(48), f.y, lw(g_dt_help) + S(30), g_rowh); }
        f.y += g_rowh + S(4);
        place(g_dt_msg, x0, f.y, cw, g_rowh); f.y += g_rowh + S(6);
        place(g_dt_list, x0, f.y, cw, S(300)); f.y += S(300);
        break;
    }
    case PG_ITEMS: {
        place(g_it_title, x0, f.y, cw, g_rowh); f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_it_note, cw); place(g_it_note, x0, f.y, cw, nh); f.y += nh + S(12); }
        const int lwid = S(110);
        place(g_it_l_player, x0, f.y, lwid, g_rowh); place(g_it_player, x0 + lwid, f.y, S(360), S(300)); f.y += g_rowh + S(8);
        place(g_it_l_code, x0, f.y, lwid, g_rowh); place(g_it_code, x0 + lwid, f.y, S(140), g_rowh);
        { const int dw = lw(g_it_drop) + S(40);
          place(g_it_drop, x0 + lwid + S(150), f.y, dw, g_rowh);
          place(g_it_msg, x0 + lwid + S(160) + dw, f.y, cw - lwid - S(160) - dw, g_rowh); }
        f.y += g_rowh + S(10);
        place(g_it_last, x0, f.y, cw, g_rowh); f.y += g_rowh + S(14);
        place(g_it_l_filter, x0, f.y, lwid, g_rowh); place(g_it_filter, x0 + lwid, f.y, S(260), g_rowh);
        place(g_it_count, x0 + lwid + S(272), f.y, cw - lwid - S(272), g_rowh); f.y += g_rowh + S(6);
        place(g_it_list, x0, f.y, cw, S(360));
        break;
    }
    case PG_RATES: {
        place(g_rt_title, x0, f.y, cw, g_rowh); f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_rt_note, cw); place(g_rt_note, x0, f.y, cw, nh); f.y += nh + S(12); }
        const int lwid = S(230), ew = S(80);
        for (int i = 0; i < SRVW_RATE_COUNT; i++) {
            place(g_rt_l[i], x0, f.y, lwid, g_rowh);
            place(g_rt_e[i], x0 + lwid, f.y, ew, g_rowh);
            place(g_rt_saved[i], x0 + lwid + ew + S(12), f.y, cw - lwid - ew - S(12), g_rowh);
            f.y += g_rowh + S(6);
        }
        f.y += S(8);
        { const int aw = lw(g_rt_apply) + S(40), sw = lw(g_rt_save) + S(30), bw = lw(g_rt_back) + S(30);
          place(g_rt_apply, x0, f.y, aw, g_rowh); place(g_rt_save, x0 + aw + S(8), f.y, sw, g_rowh);
          place(g_rt_back, x0 + aw + sw + S(16), f.y, bw, g_rowh);
          place(g_rt_msg, x0 + aw + sw + bw + S(28), f.y, cw - aw - sw - bw - S(28), g_rowh); }
        f.y += g_rowh + S(8);
        place(g_rt_state, x0, f.y, cw, g_rowh);
        break;
    }
    case PG_PROTECT: {
        place(g_pr_title, x0, f.y, cw, g_rowh); f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_pr_note, cw); place(g_pr_note, x0, f.y, cw, nh); f.y += nh + S(12); }
        const int lwid = S(430), ew = S(90);
        for (int i = 0; i < SRVW_PROT_COUNT; i++) {
            if (i == SRVW_PROT_LOOPBACK) {
                place(g_pr_e[i], x0, f.y, lwid + ew, g_rowh);
                place(g_pr_saved[i], x0 + lwid + ew + S(12), f.y, cw - lwid - ew - S(12), g_rowh);
                f.y += g_rowh + S(6);
                continue;
            }
            place(g_pr_l[i], x0, f.y, lwid, g_rowh);
            place(g_pr_e[i], x0 + lwid, f.y, ew, g_rowh);
            place(g_pr_saved[i], x0 + lwid + ew + S(12), f.y, cw - lwid - ew - S(12), g_rowh);
            f.y += g_rowh + S(6);
        }
        f.y += S(8);
        { const int aw = lw(g_pr_apply) + S(40), sw = lw(g_pr_save) + S(30), bw = lw(g_pr_back) + S(30);
          place(g_pr_apply, x0, f.y, aw, g_rowh); place(g_pr_save, x0 + aw + S(8), f.y, sw, g_rowh);
          place(g_pr_back, x0 + aw + sw + S(16), f.y, bw, g_rowh);
          place(g_pr_msg, x0 + aw + sw + bw + S(28), f.y, cw - aw - sw - bw - S(28), g_rowh); }
        f.y += g_rowh + S(8);
        place(g_pr_state, x0, f.y, cw, g_rowh); f.y += g_rowh + S(12);
        for (int i = 0; i < 5; i++) { place(g_pr_counts[i], x0, f.y, cw, g_rowh); f.y += g_rowh + S(2); }
        break;
    }
    case PG_ACCOUNTS: {
        place(g_ac_title, x0, f.y, cw, g_rowh); f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_ac_note, cw); place(g_ac_note, x0, f.y, cw, nh); f.y += nh + S(10); }
        const int lwid = S(330), ew = S(80);
        place(g_ac_l_mode, x0, f.y, S(80), g_rowh);
        place(g_ac_mode, x0 + S(84), f.y, S(190), S(200));
        place(g_ac_signups, x0 + S(290), f.y, cw - S(290), g_rowh);
        f.y += g_rowh + S(8);
        for (int i = 0; i < 4; i++) {
            const int cx = x0 + (i % 2) * (lwid + ew + S(24)), cy = f.y + (i / 2) * (g_rowh + S(6));
            place(g_ac_l[i], cx, cy, lwid, g_rowh);
            place(g_ac_e[i], cx + lwid, cy, ew, g_rowh);
        }
        f.y += 2 * (g_rowh + S(6)) + S(2);
        { const int aw = lw(g_ac_apply) + S(30);
          place(g_ac_apply, x0, f.y, aw, g_rowh);
          place(g_ac_smsg, x0 + aw + S(10), f.y, cw - aw - S(10), g_rowh); }
        f.y += g_rowh + S(4);
        place(g_ac_state, x0, f.y, cw, g_rowh); f.y += g_rowh + S(12);
        const int l1 = lw(g_ac_l_search);
        place(g_ac_l_search, x0, f.y, l1, g_rowh);
        place(g_ac_search, x0 + l1 + S(4), f.y, S(220), g_rowh);
        place(g_ac_count, x0 + l1 + S(236), f.y, cw - l1 - S(236), g_rowh);
        const int ly = f.y + g_rowh + S(6), by = bottom - g_rowh;
        place(g_ac_list, x0, ly, cw, by - S(8) - ly);
        int bx = x0;
        HWND bs[5] = { g_ac_add, g_ac_password, g_ac_role, g_ac_ban, g_ac_remove };
        for (int i = 0; i < 5; i++) { const int w = lw(bs[i]) + S(26); place(bs[i], bx, by, w, g_rowh); bx += w + S(6); }
        place(g_ac_msg, bx + S(6), by, right - bx - S(6), g_rowh);
        break;
    }
    case PG_PLUGINS: {
        place(g_pg_title, x0, f.y, cw, g_rowh); f.y += g_rowh + S(2);
        { const int nh = wrap_h(g_pg_note, cw); place(g_pg_note, x0, f.y, cw, nh); f.y += nh + S(10); }
        { const int l1 = lw(g_pg_l_mode), aw = lw(g_pg_apply) + S(30);
          place(g_pg_l_mode, x0, f.y, l1, g_rowh); place(g_pg_mode, x0 + l1 + S(8), f.y, S(220), S(200));
          place(g_pg_apply, x0 + l1 + S(236), f.y, aw, g_rowh); }
        f.y += g_rowh + S(10);
        const int by = bottom - g_rowh, ey = by - S(8) - g_rowh;
        place(g_pg_list, x0, f.y, cw, ey - S(10) - f.y);
        { const int l1 = lw(g_pg_l_hash);
          place(g_pg_l_hash, x0, ey, l1, g_rowh); place(g_pg_hash, x0 + l1 + S(8), ey, cw - l1 - S(8), g_rowh); }
        { const int aw = lw(g_pg_allow) + S(30), rw = lw(g_pg_remove) + S(30), fw = lw(g_pg_refresh) + S(30);
          place(g_pg_allow, x0, by, aw, g_rowh); place(g_pg_remove, x0 + aw + S(8), by, rw, g_rowh);
          place(g_pg_refresh, x0 + aw + rw + S(16), by, fw, g_rowh);
          place(g_pg_msg, x0 + aw + rw + fw + S(26), by, cw - aw - rw - fw - S(26), g_rowh); }
        break;
    }
    case PG_AUDIT: {
        const int l1 = lw(g_au_l_filter), rw = lw(g_au_refresh) + S(30);
        place(g_au_l_filter, x0, f.y, l1, g_rowh);
        place(g_au_filter, x0 + l1 + S(4), f.y, S(280), g_rowh);
        place(g_au_count, x0 + l1 + S(296), f.y, cw - l1 - S(296) - rw - S(8), g_rowh);
        place(g_au_refresh, right - rw, f.y, rw, g_rowh);
        const int ly = f.y + g_rowh + S(8);
        place(g_au_list, x0, ly, cw, bottom - ly);
        break;
    }
    case PG_TEXTS: {
        const int nh = wrap_h(g_tx_note, cw);
        place(g_tx_note, x0, f.y, cw, nh); f.y += nh + S(10);
        const int two = cw >= S(720), colw = two ? (cw - S(16)) / 2 : cw;
        const int avail = bottom - f.y - g_rowh - S(12), each = two ? avail : (avail - S(12)) / 2;
        const int sw = lw(g_tx_scr_open) + S(36);
        place(g_tx_scr_open, x0, bottom - g_rowh, sw, g_rowh);
        place(g_tx_scr_note, x0 + sw + S(10), bottom - g_rowh, cw - sw - S(10), g_rowh);
        for (int i = 0; i < 2; i++) {
            const int cx = two ? x0 + i * (colw + S(16)) : x0, cy = two ? f.y : f.y + i * (each + S(12));
            place(g_tx_title[i], cx, cy, colw, g_rowh);
            const int eh = each - g_rowh * 2 - S(10);
            place(g_tx_edit[i], cx, cy + g_rowh, colw, eh);
            const int by = cy + g_rowh + eh + S(8), b1 = lw(g_tx_save[i]) + S(36), b2 = lw(g_tx_revert[i]) + S(30);
            place(g_tx_save[i], cx, by, b1, g_rowh);
            place(g_tx_revert[i], cx + b1 + S(8), by, b2, g_rowh);
            const int rx = cx + b1 + b2 + S(20);
            place(g_tx_bytes[i], rx, by, S(140), g_rowh);
            place(g_tx_msg[i], rx + S(146), by, cx + colw - (rx + S(146)), g_rowh);
        }
        break;
    }
    default:                                            /* a page for later */
        if (g_later_title[page]) {
            place(g_later_title[page], x0, f.y, cw, g_rowh); f.y += g_rowh + S(4);
            place(g_later_note[page], x0, f.y, cw, wrap_h(g_later_note[page], cw));
        }
        break;
    }
}

static void layout(void) {
    RECT cr;
    GetClientRect(g_wnd, &cr);
    const int W = cr.right, H = cr.bottom, m = S(10);
    g_dwp = BeginDeferWindowPos(g_nctl + 4);

    /* header: the state, the details, Start/Stop and Restart */
    const int bigh = g_texth * 4 / 3 + S(4);
    g_header_h = S(8) + bigh + g_rowh - S(6) + S(8);
    const int bw = S(100);
    place(g_restart_btn, W - m - bw, S(8) + (g_header_h - S(16) - g_rowh - S(4)) / 2, bw, g_rowh + S(4));
    place(g_startstop, W - m - 2 * bw - S(8), S(8) + (g_header_h - S(16) - g_rowh - S(4)) / 2, bw, g_rowh + S(4));
    place(g_status, m + S(2), S(8), W - 2 * bw - 3 * m - S(10), bigh);
    place(g_detail, m + S(2), S(8) + bigh, W - 2 * bw - 3 * m - S(10), g_rowh - S(6));

    /* the pages and the console */
    RECT r = { 0, g_header_h, W, H };
    const int gap = S(6);
    RECT P = r, K = r;
    const int minp = S(320), mink = S(110);
    if (g_set.dock == 0 || g_set.dock == 2) {
        int kh = S(g_set.split_v);
        if (kh > (r.bottom - r.top) - minp - gap) kh = (r.bottom - r.top) - minp - gap;
        if (kh < mink) kh = mink;
        if (g_set.dock == 0) { K.top = r.bottom - kh; P.bottom = K.top - gap; }
        else { K.bottom = r.top + kh; P.top = K.bottom + gap; }
        g_split = (RECT){ 0, g_set.dock == 0 ? P.bottom : K.bottom, W, g_set.dock == 0 ? K.top : P.top };
    } else {
        int kw = S(g_set.split_h);
        if (kw > W - S(520) - gap) kw = W - S(520) - gap;
        if (kw < S(220)) kw = S(220);
        if (g_set.dock == 1) { K.left = r.right - kw; P.right = K.left - gap; }
        else { K.right = r.left + kw; P.left = K.right + gap; }
        g_split = (RECT){ g_set.dock == 1 ? P.right : K.right, r.top, g_set.dock == 1 ? K.left : P.left, r.bottom };
    }

    /* the tab strip, then the page under it */
    const int tab_h = tabs_layout(P.right - P.left - 2 * m);
    place(g_tab, P.left + m, P.top + S(4), P.right - P.left - 2 * m, tab_h);
    InvalidateRect(g_tab, NULL, FALSE);
    const int py = P.top + S(4) + tab_h + S(2);
    place(g_pagehost, P.left, py, P.right - P.left, P.bottom - py);

    /* the console */
    {
        const int kx = K.left + m, kr = K.right - m, ky = K.top + S(4);
        const int l1 = lw(g_con_label), cbw = text_w(L"Place: at the bottom  \u25BE", g_font) + S(24), clw = lw(g_clear) + S(24);
        place(g_con_label, kx, ky, l1, g_rowh);
        place(g_dock, kx + l1 + S(10), ky, cbw, g_rowh);
        place(g_clear, kr - clw, ky, clw, g_rowh);
        const int rb = lw(g_run_btn) + S(36), cy = K.bottom - S(8) - g_rowh;
        place(g_log, kx, ky + g_rowh + S(4), kr - kx, cy - S(6) - (ky + g_rowh + S(4)));
        place(g_cmd, kx, cy, kr - kx - rb - S(6), g_rowh);
        place(g_run_btn, kr - rb, cy, rb, g_rowh);
    }
    EndDeferWindowPos(g_dwp);
    g_dwp = NULL;
    layout_pages();
    InvalidateRect(g_wnd, NULL, TRUE);
}

static void show_page(int p) {
    if (p < 0 || p >= PG_COUNT) p = PG_SERVER;
    g_page = p;
    InvalidateRect(g_tab, NULL, FALSE);
    for (int i = 0; i < g_nctl; i++) if (g_ctl[i].page >= 0) ShowWindow(g_ctl[i].h, g_ctl[i].page == p ? SW_SHOW : SW_HIDE);
    layout_pages();
}
static void update_settings_note(void);
static void page_shown(int p);
/* a page picked (a tab, Ctrl+Tab, WM_APP_PAGE): show it */
static void select_page(int p) {
    show_page(p);
    page_shown(p);
    update_settings_note();
}
/* light or dark, as picked (or as Windows' apps are) */
static void apply_theme(void) {
    g_dark = g_set.look == LOOK_DARK || (g_set.look == LOOK_WINDOWS && windows_apps_dark());
    set_colours();
    menu_look();
    dark_title(g_wnd);
    for (int i = 0; i < g_nctl; i++) theme_control(g_ctl[i].h);
    SetWindowTheme(g_pagehost, g_dark ? L"DarkMode_Explorer" : NULL, NULL);
    RedrawWindow(g_wnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}

/* ------------------------------------------------------------------------------------------ */
/* state shown                                                                                */

static int g_have;                       /* g_st and g_pl are the server's (else stopped) */
static srvw_status_t g_st;
static srvw_player_t g_pl[256];
static int g_npl;

static void dur(uint64_t s, wchar_t *o, size_t cap) {
    const uint64_t d = s / 86400, h = s / 3600 % 24, mi = s / 60 % 60;
    if (d) swprintf(o, cap, L"%llud %lluh", d, h);
    else if (h) swprintf(o, cap, L"%lluh %02llum", h, mi);
    else if (mi) swprintf(o, cap, L"%llum %02llus", mi, s % 60);
    else swprintf(o, cap, L"%llus", s);
}
/* ---- the notification area (Server page, "Minimize to the system tray"): the window is minimized
 * and hidden while its icon is there; being restored, by anything, takes the icon away (WM_SIZE) ---- */

static int g_tray_on;                   /* the icon is there and the window hidden */
static UINT g_msg_taskbar;              /* "TaskbarCreated": Explorer (re)started */
static wchar_t g_tray_tip[128];

static int tray_icon(DWORD what) {
    NOTIFYICONDATAW n = { sizeof n };
    n.hWnd = g_wnd;
    n.uID = 1;
    n.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    n.uCallbackMessage = WM_APP_TRAY;
    n.hIcon = (HICON)GetClassLongPtrW(g_wnd, GCLP_HICONSM);
    GetWindowTextW(g_wnd, g_tray_tip, 128);   /* the title: the name, running or not, the players */
    wcscpy_s(n.szTip, 128, g_tray_tip);
    return Shell_NotifyIconW(what, &n) != 0;
}
/* NIM_ADD also fails when Explorer has the icon already (it was only slow to answer): then it can be changed */
static int tray_add(void) { return tray_icon(NIM_ADD) || tray_icon(NIM_MODIFY); }
static void tray_hide(void) {           /* no icon: it stays minimized in the taskbar */
    if (g_tray_on || !g_set.tray || !IsIconic(g_wnd) || !IsWindowEnabled(g_wnd) || !tray_add()) return;
    g_tray_on = 1;
    ShowWindow(g_wnd, SW_HIDE);
}
static void tray_remove(void) {
    if (!g_tray_on) return;
    g_tray_on = 0;
    tray_icon(NIM_DELETE);
}
static HWND g_ask;                      /* the question that is open (below) */
static void ask_front(void);
static void tray_open(void) {
    if (g_ask) { ask_front(); return; } /* it wants its answer first */
    ShowWindow(g_wnd, SW_RESTORE);      /* maximized if it was */
    SetForegroundWindow(g_wnd);
}
static void tray_explorer_started(void) {
    if (g_tray_on && !tray_add()) { g_tray_on = 0; ShowWindow(g_wnd, SW_SHOWMINNOACTIVE); }
}
static void tray_menu(void) {
    if (g_ask) { ask_front(); return; }
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, L"Open");
    AppendMenuW(m, MF_STRING, 2, L"Close");
    SetMenuDefaultItem(m, 1, FALSE);
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(g_wnd);         /* else a click elsewhere does not close the menu */
    const int pick = (int)TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, p.x, p.y, 0, g_wnd, NULL);
    DestroyMenu(m);
    if (pick == 1) tray_open();
    else if (pick == 2) PostMessageW(g_wnd, WM_CLOSE, 0, 0);   /* as the X */
}

static void update_header(void) {
    const wchar_t *st = L"Stopped";
    int tone = TONE_NORMAL;
    switch (g_state) {
    case ST_STARTING: st = L"Starting..."; break;
    case ST_RUNNING: st = L"Running"; tone = TONE_GOOD; break;
    case ST_STOPPING: st = g_restart ? L"Restarting..." : L"Stopping..."; break;
    case ST_FAILED: st = L"Could not start"; tone = TONE_BAD; break;
    }
    set_textf(g_status, L"%ls", st);
    if ((int)GetWindowLongPtrW(g_status, GWLP_USERDATA) != tone) set_tone(g_status, tone);
    if (g_state == ST_RUNNING && g_have) {
        wchar_t up[32], perf[200] = L"";
        dur(g_st.up_seconds, up, 32);
        if (g_st.tick_rate > 0 || g_st.cpu_percent > 0 || g_st.memory_mb > 0)
            if (g_st.tick_rate > 0) swprintf(perf, 120, L"   |   %.0f ticks/s, CPU %.1f %%, %.1f MB", g_st.tick_rate, g_st.cpu_percent, g_st.memory_mb);
            else swprintf(perf, 120, L"   |   CPU %.1f %%, %.1f MB", g_st.cpu_percent, g_st.memory_mb);
        /* protection: shown once anything was blocked (docs/server-admin.md "Protection") */
        if (g_st.refused_limit || g_st.limited || g_st.flood_kicks || g_st.chat_dropped) {
            const size_t at = wcslen(perf);
            swprintf(perf + at, 200 - at, L"   |   blocked: %llu conn., %llu msgs, %llu kicked", (unsigned long long)g_st.refused_limit,
                     (unsigned long long)(g_st.limited + g_st.chat_dropped), (unsigned long long)g_st.flood_kicks);
        }
        wchar_t *name = u8to16(g_st.name);
        set_textf(g_detail, L"%ls   |   \"%ls\"   |   %d of %d players   |   up %ls%ls",
                  g_st.online ? L"Online" : L"LAN party", name ? name : L"", g_st.players, g_st.player_limit, up, perf);
        free(name);
    } else if (g_state == ST_FAILED) set_textf(g_detail, L"The console below says why (another server on the same port?). Check the settings, then press Start.");
    else if (g_state == ST_STOPPED) set_textf(g_detail, L"Press Start to run the server. Internet Multi Mode needs it; Story Mode and Multi Mode do not.");
    else set_textf(g_detail, L"");
    SetWindowTextW(g_startstop, g_state == ST_RUNNING || g_state == ST_STARTING ? L"Stop" : L"Start");
    EnableWindow(g_startstop, g_state != ST_STOPPING);
    EnableWindow(g_restart_btn, g_state == ST_RUNNING);
    wchar_t title[160];
    if (g_state == ST_RUNNING && g_have) swprintf(title, 160, APP_NAME L" - running, %d player%ls", g_st.players, g_st.players == 1 ? L"" : L"s");
    else swprintf(title, 160, APP_NAME L" - %ls", g_state == ST_FAILED ? L"could not start" : L"stopped");
    set_textf(g_wnd, L"%ls", title);
    if (g_tray_on && wcscmp(title, g_tray_tip)) tray_icon(NIM_MODIFY);
}
/* the web panel's line on the Server page: its address while the server runs with it */
static void update_web_note(void) {
    const int want = SendMessageW(g_web, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (g_state == ST_RUNNING && g_have && g_st.web_url[0]) {
        wchar_t u[100];
        MultiByteToWideChar(CP_UTF8, 0, g_st.web_url, -1, u, 100);
        set_textf(g_n_web, L"on: open %ls in a browser", u);
        set_tone(g_n_web, TONE_GOOD);
    } else if (g_state == ST_RUNNING && g_have && g_run.web) {
        set_textf(g_n_web, L"could not listen (the log says why)");
        set_tone(g_n_web, TONE_BAD);
    } else {
        set_textf(g_n_web, want ? L"this PC only unless you give a LAN address" : L"off");
        set_tone(g_n_web, TONE_NOTE);
    }
}
static void update_settings_note(void) {
    win_settings s;
    wchar_t err[200];
    const int ok = controls_to_settings(&s, err, 200);
    const int changed = g_state == ST_RUNNING && (!ok || !same_settings(&s, &g_run));
    if (!ok) { set_textf(g_n_apply, L"%ls", err); set_tone(g_n_apply, TONE_BAD); }
    else if (changed) { set_textf(g_n_apply, L"Changed: the server uses these after a restart."); set_tone(g_n_apply, TONE_WARN); }
    else { set_textf(g_n_apply, L"These settings are used when the server starts."); set_tone(g_n_apply, TONE_NOTE); }
    update_web_note();
    EnableWindow(g_webbind, SendMessageW(g_web, BM_GETCHECK, 0, 0) == BST_CHECKED);
    EnableWindow(g_webport, SendMessageW(g_web, BM_GETCHECK, 0, 0) == BST_CHECKED);
    const int show_ar = g_page == PG_SERVER && changed && ok;
    if (!IsWindowVisible(g_applyrestart) != !show_ar) ShowWindow(g_applyrestart, show_ar ? SW_SHOW : SW_HIDE);
    EnableWindow(g_ratelimit, srvw_has(SRVW_PACKET_LIMIT) && SendMessageW(g_online, BM_GETCHECK, 0, 0) == BST_CHECKED);
    EnableWindow(g_lanport, srvw_has(SRVW_LAN) && SendMessageW(g_online, BM_GETCHECK, 0, 0) != BST_CHECKED);
    EnableWindow(g_lan, srvw_has(SRVW_LAN));
    if (g_page == PG_SERVER) layout_pages();
}

static uint64_t selected_session(HWND lv) {
    const int i = ListView_GetNextItem(lv, -1, LVNI_SELECTED);
    if (i < 0) return 0;
    LVITEMW it = { LVIF_PARAM };
    it.iItem = i;
    ListView_GetItem(lv, &it);
    return (uint64_t)it.lParam;
}
/* the selected player is muted (the last player list) */
static int selected_muted(void) {
    const uint64_t s = selected_session(g_players);
    for (int i = 0; i < (g_have ? g_npl : 0); i++) if (g_pl[i].session == s) return g_pl[i].muted;
    return 0;
}
static void enable_player_buttons(void) {
    const int sel = g_state == ST_RUNNING && ListView_GetNextItem(g_players, -1, LVNI_SELECTED) >= 0;
    EnableWindow(g_kick, srvw_has(SRVW_KICK) && sel);
    EnableWindow(g_ban, srvw_has(SRVW_BANS) && sel);
    EnableWindow(g_mute, srvw_has(SRVW_BANS) && sel);
    SetWindowTextW(g_mute, sel && selected_muted() ? L"Unmute" : L"Mute...");
}
static void lv_set(HWND lv, int row, int c, const wchar_t *t) { ListView_SetItemText(lv, row, c, (LPWSTR)t); }
static void lv_set8(HWND lv, int row, int c, const char *t) { wchar_t *w = u8to16(t); lv_set(lv, row, c, w ? w : L""); free(w); }

static void update_players(void) {
    const int n = g_have ? g_npl : 0;
    const uint64_t keep = selected_session(g_players);
    SendMessageW(g_players, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_players);
    for (int i = 0; i < n; i++) {
        const srvw_player_t *p = &g_pl[i];
        wchar_t b[64];
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i;
        swprintf(b, 64, L"%llu", (unsigned long long)p->session);
        it.pszText = b;
        it.lParam = (LPARAM)p->session;
        const int row = ListView_InsertItem(g_players, &it);
        lv_set8(g_players, row, 1, p->name);
        lv_set8(g_players, row, 2, p->addr);
        lv_set8(g_players, row, 3, p->local_addr[0] ? p->local_addr : "-");
        if (p->ping >= 0) swprintf(b, 64, L"%d ms", p->ping); else wcscpy_s(b, 64, L"-");
        lv_set(g_players, row, 4, b);
        dur(p->connected_seconds, b, 64);
        lv_set(g_players, row, 5, b);
        lv_set8(g_players, row, 6, p->where);
        {
            char acc[48];
            if (p->account[0]) snprintf(acc, sizeof acc, "%s%s", p->account, p->role == SRVW_ROLE_ADMIN ? " (admin)" : p->role == SRVW_ROLE_MODERATOR ? " (moderator)" : "");
            else snprintf(acc, sizeof acc, "guest");
            if (p->muted) strncat(acc, " (muted)", sizeof acc - strlen(acc) - 1);
            lv_set8(g_players, row, 7, acc);
        }
        if (p->session == keep) ListView_SetItemState(g_players, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(g_players, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_players, NULL, TRUE);
    if (g_state != ST_RUNNING) set_textf(g_pl_count, L"The server is not running.");
    else if (!n) set_textf(g_pl_count, L"No one is connected (up to %d players).", g_have ? g_st.player_limit : g_run.player_limit);
    else set_textf(g_pl_count, L"%d of %d players online", n, g_st.player_limit);
    enable_player_buttons();
}

/* ---- Bans, Announce, Audit log ---- */

static srvw_ban_t g_bans[SRVW_BANS_MAX];
static int g_nbans = -1;                 /* -1: not known (the server is not running) */
static srvw_audit_t g_audit[SRVW_AUDIT_MAX];
static int g_naudit = -1;
static uint32_t g_admin_seen;            /* srvw_admin_changes() when they were last read */
static int g_admin_known, g_audit_stale = 1;

static uint64_t now_ms(void) {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const uint64_t t = (uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime;
    return (t - 116444736000000000ull) / 10000;
}
/* local time, "2026-12-18 14:05" (secs: ":09" too) */
static void when_text(uint64_t ms, int secs, wchar_t *o, size_t cap) {
    const uint64_t t = ms * 10000 + 116444736000000000ull;
    FILETIME ft = { (DWORD)t, (DWORD)(t >> 32) };
    SYSTEMTIME u, l;
    if (!FileTimeToSystemTime(&ft, &u) || !SystemTimeToTzSpecificLocalTime(NULL, &u, &l)) { wcscpy_s(o, cap, L"?"); return; }
    if (secs) swprintf(o, cap, L"%04u-%02u-%02u %02u:%02u:%02u", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute, l.wSecond);
    else swprintf(o, cap, L"%04u-%02u-%02u %02u:%02u", l.wYear, l.wMonth, l.wDay, l.wHour, l.wMinute);
}
static void ban_ends(const srvw_ban_t *b, wchar_t *o, size_t cap) {
    if (!b->expires_ms) { wcscpy_s(o, cap, L"permanent"); return; }
    wchar_t when[40], left[32];
    when_text(b->expires_ms, 0, when, 40);
    const uint64_t now = now_ms();
    dur(b->expires_ms > now ? (b->expires_ms - now + 999) / 1000 : 0, left, 32);
    swprintf(o, cap, L"%ls (in %ls)", when, left);
}
static void enable_ban_buttons(void) {
    const int run = g_state == ST_RUNNING && g_nbans >= 0;
    EnableWindow(g_bn_unban, run && ListView_GetNextItem(g_bn_list, -1, LVNI_SELECTED) >= 0);
    EnableWindow(g_bn_add, run);
}
/* the bans list: made again (rebuild), or only its "Ends" column brought up to date */
static void show_bans(int rebuild) {
    const int n = g_nbans > 0 ? g_nbans : 0;
    wchar_t b[200];
    if (!rebuild && ListView_GetItemCount(g_bn_list) == n) {
        for (int i = 0; i < n; i++) { ban_ends(&g_bans[i], b, 200); lv_set(g_bn_list, i, 4, b); }
        return;
    }
    const uint64_t keep = selected_session(g_bn_list);
    SendMessageW(g_bn_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_bn_list);
    for (int i = 0; i < n; i++) {
        const srvw_ban_t *x = &g_bans[i];
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i;
        swprintf(b, 200, L"%u", x->id);
        it.pszText = b;
        it.lParam = (LPARAM)x->id;
        const int row = ListView_InsertItem(g_bn_list, &it);
        lv_set(g_bn_list, row, 1, x->kind == SRVW_BAN_DEVICE ? L"Device" : x->kind == SRVW_BAN_ACCOUNT ? L"Account" : strchr(x->target, '/') ? L"Network" : L"IP");
        lv_set8(g_bn_list, row, 2, x->target);
        lv_set8(g_bn_list, row, 3, x->name[0] ? x->name : "-");
        ban_ends(x, b, 200);
        lv_set(g_bn_list, row, 4, b);
        lv_set8(g_bn_list, row, 5, x->reason[0] ? x->reason : "-");
        lv_set8(g_bn_list, row, 6, x->by);
        when_text(x->created_ms, 0, b, 200);
        lv_set(g_bn_list, row, 7, b);
        if (x->id == keep) ListView_SetItemState(g_bn_list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    }
    SendMessageW(g_bn_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_bn_list, NULL, TRUE);
    if (g_nbans < 0) set_textf(g_bn_count, L"The server is not running: start it to see and change the bans.");
    else if (!n) set_textf(g_bn_count, L"No bans: everyone may connect.");
    else set_textf(g_bn_count, L"%d ban%ls in force", n, n == 1 ? L"" : L"s");
    enable_ban_buttons();
}
static void show_audit(void) {
    const int n = g_naudit > 0 ? g_naudit : 0;
    SendMessageW(g_au_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_au_list);
    for (int i = 0; i < n; i++) {
        const srvw_audit_t *e = &g_audit[i];
        wchar_t b[40];
        when_text(e->ms, 1, b, 40);
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i;
        it.pszText = b;
        it.lParam = i;
        const int row = ListView_InsertItem(g_au_list, &it);
        lv_set8(g_au_list, row, 1, e->by);
        lv_set8(g_au_list, row, 2, e->action);
        lv_set(g_au_list, row, 3, e->ok ? L"done" : L"failed");
        lv_set8(g_au_list, row, 4, e->target);
        lv_set8(g_au_list, row, 5, e->detail);
    }
    SendMessageW(g_au_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_au_list, NULL, TRUE);
    const int filtered = GetWindowTextLengthW(g_au_filter) > 0;
    if (g_naudit < 0) set_textf(g_au_count, L"The server is not running: start it to read the audit log.");
    else if (!n) set_textf(g_au_count, filtered ? L"Nothing matches." : L"No admin operations yet.");
    else if (n >= SRVW_AUDIT_MAX) set_textf(g_au_count, L"The latest %d entries, newest first", n);
    else set_textf(g_au_count, L"%d entr%ls, newest first", n, n == 1 ? L"y" : L"ies");
    EnableWindow(g_au_refresh, g_state == ST_RUNNING);
}
static void fetch_audit(void) {
    g_audit_stale = 0;
    if (g_state != ST_RUNNING) g_naudit = -1;
    else {
        char *f = get_text8(g_au_filter);
        g_naudit = srvw_audit(f ? f : "", g_audit, SRVW_AUDIT_MAX);
        free(f);
    }
    show_audit();
}
/* ---- Rates: the boxes show the live rates (refilled when they change, unless typed in); beside
 * each, the saved one ---- */
static void rate_text(double v, wchar_t *out, size_t cap) {
    _snwprintf_s(out, cap, _TRUNCATE, L"%.3f", v);
    wchar_t *e = out + wcslen(out);
    while (e > out && e[-1] == L'0') *--e = 0;
    if (e > out && e[-1] == L'.') *--e = 0;
}
static void msg_to(HWND h, int tone, const char *text);
static void show_rates(int refill) {
    srvw_rates_t live, saved;
    const int run = g_state == ST_RUNNING && srvw_rates(&live, &saved) == 0;
    for (int i = 0; i < SRVW_RATE_COUNT; i++) {
        EnableWindow(g_rt_e[i], run);
        wchar_t v[32];
        if (run && (refill || !g_rt_dirty)) {
            rate_text(live.v[i], v, 32);
            g_rt_filling = 1;
            SetWindowTextW(g_rt_e[i], v);
            g_rt_filling = 0;
        }
        if (run) { rate_text(saved.v[i], v, 32); set_textf(g_rt_saved[i], L"saved: %ls", v); }
        else { SetWindowTextW(g_rt_e[i], L""); SetWindowTextW(g_rt_saved[i], L""); }
    }
    if (refill || !run) g_rt_dirty = 0;
    EnableWindow(g_rt_apply, run);
    EnableWindow(g_rt_save, run);
    EnableWindow(g_rt_back, run);
    int same = run;
    for (int i = 0; run && i < SRVW_RATE_COUNT; i++) same &= live.v[i] == saved.v[i];
    SetWindowTextW(g_rt_state, !run ? L"The server is not running: it starts with the saved rates (rates.txt in its data folder)."
                               : same ? L"The live rates are the saved ones."
                                      : L"The live rates are not saved: the server's next start uses the saved ones.");
}
/* the boxes as rates: 0, or -1 (the message says which box) */
static int read_rates(srvw_rates_t *r) {
    for (int i = 0; i < SRVW_RATE_COUNT; i++) {
        char *t = get_text8(g_rt_e[i]);
        const int ok = t && srvw_rate_parse(t, &r->v[i]) == 0;
        free(t);
        if (!ok) {
            char m[160];
            snprintf(m, sizeof m, "%s: a number from 0 to 100, please (1 is the game as made).", srvw_rate_label(i));
            msg_to(g_rt_msg, TONE_BAD, m);
            SetFocus(g_rt_e[i]);
            return -1;
        }
    }
    return 0;
}
static void refresh_admin(int force);
/* Apply (save 0) or Save these rates (save 1): what the boxes say, live; then saved */
static void do_rates(int save) {
    srvw_rates_t r;
    if (read_rates(&r) != 0) return;
    char out[512] = "";
    int rc = srvw_rates_set(&r, out, sizeof out);
    if (!rc && save) rc = srvw_rates_save(out, sizeof out);
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_rt_msg, rc ? TONE_BAD : TONE_GOOD, rc ? (*out ? out : "Not done.") : save ? "Live and saved." : "Live for every player.");
    if (!rc) show_rates(1);
    refresh_admin(1);
}
static void do_rates_back(void) {
    char out[512] = "";
    const int rc = srvw_rates_revert(out, sizeof out);
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_rt_msg, rc ? TONE_BAD : TONE_GOOD, rc ? (*out ? out : "Not done.") : "Back to the saved rates, live for every player.");
    if (!rc) show_rates(1);
    refresh_admin(1);
}

/* ---- Protection: the boxes show the live limits (refilled when they change, unless typed in);
 * beside each, the saved one. The saved limits are Plus1_window.ini's [protection] (the console
 * server's Plus1_server.ini names). Stopped: the boxes show the saved ones and Save edits them. ---- */
static void load_protect(void) {
    srvw_protect_defaults(&g_prot_saved);
    for (int i = 0; i < SRVW_PROT_COUNT; i++) {
        wchar_t k[48];
        swprintf(k, 48, L"%hs", srvw_protect_key(i));
        g_prot_saved.v[i] = (int)GetPrivateProfileIntW(L"protection", k, g_prot_saved.v[i], g_ini);
    }
    srvw_protect_clamp(&g_prot_saved);
}
static void write_protect(void) {
    for (int i = 0; i < SRVW_PROT_COUNT; i++) {
        wchar_t k[48];
        swprintf(k, 48, L"%hs", srvw_protect_key(i));
        put_int(L"protection", k, g_prot_saved.v[i]);
    }
}
static void show_protect(int refill) {
    srvw_protect_t live;
    const int run = g_state == ST_RUNNING && srvw_protect(&live) == 0;
    const srvw_protect_t *shown = run ? &live : &g_prot_saved;
    for (int i = 0; i < SRVW_PROT_COUNT; i++) {
        if (i == SRVW_PROT_LOOPBACK) {
            if (refill || !g_pr_dirty) SendMessageW(g_pr_e[i], BM_SETCHECK, shown->v[i] ? BST_CHECKED : BST_UNCHECKED, 0);
            set_textf(g_pr_saved[i], L"saved: %ls", g_prot_saved.v[i] ? L"yes" : L"no");
            continue;
        }
        if (refill || !g_pr_dirty) {
            wchar_t v[24];
            swprintf(v, 24, L"%d", shown->v[i]);
            g_pr_filling = 1;
            SetWindowTextW(g_pr_e[i], v);
            g_pr_filling = 0;
        }
        set_textf(g_pr_saved[i], L"saved: %d%ls", g_prot_saved.v[i], g_prot_saved.v[i] ? L"" : L" (off)");
    }
    if (refill) g_pr_dirty = 0;
    EnableWindow(g_pr_apply, run);
    int same = 1;
    for (int i = 0; run && i < SRVW_PROT_COUNT; i++) same &= live.v[i] == g_prot_saved.v[i];
    SetWindowTextW(g_pr_state, !run ? L"The server is not running: it starts with the saved limits; Save these limits changes them."
                               : same ? L"The live limits are the saved ones."
                                      : L"The live limits are not saved: the server's next start uses the saved ones.");
    static const wchar_t *const CN[5] = { L"Connections refused", L"Messages dropped over a limit", L"Flooders disconnected",
                                          L"Address cool-downs", L"Chat lines dropped" };
    const uint64_t cv[5] = { g_st.refused_limit, g_st.limited, g_st.flood_kicks, g_st.cooldowns, g_st.chat_dropped };
    for (int i = 0; i < 5; i++) {
        if (run && g_have) set_textf(g_pr_counts[i], L"%ls: %llu", CN[i], (unsigned long long)cv[i]);
        else set_textf(g_pr_counts[i], L"%ls: -", CN[i]);
    }
}
/* the boxes as limits: 0, or -1 (the message says which box) */
static int read_protect(srvw_protect_t *p) {
    for (int i = 0; i < SRVW_PROT_NUMS; i++) {
        char *t = get_text8(g_pr_e[i]);
        char *e = NULL;
        const long n = t && *t ? strtol(t, &e, 10) : -1;
        const int ok = t && *t && e && !*e && n >= 0 && n <= 100000000;
        free(t);
        if (!ok) {
            char m[200];
            snprintf(m, sizeof m, "Please type a whole number, 0 or more, for \"%s\" (0 = off).", srvw_protect_key(i));
            msg_to(g_pr_msg, TONE_BAD, m);
            SetFocus(g_pr_e[i]);
            return -1;
        }
        p->v[i] = (int)n;
    }
    p->v[SRVW_PROT_LOOPBACK] = SendMessageW(g_pr_e[SRVW_PROT_LOOPBACK], BM_GETCHECK, 0, 0) == BST_CHECKED;
    srvw_protect_clamp(p);
    return 0;
}
/* Apply (save 0) or Save these limits (save 1): live when the server runs; then saved */
static void do_protect(int save) {
    srvw_protect_t p;
    if (read_protect(&p) != 0) return;
    char out[512] = "";
    int rc = 0;
    const int run = g_state == ST_RUNNING;
    if (run) rc = srvw_protect_set(&p, out, sizeof out);
    if (!rc && save) { g_prot_saved = p; write_protect(); }
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_pr_msg, rc ? TONE_BAD : TONE_GOOD, rc ? (*out ? out : "Not done.") : !save ? "Live for every player." : run ? "Live and saved." : "Saved: the server starts with these.");
    if (!rc) show_protect(1);
    refresh_admin(1);
}
static void do_protect_back(void) {
    char out[512] = "";
    const int rc = g_state == ST_RUNNING ? srvw_protect_set(&g_prot_saved, out, sizeof out) : 0;
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_pr_msg, rc ? TONE_BAD : TONE_GOOD, rc ? (*out ? out : "Not done.") : "Back to the saved limits.");
    if (!rc) show_protect(1);
    refresh_admin(1);
}

static void show_plugins(void);
/* once a second, and after the window's own operations (force): read the bans and the audit
 * log again when an admin operation happened (anyone's: the console's too, a ban that ended) */
static void refresh_admin(int force) {
    if (g_state != ST_RUNNING) {
        g_admin_known = 0;
        if (g_nbans != -1 || g_naudit != -1 || g_naccts != -1 || force) { g_nbans = g_naudit = g_naccts = -1; show_bans(1); show_audit(); show_rates(1); show_protect(1); show_acct(1); show_plugins(); }
        return;
    }
    const uint32_t c = srvw_admin_changes();
    if (!force && g_admin_known && c == g_admin_seen) { if (g_page == PG_BANS) show_bans(0); return; }
    show_rates(!g_admin_known);     /* the server just started: the boxes take its rates */
    show_protect(!g_admin_known);
    const int started = !g_admin_known;
    g_admin_seen = c;
    g_admin_known = 1;
    g_nbans = srvw_bans(g_bans, SRVW_BANS_MAX);
    show_bans(1);
    g_audit_stale = 1;
    if (g_page == PG_AUDIT) fetch_audit();
    if (g_page == PG_ACCOUNTS || started) { fetch_accounts(); show_acct(started); }
    if (g_page == PG_PLUGINS) show_plugins();
}

/* the Plugins page: /plugins' own text (the setting, the whitelist, the plugins seen at logins) */
static void show_plugins(void) {
    if (g_state != ST_RUNNING) {
        SetWindowTextW(g_pg_list, L"The server is not running: start it to see the whitelist and the plugins seen at logins.\r\n"
                                  L"The setting above is what it starts with.");
    } else {
        static char out[24 * 1024];
        out[0] = '\0';
        srvw_command("/plugins show", out, sizeof out);
        /* the edit box wants \r\n */
        static char crlf[48 * 1024];
        size_t n = 0;
        for (const char *p = out; *p && n + 3 < sizeof crlf; p++) { if (*p == '\n') crlf[n++] = '\r'; crlf[n++] = *p; }
        crlf[n] = '\0';
        wchar_t *w = u8to16(crlf);
        if (w) { SetWindowTextW(g_pg_list, w); free(w); }
    }
    const int run = g_state == ST_RUNNING;
    EnableWindow(g_pg_allow, run);
    EnableWindow(g_pg_remove, run);
    EnableWindow(g_pg_refresh, run);
}
static void pg_answer(int rc, const char *out) {
    wchar_t *w = u8to16(out);
    SetWindowTextW(g_pg_msg, w ? w : L"");
    free(w);
    set_tone(g_pg_msg, rc ? TONE_BAD : TONE_GOOD);
    show_plugins();
}
static void do_plugins_apply(void) {
    static const char *const M[] = { "allow", "refuse", "whitelist" };
    const int m = (int)SendMessageW(g_pg_mode, CB_GETCURSEL, 0, 0);
    if (m < 0 || m > 2) return;
    g_set.plugins = m;
    save_settings();
    if (g_state != ST_RUNNING) { pg_answer(0, "Saved: the server starts with it."); return; }
    char line[40], out[600];
    snprintf(line, sizeof line, "/plugins %s", M[m]);
    const int rc = srvw_command(line, out, sizeof out);
    pg_answer(rc, rc ? out : "Saved, and live from the next login.");
}
static void do_plugins_op(int allow) {
    char *h = get_text8(g_pg_hash);
    char line[300], out[600];
    snprintf(line, sizeof line, "/plugins %s %s", allow ? "allow" : "remove", h ? h : "");
    free(h);
    const int rc = srvw_command(line, out, sizeof out);
    pg_answer(rc, out);
    if (!rc) SetWindowTextW(g_pg_hash, L"");
}

static void update_announce(void);
static void show_sched(int rebuild);
/* a page came into view */
static void page_shown(int p) {
    if (p == PG_AUDIT && g_audit_stale) fetch_audit();
    if (p == PG_BANS) show_bans(0);
    if (p == PG_PLUGINS) show_plugins();
    if (p == PG_ACCOUNTS) { fetch_accounts(); show_acct(0); }
    if (p == PG_ANNOUNCE) { update_announce(); show_sched(0); }
}

/* the announcement's colour as picked: 0, or -1 when the typed one is not a colour */
static int an_colour(uint32_t *rgb) {
    const int sel = (int)SendMessageW(g_an_colour, CB_GETCURSEL, 0, 0);
    char c[24];
    if (sel == AN_OTHER) {
        char *h = get_text8(g_an_hex);
        snprintf(c, sizeof c, "%s%s", h && h[0] != '#' ? "#" : "", h ? h : "");
        free(h);
    } else WideCharToMultiByte(CP_UTF8, 0, AN_COLOURS[sel >= 0 ? sel : 0], -1, c, sizeof c, NULL, NULL);
    return srvw_colour(c, rgb);
}
/* the preview's height for its text at width w */
static int preview_h(int w) {
    wchar_t t[512];
    GetWindowTextW(g_an_preview, t, 512);
    HDC dc = GetDC(g_wnd);
    HGDIOBJ old = SelectObject(dc, g_bold);
    RECT r = { 0, 0, w - S(24), 0 };
    DrawTextW(dc, t[0] ? t : L"x", -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(g_wnd, dc);
    return r.bottom - r.top + S(20);
}
/* the message or the colour changed: the preview, the count, Send */
static void update_announce(void) {
    char *t = get_text8(g_an_text), ascii[1024];
    uint32_t ms = 0, rgb = 0;
    const int n = srvw_announce_preview(t ? t : "", ascii, sizeof ascii, &ms);
    free(t);
    const int colour_ok = an_colour(&rgb) == 0;
    if (colour_ok) g_an_rgb = rgb;
    set_text8(g_an_preview, ascii);
    if (!colour_ok) { set_textf(g_an_count, L"The colour: type #RRGGBB, for example #FF8040."); set_tone(g_an_count, TONE_BAD); }
    else if (n <= 0) { set_textf(g_an_count, L"Type a message."); set_tone(g_an_count, TONE_NOTE); }
    else if (n > SRVW_ANNOUNCE_MAX) {
        set_textf(g_an_count, L"%d characters: %d too many (%d at most).", n, n - SRVW_ANNOUNCE_MAX, SRVW_ANNOUNCE_MAX);
        set_tone(g_an_count, TONE_BAD);
    } else {
        set_textf(g_an_count, L"%d of %d characters, %u s on screen", n, SRVW_ANNOUNCE_MAX, (ms + 500) / 1000);
        set_tone(g_an_count, TONE_NOTE);
    }
    EnableWindow(g_an_send, g_state == ST_RUNNING && colour_ok && n > 0 && n <= SRVW_ANNOUNCE_MAX);
    EnableWindow(g_an_sched, colour_ok && n > 0 && n <= SRVW_ANNOUNCE_MAX && GetWindowTextLengthW(g_an_when) > 0);
    RECT r;
    GetClientRect(g_an_preview, &r);
    if (g_page == PG_ANNOUNCE && r.right > 0 && preview_h(r.right) != r.bottom) layout_pages();
    else InvalidateRect(g_an_preview, NULL, FALSE);
}
/* the preview: the text on a dark band, in the colour players will see */
static void draw_preview(const DRAWITEMSTRUCT *d) {
    RECT r = d->rcItem;
    HBRUSH band = CreateSolidBrush(RGB(20, 24, 36)), line = CreateSolidBrush(C_LINE);
    FillRect(d->hDC, &r, band);
    FrameRect(d->hDC, &r, line);
    DeleteObject(band);
    DeleteObject(line);
    wchar_t t[512];
    GetWindowTextW(d->hwndItem, t, 512);
    HGDIOBJ of = SelectObject(d->hDC, g_bold);
    SetBkMode(d->hDC, TRANSPARENT);
    SetTextColor(d->hDC, t[0] ? RGB(g_an_rgb >> 16 & 255, g_an_rgb >> 8 & 255, g_an_rgb & 255) : RGB(120, 124, 136));
    InflateRect(&r, -S(12), -S(10));
    DrawTextW(d->hDC, t[0] ? t : L"(nothing to send yet)", -1, &r, DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX);
    SelectObject(d->hDC, of);
}

/* ---- Item spawner: the player list in the picker (kept on the same player), the last drop's
 * answer from the audit log. */
static uint64_t g_it_sids[256];
static int g_it_n = -1;
static void show_items(void) {
    if (!g_it_player) return;
    uint64_t sel = 0;
    const int cur = (int)SendMessageW(g_it_player, CB_GETCURSEL, 0, 0);
    if (cur >= 0 && cur < g_it_n) sel = g_it_sids[cur];
    int changed = g_it_n != (g_state == ST_RUNNING ? g_npl : 0);
    for (int i = 0; !changed && i < g_npl && i < 256; i++) changed = g_it_sids[i] != g_pl[i].session;
    if (changed) {
        SendMessageW(g_it_player, CB_RESETCONTENT, 0, 0);
        g_it_n = 0;
        for (int i = 0; g_state == ST_RUNNING && i < g_npl && i < 256; i++) {
            char line[200];
            snprintf(line, sizeof line, "%s (session %llu%s%s)", g_pl[i].name, (unsigned long long)g_pl[i].session,
                     g_pl[i].where[0] ? ", " : "", g_pl[i].where);
            wchar_t *wl = u8to16(line);
            SendMessageW(g_it_player, CB_ADDSTRING, 0, (LPARAM)(wl ? wl : L"?"));
            free(wl);
            g_it_sids[g_it_n] = g_pl[i].session;
            if (g_pl[i].session == sel) SendMessageW(g_it_player, CB_SETCURSEL, (WPARAM)g_it_n, 0);
            g_it_n++;
        }
    }
    static int was_running = -1;
    if ((g_state == ST_RUNNING) != was_running) { was_running = g_state == ST_RUNNING; fetch_items(); fetch_dt_tables(); }
    if (g_state != ST_RUNNING) { SetWindowTextW(g_it_last, L"The server is not running."); return; }
    srvw_audit_t a[200];
    const int n = srvw_audit("drop", a, 200);
    for (int i = 0; i < n; i++) {
        if (strcmp(a[i].action, "drop")) continue;
        char line[420];
        snprintf(line, sizeof line, "Last drop: %s, %s%s%s", a[i].target, a[i].ok ? "dropped" : "not dropped: ",
                 a[i].ok ? "" : a[i].detail, "");
        wchar_t *wl = u8to16(line);
        SetWindowTextW(g_it_last, wl ? wl : L"");
        SetWindowLongPtrW(g_it_last, GWLP_USERDATA, a[i].ok ? TONE_GOOD : TONE_BAD);
        InvalidateRect(g_it_last, NULL, TRUE);
        free(wl);
        return;
    }
    SetWindowTextW(g_it_last, L"No drops yet.");
}

/* ---- Drop tables: the table picker (filled when the server starts), the rows of a kind ---- */
static srvw_table_t *g_dts;
static int g_ndts = -1;
static srvw_droprow_t *g_dtrows;
static int g_ndtrows;
/* the area picker lists each area once; the For picker the tables of the picked area (item data: g_dts' place) */
static int dt_current(void) {
    const int k = (int)SendMessageW(g_dt_slot, CB_GETCURSEL, 0, 0);
    const int i = k >= 0 ? (int)SendMessageW(g_dt_slot, CB_GETITEMDATA, (WPARAM)k, 0) : -1;
    return i >= 0 && i < g_ndts ? g_dts[i].index : -1;
}
static void fetch_dt_rows(void) {
    if (!g_dt_list) return;
    if (!g_dtrows) g_dtrows = calloc(SRVW_DROPROWS_MAX, sizeof *g_dtrows);
    const int t = dt_current(), kind = (int)SendMessageW(g_dt_kind, CB_GETCURSEL, 0, 0);
    static const int KIND[4] = { 2, 1, 3, 4 };
    const int n = t >= 0 && g_dtrows && g_state == ST_RUNNING ? srvw_droptable_rows(t, KIND[kind < 0 ? 0 : kind], g_dtrows, SRVW_DROPROWS_MAX) : 0;
    SendMessageW(g_dt_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_dt_list);
    g_ndtrows = n > 0 ? n : 0;
    int shown = 0;
    for (int i = 0; i < g_ndtrows; i++) {
        if (kind <= 1 && !g_dtrows[i].name[0] && !g_dtrows[i].changed) continue;   /* types with no enemy */
        char rn[12];
        snprintf(rn, sizeof rn, "%d", g_dtrows[i].row);
        wchar_t *wr = u8to16(rn);
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = shown++;
        it.pszText = wr ? wr : L"";
        it.lParam = i;
        const int row = ListView_InsertItem(g_dt_list, &it);
        free(wr);
        lv_set8(g_dt_list, row, 1, g_dtrows[i].name);
        lv_set(g_dt_list, row, 2, g_dtrows[i].changed ? L"changed" : L"");
        lv_set8(g_dt_list, row, 3, g_dtrows[i].what);
    }
    SendMessageW(g_dt_list, WM_SETREDRAW, TRUE, 0);
}
/* the area picker's text of table i: its area, marked when any of its tables is changed */
static int dt_area_changed(int i) {
    for (int k = 0; k < g_ndts; k++) if (g_dts[k].changed && !strcmp(g_dts[k].area, g_dts[i].area)) return 1;
    return 0;
}
static void fill_dt_slots(int keep) {
    const int a = (int)SendMessageW(g_dt_table, CB_GETCURSEL, 0, 0);
    const int first = a >= 0 ? (int)SendMessageW(g_dt_table, CB_GETITEMDATA, (WPARAM)a, 0) : -1;
    SendMessageW(g_dt_slot, CB_RESETCONTENT, 0, 0);
    if (first < 0 || first >= g_ndts) { SetWindowTextW(g_dt_missions, L""); fetch_dt_rows(); return; }
    char m[700];
    snprintf(m, sizeof m, "%s%s", g_dts[first].missions[0] ? "Area missions: " : "", g_dts[first].missions);
    wchar_t *wm = u8to16(m);
    SetWindowTextW(g_dt_missions, wm ? wm : L"");
    free(wm);
    int sel = 0, n = 0;
    for (int i = 0; i < g_ndts; i++) {
        if (strcmp(g_dts[i].area, g_dts[first].area)) continue;
        char line[120];
        snprintf(line, sizeof line, "%s  (table %d)%s", g_dts[i].slot, g_dts[i].index, g_dts[i].changed ? "  changed" : "");
        wchar_t *wl = u8to16(line);
        const int k = (int)SendMessageW(g_dt_slot, CB_ADDSTRING, 0, (LPARAM)(wl ? wl : L"?"));
        free(wl);
        SendMessageW(g_dt_slot, CB_SETITEMDATA, (WPARAM)k, (LPARAM)i);
        if (g_dts[i].index == keep) sel = n;
        n++;
    }
    if (n) SendMessageW(g_dt_slot, CB_SETCURSEL, (WPARAM)sel, 0);
    layout();
    fetch_dt_rows();
}
static void fetch_dt_tables(void) {
    if (!g_dt_table) return;
    if (!g_dts) g_dts = calloc(SRVW_TABLES_MAX, sizeof *g_dts);
    const int keep = dt_current();
    g_ndts = g_dts && g_state == ST_RUNNING ? srvw_droptables(g_dts, SRVW_TABLES_MAX) : -1;
    SendMessageW(g_dt_table, CB_RESETCONTENT, 0, 0);
    int sel = 0, n = 0;
    for (int i = 0; i < g_ndts; i++) {
        int seen = 0;
        for (int k = 0; k < i && !seen; k++) seen = !strcmp(g_dts[k].area, g_dts[i].area);
        if (seen) { if (g_dts[i].index == keep) sel = -1 - i; continue; }
        char line[200];
        snprintf(line, sizeof line, "%s%s", g_dts[i].area, dt_area_changed(i) ? "  (changed)" : "");
        wchar_t *wl = u8to16(line);
        const int k = (int)SendMessageW(g_dt_table, CB_ADDSTRING, 0, (LPARAM)(wl ? wl : L"?"));
        free(wl);
        SendMessageW(g_dt_table, CB_SETITEMDATA, (WPARAM)k, (LPARAM)i);
        if (g_dts[i].index == keep) sel = n;
        n++;
    }
    /* the kept table's area when it is not the first of its area */
    if (sel < 0) {
        const int i = -1 - sel;
        sel = 0;
        for (int k = 0; k < n; k++) {
            const int f = (int)SendMessageW(g_dt_table, CB_GETITEMDATA, (WPARAM)k, 0);
            if (!strcmp(g_dts[f].area, g_dts[i].area)) { sel = k; break; }
        }
    }
    if (n > 0) SendMessageW(g_dt_table, CB_SETCURSEL, (WPARAM)sel, 0);
    if (g_ndts == 0) msg_to(g_dt_msg, TONE_WARN, "No drop tables: make the game's data from your disc (docs/server-admin.md, \"The game's data\").");
    fill_dt_slots(keep);
}
static void dt_picked(void) {
    const int sel = ListView_GetNextItem(g_dt_list, -1, LVNI_SELECTED);
    if (sel < 0) return;
    LVITEMW it = { LVIF_PARAM };
    it.iItem = sel;
    ListView_GetItem(g_dt_list, &it);
    const int i = (int)it.lParam;
    if (i < 0 || i >= g_ndtrows) return;
    /* the row without its table's number: Apply puts it in the table picked above */
    const char *l = g_dtrows[i].line;
    while (*l && *l != ' ') l++;
    while (*l == ' ') l++;
    wchar_t *wl = u8to16(l);
    SetWindowTextW(g_dt_edit, wl ? wl : L"");
    free(wl);
}
static void dt_command(const char *line, const char *done) {
    char out[2048] = "";
    if (g_state != ST_RUNNING) { msg_to(g_dt_msg, TONE_BAD, "The server is not running."); return; }
    const int rc = srvw_command(line, out, sizeof out);
    for (char *p = out; *p; p++) if (*p == '\n' || *p == '\r') { *p = 0; break; }
    msg_to(g_dt_msg, rc ? TONE_BAD : TONE_GOOD, *out ? out : (rc ? "Not done." : done));
    fetch_dt_tables();
    refresh_admin(1);
}
static void dt_apply(void) {
    wchar_t wl[700];
    GetWindowTextW(g_dt_edit, wl, 700);
    char *l8 = u16to8(wl);
    if (!l8) return;
    /* "<kind> <row> <values>" -> /droptable set <the picked table> <kind> <row> row <values>; a row copied
     * with its table's number in front (as /droptable show writes it) goes to the picked table too */
    const char *p = l8;
    while (*p == ' ') p++;
    if (*p >= '0' && *p <= '9') { while (*p && *p != ' ') p++; while (*p == ' ') p++; }
    char k[16] = "", r[16] = "";
    int used = 0;
    sscanf(p, "%15s %15s %n", k, r, &used);
    const int t = dt_current();
    if (t < 0 || (strcmp(k, "own") && strcmp(k, "enemy") && strcmp(k, "area") && strcmp(k, "object"))) {
        free(l8);
        msg_to(g_dt_msg, TONE_BAD, "The Row box needs a whole row: click a row in the list to put it there, then change its numbers and Apply. "
                                   "It starts with the kind and the row number (for example enemy 40 ...).");
        return;
    }
    char cmd[800], done[80];
    snprintf(cmd, sizeof cmd, "/droptable set %d %s %s row %s", t, k, r, used > 0 ? p + used : "");
    snprintf(done, sizeof done, "Table %d changed, live.", t);
    free(l8);
    dt_command(cmd, done);
}
/* Help: docs/drop-table-rows.md (built in as resource 2) in a window of its own */
/* (g_help, g_help_text: declared with the fonts) */
static LRESULT CALLBACK help_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_SIZE: if (g_help_text) MoveWindow(g_help_text, 0, 0, LOWORD(lp), HIWORD(lp), TRUE); return 0;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: {
        int done;
        const LRESULT r = colour_msg(m, wp, lp, &done);
        if (done) return r;
        break;
    }
    case WM_DESTROY: g_help = g_help_text = NULL; return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}
static void dt_help(void) {
    if (g_help) { ShowWindow(g_help, SW_RESTORE); SetForegroundWindow(g_help); return; }
    HRSRC r = FindResourceW(g_inst, MAKEINTRESOURCEW(2), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    HGLOBAL g = r ? LoadResource(g_inst, r) : NULL;
    const char *doc = g ? (const char *)LockResource(g) : NULL;
    const DWORD n = r ? SizeofResource(g_inst, r) : 0;
    if (!doc || !n) { msg_to(g_dt_msg, TONE_BAD, "The help is not in this build: see docs/drop-table-rows.md."); return; }
    /* the edit control wants CR LF */
    char *t = malloc(2 * (size_t)n + 1);
    if (!t) return;
    size_t k = 0;
    for (DWORD i = 0; i < n; i++) { if (doc[i] == '\n' && (i == 0 || doc[i - 1] != '\r')) t[k++] = '\r'; t[k++] = doc[i]; }
    t[k] = 0;
    wchar_t *wt = u8to16(t);
    free(t);
    static int reg;
    if (!reg) {
        WNDCLASSEXW wc = { sizeof wc };
        wc.lpfnWndProc = help_proc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
        wc.lpszClassName = L"PSP2iServerHelp";
        RegisterClassExW(&wc);
        reg = 1;
    }
    g_help = CreateWindowExW(0, L"PSP2iServerHelp", L"Drop tables: how to write a row", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, S(980), S(760), NULL, NULL, g_inst, NULL);
    g_help_text = CreateWindowExW(0, L"EDIT", wt ? wt : L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
                                  0, 0, 10, 10, g_help, NULL, g_inst, NULL);
    free(wt);
    SendMessageW(g_help_text, WM_SETFONT, (WPARAM)g_helpfont, FALSE);
    RECT cr;
    GetClientRect(g_help, &cr);
    MoveWindow(g_help_text, 0, 0, cr.right, cr.bottom, FALSE);
    dark_title(g_help);
    ShowWindow(g_help, SW_SHOWNORMAL);
}
static void dt_reset(void) {
    const int t = dt_current();
    if (t < 0) return;
    char cmd[64];
    snprintf(cmd, sizeof cmd, "/droptable reset %d", t);
    dt_command(cmd, "Back to the game's own.");
}

/* the named list: what matches the Find box (a name, a category, a code, "visiphone") */
static srvw_item_t *g_items;
static int g_nitems_shown;
static void fetch_items(void) {
    if (!g_it_list) return;
    if (!g_items) g_items = calloc(SRVW_ITEMS_MAX, sizeof *g_items);
    if (!g_items) return;
    wchar_t wf[80];
    GetWindowTextW(g_it_filter, wf, 80);
    char *f8 = u16to8(wf);
    int total = 0;
    const int n = g_state == ST_RUNNING ? srvw_items(f8 ? f8 : "", g_items, SRVW_ITEMS_MAX, &total) : -1;
    free(f8);
    SendMessageW(g_it_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_it_list);
    g_nitems_shown = n > 0 ? n : 0;
    for (int i = 0; i < g_nitems_shown; i++) {
        char code[12];
        snprintf(code, sizeof code, "%08X", g_items[i].code);
        wchar_t *wc = u8to16(code);
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i;
        it.pszText = wc ? wc : L"";
        it.lParam = i;
        const int row = ListView_InsertItem(g_it_list, &it);
        free(wc);
        lv_set8(g_it_list, row, 1, g_items[i].category);
        lv_set8(g_it_list, row, 2, g_items[i].name);
        lv_set(g_it_list, row, 3, g_items[i].visiphone ? L"yes" : L"");
    }
    SendMessageW(g_it_list, WM_SETREDRAW, TRUE, 0);
    char line[200];
    if (n < 0) snprintf(line, sizeof line, "The server is not running.");
    else if (!total && !wf[0]) snprintf(line, sizeof line, "No item names: put items.txt in the server's data folder (docs/server-admin.md, \"The game's data\").");
    else snprintf(line, sizeof line, "%d item%s%s", total, total == 1 ? "" : "s", total > n ? " (the first shown)" : "");
    wchar_t *wl = u8to16(line);
    SetWindowTextW(g_it_count, wl ? wl : L"");
    free(wl);
}

/* a row picked: its code goes in the code box */
static void item_picked(void) {
    const int row = ListView_GetNextItem(g_it_list, -1, LVNI_SELECTED);
    if (row < 0 || row >= g_nitems_shown) return;
    char code[12];
    snprintf(code, sizeof code, "%08X", g_items[row].code);
    wchar_t *wc = u8to16(code);
    SetWindowTextW(g_it_code, wc ? wc : L"");
    free(wc);
}

static void do_drop(void) {
    const int cur = (int)SendMessageW(g_it_player, CB_GETCURSEL, 0, 0);
    if (g_state != ST_RUNNING) { msg_to(g_it_msg, TONE_BAD, "The server is not running."); return; }
    if (cur < 0 || cur >= g_it_n) { msg_to(g_it_msg, TONE_BAD, "Pick a player."); return; }
    wchar_t wc[64];
    GetWindowTextW(g_it_code, wc, 64);
    char *code = u16to8(wc), line[128], out[1024] = "";
    snprintf(line, sizeof line, "/drop %llu %s", (unsigned long long)g_it_sids[cur], code ? code : "");
    free(code);
    const int rc = srvw_command(line, out, sizeof out);
    for (char *p = out; *p; p++) if (*p == '\n' || *p == '\r') { *p = 0; break; }
    gui_logf("%s", out);
    msg_to(g_it_msg, rc ? TONE_BAD : TONE_GOOD, *out ? out : (rc ? "Not done." : "Asked."));
    refresh_admin(1);
}

static void dt_gamedata_poll(void);
/* once a second while it runs: the server's state */
static void poll_server(void) {
    if (g_state != ST_RUNNING) return;
    g_have = srvw_status(&g_st) == 0;
    g_npl = g_have ? srvw_players(g_pl, (int)(sizeof g_pl / sizeof *g_pl)) : 0;
    if (g_npl < 0) g_npl = 0;
    update_header();
    update_web_note();
    update_players();
    refresh_admin(0);
    show_protect(0);
    show_items();
    dt_gamedata_poll();
}

/* ------------------------------------------------------------------------------------------ */
/* the log                                                                                    */

static void log_flush(void) {
    EnterCriticalSection(&g_log_lock);
    char *t = g_logq;
    g_logq = NULL;
    g_logq_n = g_logq_cap = 0;
    g_log_posted = 0;
    LeaveCriticalSection(&g_log_lock);
    if (!t) return;
    wchar_t *w = u8to16(t), *c = w ? crlf(w) : NULL;
    free(t); free(w);
    if (!c) return;
    /* follow the end only when it is in view (reading further up stays put). The edit's own scroll
     * bar does not say (no page size): count the lines that fit. Minimized: follow. */
    RECT rc;
    GetClientRect(g_log, &rc);
    const int lh = g_monoh > 0 ? g_monoh : 16, fit = rc.bottom / lh;
    const int first = (int)SendMessageW(g_log, EM_GETFIRSTVISIBLELINE, 0, 0);
    const int lines = (int)SendMessageW(g_log, EM_GETLINECOUNT, 0, 0);
    const int at_end = IsIconic(g_wnd) || fit <= 0 || first + fit >= lines - 1;
    DWORD s0, s1;
    SendMessageW(g_log, EM_GETSEL, (WPARAM)&s0, (LPARAM)&s1);
    int len = GetWindowTextLengthW(g_log);
    if (len > 1500000) {                               /* keep the log to ~1.5 MB: drop the oldest third */
        const int line = (int)SendMessageW(g_log, EM_LINEFROMCHAR, len / 3, 0);
        const int cut = (int)SendMessageW(g_log, EM_LINEINDEX, line + 1, 0);
        SendMessageW(g_log, EM_SETSEL, 0, cut);
        SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)L"");
        s0 = s1 = 0;
        len = GetWindowTextLengthW(g_log);
    }
    SendMessageW(g_log, EM_SETSEL, len, len);
    SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)c);
    if (at_end) {
        const int end = GetWindowTextLengthW(g_log);
        SendMessageW(g_log, EM_SETSEL, end, end);
        SendMessageW(g_log, WM_VSCROLL, SB_BOTTOM, 0);
        SendMessageW(g_log, WM_HSCROLL, SB_LEFT, 0);
    } else {
        SendMessageW(g_log, EM_SETSEL, s0, s1);
        const int now = (int)SendMessageW(g_log, EM_GETFIRSTVISIBLELINE, 0, 0);
        SendMessageW(g_log, EM_LINESCROLL, 0, first - now);
    }
    free(c);
}

/* ------------------------------------------------------------------------------------------ */
/* a small question window (a kick's reason; later pages' questions too)                      */

typedef struct { const wchar_t *label; int type; wchar_t value[256]; int checked; HWND h; } field;   /* type 0 text, 1 password, 2 number, 3 checkbox */
/* g_ask: the question that is open (a second one can come while one is: a finished job's); each has
 * its own answer (GWLP_USERDATA). g_ask_alone: the window is minimized or in the tray, and stays so */
static HWND g_ask;
static int g_ask_alone;
static void ask_front(void) {
    if (g_ask_alone && !IsIconic(g_wnd)) {      /* the window was opened meanwhile: the question belongs to it again */
        g_ask_alone = 0;
        SetWindowLongPtrW(g_ask, GWLP_HWNDPARENT, (LONG_PTR)g_wnd);
        SetWindowPos(g_ask, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    SetForegroundWindow(g_ask);
}
static LRESULT CALLBACK ask_proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int *answer = (int *)GetWindowLongPtrW(h, GWLP_USERDATA);
    switch (m) {
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) { if (answer) *answer = LOWORD(wp); return 0; }
        break;
    case WM_CLOSE: if (answer) *answer = IDCANCEL; return 0;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORBTN: case WM_CTLCOLORLISTBOX: {
        int done;
        const LRESULT r = colour_msg(m, wp, lp, &done);
        if (done) return r;
        break;
    }
    case WM_NOTIFY: {
        int done;
        const LRESULT r = custom_draw(lp, &done);
        if (done) return r;
        break;
    }
    case WM_ERASEBKGND: {
        RECT cr;
        GetClientRect(h, &cr);
        FillRect((HDC)wp, &cr, g_br_bg);
        return 1;
    }
    }
    return DefWindowProcW(h, m, wp, lp);
}
static int ask(const wchar_t *title, const wchar_t *text, field *f, int nf, const wchar_t *ok) {
    static int reg;
    if (!reg) {
        WNDCLASSEXW wc = { sizeof wc };
        wc.lpfnWndProc = ask_proc;
        wc.hInstance = g_inst;
        wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
        wc.hbrBackground = NULL;
        wc.lpszClassName = L"PSP2iServerAsk";
        RegisterClassExW(&wc);
        reg = 1;
    }
    const int W = S(440), m = S(16), cw = W - 2 * m;
    /* A minimized window (closed from the taskbar, or in the tray) sits far off-screen, and hides the
     * windows it owns: the question then stands alone, in the middle of the screen. */
    const HWND outer = g_ask;
    const int alone = IsIconic(g_wnd) && !g_behind;
    HWND before = GetForegroundWindow();
    const int front = !g_behind || before == g_wnd;
    HWND d = CreateWindowExW(WS_EX_DLGMODALFRAME | (front ? 0 : WS_EX_NOACTIVATE), L"PSP2iServerAsk", title, WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             0, 0, W, 100, front && !alone ? g_wnd : NULL, NULL, g_inst, NULL);
    int y = m;
    HWND t = CreateWindowExW(0, L"STATIC", text ? text : L"", WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, m, y, cw, 10, d, NULL, g_inst, NULL);
    SendMessageW(t, WM_SETFONT, (WPARAM)g_font, FALSE);
    SetWindowLongPtrW(t, GWLP_USERDATA, TONE_NOTE);
    const int th = text && *text ? wrap_h(t, cw) : 0;
    MoveWindow(t, m, y, cw, th, FALSE);
    y += th + (th ? S(10) : 0);
    HWND first = NULL;
    for (int i = 0; i < nf; i++) {
        if (f[i].type == 3) {
            f[i].h = CreateWindowExW(0, L"BUTTON", f[i].label, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, m, y, cw, g_rowh, d, NULL, g_inst, NULL);
            SendMessageW(f[i].h, BM_SETCHECK, f[i].checked ? BST_CHECKED : BST_UNCHECKED, 0);
            y += g_rowh + S(6);
        } else {
            HWND l = CreateWindowExW(0, L"STATIC", f[i].label, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX, m, y, cw, g_texth + S(2), d, NULL, g_inst, NULL);
            SendMessageW(l, WM_SETFONT, (WPARAM)g_font, FALSE);
            y += g_texth + S(4);
            f[i].h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", f[i].value, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                                     (f[i].type == 1 ? ES_PASSWORD : 0) | (f[i].type == 2 ? ES_NUMBER : 0), m, y, f[i].type == 2 ? S(100) : cw, g_rowh, d, NULL, g_inst, NULL);
            SendMessageW(f[i].h, EM_SETLIMITTEXT, 250, 0);
            y += g_rowh + S(10);
        }
        SendMessageW(f[i].h, WM_SETFONT, (WPARAM)g_font, FALSE);
        if (!first) first = f[i].h;
    }
    y += S(6);
    const int bw = S(100);
    HWND okb = CreateWindowExW(0, L"BUTTON", ok ? ok : L"OK", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                               ok ? W - m - 2 * bw - S(8) : W - m - bw, y, bw, g_rowh + S(2), d, (HMENU)IDOK, g_inst, NULL);
    HWND cb = ok ? CreateWindowExW(0, L"BUTTON", L"Cancel", WS_CHILD | WS_VISIBLE | WS_TABSTOP, W - m - bw, y, bw, g_rowh + S(2), d, (HMENU)IDCANCEL, g_inst, NULL) : NULL;
    SendMessageW(okb, WM_SETFONT, (WPARAM)g_font, FALSE);
    if (cb) SendMessageW(cb, WM_SETFONT, (WPARAM)g_font, FALSE);
    y += g_rowh + S(2) + m;
    RECT wr = { 0, 0, W, y };
    AdjustWindowRectExForDpi(&wr, WS_POPUP | WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, (UINT)g_dpi);
    RECT pr;
    if (alone) SystemParametersInfoW(SPI_GETWORKAREA, 0, &pr, 0);
    else GetWindowRect(g_wnd, &pr);
    const int ww = wr.right - wr.left, wh = wr.bottom - wr.top;
    /* --behind (scripts) and not in front: it stays behind. The window is not disabled then (that would
     * move activation to the question, and so to the front); a script answers the question */
    SetWindowPos(d, NULL, pr.left + (pr.right - pr.left - ww) / 2, pr.top + (pr.bottom - pr.top - wh) / 3, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    if (front) EnableWindow(g_wnd, FALSE);
    dark_title(d);
    for (HWND c = GetWindow(d, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) theme_control(c);
    ShowWindow(d, front ? SW_SHOW : SW_SHOWNOACTIVATE);
    if (!front && before && GetForegroundWindow() != before) SetForegroundWindow(before);
    if (front) SetFocus(first ? first : okb);
    if (first && f[0].type != 3) SendMessageW(first, EM_SETSEL, 0, -1);
    if (front && GetForegroundWindow() != d) {      /* closed from the taskbar with another program in front: be seen */
        SetForegroundWindow(d);
        if (GetForegroundWindow() != d) SetWindowPos(d, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    int done = 0;
    SetWindowLongPtrW(d, GWLP_USERDATA, (LONG_PTR)&done);
    g_ask = d;
    g_ask_alone = alone;
    MSG msg;
    while (!done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(d, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    if (!done) PostQuitMessage(0);
    for (int i = 0; i < nf; i++) {
        if (f[i].type == 3) f[i].checked = SendMessageW(f[i].h, BM_GETCHECK, 0, 0) == BST_CHECKED;
        else GetWindowTextW(f[i].h, f[i].value, 256);
    }
    g_ask = outer;
    g_ask_alone = outer && GetWindow(outer, GW_OWNER) == NULL;
    if (front && !outer) EnableWindow(g_wnd, TRUE);
    SetWindowLongPtrW(d, GWLP_USERDATA, 0);
    DestroyWindow(d);
    if (outer) ask_front();
    else if (front && IsIconic(g_wnd)) { }          /* it stays minimized, or in the tray */
    else if (front) SetForegroundWindow(g_wnd);
    else if (before && GetForegroundWindow() != before) SetForegroundWindow(before);
    return done == IDOK;
}
static void fetch_items(void);
/* Make game data from disc: the four files from the install's own disc image (/gamedata), asking
 * before it makes them again over ones that are there */
static int g_gd_waiting;                 /* a make started here: its result is shown when it comes */
static uint32_t g_gd_seq;
static void dt_gamedata(void) {
    char out[2048] = "";
    if (g_state != ST_RUNNING) { msg_to(g_dt_msg, TONE_BAD, "The server is not running."); return; }
    const uint32_t seq = g_have ? g_st.gamedata_seq : 0;
    int rc = srvw_command("/gamedata make", out, sizeof out);
    if (rc && strstr(out, "Make it again from")) {
        wchar_t *w = u8to16(out);
        const int yes = ask(L"Make game data from disc", w ? w : L"Make the game data again?", NULL, 0, L"Make it again");
        free(w);
        if (!yes) { msg_to(g_dt_msg, TONE_NOTE, "Not made: the game data stays as it is."); return; }
        rc = srvw_command("/gamedata remake", out, sizeof out);
    }
    for (char *p = out; *p; p++) if (*p == '\n' || *p == '\r') { *p = 0; break; }
    msg_to(g_dt_msg, rc ? TONE_BAD : TONE_NOTE, *out ? out : (rc ? "Not done." : "Making it..."));
    if (!rc) { g_gd_waiting = 1; g_gd_seq = seq; }
}
/* once a second: a make started here that has finished (the server says "Game data: done") */
static void dt_gamedata_poll(void) {
    if (!g_gd_waiting || !g_have || g_st.gamedata_busy || g_st.gamedata_seq == g_gd_seq) return;
    g_gd_waiting = 0;
    msg_to(g_dt_msg, strstr(g_st.gamedata_msg, "done") ? TONE_GOOD : TONE_BAD, g_st.gamedata_msg);
    fetch_dt_tables();
    fetch_items();
    refresh_admin(1);
}

/* ------------------------------------------------------------------------------------------ */
/* actions                                                                                    */

static void msg_to(HWND h, int tone, const char *text) {
    set_text8(h, text);
    set_tone(h, tone);
}
static void start_server(void);
static void stop_server(int restart);
/* "/shutdown", or its short forms: the window's own Stop (it asks when players are connected) */
static int is_shutdown(const char *c) {
    static const char *const W[] = { "shutdown", "stop", "quit" };
    for (int i = 0; i < 3; i++) {
        const size_t n = strlen(W[i]);
        if (!_strnicmp(c, W[i], n) && (!c[n] || c[n] == ' ')) return 1;
    }
    return 0;
}

static void run_command(void) {
    char *line = get_text8(g_cmd);
    if (!line) return;
    char *p = line;
    while (*p == ' ') p++;
    if (*p) {
        if (!g_nhist || strcmp(g_hist[g_nhist - 1], p)) {
            if (g_nhist == 50) { free(g_hist[0]); memmove(g_hist, g_hist + 1, 49 * sizeof *g_hist); g_nhist--; }
            g_hist[g_nhist++] = _strdup(p);
        }
        g_hist_pos = g_nhist;
        char echo[1100];
        snprintf(echo, sizeof echo, "> %s\n", p);
        log_raw(echo);
        const char *c = *p == '/' ? p + 1 : p;
        if (is_shutdown(c)) stop_server(0);
        else if (g_state != ST_RUNNING) gui_log("The server is not running: press Start.");
        else {
            char out[8192];
            out[0] = 0;
            srvw_command(p, out, sizeof out);
            if (*out) {
                const size_t n = strlen(out);
                char *b = malloc(n + 2);
                if (b) { memcpy(b, out, n); b[n] = '\n'; b[n + 1] = 0; log_raw(b); free(b); }
            }
        }
        SetWindowTextW(g_cmd, L"");
    }
    free(line);
}

static void load_text_file(HWND ed, const char *path, HWND msg) {
    size_t n = 0;
    char *t = read_file(path, &n);
    wchar_t *w = u8to16(t ? (strncmp(t, "\xEF\xBB\xBF", 3) ? t : t + 3) : ""), *c = w ? crlf(w) : NULL;
    SetWindowTextW(ed, c ? c : L"");
    SendMessageW(ed, EM_SETMODIFY, FALSE, 0);
    free(t); free(w); free(c);
    if (msg) { if (!t) msg_to(msg, TONE_WARN, "The file is not there yet: Save makes it."); else msg_to(msg, TONE_NOTE, ""); }
}
static int64_t g_text_stamp[2] = { -1, -1 };
static wchar_t g_text_path[2][MAX_PATH + 40];    /* "" when the server has no such text */
static char *path8(const wchar_t *w) { return u16to8(w); }

static void load_text(int i) {
    if (!g_text_path[i][0]) {
        SetWindowTextW(g_tx_edit[i], L"");
        msg_to(g_tx_msg[i], TONE_WARN, "Not yet: the server behind this window has no player texts.");
        return;
    }
    char *p = path8(g_text_path[i]);
    if (p) load_text_file(g_tx_edit[i], p, g_tx_msg[i]);
    g_text_stamp[i] = p ? file_stamp(p) : -1;
    free(p);
}
static void update_text_bytes(int i) {
    char *t = get_text8(g_tx_edit[i]);
    if (!t) return;
    lf_only(t);
    const size_t n = strlen(t);
    set_textf(g_tx_bytes[i], L"%zu of %d bytes", n, SRVW_TEXT_MAX);
    set_tone(g_tx_bytes[i], n > SRVW_TEXT_MAX ? TONE_BAD : TONE_NOTE);
    free(t);
}
static void save_text(int i) {
    if (!g_text_path[i][0]) return;
    char *t = get_text8(g_tx_edit[i]), *p = path8(g_text_path[i]);
    if (t && p) {
        lf_only(t);
        const size_t n = strlen(t);
        if (n > SRVW_TEXT_MAX) msg_to(g_tx_msg[i], TONE_BAD, "Too long: players would not see all of it. Shorten it.");
        else if (write_file(p, t, n) != 0) msg_to(g_tx_msg[i], TONE_BAD, "Could not write the file.");
        else {
            SendMessageW(g_tx_edit[i], EM_SETMODIFY, FALSE, 0);
            g_text_stamp[i] = file_stamp(p);
            msg_to(g_tx_msg[i], TONE_GOOD, "Saved.");
            gui_logf("%s saved from the window (%zu bytes)", p, n);
        }
    }
    free(t);
    free(p);
}

static uint64_t player_for_action(wchar_t *name, size_t cap) {
    const int i = ListView_GetNextItem(g_players, -1, LVNI_SELECTED);
    if (i < 0) return 0;
    ListView_GetItemText(g_players, i, 1, name, (int)cap);
    return selected_session(g_players);
}
/* Players: Mute... / Unmute (the console's /mute and /unmute, so the same checks and audit entry) */
static void do_mute(void) {
    wchar_t name[64], t[160];
    const uint64_t s = player_for_action(name, 64);
    if (!s || !srvw_has(SRVW_BANS)) return;
    char cmd[400], out[1024] = "";
    if (selected_muted()) snprintf(cmd, sizeof cmd, "unmute %llu", (unsigned long long)s);
    else {
        swprintf(t, 160, L"Mute %ls?", name);
        field f[2] = { { L"Minutes (empty: until unmuted)", 2 }, { L"Reason (they see it)", 0 } };
        if (!ask(t, L"Their chat lines and Simple Mail go nowhere; everything else of the game works. They are told, with "
                    L"the reason; nobody else is. The mute follows their account (a guest: their PC), across reconnects and "
                    L"restarts.", f, 2, L"Mute")) return;
        char *r = u16to8(f[1].value);
        if (r) one_line(r);
        const long min = f[0].value[0] ? wcstol(f[0].value, NULL, 10) : 0;
        if (min > 0) snprintf(cmd, sizeof cmd, "mute %llu %ld %s", (unsigned long long)s, min, r ? r : "");
        else snprintf(cmd, sizeof cmd, "mute %llu perm %s", (unsigned long long)s, r ? r : "");
        free(r);
    }
    const int rc = srvw_command(cmd, out, sizeof out);
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_pl_note, rc ? TONE_BAD : TONE_GOOD, *out ? out : rc ? "Failed." : "Done.");
    poll_server();
}
static void do_kick(void) {
    wchar_t name[64], t[160];
    const uint64_t s = player_for_action(name, 64);
    if (!s || !srvw_has(SRVW_KICK)) return;
    swprintf(t, 160, L"Kick %ls?", name);
    field f[1] = { { L"Reason (optional)", 0 } };
    if (!ask(t, L"They are disconnected now and can reconnect straight away.", f, 1, L"Kick")) return;
    char *r = u16to8(f[0].value), out[512];
    if (r) one_line(r);
    out[0] = 0;
    const int rc = srvw_kick(s, r ? r : "", out, sizeof out);
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    free(r);
    poll_server();
}

/* a ban's length as typed: 30m (or 30: minutes), 2h, 7d, 2w; empty, "perm" or "for good":
 * permanent (*sec 0). 0, or -1 when it is not a time */
static int parse_span(const wchar_t *t, uint32_t *sec) {
    wchar_t w[64];
    while (*t == L' ') t++;
    wcsncpy_s(w, 64, t, _TRUNCATE);
    size_t n = wcslen(w);
    while (n && w[n - 1] == L' ') w[--n] = 0;
    for (wchar_t *p = w; *p; p++) *p = towlower(*p);
    if (!w[0] || !wcscmp(w, L"perm") || !wcscmp(w, L"permanent") || !wcscmp(w, L"forever") || !wcscmp(w, L"for good")) {
        *sec = 0;
        return 0;
    }
    if (!iswdigit(w[0])) return -1;
    wchar_t *e;
    const unsigned long long v = wcstoull(w, &e, 10);
    while (*e == L' ') e++;
    static const struct { const wchar_t *unit; unsigned mult; } U[] = {
        { L"", 60 }, { L"m", 60 }, { L"min", 60 }, { L"mins", 60 }, { L"minute", 60 }, { L"minutes", 60 },
        { L"h", 3600 }, { L"hour", 3600 }, { L"hours", 3600 }, { L"d", 86400 }, { L"day", 86400 }, { L"days", 86400 },
        { L"w", 604800 }, { L"week", 604800 }, { L"weeks", 604800 } };
    for (size_t i = 0; i < sizeof U / sizeof *U; i++) {
        if (wcscmp(e, U[i].unit)) continue;
        if (!v) return -1;                      /* "0 minutes": not a ban */
        const unsigned long long s = v > 0xFFFFFFFFull ? 0xFFFFFFFFull : v * U[i].mult;
        *sec = s > 0xFFFFFFFFull ? 0xFFFFFFFFu : (uint32_t)s;
        return 0;
    }
    return -1;
}
static const wchar_t SPAN_HELP[] = L"How long: 30m, 2h, 7d or 2w (empty: for good)";
static const wchar_t IP_NOTE[] = L"An IP ban refuses everyone at that address: a whole household or network may share it, "
                                 L"and the provider may change it, so it may later hit someone else.";

/* the server's answer to a ban or an unban: on the page that asked, and in the console */
static void ban_answer(HWND msg, int rc, const char *out) {
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(msg, rc ? TONE_BAD : TONE_GOOD, *out ? out : rc ? "Failed." : "Done.");
    poll_server();
    refresh_admin(1);
}

/* Players: Ban... the selected player's PC (or their address) */
static void do_ban(void) {
    wchar_t name[64], t[160], addr[64] = L"", ipl[120], text[900], acc[48] = L"";
    const uint64_t s = player_for_action(name, 64);
    if (!s || !srvw_has(SRVW_BANS)) return;
    const int row = ListView_GetNextItem(g_players, -1, LVNI_SELECTED);
    ListView_GetItemText(g_players, row, 2, addr, 64);
    ListView_GetItemText(g_players, row, 7, acc, 48);
    const int has_account = acc[0] && wcscmp(acc, L"guest") != 0;
    wchar_t *colon = wcsrchr(addr, L':');
    if (colon) *colon = 0;                      /* address:port -> address */
    swprintf(t, 160, L"Ban %ls?", name);
    swprintf(ipl, 120, L"Ban the address %ls instead", addr);
    static const wchar_t BASE[] = L"They are disconnected now and refused when they come back, until the ban ends or "
                                  L"you lift it on the Bans page. A ban on their PC holds on any address.";
    static const wchar_t ACC[] = L"They have an account: the ban is on the account (any PC, any address) unless you pick "
                                 L"their PC or address below.";
    swprintf(text, 900, L"%ls %ls %ls", has_account ? ACC : L"", BASE, IP_NOTE);
    field f[4] = { { ipl, 3 }, { L"Ban their PC (device) instead of their account", 3 }, { SPAN_HELP, 0 }, { L"Reason (they see it)", 0 } };
    field *g = has_account ? f : NULL;
    field fg[3] = { { ipl, 3 }, { SPAN_HELP, 0 }, { L"Reason (they see it)", 0 } };
    if (!g) g = fg;
    const int nf = has_account ? 4 : 3, span = nf - 2, why = nf - 1;
    uint32_t sec = 0;
    for (;;) {
        if (!ask(t, text, g, nf, L"Ban")) return;
        if (parse_span(g[span].value, &sec) == 0) break;
        swprintf(text, 900, L"\"%ls\" is not a length: type 30m, 2h, 7d or 2w, or leave it empty for a ban for good.\n\n%ls %ls",
                 g[span].value, BASE, IP_NOTE);
    }
    const int kind = g[0].checked ? SRVW_BAN_IP : has_account && !f[1].checked ? SRVW_BAN_ACCOUNT : SRVW_BAN_DEVICE;
    char *r = u16to8(g[why].value), out[512] = "";
    if (r) one_line(r);
    const int rc = srvw_ban_player(s, kind, sec, r ? r : "", out, sizeof out);
    free(r);
    ban_answer(g_pl_note, rc, out);
}

/* Bans: Ban a device or address... (someone not online, or a whole network) */
static void do_ban_add(void) {
    if (g_state != ST_RUNNING) return;
    wchar_t text[800];
    static const wchar_t BASE[] = L"A device id is 32 hex digits (the console's /players shows each player's). An IP "
                                  L"address: a.b.c.d, or a.b.c.d/24 for a whole network (256 addresses).";
    swprintf(text, 800, L"%ls %ls", BASE, IP_NOTE);
    field f[3] = { { L"Device id or IP address", 0 }, { SPAN_HELP, 0 }, { L"Reason (they see it)", 0 } };
    uint32_t sec = 0;
    for (;;) {
        if (!ask(L"Ban a device or an address", text, f, 3, L"Ban")) return;
        wchar_t *v = f[0].value;
        while (*v == L' ') v++;
        if (!*v) swprintf(text, 800, L"Type a device id or an IP address.\n\n%ls %ls", BASE, IP_NOTE);
        else if (parse_span(f[1].value, &sec) != 0)
            swprintf(text, 800, L"\"%ls\" is not a length: type 30m, 2h, 7d or 2w, or leave it empty for a ban for good.\n\n%ls %ls",
                     f[1].value, BASE, IP_NOTE);
        else break;
    }
    char *target = u16to8(f[0].value), *r = u16to8(f[2].value), out[512] = "";
    if (target) {                               /* no spaces in an id or an address */
        char *q = target;
        for (const char *p = target; *p; p++) if (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') *q++ = *p;
        *q = 0;
    }
    if (r) one_line(r);
    const int ip = target && strchr(target, '.') != NULL;
    const int rc = srvw_ban(ip ? SRVW_BAN_IP : SRVW_BAN_DEVICE, target ? target : "", sec, r ? r : "", out, sizeof out);
    free(target);
    free(r);
    ban_answer(g_bn_msg, rc, out);
}

/* ---- Accounts: the settings (saved in Plus1_window.ini [accounts], live when the server runs)
 * and the list with its actions ---- */

static void load_acct(void) {
    srvw_acct_defaults(&g_acct_saved);
    srvw_acct_settings_t *a = &g_acct_saved;
    a->mode = (int)GetPrivateProfileIntW(L"accounts", L"accounts", a->mode, g_ini);
    a->signups = (int)GetPrivateProfileIntW(L"accounts", L"signups", a->signups, g_ini);
    a->fails_ip = (int)GetPrivateProfileIntW(L"accounts", L"login_fails_per_address", a->fails_ip, g_ini);
    a->fails_account = (int)GetPrivateProfileIntW(L"accounts", L"login_fails_per_account", a->fails_account, g_ini);
    a->wait_min = (int)GetPrivateProfileIntW(L"accounts", L"login_wait_minutes", a->wait_min, g_ini);
    a->signups_hour = (int)GetPrivateProfileIntW(L"accounts", L"signups_per_hour", a->signups_hour, g_ini);
    srvw_acct_clamp(a);
}
static void write_acct(void) {
    const srvw_acct_settings_t *a = &g_acct_saved;
    put_int(L"accounts", L"accounts", a->mode);
    put_int(L"accounts", L"signups", a->signups);
    put_int(L"accounts", L"login_fails_per_address", a->fails_ip);
    put_int(L"accounts", L"login_fails_per_account", a->fails_account);
    put_int(L"accounts", L"login_wait_minutes", a->wait_min);
    put_int(L"accounts", L"signups_per_hour", a->signups_hour);
}
static const wchar_t *const ROLE_NAMES[3] = { L"player", L"moderator", L"admin" };

static void enable_acct_buttons(void) {
    const int run = g_state == ST_RUNNING && g_naccts >= 0;
    const int sel = run && ListView_GetNextItem(g_ac_list, -1, LVNI_SELECTED) >= 0;
    EnableWindow(g_ac_add, run);
    EnableWindow(g_ac_password, sel);
    EnableWindow(g_ac_role, sel);
    EnableWindow(g_ac_ban, sel);
    EnableWindow(g_ac_remove, sel);
    EnableWindow(g_ac_search, run);
}
static void fetch_accounts(void) {
    if (g_state != ST_RUNNING) { g_naccts = -1; return; }
    char *f = get_text8(g_ac_search);
    g_naccts = srvw_accounts(f ? f : "", g_accts, SRVW_ACCOUNTS_MAX, &g_accts_total);
    free(f);
}
/* the settings boxes (refill: from the live settings, or the saved ones when stopped) and the list */
static void show_acct(int refill) {
    srvw_acct_settings_t live;
    const int run = g_state == ST_RUNNING && srvw_acct_settings(&live) == 0;
    const srvw_acct_settings_t *a = run ? &live : &g_acct_saved;
    if (refill || !g_ac_dirty) {
        g_ac_filling = 1;
        SendMessageW(g_ac_mode, CB_SETCURSEL, (WPARAM)a->mode, 0);
        SendMessageW(g_ac_signups, BM_SETCHECK, a->signups ? BST_CHECKED : BST_UNCHECKED, 0);
        const int v[4] = { a->fails_ip, a->fails_account, a->wait_min, a->signups_hour };
        for (int i = 0; i < 4; i++) { wchar_t t[16]; swprintf(t, 16, L"%d", v[i]); SetWindowTextW(g_ac_e[i], t); }
        g_ac_filling = 0;
        g_ac_dirty = 0;
    }
    SetWindowTextW(g_ac_state, !run ? L"The server is not running: it starts with these settings."
                               : L"Changes count from the next login; players online stay as they are.");
    /* the list, keeping the selected name */
    wchar_t keep[24] = L"";
    const int s = ListView_GetNextItem(g_ac_list, -1, LVNI_SELECTED);
    if (s >= 0) ListView_GetItemText(g_ac_list, s, 0, keep, 24);
    SendMessageW(g_ac_list, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_ac_list);
    const int n = g_naccts > 0 ? g_naccts : 0;
    for (int i = 0; i < n; i++) {
        const srvw_account_t *x = &g_accts[i];
        wchar_t *nm = u8to16(x->name), b[200];
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i;
        it.pszText = nm ? nm : (LPWSTR)L"?";
        it.lParam = i;
        const int row = ListView_InsertItem(g_ac_list, &it);
        lv_set(g_ac_list, row, 1, ROLE_NAMES[x->role >= 0 && x->role <= 2 ? x->role : 0]);
        lv_set(g_ac_list, row, 2, x->online ? L"online" : L"-");
        if (x->seen_ms) when_text(x->seen_ms, 0, b, 200); else wcscpy_s(b, 200, L"never");
        lv_set(g_ac_list, row, 3, b);
        lv_set8(g_ac_list, row, 4, x->last_ip[0] ? x->last_ip : "-");
        when_text(x->created_ms, 0, b, 200);
        lv_set(g_ac_list, row, 5, b);
        if (!x->ban_id) wcscpy_s(b, 200, L"-");
        else if (!x->ban_expires_ms) swprintf(b, 200, L"ban %u, permanent", x->ban_id);
        else { wchar_t w[40]; when_text(x->ban_expires_ms, 0, w, 40); swprintf(b, 200, L"ban %u, until %ls", x->ban_id, w); }
        lv_set(g_ac_list, row, 6, b);
        if (nm && keep[0] && !_wcsicmp(nm, keep)) ListView_SetItemState(g_ac_list, row, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
        free(nm);
    }
    SendMessageW(g_ac_list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_ac_list, NULL, TRUE);
    const int filtered = GetWindowTextLengthW(g_ac_search) > 0;
    if (g_naccts < 0) set_textf(g_ac_count, L"The server is not running: start it to see and change the accounts.");
    else if (!n) set_textf(g_ac_count, filtered ? L"No account matches." : L"No accounts yet.");
    else if (g_accts_total > n) set_textf(g_ac_count, L"The first %d of %d accounts (search to narrow)", n, g_accts_total);
    else set_textf(g_ac_count, L"%d account%ls", n, n == 1 ? L"" : L"s");
    enable_acct_buttons();
}
static void do_acct_apply(void) {
    srvw_acct_settings_t a;
    a.mode = (int)SendMessageW(g_ac_mode, CB_GETCURSEL, 0, 0);
    if (a.mode < 0) a.mode = 0;
    a.signups = SendMessageW(g_ac_signups, BM_GETCHECK, 0, 0) == BST_CHECKED;
    int v[4];
    for (int i = 0; i < 4; i++) {
        char *t = get_text8(g_ac_e[i]);
        v[i] = t && *t ? atoi(t) : -1;
        free(t);
        if (v[i] < 0) { msg_to(g_ac_smsg, TONE_BAD, "Please type a whole number, 0 or more (0 = no limit)."); SetFocus(g_ac_e[i]); return; }
    }
    a.fails_ip = v[0]; a.fails_account = v[1]; a.wait_min = v[2]; a.signups_hour = v[3];
    srvw_acct_clamp(&a);
    char out[512] = "";
    int rc = 0;
    if (g_state == ST_RUNNING) rc = srvw_acct_configure(&a, out, sizeof out);
    if (!rc) { g_acct_saved = a; write_acct(); }
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_ac_smsg, rc ? TONE_BAD : TONE_GOOD, rc ? (*out ? out : "Not done.") : g_state == ST_RUNNING ? "Live for the next logins, and saved." : "Saved: the server starts with these.");
    g_ac_dirty = 0;
    show_acct(1);
    refresh_admin(1);
}
/* the selected account's name (UTF-8), or "" */
static void acct_selected(char *out, size_t cap) {
    out[0] = 0;
    const int i = ListView_GetNextItem(g_ac_list, -1, LVNI_SELECTED);
    if (i < 0) return;
    wchar_t w[24];
    ListView_GetItemText(g_ac_list, i, 0, w, 24);
    char *u = u16to8(w);
    snprintf(out, cap, "%s", u ? u : "");
    free(u);
}
static int role_of_text(const wchar_t *t) {
    wchar_t w[32];
    while (*t == L' ') t++;
    wcsncpy_s(w, 32, t, _TRUNCATE);
    for (wchar_t *p = w; *p; p++) *p = towlower(*p);
    size_t n = wcslen(w);
    while (n && w[n - 1] == L' ') w[--n] = 0;
    /* the window's numbers: 0 admin, 1 moderator, 2 player (empty: player) */
    if (!w[0] || !wcscmp(w, L"2")) return SRVW_ROLE_PLAYER;
    if (!wcscmp(w, L"1")) return SRVW_ROLE_MODERATOR;
    if (!wcscmp(w, L"0")) return SRVW_ROLE_ADMIN;
    return -1;
}
static void acct_answer(int rc, const char *out) {
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_ac_msg, rc ? TONE_BAD : TONE_GOOD, *out ? out : rc ? "Failed." : "Done.");
    fetch_accounts();
    show_acct(0);
    refresh_admin(1);
}
static const wchar_t ROLE_FIELD[] = L"Role: 0 = admin, 1 = moderator, 2 = player";
static const wchar_t NAME_RULES[] = L"A name: 3 to 16 letters, digits, - and _ (not case-sensitive). A password: 6 to 63 characters. "
                                    L"The player types both on Settings > NETWORK.";
static void do_acct_add(void) {
    if (g_state != ST_RUNNING) return;
    field f[3] = { { L"Account name", 0 }, { L"Password", 1 }, { ROLE_FIELD, 2 } };
    wcscpy_s(f[2].value, 256, L"2");
    wchar_t text[400];
    wcscpy_s(text, 400, NAME_RULES);
    int role;
    for (;;) {
        if (!ask(L"Add an account", text, f, 3, L"Add")) return;
        role = role_of_text(f[2].value);
        if (role >= 0) break;
        swprintf(text, 400, L"\"%ls\" is not a role: type 0 (admin), 1 (moderator) or 2 (player).\n\n%ls", f[2].value, NAME_RULES);
    }
    char *n = u16to8(f[0].value), *p = u16to8(f[1].value), out[512] = "";
    if (n) one_line(n);
    const int rc = srvw_account_op(SRVW_ACCT_CREATE, n ? n : "", p ? p : "", role, 0, out, sizeof out);
    if (p) SecureZeroMemory(p, strlen(p));
    SecureZeroMemory(f[1].value, sizeof f[1].value);
    free(n);
    free(p);
    acct_answer(rc, out);
}
static void do_acct_password(void) {
    char name[24], out[512] = "";
    acct_selected(name, sizeof name);
    if (!name[0]) return;
    wchar_t t[80];
    swprintf(t, 80, L"New password for %hs", name);
    field f[1] = { { L"New password (6 to 63 characters)", 1 } };
    if (!ask(t, L"Give it to the player: they type it on Settings > NETWORK. The old one stops working at once.", f, 1, L"Change")) return;
    char *p = u16to8(f[0].value);
    const int rc = srvw_account_op(SRVW_ACCT_PASSWORD, name, p ? p : "", 0, 0, out, sizeof out);
    if (p) SecureZeroMemory(p, strlen(p));
    SecureZeroMemory(f[0].value, sizeof f[0].value);
    free(p);
    acct_answer(rc, out);
}
static void do_acct_role(void) {
    char name[24], out[512] = "";
    acct_selected(name, sizeof name);
    if (!name[0]) return;
    wchar_t t[80], text[300] = L"A moderator may list players, kick, ban, unban, announce and read the audit log from the game's "
                                L"chat (/players, /kick ...); an admin every command but /shutdown and /reload.";
    swprintf(t, 80, L"Role of %hs", name);
    field f[1] = { { ROLE_FIELD, 2 } };
    const int i = ListView_GetNextItem(g_ac_list, -1, LVNI_SELECTED);
    if (i >= 0) {   /* the role shown in the list, as its number */
        wchar_t r[24];
        ListView_GetItemText(g_ac_list, i, 1, r, 24);
        wcscpy_s(f[0].value, 256, !wcscmp(r, L"admin") ? L"0" : !wcscmp(r, L"moderator") ? L"1" : L"2");
    }
    int role;
    for (;;) {
        if (!ask(t, text, f, 1, L"Set")) return;
        role = role_of_text(f[0].value);
        if (role >= 0) break;
        swprintf(text, 300, L"\"%ls\" is not a role: type 0 (admin), 1 (moderator) or 2 (player).", f[0].value);
    }
    const int rc = srvw_account_op(SRVW_ACCT_ROLE, name, "", role, 0, out, sizeof out);
    acct_answer(rc, out);
}
static void do_acct_ban(void) {
    char name[24];
    acct_selected(name, sizeof name);
    if (!name[0]) return;
    wchar_t t[80], text[400];
    swprintf(t, 80, L"Ban the account %hs?", name);
    static const wchar_t BASE[] = L"It cannot log in from any PC or address until the ban ends or you lift it on the Bans page; if "
                                  L"online, it is disconnected now. With accounts optional it could still join as a guest: a device "
                                  L"or address ban (the Players page) covers that.";
    wcscpy_s(text, 400, BASE);
    field f[2] = { { SPAN_HELP, 0 }, { L"Reason (they see it)", 0 } };
    uint32_t sec = 0;
    for (;;) {
        if (!ask(t, text, f, 2, L"Ban")) return;
        if (parse_span(f[0].value, &sec) == 0) break;
        swprintf(text, 400, L"\"%ls\" is not a length: type 30m, 2h, 7d or 2w, or leave it empty for a ban for good.\n\n%ls", f[0].value, BASE);
    }
    char *r = u16to8(f[1].value), out[512] = "";
    if (r) one_line(r);
    const int rc = srvw_account_op(SRVW_ACCT_BAN, name, r ? r : "", 0, sec, out, sizeof out);
    free(r);
    acct_answer(rc, out);
}
static void do_acct_remove(void) {
    char name[24], out[512] = "";
    acct_selected(name, sizeof name);
    if (!name[0]) return;
    wchar_t t[80];
    swprintf(t, 80, L"Remove the account %hs?", name);
    if (!ask(t, L"It goes for good, with its bans; if online, it is disconnected. Its name is free again (with sign-ups on, "
                L"anyone may take it). Characters and saves stay on the player's PC.", NULL, 0, L"Remove")) return;
    const int rc = srvw_account_op(SRVW_ACCT_REMOVE, name, "", 0, 0, out, sizeof out);
    acct_answer(rc, out);
}

/* Bans: Lift the ban */
static void do_unban(void) {
    if (ListView_GetNextItem(g_bn_list, -1, LVNI_SELECTED) < 0) return;
    char out[512] = "";
    const int rc = srvw_unban((uint32_t)selected_session(g_bn_list), out, sizeof out);
    ban_answer(g_bn_msg, rc, out);
}

/* Announce: Send */
static void do_announce(void) {
    update_announce();
    if (!IsWindowEnabled(g_an_send)) return;    /* Enter in the message: only when Send could */
    uint32_t rgb;
    char *t = get_text8(g_an_text), out[512] = "";
    if (!t || an_colour(&rgb) != 0) { free(t); return; }
    one_line(t);
    const int rc = srvw_announce(t, rgb, out, sizeof out);
    free(t);
    if (*out) gui_logf("%s%s", rc ? "failed: " : "", out);
    msg_to(g_an_msg, rc ? TONE_BAD : TONE_GOOD, *out ? out : rc ? "Not sent." : "Sent.");
    if (!rc) { SetWindowTextW(g_an_text, L""); update_announce(); }
    refresh_admin(1);
}

/* ---- scheduled announcements: kept in scheduled_announcements.txt in the window's folder (one
 * a line, tab-separated: when (ms since 1970), the colour (RRGGBB), 1 every day or 0, the text);
 * the window sends them while it runs the server ---- */

#define SCHED_MAX 100
#define SCHED_LATE_MS (5 * 60 * 1000)        /* missed by more than this (the server was stopped): skipped */
typedef struct { uint64_t at; uint32_t rgb; int daily; char text[512]; } sched_t;
static sched_t g_sched[SCHED_MAX];
static int g_nsched;
static wchar_t g_sched_file[MAX_PATH + 40];

static void save_sched(void) {
    char *p = u16to8(g_sched_file);
    size_t cap = (size_t)g_nsched * 600 + 1, n = 0;
    char *b = malloc(cap);
    if (p && b) {
        b[0] = 0;
        for (int i = 0; i < g_nsched; i++)
            n += (size_t)snprintf(b + n, cap - n, "%llu\t%06X\t%d\t%s\n", (unsigned long long)g_sched[i].at,
                                  g_sched[i].rgb & 0xFFFFFFu, g_sched[i].daily, g_sched[i].text);
        if (write_file(p, b, n) != 0) gui_logf("could not write %s", p);
    }
    free(p);
    free(b);
}
static int sched_cmp(const void *a, const void *b) {
    const uint64_t x = ((const sched_t *)a)->at, y = ((const sched_t *)b)->at;
    return x < y ? -1 : x > y;
}
static void load_sched(void) {
    char *p = u16to8(g_sched_file);
    char *t = p ? read_file(p, NULL) : NULL;
    g_nsched = 0;
    for (char *line = t, *next; line && *line && g_nsched < SCHED_MAX; line = next) {
        next = strchr(line, '\n');
        if (next) *next++ = 0;
        unsigned long long at;
        unsigned rgb;
        int daily, used = 0;
        if (sscanf(line, "%llu\t%x\t%d\t%n", &at, &rgb, &daily, &used) < 3 || !used) continue;
        sched_t *s = &g_sched[g_nsched++];
        s->at = at;
        s->rgb = rgb & 0xFFFFFFu;
        s->daily = daily != 0;
        snprintf(s->text, sizeof s->text, "%s", line + used);
        lf_only(s->text);
    }
    free(t);
    free(p);
    qsort(g_sched, (size_t)g_nsched, sizeof *g_sched, sched_cmp);
}

/* "21:30" (the next time it is 21:30), "2026-12-24 20:00", or "+15m" / "+2h" / "+1d": ms since
 * 1970, or 0 when not understood or past */
static uint64_t parse_when(const wchar_t *t) {
    while (*t == L' ') t++;
    const uint64_t now = now_ms();
    if (*t == L'+') {
        uint32_t sec;
        if (!t[1] || parse_span(t + 1, &sec) != 0 || !sec) return 0;
        return now + (uint64_t)sec * 1000;
    }
    SYSTEMTIME l;
    GetLocalTime(&l);
    int y, mo, d, h, mi, n = 0;
    if (swscanf(t, L"%d-%d-%d %d:%d%n", &y, &mo, &d, &h, &mi, &n) == 5 && n > 0) {
        l.wYear = (WORD)y; l.wMonth = (WORD)mo; l.wDay = (WORD)d;
    } else if (swscanf(t, L"%d:%d%n", &h, &mi, &n) != 2 || n <= 0) return 0;
    while (t[n] == L' ') n++;
    if (t[n] || h < 0 || h > 23 || mi < 0 || mi > 59) return 0;
    l.wHour = (WORD)h; l.wMinute = (WORD)mi; l.wSecond = 0; l.wMilliseconds = 0; l.wDayOfWeek = 0;
    SYSTEMTIME u;
    FILETIME ft;
    if (!TzSpecificLocalTimeToSystemTime(NULL, &l, &u) || !SystemTimeToFileTime(&u, &ft)) return 0;
    uint64_t at = (((uint64_t)ft.dwHighDateTime << 32 | ft.dwLowDateTime) - 116444736000000000ull) / 10000;
    if (n && !wcschr(t, L'-') && at <= now) at += 86400000ull;     /* "21:30" already gone today: tomorrow */
    return at > now ? at : 0;
}

static void sched_when(const sched_t *s, wchar_t *o, size_t cap) {
    wchar_t when[40], left[32];
    when_text(s->at, 0, when, 40);
    const uint64_t now = now_ms();
    dur(s->at > now ? (s->at - now + 999) / 1000 : 0, left, 32);
    swprintf(o, cap, L"%ls (in %ls)", when, left);
}
static void show_sched(int rebuild) {
    wchar_t b[120];
    if (!rebuild && ListView_GetItemCount(g_an_slist) == g_nsched) {
        for (int i = 0; i < g_nsched; i++) { sched_when(&g_sched[i], b, 120); lv_set(g_an_slist, i, 0, b); }
        return;
    }
    SendMessageW(g_an_slist, WM_SETREDRAW, FALSE, 0);
    ListView_DeleteAllItems(g_an_slist);
    for (int i = 0; i < g_nsched; i++) {
        const sched_t *s = &g_sched[i];
        sched_when(s, b, 120);
        LVITEMW it = { LVIF_TEXT | LVIF_PARAM };
        it.iItem = i;
        it.pszText = b;
        it.lParam = i;
        const int row = ListView_InsertItem(g_an_slist, &it);
        lv_set(g_an_slist, row, 1, s->daily ? L"every day" : L"once");
        swprintf(b, 120, L"#%06X", s->rgb);
        lv_set(g_an_slist, row, 2, b);
        lv_set8(g_an_slist, row, 3, s->text);
    }
    SendMessageW(g_an_slist, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_an_slist, NULL, TRUE);
    EnableWindow(g_an_unsched, ListView_GetNextItem(g_an_slist, -1, LVNI_SELECTED) >= 0);
}

/* Announce: Schedule */
static void do_schedule(void) {
    update_announce();
    if (!IsWindowEnabled(g_an_sched)) return;
    wchar_t w[48];
    GetWindowTextW(g_an_when, w, 48);
    const uint64_t at = parse_when(w);
    uint32_t rgb;
    char *t = get_text8(g_an_text);
    if (!t || an_colour(&rgb) != 0) { free(t); return; }
    if (!at) {
        msg_to(g_an_msg, TONE_BAD, "The time: 21:30 (the next 21:30), 2026-12-24 20:00, or +15m, +2h; not in the past.");
    } else if (g_nsched >= SCHED_MAX) {
        msg_to(g_an_msg, TONE_BAD, "100 announcements are scheduled already: remove one first.");
    } else {
        one_line(t);
        sched_t *s = &g_sched[g_nsched++];
        s->at = at;
        s->rgb = rgb;
        s->daily = SendMessageW(g_an_daily, BM_GETCHECK, 0, 0) == BST_CHECKED;
        snprintf(s->text, sizeof s->text, "%s", t);
        qsort(g_sched, (size_t)g_nsched, sizeof *g_sched, sched_cmp);
        save_sched();
        wchar_t when[40];
        when_text(at, 0, when, 40);
        char *w8 = u16to8(when), m[700];
        snprintf(m, sizeof m, "Scheduled for %s%s: %s", w8 ? w8 : "?", s->daily ? ", then every day" : "", t);
        free(w8);
        msg_to(g_an_msg, TONE_GOOD, m);
        gui_log(m);
        SetWindowTextW(g_an_text, L"");
        SetWindowTextW(g_an_when, L"");
        update_announce();
        show_sched(1);
    }
    free(t);
}
/* Announce: Remove (the selected scheduled one) */
static void do_unschedule(void) {
    const int i = ListView_GetNextItem(g_an_slist, -1, LVNI_SELECTED);
    if (i < 0 || i >= g_nsched) return;
    gui_logf("scheduled announcement removed: %s", g_sched[i].text);
    memmove(&g_sched[i], &g_sched[i + 1], (size_t)(g_nsched - i - 1) * sizeof *g_sched);
    g_nsched--;
    save_sched();
    show_sched(1);
}
/* once a second: send what is due */
static void sched_tick(void) {
    const uint64_t now = now_ms();
    int changed = 0;
    for (int i = 0; i < g_nsched;) {
        sched_t *s = &g_sched[i];
        if (s->at > now) break;                 /* sorted: the rest are later */
        if (now - s->at > SCHED_LATE_MS) gui_logf("scheduled announcement skipped (the server was not running at its time): %s", s->text);
        else if (g_state != ST_RUNNING) break;  /* wait a little for the server */
        else {
            char out[512] = "";
            const int rc = srvw_announce(s->text, s->rgb, out, sizeof out);
            gui_logf("scheduled: %s%s", rc ? "failed: " : "", out);
        }
        changed = 1;
        if (s->daily) {
            while (s->at <= now) s->at += 86400000ull;
            qsort(g_sched, (size_t)g_nsched, sizeof *g_sched, sched_cmp);
        } else {
            memmove(s, s + 1, (size_t)(g_nsched - i - 1) * sizeof *g_sched);
            g_nsched--;
        }
    }
    if (changed) { save_sched(); show_sched(1); refresh_admin(1); }
    else if (g_page == PG_ANNOUNCE) show_sched(0);
}

static void start_server(void) {
    if (g_state == ST_RUNNING || g_state == ST_STARTING || g_state == ST_STOPPING) return;
    win_settings s;
    wchar_t err[200];
    if (!controls_to_settings(&s, err, 200)) {
        show_page(PG_SERVER);
        layout();
        update_settings_note();
        ask(L"The server's settings", err, NULL, 0, NULL);
        return;
    }
    g_set.s = s;
    save_settings();
    g_run = s;
    memset(&g_cfg, 0, sizeof g_cfg);
    g_cfg.online = s.online;
    WideCharToMultiByte(CP_UTF8, 0, s.name, -1, g_cfg.name, sizeof g_cfg.name, NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, s.bind_addr, -1, g_cfg.bind_addr, sizeof g_cfg.bind_addr, NULL, NULL);
    g_cfg.game_port = s.game_port;
    g_cfg.discovery_port = s.discovery_port;
    g_cfg.player_limit = s.player_limit;
    g_cfg.packet_limit = s.packet_limit;
    g_cfg.protect = &g_prot_saved;
    g_cfg.accounts = &g_acct_saved;
    g_cfg.plugins = g_set.plugins;
    g_cfg.web_panel = s.web;
    WideCharToMultiByte(CP_UTF8, 0, s.web_bind, -1, g_cfg.web_bind, sizeof g_cfg.web_bind, NULL, NULL);
    g_cfg.web_port = s.web_port;
    g_cfg.log = gui_log;
    g_cfg.up = on_up;
    g_quit = 0;
    char dir[MAX_PATH * 3];
    WideCharToMultiByte(CP_UTF8, 0, g_srvdir, -1, dir, sizeof dir, NULL, NULL);
    if (s.online) gui_logf("starting: online, game port %d, data: %s", s.game_port, dir);
    else gui_logf("starting: LAN party, game port %d, discovery port %d, data: %s", s.game_port, s.discovery_port, dir);
    g_state = ST_STARTING;
    g_thread = (HANDLE)_beginthreadex(NULL, 0, server_thread, NULL, 0, NULL);
    if (!g_thread) { g_state = ST_FAILED; gui_log("could not start the server's thread"); }
    else SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);   /* players' traffic before the window's drawing */
    update_header();
    update_settings_note();
}
static void stop_server(int restart) {
    if (g_state != ST_RUNNING && g_state != ST_STARTING) return;
    if (g_have && g_st.players > 0 && !g_closing) {
        wchar_t t[200];
        swprintf(t, 200, L"%d player%ls connected. %ls the server disconnects them. Go on?", g_st.players,
                 g_st.players == 1 ? L" is" : L"s are", restart ? L"Restarting" : L"Stopping");
        if (!ask(restart ? L"Restart the server?" : L"Stop the server?", t, NULL, 0, restart ? L"Restart" : L"Stop")) return;
        /* the server may have ended by itself while the question was open: nothing is left to stop */
        if (g_state != ST_RUNNING && g_state != ST_STARTING) {
            if (!restart) return;
            if (g_state == ST_STOPPING) g_restart = 1; else start_server();
            return;
        }
    }
    g_restart = restart;
    g_quit = 1;
    g_state = ST_STOPPING;
    update_header();
}

/* ------------------------------------------------------------------------------------------ */
/* the window procedure                                                                       */

static int g_dragging, g_drag_off;

/* a text file changed on disk and not being edited here: show the new one */
static void timer_files(void) {
    for (int i = 0; i < 2; i++) {
        if (!g_text_path[i][0] || SendMessageW(g_tx_edit[i], EM_GETMODIFY, 0, 0)) continue;
        char *p = path8(g_text_path[i]);
        if (p && file_stamp(p) != g_text_stamp[i]) { load_text(i); update_text_bytes(i); }
        free(p);
    }
}

static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (g_msg_taskbar && m == g_msg_taskbar) { tray_explorer_started(); return 0; }
    switch (m) {
    case WM_CREATE:
        g_wnd = h;
        return 0;
    case WM_ACTIVATE:   /* --behind: activated by anything but a click, it hands the front back */
        if (g_behind && LOWORD(wp) == WA_ACTIVE && g_other_fg && IsWindow(g_other_fg)) {
            SetForegroundWindow(g_other_fg);
            SetWindowPos(h, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        break;
    case WM_SIZE:
        if (wp == SIZE_MINIMIZED) { if (g_set.tray) PostMessageW(h, WM_APP_TOTRAY, 0, 0); }
        else if (!IsIconic(h)) {
            tray_remove();
            if (g_ask && g_ask_alone) ask_front();
        }
        if (g_tab) layout();
        return 0;
    case WM_APP_TOTRAY: tray_hide(); return 0;
    case WM_APP_TRAY:
        if (lp == WM_LBUTTONDBLCLK) tray_open();
        else if (lp == WM_RBUTTONUP) tray_menu();
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize.x = S(760);
        mm->ptMinTrackSize.y = S(560);
        return 0;
    }
    case WM_DPICHANGED: {
        g_dpi = HIWORD(wp);
        make_fonts();
        apply_fonts();
        const RECT *r = (const RECT *)lp;
        SetWindowPos(h, NULL, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        layout();
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT cr;
        GetClientRect(h, &cr);
        RECT line = { 0, g_header_h - 1, cr.right, g_header_h };
        HBRUSH bl = CreateSolidBrush(C_LINE), bs = CreateSolidBrush(C_SPLIT);
        FillRect(dc, &line, bl);
        FillRect(dc, &g_split, bs);
        DeleteObject(bl);
        DeleteObject(bs);
        frame_edits(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            POINT p;
            GetCursorPos(&p);
            ScreenToClient(h, &p);
            if (PtInRect(&g_split, p)) {
                SetCursor(LoadCursorW(NULL, g_set.dock == 0 || g_set.dock == 2 ? IDC_SIZENS : IDC_SIZEWE));
                return TRUE;
            }
        }
        break;
    case WM_LBUTTONDOWN: {
        POINT p = { (short)LOWORD(lp), (short)HIWORD(lp) };
        if (PtInRect(&g_split, p)) {
            g_dragging = 1;
            g_drag_off = g_set.dock == 0 || g_set.dock == 2 ? p.y - g_split.top : p.x - g_split.left;
            SetCapture(h);
        }
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g_dragging) {
            RECT cr;
            GetClientRect(h, &cr);
            const int x = (short)LOWORD(lp), y = (short)HIWORD(lp), gap = S(6);
            int v;
            switch (g_set.dock) {
            case 0: v = cr.bottom - (y - g_drag_off) - gap; break;
            case 2: v = (y - g_drag_off) - g_header_h; break;
            case 1: v = cr.right - (x - g_drag_off) - gap; break;
            default: v = x - g_drag_off; break;
            }
            v = MulDiv(v, 96, g_dpi);
            if (v < 80) v = 80;
            if (g_set.dock == 0 || g_set.dock == 2) g_set.split_v = v; else g_set.split_h = v;
            layout();
            UpdateWindow(h);
        }
        return 0;
    case WM_LBUTTONUP:
        if (g_dragging) { g_dragging = 0; ReleaseCapture(); layout(); }
        return 0;
    case WM_DRAWITEM:
        if (wp == ID_AN_PREVIEW) { draw_preview((const DRAWITEMSTRUCT *)lp); return TRUE; }
        break;
    case WM_CTLCOLORSTATIC: case WM_CTLCOLOREDIT: case WM_CTLCOLORBTN: case WM_CTLCOLORLISTBOX: {
        int done;
        const LRESULT r = colour_msg(m, wp, lp, &done);
        if (done) return r;
        break;
    }
    case WM_ERASEBKGND: {
        RECT cr;
        GetClientRect(h, &cr);
        FillRect((HDC)wp, &cr, g_br_bg);
        return 1;
    }
    case WM_SETTINGCHANGE:
        if (lp && !wcscmp((const wchar_t *)lp, L"ImmersiveColorSet") && g_set.look == LOOK_WINDOWS) apply_theme();
        break;
    case WM_NOTIFY: {
        NMHDR *n = (NMHDR *)lp;
        {
            int done;
            const LRESULT r = custom_draw(lp, &done);
            if (done) return r;
        }
        if (n->hwndFrom == g_players && n->code == LVN_ITEMCHANGED) { enable_player_buttons(); return 0; }
        if (n->hwndFrom == g_it_list && n->code == LVN_ITEMCHANGED) { item_picked(); return 0; }
        if (n->hwndFrom == g_dt_list && n->code == LVN_ITEMCHANGED) { dt_picked(); return 0; }
        if (n->hwndFrom == g_dt_list && n->code == NM_DBLCLK) { SetFocus(g_dt_edit); SendMessageW(g_dt_edit, EM_SETSEL, 0, -1); return 0; }   /* edit the row in the Row box */
        if (n->hwndFrom == g_bn_list && n->code == LVN_ITEMCHANGED) { enable_ban_buttons(); return 0; }
        if (n->hwndFrom == g_ac_list && n->code == LVN_ITEMCHANGED) { enable_acct_buttons(); return 0; }
        if (n->hwndFrom == g_an_slist && n->code == LVN_ITEMCHANGED) {
            EnableWindow(g_an_unsched, ListView_GetNextItem(g_an_slist, -1, LVNI_SELECTED) >= 0);
            return 0;
        }
        if (n->hwndFrom == g_au_list && n->code == NM_CUSTOMDRAW) {   /* failed operations in the warning colour */
            NMLVCUSTOMDRAW *cd = (NMLVCUSTOMDRAW *)lp;
            if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
            if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) {
                const int i = (int)cd->nmcd.lItemlParam;
                cd->clrText = i >= 0 && i < g_naudit && !g_audit[i].ok ? C_BAD : C_TEXT;
                return CDRF_DODEFAULT;
            }
        }
        break;
        break;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        switch (id) {
        case ID_STARTSTOP:
            if (g_state == ST_RUNNING || g_state == ST_STARTING) stop_server(0); else start_server();
            return 0;
        case ID_RESTART: case ID_APPLYRESTART:
            if (g_state == ST_RUNNING) {
                win_settings s;
                wchar_t err[200];
                if (!controls_to_settings(&s, err, 200)) { ask(L"The server's settings", err, NULL, 0, NULL); return 0; }
                stop_server(1);
            }
            return 0;
        case ID_DOCK:
            if (code == BN_CLICKED) dock_menu();
            return 0;
        case ID_CLEAR: SetWindowTextW(g_log, L""); return 0;
        case ID_RUN: run_command(); SetFocus(g_cmd); return 0;
        case ID_LAN: case ID_ONLINE: case ID_AUTOSTART: case ID_WEB:
            if (code == BN_CLICKED) update_settings_note();
            return 0;
        case ID_TRAY:                                        /* at once, and kept at once */
            if (code == BN_CLICKED) {
                g_set.tray = SendMessageW(g_traybox, BM_GETCHECK, 0, 0) == BST_CHECKED;
                put_int(L"server", L"minimize_to_tray", g_set.tray);
            }
            return 0;
        case ID_NAME: case ID_PORT: case ID_LANPORT: case ID_MAXP: case ID_BIND: case ID_RATELIMIT: case ID_WEBBIND: case ID_WEBPORT:
            if (code == EN_CHANGE) update_settings_note();
            return 0;
        case ID_LOOK:
            if (code == CBN_SELCHANGE) { g_set.look = (int)SendMessageW(g_look, CB_GETCURSEL, 0, 0); apply_theme(); }
            return 0;
        case ID_OPENDIR: ShellExecuteW(g_wnd, L"open", g_srvdir, NULL, NULL, SW_SHOWNORMAL); return 0;
        case ID_TX_SCREENS: {                                /* made if it is not there yet */
            wchar_t dir[MAX_PATH + 40];
            if (srvw_screens_dir(dir, MAX_PATH + 40) != 0) {
                ask(L"The lobby screens", L"Not yet: the server behind this window has no lobby screens folder.", NULL, 0, NULL);
                return 0;
            }
            CreateDirectoryW(dir, NULL);
            static const wchar_t *const SIDES[] = { L"left", L"right" };   /* one screen's pictures each */
            for (int i = 0; i < 2; i++) {
                wchar_t sub[MAX_PATH + 60];
                _snwprintf(sub, sizeof sub / sizeof sub[0], L"%ls\\%ls", dir, SIDES[i]);
                sub[sizeof sub / sizeof sub[0] - 1] = 0;
                CreateDirectoryW(sub, NULL);
            }
            ShellExecuteW(g_wnd, L"open", dir, NULL, NULL, SW_SHOWNORMAL);
            return 0;
        }
        case ID_KICK: do_kick(); return 0;
        case ID_BAN: do_ban(); return 0;
        case ID_MUTE: do_mute(); return 0;
        case ID_BN_UNBAN: do_unban(); return 0;
        case ID_BN_ADD: do_ban_add(); return 0;
        case ID_AN_SEND: do_announce(); return 0;
        case ID_RT_APPLY: do_rates(0); return 0;
        case ID_IT_DROP: do_drop(); return 0;
        case ID_IT_FILTER: if (code == EN_CHANGE) SetTimer(h, TM_ITEMS, 300, NULL); return 0;
        /* a new pick: the last answer is about something else now */
        case ID_DT_TABLE: if (code == CBN_SELCHANGE) { msg_to(g_dt_msg, TONE_NOTE, ""); fill_dt_slots(-1); } return 0;
        case ID_DT_SLOT: case ID_DT_KIND: if (code == CBN_SELCHANGE) { msg_to(g_dt_msg, TONE_NOTE, ""); fetch_dt_rows(); } return 0;
        case ID_DT_APPLY: dt_apply(); return 0;
        case ID_DT_SAVE: dt_command("/droptable save", "Saved."); return 0;
        case ID_DT_BACK: dt_command("/droptable revert", "Back to the saved tables."); return 0;
        case ID_DT_RESET: dt_reset(); return 0;
        case ID_DT_MAKE: dt_gamedata(); return 0;
        case ID_DT_HELP: dt_help(); return 0;
        case ID_RT_SAVE: do_rates(1); return 0;
        case ID_RT_BACK: do_rates_back(); return 0;
        case ID_PR_APPLY: do_protect(0); return 0;
        case ID_PR_LOOP: if (code == BN_CLICKED) g_pr_dirty = 1; return 0;
        case ID_PR_SAVE: do_protect(1); return 0;
        case ID_PR_BACK: do_protect_back(); return 0;
        case ID_AC_APPLY: do_acct_apply(); return 0;
        case ID_PG_APPLY: do_plugins_apply(); return 0;
        case ID_PG_ALLOW: do_plugins_op(1); return 0;
        case ID_PG_REMOVE: do_plugins_op(0); return 0;
        case ID_PG_REFRESH: show_plugins(); return 0;
        case ID_AC_MODE: if (code == CBN_SELCHANGE) g_ac_dirty = 1; return 0;
        case ID_AC_SIGNUPS: if (code == BN_CLICKED) g_ac_dirty = 1; return 0;
        case ID_AC_E0: case ID_AC_E1: case ID_AC_E2: case ID_AC_E3: if (code == EN_CHANGE && !g_ac_filling) g_ac_dirty = 1; return 0;
        case ID_AC_SEARCH: if (code == EN_CHANGE) SetTimer(h, TM_ACCOUNTS, 300, NULL); return 0;
        case ID_AC_ADD: do_acct_add(); return 0;
        case ID_AC_PASSWORD: do_acct_password(); return 0;
        case ID_AC_ROLE: do_acct_role(); return 0;
        case ID_AC_BAN: do_acct_ban(); return 0;
        case ID_AC_REMOVE: do_acct_remove(); return 0;
        case ID_PR_E0: case ID_PR_E1: case ID_PR_E2: case ID_PR_E3: case ID_PR_E4:
        case ID_PR_E5: case ID_PR_E6: case ID_PR_E7: case ID_PR_E8: case ID_PR_E9:
            if (code == EN_CHANGE && !g_pr_filling) g_pr_dirty = 1;
            return 0;
        case ID_RT_E0: case ID_RT_E1: case ID_RT_E2: case ID_RT_E3: case ID_RT_E4:
            if (code == EN_CHANGE && !g_rt_filling) g_rt_dirty = 1;
            return 0;
        case ID_AN_SCHED: do_schedule(); return 0;
        case ID_AN_UNSCHED: do_unschedule(); return 0;
        case ID_AN_WHEN: if (code == EN_CHANGE) update_announce(); return 0;
        case ID_AN_TEXT: case ID_AN_HEX: if (code == EN_CHANGE) update_announce(); return 0;
        case ID_AN_COLOUR:
            if (code == CBN_SELCHANGE) {
                EnableWindow(g_an_hex, SendMessageW(g_an_colour, CB_GETCURSEL, 0, 0) == AN_OTHER);
                update_announce();
            }
            return 0;
        case ID_AU_FILTER: if (code == EN_CHANGE) SetTimer(h, TM_AUDIT, 300, NULL); return 0;   /* after a pause in the typing */
        case ID_AU_REFRESH: fetch_audit(); return 0;
        case ID_TX_EDIT0: case ID_TX_EDIT1: if (code == EN_CHANGE) update_text_bytes(id - ID_TX_EDIT0); return 0;
        case ID_TX_SAVE0: case ID_TX_SAVE1: save_text(id - ID_TX_SAVE0); return 0;
        case ID_TX_REVERT0: case ID_TX_REVERT1: load_text(id - ID_TX_REVERT0); update_text_bytes(id - ID_TX_REVERT0); return 0;
        }
        break;
    }
    case WM_TIMER:
        if (wp == TM_FILES) timer_files();
        else if (wp == TM_POLL) { note_other_front(); poll_server(); sched_tick(); }
        else if (wp == TM_AUDIT) { KillTimer(h, TM_AUDIT); fetch_audit(); }
        else if (wp == TM_ACCOUNTS) { KillTimer(h, TM_ACCOUNTS); fetch_accounts(); show_acct(0); }
        else if (wp == TM_ITEMS) { KillTimer(h, TM_ITEMS); fetch_items(); }
        return 0;
    case WM_APP_LOG:
        log_flush();
        return 0;
    case WM_APP_PAGE:
        select_page((int)wp);
        return 0;
    case WM_APP_STATE:
        if (wp == 1) {
            if (g_state == ST_STARTING) g_state = ST_RUNNING;
            poll_server();
        } else {
            if (g_thread) { WaitForSingleObject(g_thread, INFINITE); CloseHandle(g_thread); g_thread = NULL; }
            const int failed = lp != 0;
            g_state = failed ? ST_FAILED : ST_STOPPED;
            g_have = 0;
            g_npl = 0;
            if (failed) gui_log("the server could not start (see above)");
            else gui_log("the server is stopped");
            if (g_closing) { DestroyWindow(h); return 0; }
            if (g_restart && !failed) { g_restart = 0; start_server(); }
            g_restart = 0;
        }
        update_header();
        update_players();
        refresh_admin(1);
        update_announce();
        update_settings_note();
        return 0;
    case WM_QUERYENDSESSION: return TRUE;
    case WM_ENDSESSION:
        if (wp) g_session_end = 1;
        return 0;
    case WM_CLOSE:
        if (g_closing) return 0;                             /* answered: it closes once the server has stopped */
        if (!g_session_end && g_ask) { ask_front(); return 0; }
        if (!g_session_end && (g_state == ST_RUNNING || g_state == ST_STARTING || g_state == ST_STOPPING)) {
            wchar_t t[240] = L"Closing this window stops the server. Close it?";
            if (g_have && g_st.players > 0)
                swprintf(t, 240, L"%d player%ls connected. Closing this window stops the server and disconnects them. Close it?",
                         g_st.players, g_st.players == 1 ? L" is" : L"s are");
            if (!ask(L"Close " APP_NAME L"?", t, NULL, 0, L"Close")) return 0;
        }
        /* asked again: the server may have stopped by itself while the question was open */
        if (g_state == ST_RUNNING || g_state == ST_STARTING || g_state == ST_STOPPING) {
            win_settings s;
            wchar_t err[200];
            if (controls_to_settings(&s, err, 200)) g_set.s = s;
            save_settings();
            g_closing = 1;
            if (g_state != ST_STOPPING) { g_quit = 1; g_state = ST_STOPPING; }
            update_header();
            return 0;
        }
        {
            win_settings s;
            wchar_t err[200];
            if (controls_to_settings(&s, err, 200)) g_set.s = s;
            save_settings();
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        tray_remove();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

/* ------------------------------------------------------------------------------------------ */
/* a crash leaves server_window_crash.txt in the data folder: what and where (file and line when
 * the .pdb is next to the exe, else offsets into the exe)                                     */

static void crash_write(const char *what, void **frames, int n) {
    wchar_t path[MAX_PATH + 40];
    swprintf(path, MAX_PATH + 40, L"%ls\\server_window_crash.txt", g_datadir);
    FILE *f = _wfopen(path, L"a");
    if (!f) return;
    char ts[40];
    stamp(ts, sizeof ts);
    fprintf(f, "%sInfinityPlus1 Server crashed: %s\n", ts, what);
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    const int sym = SymInitialize(proc, NULL, TRUE);
    const uintptr_t base = (uintptr_t)GetModuleHandleW(NULL);
    for (int i = 0; i < n; i++) {
        const DWORD64 a = (DWORD64)(uintptr_t)frames[i];
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
        memset(buf, 0, sizeof buf);
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 d = 0;
        IMAGEHLP_LINE64 ln = { sizeof ln };
        DWORD dl = 0;
        HMODULE mod = NULL;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)frames[i], &mod);
        char mname[MAX_PATH] = "?";
        if (mod) { GetModuleFileNameA(mod, mname, MAX_PATH); }
        const char *mn = strrchr(mname, '\\') ? strrchr(mname, '\\') + 1 : mname;
        fprintf(f, "  %2d  %s+0x%llx", i, mn, (unsigned long long)(a - (uintptr_t)(mod ? (uintptr_t)mod : base)));
        if (sym && SymFromAddr(proc, a, &d, si)) fprintf(f, "  %s+0x%llx", si->Name, (unsigned long long)d);
        if (sym && SymGetLineFromAddr64(proc, a, &dl, &ln)) fprintf(f, "  (%s:%lu)", ln.FileName, ln.LineNumber);
        fputc('\n', f);
    }
    fclose(f);
}
static void crash_invalid_parameter(const wchar_t *e, const wchar_t *fn, const wchar_t *file, unsigned line, uintptr_t r) {
    (void)e; (void)fn; (void)file; (void)line; (void)r;
    void *frames[48];
    const int n = CaptureStackBackTrace(1, 48, frames, NULL);
    crash_write("a C runtime function was given a bad argument", frames, n);
    TerminateProcess(GetCurrentProcess(), 3);
}
static LONG WINAPI crash_filter(EXCEPTION_POINTERS *ep) {
    void *frames[48];
    frames[0] = ep->ExceptionRecord->ExceptionAddress;
    const int n = 1 + CaptureStackBackTrace(0, 47, frames + 1, NULL);
    char what[80];
    snprintf(what, sizeof what, "exception 0x%08lX", (unsigned long)ep->ExceptionRecord->ExceptionCode);
    crash_write(what, frames, n);
    return EXCEPTION_CONTINUE_SEARCH;
}

/* ------------------------------------------------------------------------------------------ */

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmdline, int show) {
    (void)prev;
    g_behind = cmdline && wcsstr(cmdline, L"--behind") != NULL;
    note_other_front();
    g_inst = inst;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);   /* also set by the manifest */
    {   /* Windows 11 slows a program whose window is minimized or hidden: its 1 ms timer and its
         * speed (EcoQoS). The server must keep its pace while you play. */
        PROCESS_POWER_THROTTLING_STATE pt = { PROCESS_POWER_THROTTLING_CURRENT_VERSION };
        pt.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION;
        pt.StateMask = 0;
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt);
    }

    /* one window at a time: a second start brings the first to the front (in the tray it is minimized
     * too; restored, it takes its tray icon away itself) */
    HWND other = FindWindowW(CLASS_NAME, NULL);
    if (other) {
        if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
        SetForegroundWindow(other);
        return 0;
    }

    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES | ICC_TAB_CLASSES | ICC_LISTVIEW_CLASSES | ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);
    InitializeCriticalSection(&g_log_lock);

    srvw_defaults(&g_def);
    if (srvw_data_dir(g_datadir, MAX_PATH) != 0) _wgetcwd(g_datadir, MAX_PATH);
    SetCurrentDirectoryW(g_datadir);
    _set_invalid_parameter_handler(crash_invalid_parameter);
    SetUnhandledExceptionFilter(crash_filter);
    swprintf(g_ini, MAX_PATH + 40, L"%ls\\Plus1_window.ini", g_datadir);
    char ini_note[300] = "";   /* renamed after the project: server_window.ini -> Plus1_window.ini, every setting kept */
    {
        wchar_t old[MAX_PATH + 40];
        swprintf(old, MAX_PATH + 40, L"%ls\\server_window.ini", g_datadir);
        if (GetFileAttributesW(old) != INVALID_FILE_ATTRIBUTES) {
            if (GetFileAttributesW(g_ini) != INVALID_FILE_ATTRIBUTES)
                snprintf(ini_note, sizeof ini_note, "settings: Plus1_window.ini is used; the old server_window.ini beside it was left as it is (delete it when you like)");
            else if (MoveFileExW(old, g_ini, MOVEFILE_WRITE_THROUGH))
                snprintf(ini_note, sizeof ini_note, "settings: renamed server_window.ini to Plus1_window.ini (the new name; every setting kept)");
            else
                snprintf(ini_note, sizeof ini_note, "settings: could not rename server_window.ini to Plus1_window.ini (error %lu): rename it by hand", GetLastError());
        }
    }
    if (srvw_server_dir(g_srvdir, MAX_PATH + 16) != 0) wcscpy_s(g_srvdir, MAX_PATH + 16, g_datadir);
    load_settings();
    load_protect();
    load_acct();
    for (int i = 0; i < 2; i++) if (srvw_text_file(i, g_text_path[i], MAX_PATH + 40) != 0) g_text_path[i][0] = 0;

    WNDCLASSEXW wc = { sizeof wc };
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = NULL;                       /* WM_ERASEBKGND paints the background (light or dark) */
    wc.lpszClassName = CLASS_NAME;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
    RegisterClassExW(&wc);

    HWND w = CreateWindowExW(0, CLASS_NAME, APP_NAME, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                             CW_USEDEFAULT, CW_USEDEFAULT, 1000, 700, NULL, NULL, inst, NULL);
    if (!w) return 1;
    g_msg_taskbar = RegisterWindowMessageW(L"TaskbarCreated");
    ChangeWindowMessageFilterEx(w, g_msg_taskbar, MSGFLT_ALLOW, NULL);   /* run as administrator too */
    g_dpi = (int)GetDpiForWindow(w);
    make_fonts();
    create_controls();
    apply_fonts();
    apply_theme();
    settings_to_controls();
    for (int i = 0; i < 2; i++) { load_text(i); update_text_bytes(i); }
    refresh_admin(1);
    swprintf(g_sched_file, MAX_PATH + 40, L"%ls\\scheduled_announcements.txt", g_datadir);
    load_sched();
    show_sched(1);
    update_announce();
    wchar_t addr[600], b[800];
    local_addresses(addr, 600);
    swprintf(b, 800, L"This PC's addresses: %ls", addr);
    SetWindowTextW(g_l_addr, b);
    swprintf(b, 800, L"The server's data folder (player texts, bans, audit log): %ls", g_srvdir);
    SetWindowTextW(g_l_data, b);

    /* the size: as last time (96-dpi px), else most of the work area */
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int ww = g_set.win.right > 0 ? S(g_set.win.right) : S(1120), wh = g_set.win.bottom > 0 ? S(g_set.win.bottom) : S(760);
    if (ww > wa.right - wa.left) ww = wa.right - wa.left;
    if (wh > wa.bottom - wa.top) wh = wa.bottom - wa.top;
    int x = g_set.win.left, y = g_set.win.top;
    RECT want = { x, y, x + ww, y + wh };
    if (x == CW_USEDEFAULT || y == CW_USEDEFAULT || !MonitorFromRect(&want, MONITOR_DEFAULTTONULL)) {
        x = wa.left + (wa.right - wa.left - ww) / 2;
        y = wa.top + (wa.bottom - wa.top - wh) / 2;
    }
    SetWindowPos(w, NULL, x, y, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    {   /* the monitor it landed on may have another DPI */
        const int d = (int)GetDpiForWindow(w);
        if (d != g_dpi) { g_dpi = d; make_fonts(); apply_fonts(); }
    }
    show_page(g_set.page);
    layout();
    update_header();
    update_players();
    update_settings_note();
    ShowWindow(w, g_set.maximized ? SW_SHOWMAXIMIZED : show);
    UpdateWindow(w);
    SetTimer(w, TM_FILES, 1000, NULL);
    SetTimer(w, TM_POLL, 1000, NULL);
    gui_log("Server window: the server's commands go in the line below");
    if (ini_note[0]) gui_log(ini_note);
    if (g_set.s.autostart) start_server();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && GetKeyState(VK_CONTROL) < 0 &&
            (msg.hwnd == g_wnd || IsChild(g_wnd, msg.hwnd)) && IsWindowEnabled(g_wnd)) {
            select_page((g_page + (GetKeyState(VK_SHIFT) < 0 ? PG_COUNT - 1 : 1)) % PG_COUNT);   /* Ctrl+Tab, Ctrl+Shift+Tab */
            continue;
        }
        if (!IsDialogMessageW(g_wnd, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    return 0;
}
