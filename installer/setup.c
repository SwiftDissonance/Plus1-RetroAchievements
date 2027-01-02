/* InfinityPlus1_Setup.exe: installs the game (shown as the infinity sign and "+1")
 * from a single portable file.
 *
 * A window with four inputs: the Phantasy Star Portable 2 Infinity disc image, either already
 * English-patched or untranslated; for an untranslated one, the fan translation's English patch
 * (.xdelta), which setup applies itself (vcdiff.c); the US Phantasy Star Portable 2 disc image
 * (optional: English voices in the story movies and clips); and the install folder. Each is checked as it
 * is filled in: discs by their ID, the PSP2i disc's EBOOT against the code this build was
 * recompiled from, the patch by applying its first window to the disc. Install then unpacks the
 * game (appended to this exe by pack.c, see payload.h), puts the English disc in
 * the folder (copied, or patched straight into it), makes english_voices\ from the US disc
 * (voices_make.c), copies the PSP fonts from PPSSPP when it finds one, and makes the desktop
 * shortcuts (the game; the server window, "InfinityPlus1 Server.exe" next to InfinityPlus1.exe). An
 * install from before the rename (psp2i.exe, "PSP2i Server.exe", their shortcuts) is updated in place, and
 * so is one with the console server beside the game (it is server\infinityplus1-server.exe now;
 * its ini and data move with it). Nothing is downloaded;
 * nothing outside the install folder changes but the shortcuts. Run again on the same folder to
 * update: saves and settings stay.
 *
 * Discs and the patch next to this exe fill the boxes by themselves (keep it next to them).
 *
 * Without the window (tests, scripts):
 *   InfinityPlus1_Setup.exe /install /game <psp2i.iso> [/patch <english.xdelta>] [/us <us.iso>]
 *                   /dir <folder> [/noshortcut] [/noservershortcut] [/nobuildtools]
 * prints what it does and exits 0 (done), 1 (failed) or 2 (bad arguments or discs).
 * /noservershortcut: no server shortcut. /nobuildtools: after the build, delete Zig and its cache
 * (build\zig, build\work\zigcache; the window's "Keep the build tools" box unticked).
 *
 * An update, as the game starts it (port/host/update.c, main.c setup_start):
 *   InfinityPlus1_Setup.exe /update /dir <folder> [/wait <process id>]
 * the window, on an install that is there: waits for that process (the game) to end, installs without
 * a click, keeps the shortcuts and the build tools as they are, then starts the game and closes. When something
 * is wrong it stays open and says so. */
#define WIN32_LEAN_AND_MEAN
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define COBJMACROS
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <compressapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <uxtheme.h>
#include <vssym32.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "payload.h"
#include "plus1_version.h"   /* from VERSION (port/cmake/Version.cmake) */
#include "discs.h"
#include "voices.h"
#include "vcdiff.h"

#define PATHN 1024
#define WM_APP_LOG (WM_APP + 1)
#define WM_APP_PROGRESS (WM_APP + 2)
#define WM_APP_DONE (WM_APP + 3)

enum { F_GAME, F_PATCH, F_US, F_DIR, NF };
enum { K_NEUTRAL, K_OK, K_ERROR };
enum { ID_EDIT = 100, ID_BROWSE = 110, ID_INSTALL = 200, ID_CLOSE, ID_FOLDER, ID_SHORTCUT, ID_DETAILS, ID_SRVSHORTCUT, ID_KEEPTOOLS, ID_PHONE };
#define PHONE_FILE L"InfinityPlus1-Android.plus1"   /* the game's code for the Android app */

/* ---- state ---- */

static HWND g_wnd, g_edit[NF], g_browse[NF], g_status[NF], g_shortcut, g_srvshortcut, g_keeptools, g_phone, g_progress, g_log, g_install, g_close, g_folder;
static HWND g_line, g_details_btn;   /* the one-line status under the progress bar; Show / Hide details */
static int g_line_err, g_details;
static void layout(void);
static int g_kind[NF], g_ok[NF];
static int g_needs_patch;            /* the game disc is the untranslated one */
static HFONT g_font, g_bold, g_big;
static int g_dpi = 96;
static int g_cli;
static volatile LONG g_cancel;
static int g_update;                /* /update: starts and ends by itself */
static HANDLE g_wait_for;           /* the game that is still closing */
static ULONGLONG g_wait_until;
#define ID_UPDATE_TIMER 99
static int g_state;                 /* 0 ready, 1 installing, 2 done, 3 failed */
static int g_closing;
static HANDLE g_logfile = INVALID_HANDLE_VALUE;
static wchar_t g_done_dir[PATHN];

static wchar_t g_self[PATHN];
static payload_header g_hdr;
static payload_entry *g_ent;
static uint64_t g_payload_off;
static wchar_t g_payload_err[300];

typedef struct { wchar_t game[PATHN], patch[PATHN], us[PATHN], dir[PATHN]; int shortcut, server_shortcut, keep_tools, needs_patch, phone; } job;
static job g_job;

static int S(int x) { return MulDiv(x, g_dpi, 96); }

/* ---- text ---- */

/* The ANSI code page is UTF-8 here (setup.manifest), so the C library's file functions,
 * used by discs.c and voices_make.c, take any path in it. */
static char *to_acp(const wchar_t *w) {
    const int n = WideCharToMultiByte(CP_ACP, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = (char *)malloc(n > 0 ? (size_t)n : 1);
    if (s) { if (n > 0) WideCharToMultiByte(CP_ACP, 0, w, -1, s, n, NULL, NULL); else s[0] = 0; }
    return s;
}

static void from_acp(const char *s, wchar_t *out, int cap) {
    if (!MultiByteToWideChar(CP_ACP, 0, s, -1, out, cap)) out[0] = 0;
}

static void out_cli(const wchar_t *w) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS)) h = GetStdHandle(STD_OUTPUT_HANDLE);
    }
    if (!h || h == INVALID_HANDLE_VALUE) return;
    DWORD mode, n;
    if (GetConsoleMode(h, &mode)) { WriteConsoleW(h, w, (DWORD)wcslen(w), &n, NULL); WriteConsoleW(h, L"\r\n", 2, &n, NULL); return; }
    char buf[4096];
    const int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf - 2, NULL, NULL);
    if (k > 0) { buf[k - 1] = '\n'; WriteFile(h, buf, (DWORD)k, &n, NULL); }
}

static void log_to_file(const wchar_t *w) {
    if (g_logfile == INVALID_HANDLE_VALUE) return;
    char buf[4096];
    const int k = WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, sizeof buf - 3, NULL, NULL);
    if (k > 0) { DWORD n; buf[k - 1] = '\r'; buf[k] = '\n'; WriteFile(g_logfile, buf, (DWORD)k + 1, &n, NULL); }
}

/* A line for the log box (from any thread), the console in /install mode, and setup_log.txt. */
static void logw(int error, const wchar_t *fmt, ...) {
    wchar_t buf[2048];
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf_s(buf, 2048, _TRUNCATE, fmt, ap);
    va_end(ap);
    log_to_file(buf);
    if (g_cli) out_cli(buf);
    else if (g_wnd) PostMessageW(g_wnd, WM_APP_LOG, (WPARAM)error, (LPARAM)_wcsdup(buf));
}

static void progress(double f) {
    if (!g_cli && g_wnd) PostMessageW(g_wnd, WM_APP_PROGRESS, (WPARAM)(f < 0 ? 0 : f > 1 ? 1000 : (int)(f * 1000)), 0);
}

static void voices_line(void *user, int error, const char *line) {
    (void)user;
    wchar_t w[1600];
    from_acp(line, w, 1600);
    logw(error, L"%ls", w);
}

/* ---- paths ---- */

static void trim_path(wchar_t *p) {
    size_t n = wcslen(p);
    while (n && (p[n - 1] == L' ' || p[n - 1] == L'"' || p[n - 1] == L'\t')) p[--n] = 0;
    size_t s = 0;
    while (p[s] == L' ' || p[s] == L'"' || p[s] == L'\t') s++;
    if (s) memmove(p, p + s, (n - s + 1) * sizeof *p);
    n = wcslen(p);
    while (n > 3 && (p[n - 1] == L'\\' || p[n - 1] == L'/')) p[--n] = 0;
}

static int file_exists(const wchar_t *p) {
    const DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

static int dir_exists(const wchar_t *p) {
    const DWORD a = GetFileAttributesW(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static uint64_t file_size(const wchar_t *p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p, GetFileExInfoStandard, &d)) return 0;
    return (uint64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow;
}

/* The folder part of a file path, into out. */
static void parent_of(const wchar_t *p, wchar_t *out, size_t cap) {
    wcsncpy_s(out, cap, p, _TRUNCATE);
    wchar_t *s = wcsrchr(out, L'\\'), *t = wcsrchr(out, L'/');
    if (t > s) s = t;
    if (s) *s = 0;
}

static const wchar_t *name_of(const wchar_t *p) {
    const wchar_t *s = wcsrchr(p, L'\\'), *t = wcsrchr(p, L'/');
    if (t > s) s = t;
    return s ? s + 1 : p;
}

static int same_dir(const wchar_t *a, const wchar_t *b) {
    wchar_t fa[PATHN], fb[PATHN];
    if (!GetFullPathNameW(a, PATHN, fa, NULL) || !GetFullPathNameW(b, PATHN, fb, NULL)) return 0;
    trim_path(fa);
    trim_path(fb);
    return _wcsicmp(fa, fb) == 0;
}

/* Can the game (which opens files with ANSI names) use this path? */
static int path_is_ansi(const wchar_t *p) {
    BOOL lost = FALSE;
    char tmp[PATHN * 3];
    if (GetACP() == CP_UTF8) {
        for (const wchar_t *c = p; *c; c++) if (*c > 127) return 0;     /* the game itself runs in the legacy code page */
        return 1;
    }
    WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, p, -1, tmp, sizeof tmp, NULL, &lost);
    return !lost;
}

/* ---- the payload (appended to this exe) ---- */

static int read_at(HANDLE f, uint64_t off, void *dst, DWORD n) {
    LARGE_INTEGER li;
    li.QuadPart = (LONGLONG)off;
    DWORD got = 0;
    return SetFilePointerEx(f, li, NULL, FILE_BEGIN) && ReadFile(f, dst, n, &got, NULL) && got == n;
}

static int load_payload(void) {
    GetModuleFileNameW(NULL, g_self, PATHN);
    HANDLE f = CreateFileW(g_self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) { wcscpy_s(g_payload_err, 300, L"cannot read the setup program itself"); return -1; }
    LARGE_INTEGER size;
    payload_trailer tr;
    int ok = GetFileSizeEx(f, &size) && size.QuadPart > (LONGLONG)sizeof tr &&
             read_at(f, (uint64_t)size.QuadPart - sizeof tr, &tr, sizeof tr) && !memcmp(tr.magic, TRAILER_MAGIC, 16);
    ok = ok && read_at(f, tr.payload_offset, &g_hdr, sizeof g_hdr) && !memcmp(g_hdr.magic, PAYLOAD_MAGIC, 8) &&
         g_hdr.version == PAYLOAD_VERSION && g_hdr.count > 0 && g_hdr.count < 100000;
    if (ok) {
        g_payload_off = tr.payload_offset;
        g_ent = (payload_entry *)calloc(g_hdr.count, sizeof *g_ent);
        ok = g_ent && read_at(f, g_payload_off + sizeof g_hdr, g_ent, (DWORD)(g_hdr.count * sizeof *g_ent));
    }
    CloseHandle(f);
    if (!ok) wcscpy_s(g_payload_err, 300, L"this setup program carries no game files (it was not made with build_setup_exe.bat)");
    return ok ? 0 : -1;
}

/* ---- checking the inputs ---- */

/* Is the disc the untranslated one (NPJH-50332, its EBOOT still encrypted)? */
static int is_untranslated(const char *iso) {
    FILE *f = fopen(iso, "rb");
    if (!f) return 0;
    int64_t off;
    uint32_t size;
    char magic[4] = { 0 };
    int r = 0;
    if (disc_find(f, "PSP_GAME/SYSDIR/EBOOT.BIN", &off, &size) == 0 && _fseeki64(f, off, SEEK_SET) == 0 && fread(magic, 1, 4, f) == 4)
        r = !memcmp(magic, "~PSP", 4);
    fclose(f);
    return r;
}

/* `*needs_patch`: 1 for the untranslated disc (setup applies the English patch to it). */
static int check_game(const wchar_t *p, int *needs_patch, wchar_t *msg, size_t cap) {
    *needs_patch = 0;
    if (!p[0]) { swprintf(msg, cap, L"Required: your Phantasy Star Portable 2 Infinity disc image, English-patched or untranslated."); return K_NEUTRAL; }
    if (!file_exists(p)) { swprintf(msg, cap, L"There is no such file."); return K_ERROR; }
    char *a = to_acp(p), id[16], why[300];
    int k = K_ERROR;
    if (!a || disc_id(a, id, sizeof id) != 0) swprintf(msg, cap, L"This is not a PSP disc image.");
    else if (!strcmp(id, DISC_ID_PSP2US)) swprintf(msg, cap, L"This is the US Phantasy Star Portable 2: it goes in box 3.");
    else if (strcmp(id, DISC_ID_PSP2I)) swprintf(msg, cap, L"This is %hs, not Phantasy Star Portable 2 Infinity (%hs).", id, DISC_ID_PSP2I);
    else if (is_untranslated(a)) {
        swprintf(msg, cap, L"OK: Phantasy Star Portable 2 Infinity, untranslated (%.1f GB). Box 2's patch makes an English copy of it.",
                 file_size(p) / 1073741824.0);
        *needs_patch = 1;
        k = K_OK;
    } else if (disc_check_eboot(a, g_hdr.code_lo, g_hdr.code_hi, g_hdr.code_hash, why, sizeof why) != 0) swprintf(msg, cap, L"This disc image %hs.", why);
    else { swprintf(msg, cap, L"OK: Phantasy Star Portable 2 Infinity, English-patched (%.1f GB).", file_size(p) / 1073741824.0); k = K_OK; }
    free(a);
    return k;
}

/* The English patch: needed for the untranslated disc only. Checked by applying its first
 * window to the disc (a wrong patch or a different copy of the disc shows at once). */
static int check_patch(const wchar_t *p, const wchar_t *game, int game_ok, int needs, int *ok, wchar_t *msg, size_t cap) {
    *ok = 0;
    if (!game_ok || !needs) {
        *ok = 1;
        if (!game_ok) swprintf(msg, cap, L"Only for an untranslated disc in box 1: the fan translation's English patch (.xdelta).");
        else swprintf(msg, cap, L"Not needed: the disc in box 1 is English-patched already%ls.", p[0] ? L" (this file is left alone)" : L"");
        return K_NEUTRAL;
    }
    if (!p[0]) { swprintf(msg, cap, L"Required for the untranslated disc: the English patch (PSPo2 Infinity English v2.xdelta)."); return K_NEUTRAL; }
    if (!file_exists(p)) { swprintf(msg, cap, L"There is no such file."); return K_ERROR; }
    char app[600], err[300];
    if (vcdiff_info(p, app, sizeof app, err, sizeof err) != 0) { swprintf(msg, cap, L"This file %hs.", err); return K_ERROR; }
    if (vcdiff_apply(game, p, NULL, 1, NULL, NULL, err, sizeof err) != 0) { swprintf(msg, cap, L"This patch can't be used: %hs.", err); return K_ERROR; }
    /* xdelta3's header: "<target>//<source>/": name the disc it was made for */
    const char *src = strstr(app, "//");
    char made[300] = "";
    if (src) {
        snprintf(made, sizeof made, "%s", src + 2);
        size_t n = strlen(made);
        if (n && (made[n - 1] == '/' || made[n - 1] == '\\')) made[n - 1] = 0;
        const char *b = strrchr(made, '\\'), *f = strrchr(made, '/');
        if (f > b) b = f;
        if (b) memmove(made, b + 1, strlen(b + 1) + 1);
    }
    swprintf(msg, cap, made[0] ? L"OK: the English patch, and it fits this disc (made for %hs)." : L"OK: the English patch, and it fits this disc.%hs", made);
    *ok = 1;
    return K_OK;
}

/* An English-patched PSP2i disc already in the install folder (from an earlier install), into out. */
static int find_patched_iso(const wchar_t *dir, wchar_t *out, size_t cap) {
    wchar_t pat[PATHN], path[PATHN];
    swprintf(pat, PATHN, L"%ls\\*.iso", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        swprintf(path, PATHN, L"%ls\\%ls", dir, fd.cFileName);
        char *a = to_acp(path), why[300];
        if (a && disc_is_psp2i(a) && disc_check_eboot(a, g_hdr.code_lo, g_hdr.code_hi, g_hdr.code_hash, why, sizeof why) == 0) {
            wcsncpy_s(out, cap, path, _TRUNCATE);
            found = 1;
        }
        free(a);
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static int check_us(const wchar_t *p, wchar_t *msg, size_t cap) {
    if (!p[0]) { swprintf(msg, cap, L"Optional. Without it the story movies (with the fan subtitles) and voice clips stay in Japanese."); return K_NEUTRAL; }
    if (!file_exists(p)) { swprintf(msg, cap, L"There is no such file."); return K_ERROR; }
    char *a = to_acp(p), id[16];
    int k = K_ERROR;
    if (!a || disc_id(a, id, sizeof id) != 0) swprintf(msg, cap, L"This is not a PSP disc image.");
    else if (!strcmp(id, DISC_ID_PSP2I)) swprintf(msg, cap, L"This is Phantasy Star Portable 2 Infinity: it goes in box 1.");
    else if (!strcmp(id, "NPJH-50043")) swprintf(msg, cap, L"This is the Japanese PSP2: the English voices come from the US release (%hs).", DISC_ID_PSP2US);
    else if (strcmp(id, DISC_ID_PSP2US)) swprintf(msg, cap, L"This is %hs, not the US Phantasy Star Portable 2 (%hs).", id, DISC_ID_PSP2US);
    else { swprintf(msg, cap, L"OK: Phantasy Star Portable 2 (US). The %d story movies and %d voice clips will play in English.", voices_movie_count(), voices_clip_count()); k = K_OK; }
    free(a);
    return k;
}

static int check_dir(const wchar_t *p, const wchar_t *game, int needs_patch, int with_us, wchar_t *msg, size_t cap) {
    if (!p[0]) { swprintf(msg, cap, L"Required: the folder to install into."); return K_NEUTRAL; }
    const int absolute = (iswalpha(p[0]) && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/')) || (p[0] == L'\\' && p[1] == L'\\');
    if (!absolute) { swprintf(msg, cap, L"Give a full path, such as C:\\Games\\InfinityPlus1."); return K_ERROR; }
    if (!path_is_ansi(p)) { swprintf(msg, cap, L"The game can't open paths with these characters: pick a plain one, such as C:\\Games\\InfinityPlus1."); return K_ERROR; }
    if (file_exists(p)) { swprintf(msg, cap, L"That is a file, not a folder."); return K_ERROR; }
    wchar_t exe[PATHN];
    swprintf(exe, PATHN, L"%ls\\InfinityPlus1.exe", p);
    int update = file_exists(exe);
    swprintf(exe, PATHN, L"%ls\\psp2i.exe", p);       /* an install from before the rename */
    update = update || file_exists(exe);
    /* the space it needs: the game and its build kit, the build (game code, objects, Zig's cache: about
       1 GB while it builds), the disc unless it is in the folder already, the voices */
    uint64_t need = g_hdr.total_size + 1100ull * 1048576;
    if (game[0] && file_exists(game)) {
        wchar_t gdir[PATHN], there[PATHN];
        parent_of(game, gdir, PATHN);
        swprintf(there, PATHN, L"%ls\\%ls", p, name_of(game));
        if (needs_patch) { if (!find_patched_iso(p, there, PATHN)) need += file_size(game) + 16ull * 1048576; }   /* the patched copy */
        else if (!same_dir(gdir, p) && file_size(there) != file_size(game)) need += file_size(game);
    }
    if (with_us) need += 300ull * 1048576;
    wchar_t probe[PATHN];
    wcsncpy_s(probe, PATHN, p, _TRUNCATE);
    while (!dir_exists(probe) && wcslen(probe) > 3) { wchar_t up[PATHN]; parent_of(probe, up, PATHN); if (!wcscmp(up, probe)) break; wcscpy_s(probe, PATHN, up); }
    if (wcslen(probe) == 2 && probe[1] == L':') wcscat_s(probe, PATHN, L"\\");
    ULARGE_INTEGER free_b;
    const int have_free = GetDiskFreeSpaceExW(probe, &free_b, NULL, NULL);
    if (have_free && free_b.QuadPart < need) {
        swprintf(msg, cap, L"Not enough space there: it needs %.1f GB and %.1f GB is free.", need / 1073741824.0, free_b.QuadPart / 1073741824.0);
        return K_ERROR;
    }
    swprintf(msg, cap, L"%ls Needs %.1f GB%ls.",
             update ? L"OK: updates the \x221E+1 there (saves and settings stay)." :
             dir_exists(p) ? L"OK: the folder is there." : L"OK: the folder will be made.",
             need / 1073741824.0, have_free ? L"" : L" (free space unknown)");
    if (have_free) {
        size_t n = wcslen(msg);
        swprintf(msg + n - 1, cap - n + 1, L", %.1f GB free.", free_b.QuadPart / 1073741824.0);
    }
    return K_OK;
}

/* ---- installing ---- */

static int mkdirs(const wchar_t *p) {
    const int r = SHCreateDirectoryExW(NULL, p, NULL);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

static int unpack(const wchar_t *dir) {
    HANDLE self = CreateFileW(g_self, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (self == INVALID_HANDLE_VALUE) { logw(1, L"Cannot read the setup program itself."); return -1; }
    DECOMPRESSOR_HANDLE dec = NULL;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, NULL, &dec)) { CloseHandle(self); logw(1, L"Windows' decompressor is not available (Windows 8 or later is needed)."); return -1; }
    uint64_t done = 0;
    int bad = 0, kept = 0;
    for (uint32_t i = 0; i < g_hdr.count && !g_cancel && !bad; i++) {
        const payload_entry *e = &g_ent[i];
        wchar_t rel[260], dst[PATHN], part[PATHN + 8], parent[PATHN];
        if (!MultiByteToWideChar(CP_UTF8, 0, e->path, -1, rel, 260)) { bad = 1; break; }
        for (wchar_t *c = rel; *c; c++) if (*c == L'/') *c = L'\\';
        swprintf(dst, PATHN, L"%ls\\%ls", dir, rel);
        if ((e->flags & PF_KEEP) && file_exists(dst)) { kept++; done += e->size; continue; }
        parent_of(dst, parent, PATHN);
        mkdirs(parent);
        uint8_t *z = (uint8_t *)malloc(e->packed ? (size_t)e->packed : 1);
        uint8_t *b = e->method == PM_LZMS ? (uint8_t *)malloc(e->size ? (size_t)e->size : 1) : z;
        SIZE_T got = 0;
        int ok = z && b && read_at(self, g_payload_off + e->offset, z, (DWORD)e->packed);
        if (ok && e->method == PM_LZMS) ok = Decompress(dec, z, (SIZE_T)e->packed, b, (SIZE_T)e->size, &got) && got == e->size;
        if (!ok) { logw(1, L"The setup program is damaged (%hs). Get a fresh copy of InfinityPlus1_Setup.exe.", e->path); bad = 1; }
        if (ok) {
            swprintf(part, PATHN + 8, L"%ls.part", dst);
            HANDLE o = CreateFileW(part, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
            DWORD w = 0;
            ok = o != INVALID_HANDLE_VALUE && WriteFile(o, b, (DWORD)e->size, &w, NULL) && w == e->size;
            if (o != INVALID_HANDLE_VALUE) CloseHandle(o);
            if (ok && !MoveFileExW(part, dst, MOVEFILE_REPLACE_EXISTING)) {
                DeleteFileW(part);
                logw(1, L"Cannot replace %ls: is the game running? Close it, then install again.", dst);
                bad = 1;
            } else if (!ok) {
                DeleteFileW(part);
                logw(1, L"Cannot write %ls.", dst);
                bad = 1;
            }
        }
        if (b != z) free(b);
        free(z);
        done += e->size;
        progress(0.10 * (double)done / (double)(g_hdr.total_size ? g_hdr.total_size : 1));
    }
    CloseDecompressor(dec);
    CloseHandle(self);
    if (!bad && !g_cancel) logw(0, L"Game files: %u unpacked%ls.", g_hdr.count - kept, kept ? L" (your edited settings kept)" : L"");
    return bad || g_cancel ? -1 : 0;
}

static DWORD CALLBACK copy_progress(LARGE_INTEGER total, LARGE_INTEGER done, LARGE_INTEGER s1, LARGE_INTEGER s2,
                                    DWORD n, DWORD reason, HANDLE a, HANDLE b, LPVOID user) {
    (void)s1; (void)s2; (void)n; (void)reason; (void)a; (void)b; (void)user;
    if (total.QuadPart) progress(0.10 + 0.30 * (double)done.QuadPart / (double)total.QuadPart);
    return g_cancel ? PROGRESS_CANCEL : PROGRESS_CONTINUE;
}

static int copy_disc(const wchar_t *game, const wchar_t *dir) {
    wchar_t gdir[PATHN], dst[PATHN], part[PATHN + 8];
    parent_of(game, gdir, PATHN);
    if (same_dir(gdir, dir)) { logw(0, L"The game disc is in the install folder already."); return 0; }
    swprintf(dst, PATHN, L"%ls\\%ls", dir, name_of(game));
    if (file_exists(dst) && file_size(dst) == file_size(game)) { logw(0, L"The game disc is there already: %ls", name_of(game)); return 0; }
    logw(0, L"Copying the game disc (%.1f GB): %ls", file_size(game) / 1073741824.0, name_of(game));
    swprintf(part, PATHN + 8, L"%ls.part", dst);
    if (!CopyFileExW(game, part, copy_progress, NULL, NULL, 0)) {
        DeleteFileW(part);
        if (!g_cancel) logw(1, L"Could not copy the disc (error %lu).", GetLastError());
        return -1;
    }
    if (!MoveFileExW(part, dst, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(part); logw(1, L"Could not put the disc in place (error %lu).", GetLastError()); return -1; }
    return 0;
}

/* Another PSP2i disc in the folder besides `keep`: the game takes the first by name. */
static void note_other_discs(const wchar_t *dir, const wchar_t *keep) {
    wchar_t pat[PATHN], other[PATHN];
    swprintf(pat, PATHN, L"%ls\\*.iso", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (!_wcsicmp(fd.cFileName, keep)) continue;
        swprintf(other, PATHN, L"%ls\\%ls", dir, fd.cFileName);
        char *a = to_acp(other);
        if (a && disc_is_psp2i(a)) logw(1, L"Note: %ls is in the folder too. The game uses the first PSP2i disc by name; delete the one you don't want.", fd.cFileName);
        free(a);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static int patch_progress(void *user, uint64_t done, uint64_t total) {
    (void)user;
    if (total) progress(0.10 + 0.30 * (double)done / (double)total);
    return g_cancel != 0;
}

/* The untranslated disc + the English patch -> the English disc, written straight into the
 * folder (the source disc is only read). Checked window by window, then its EBOOT. */
static const wchar_t ENGLISH_ISO[] = L"Phantasy Star Portable 2 Infinity (English).iso";

static int patch_disc(const wchar_t *game, const wchar_t *patch, const wchar_t *dir) {
    wchar_t have[PATHN], dst[PATHN], part[PATHN + 8];
    if (find_patched_iso(dir, have, PATHN)) { logw(0, L"An English-patched disc is in the folder already: %ls", name_of(have)); return 0; }
    swprintf(dst, PATHN, L"%ls\\%ls", dir, ENGLISH_ISO);
    swprintf(part, PATHN + 8, L"%ls.part", dst);
    logw(0, L"Applying the English patch to %ls ...", name_of(game));
    char err[300];
    if (vcdiff_apply(game, patch, part, 0, patch_progress, NULL, err, sizeof err) != 0) {
        DeleteFileW(part);
        if (!g_cancel) logw(1, L"Could not apply the English patch: %hs.", err);
        return -1;
    }
    char *a = to_acp(part), why[300];
    const int ok = a && disc_check_eboot(a, g_hdr.code_lo, g_hdr.code_hi, g_hdr.code_hash, why, sizeof why) == 0;
    free(a);
    if (!ok) {
        DeleteFileW(part);
        logw(1, L"The patched disc is not the version this build needs (%hs). Use the English patch v2.", why);
        return -1;
    }
    if (!MoveFileExW(part, dst, MOVEFILE_REPLACE_EXISTING)) { DeleteFileW(part); logw(1, L"Could not put the disc in place (error %lu).", GetLastError()); return -1; }
    logw(0, L"English disc made and checked: %ls (%.1f GB).", ENGLISH_ISO, file_size(dst) / 1073741824.0);
    return 0;
}

/* ---- building the game code on this PC ----
 * The setup carries no code made from the game: it carries the build kit (our code, prebuilt) and
 * Zig, unpacked into <dir>\build\kit and <dir>\build\zig. Here the EBOOT is read from the player's
 * English disc in the install folder, allegrexrecomp emits the game code from it in parts, Zig
 * compiles them (as many at once as RAM and cores allow) and links InfinityPlus1.exe. Everything it
 * writes stays in <dir>\build\work (Zig's caches too). An update with the same EBOOT and the same
 * setup build keeps the exe. */
#define BUILD_JOB_RAM (1536ull << 20)       /* about what one Zig compile of a part needs */
#define MAX_KIDS 64

static HANDLE g_kids[MAX_KIDS];
static int g_nkids;

/* Start a program, its output into `logpath`. 0 = started (g_kids gets its handle). */
static int start_kid(const wchar_t *cmd, const wchar_t *cwd, const wchar_t *logpath, HANDLE *proc) {
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE lf = CreateFileW(logpath, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (lf == INVALID_HANDLE_VALUE) { logw(1, L"Cannot write %ls (error %lu).", logpath, GetLastError()); return -1; }
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = NULL;
    si.hStdOutput = lf;
    si.hStdError = lf;
    wchar_t *c = _wcsdup(cmd);
    const BOOL ok = c && CreateProcessW(NULL, c, NULL, NULL, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, NULL, cwd, &si, &pi);
    const DWORD e = GetLastError();
    free(c);
    CloseHandle(lf);
    if (!ok) { logw(1, L"Cannot start %ls (error %lu).", cmd, e); return -1; }
    CloseHandle(pi.hThread);
    *proc = pi.hProcess;
    if (g_nkids < MAX_KIDS) g_kids[g_nkids++] = pi.hProcess;
    return 0;
}

static void forget_kid(HANDLE h) {
    for (int i = 0; i < g_nkids; i++) if (g_kids[i] == h) { g_kids[i] = g_kids[--g_nkids]; break; }
    CloseHandle(h);
}

static void stop_kids(void) {
    for (int i = 0; i < g_nkids; i++) { TerminateProcess(g_kids[i], 1); WaitForSingleObject(g_kids[i], 5000); CloseHandle(g_kids[i]); }
    g_nkids = 0;
}

/* The last lines of a log, into setup_log.txt and the details (why a step failed). */
static void log_tail(const wchar_t *logpath) {
    HANDLE f = CreateFileW(logpath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER sz;
    char buf[2049];
    DWORD n = 0;
    if (GetFileSizeEx(f, &sz)) {
        LARGE_INTEGER at;
        at.QuadPart = sz.QuadPart > 2048 ? sz.QuadPart - 2048 : 0;
        SetFilePointerEx(f, at, NULL, FILE_BEGIN);
        ReadFile(f, buf, 2048, &n, NULL);
    }
    CloseHandle(f);
    buf[n] = 0;
    logw(1, L"  (%ls, the end:)", name_of(logpath));
    for (char *line = strtok(buf, "\r\n"); line; line = strtok(NULL, "\r\n")) logw(1, L"  %hs", line);
}

/* Run one program to its end. 0 = it exited 0. */
static int run_kid(const wchar_t *what, const wchar_t *cmd, const wchar_t *cwd, const wchar_t *logpath) {
    HANDLE p;
    if (start_kid(cmd, cwd, logpath, &p) != 0) return -1;
    while (WaitForSingleObject(p, 250) == WAIT_TIMEOUT)
        if (g_cancel) { stop_kids(); return -1; }
    DWORD code = 1;
    GetExitCodeProcess(p, &code);
    forget_kid(p);
    if (code != 0) { logw(1, L"%ls failed (exit code %lu).", what, code); log_tail(logpath); return -1; }
    return 0;
}

static uint64_t fnv64(const uint8_t *p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

/* The player's EBOOT from the disc image, checked: decrypted, and the version this setup is for. */
static uint8_t *read_eboot(const wchar_t *iso, uint32_t *len) {
    FILE *f = _wfopen(iso, L"rb");
    int64_t off = 0;
    uint32_t size = 0;
    uint8_t *b = NULL;
    if (!f || disc_find(f, "PSP_GAME/SYSDIR/EBOOT.BIN", &off, &size) != 0 || size < 64 || !(b = (uint8_t *)malloc(size)) ||
        _fseeki64(f, off, SEEK_SET) != 0 || fread(b, 1, size, f) != size) {
        if (f) fclose(f);
        free(b);
        logw(1, L"Cannot read the game's EBOOT.BIN from %ls.", name_of(iso));
        return NULL;
    }
    fclose(f);
    if (!memcmp(b, "~PSP", 4)) {
        logw(1, L"The EBOOT.BIN on %ls is still encrypted, so the game code cannot be made from it. "
                L"Use an English-patched disc image (or the untranslated one with the English patch v2).", name_of(iso));
        free(b);
        return NULL;
    }
    uint64_t h = 0;
    if (memcmp(b, "\x7f" "ELF", 4) != 0 || disc_code_hash(b, size, g_hdr.code_lo, g_hdr.code_hi, &h) != 0 || h != g_hdr.code_hash) {
        logw(1, L"The EBOOT.BIN on %ls is not the version this setup is made for.", name_of(iso));
        free(b);
        return NULL;
    }
    *len = size;
    return b;
}

static int write_file(const wchar_t *p, const void *b, size_t n) {
    HANDLE o = CreateFileW(p, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD w = 0;
    const int ok = o != INVALID_HANDLE_VALUE && WriteFile(o, b, (DWORD)n, &w, NULL) && w == n;
    if (o != INVALID_HANDLE_VALUE) CloseHandle(o);
    return ok ? 0 : -1;
}

static void delete_matching(const wchar_t *dir, const wchar_t *pattern) {
    wchar_t pat[PATHN], p[PATHN];
    swprintf(pat, PATHN, L"%ls\\%ls", dir, pattern);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        swprintf(p, PATHN, L"%ls\\%ls", dir, fd.cFileName);
        DeleteFileW(p);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

typedef struct { wchar_t name[MAX_PATH]; uint64_t size; } src_file;
static int by_size_desc(const void *a, const void *b) {
    const uint64_t x = ((const src_file *)a)->size, y = ((const src_file *)b)->size;
    return x < y ? 1 : x > y ? -1 : 0;
}

static double since(ULONGLONG t0) { return (double)(GetTickCount64() - t0) / 1000.0; }

/* Progress 0.40 .. 0.90. 0 = InfinityPlus1.exe is built (or kept), -1 = failed (said why). phone: the game's code for
 * the Android app instead (ARM64), as build_game.sh --android does. */
static int build_game(const wchar_t *dir, const wchar_t *iso, int phone) {
    const wchar_t *const made = phone ? PHONE_FILE : L"InfinityPlus1.exe";
    char abi[40] = "";
    wchar_t kit[PATHN], zig[PATHN], work[PATHN], gen[PATHN], obj[PATHN], logs[PATHN], cache[PATHN], p[PATHN], stamp_path[PATHN];
    swprintf(kit, PATHN, L"%ls\\build\\kit", dir);
    swprintf(zig, PATHN, L"%ls\\build\\zig\\zig.exe", dir);
    swprintf(work, PATHN, L"%ls\\build\\work", dir);
    swprintf(gen, PATHN, L"%ls\\gen", work);
    swprintf(obj, PATHN, L"%ls\\obj", work);
    swprintf(logs, PATHN, L"%ls\\logs", work);
    swprintf(cache, PATHN, L"%ls\\zigcache", work);
    swprintf(stamp_path, PATHN, L"%ls\\%ls", work, phone ? L"built_phone.txt" : L"built.txt");
    if (phone) {                               /* an app's update needs a new one only when the two would not fit */
        swprintf(p, PATHN, L"%ls\\android\\abi.txt", kit);
        FILE *a = _wfopen(p, L"rb");
        if (a) { const size_t n = fread(abi, 1, sizeof abi - 1, a); abi[n] = 0; fclose(a); }
        if (strlen(abi) != 16) { logw(1, L"The build kit has no Android part: the setup program is damaged."); return -1; }
    }
    swprintf(p, PATHN, L"%ls\\bin\\allegrexrecomp.exe", kit);
    if (!file_exists(p) || !file_exists(zig)) { logw(1, L"The build kit is missing from %ls\\build: the setup program is damaged.", dir); return -1; }
    if (!mkdirs(gen) || !mkdirs(obj) || !mkdirs(logs) || !mkdirs(cache)) { logw(1, L"Cannot make %ls.", work); return -1; }

    ULONGLONG t0 = GetTickCount64();
    uint32_t elen = 0;
    uint8_t *eboot = read_eboot(iso, &elen);
    if (!eboot) return -1;
    char stamp[200];
    snprintf(stamp, sizeof stamp, "eboot %016llX, %s %s\r\n", (unsigned long long)fnv64(eboot, elen), phone ? "phone" : "setup", phone ? abi : g_hdr.built);
    swprintf(p, PATHN, L"%ls\\%ls", dir, made);
    {
        char have[200] = "";
        FILE *s = _wfopen(stamp_path, L"rb");
        if (s) { size_t n = fread(have, 1, sizeof have - 1, s); have[n] = 0; fclose(s); }
        if (file_exists(p) && !strcmp(have, stamp)) {
            free(eboot);
            logw(0, L"The game code is unchanged (the same EBOOT and setup): %ls kept.", made);
            return 0;
        }
    }
    DeleteFileW(stamp_path);
    swprintf(p, PATHN, L"%ls\\EBOOT.BIN", work);
    const int wr = write_file(p, eboot, elen);
    free(eboot);
    if (wr != 0) { logw(1, L"Cannot write %ls.", p); return -1; }

    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    MEMORYSTATUSEX ms;
    ms.dwLength = sizeof ms;
    GlobalMemoryStatusEx(&ms);
    int cores = (int)si.dwNumberOfProcessors;
    if (cores < 1) cores = 1;
    int jobs = (int)(ms.ullAvailPhys / BUILD_JOB_RAM);
    if (jobs > cores) jobs = cores;
    if (jobs < 1) jobs = 1;
    int parts = cores < 12 ? 12 : cores > 32 ? 32 : cores;   /* small parts keep each compile near 1.5 GB */
    if (phone) logw(0, L"The phone's game file, a few minutes more:");
    logw(0, L"Building the game code on this PC: %d processors, %.1f GB of memory free: %d compiles at a time.",
         cores, ms.ullAvailPhys / 1073741824.0, jobs);
    progress(0.40);

    /* 1. Emit */
    delete_matching(gen, L"*.c");
    delete_matching(gen, L"*.h");
    delete_matching(obj, L"*.o");
    wchar_t cmd[8192], lp[PATHN];
    swprintf(cmd, 8192, L"\"%ls\\bin\\allegrexrecomp.exe\" emit \"%ls\\EBOOT.BIN\" \"%ls\" recomp --hooks \"%ls\\inputs\\hooks.txt\" "
             L"--fixes \"%ls\\inputs\\fixes.txt\" --switches \"%ls\\inputs\\switches.txt\" --fps30 \"%ls\\inputs\\fps30.txt\" "
             L"--siteload \"%ls\\inputs\\siteload.txt\" --hook-all --parts %d",
             kit, work, gen, kit, kit, kit, kit, kit, parts);
    swprintf(lp, PATHN, L"%ls\\emit.txt", logs);
    ULONGLONG t = GetTickCount64();
    if (run_kid(L"Making the game code (allegrexrecomp)", cmd, work, lp) != 0) return -1;
    logw(0, L"Game code made from your EBOOT (%.1f s).", since(t));
    progress(0.43);

    /* 2. Compile, `jobs` at a time, the largest first */
    src_file *src = NULL;
    int nsrc = 0;
    {
        wchar_t pat[PATHN];
        swprintf(pat, PATHN, L"%ls\\*.c", gen);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                src_file *n2 = (src_file *)realloc(src, (size_t)(nsrc + 1) * sizeof *src);
                if (!n2) break;
                src = n2;
                wcsncpy_s(src[nsrc].name, MAX_PATH, fd.cFileName, _TRUNCATE);
                src[nsrc].size = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
                nsrc++;
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }
    if (!nsrc) { logw(1, L"allegrexrecomp made no game code."); free(src); return -1; }
    qsort(src, (size_t)nsrc, sizeof *src, by_size_desc);
    SetEnvironmentVariableW(L"ZIG_GLOBAL_CACHE_DIR", cache);
    SetEnvironmentVariableW(L"ZIG_LOCAL_CACHE_DIR", cache);
    t = GetTickCount64();
    logw(0, L"Compiling the game code with Zig: %d files ...", nsrc);
    HANDLE run[MAX_KIDS];
    int runi[MAX_KIDS], nrun = 0, next = 0, done = 0, failed = 0;
    while ((next < nsrc || nrun) && !failed && !g_cancel) {
        while (next < nsrc && nrun < jobs && nrun < MAX_KIDS) {
            wchar_t base[MAX_PATH];
            wcsncpy_s(base, MAX_PATH, src[next].name, _TRUNCATE);
            wchar_t *dot = wcsrchr(base, L'.');
            if (dot) *dot = 0;
            swprintf(cmd, 8192, L"\"%ls\" cc -target %ls -std=gnu11 -O1 -DNDEBUG -I \"%ls\" -I \"%ls\\include\" -c \"%ls\\%ls\" -o \"%ls\\%ls.o\"",
                     zig, phone ? L"aarch64-linux-musl -fPIC -D__ANDROID__ -fsigned-char -ffp-contract=off" : L"x86_64-windows-gnu", gen, kit, gen, src[next].name, obj, base);
            swprintf(lp, PATHN, L"%ls\\cc_%ls.txt", logs, base);
            if (start_kid(cmd, work, lp, &run[nrun]) != 0) { failed = 1; break; }
            runi[nrun++] = next++;
        }
        if (failed || !nrun) break;
        const DWORD w = WaitForMultipleObjects((DWORD)nrun, run, FALSE, 250);
        if (w >= WAIT_OBJECT_0 && w < WAIT_OBJECT_0 + (DWORD)nrun) {
            const int k = (int)(w - WAIT_OBJECT_0);
            DWORD code = 1;
            GetExitCodeProcess(run[k], &code);
            forget_kid(run[k]);
            if (code != 0) {
                wchar_t base[MAX_PATH];
                wcsncpy_s(base, MAX_PATH, src[runi[k]].name, _TRUNCATE);
                wchar_t *dot = wcsrchr(base, L'.');
                if (dot) *dot = 0;
                swprintf(lp, PATHN, L"%ls\\cc_%ls.txt", logs, base);
                logw(1, L"Compiling %ls failed (exit code %lu).", src[runi[k]].name, code);
                log_tail(lp);
                failed = 1;
            }
            run[k] = run[nrun - 1];
            runi[k] = runi[nrun - 1];
            nrun--;
            done++;
            progress(0.43 + 0.40 * (double)done / (double)nsrc);
        }
    }
    free(src);
    if (failed || g_cancel) { stop_kids(); return -1; }
    logw(0, L"Game code compiled (%.1f s).", since(t));

    /* 3. Link, in the kit folder (link.rsp names the kit's files relative to it) */
    t = GetTickCount64();
    logw(0, L"Linking %ls ...", made);
    int n = phone ? swprintf(cmd, 8192, L"\"%ls\" ld.lld -shared -Bsymbolic -soname plus1game.so -z max-page-size=16384 --no-as-needed "
                                        L"--build-id=none --hash-style=both -s", zig)
                  : swprintf(cmd, 8192, L"\"%ls\" c++ -target x86_64-windows-gnu -O1", zig);
    {
        wchar_t pat[PATHN];
        swprintf(pat, PATHN, L"%ls\\*.o", obj);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do n += swprintf(cmd + n, 8192 - n, L" \"%ls\\%ls\"", obj, fd.cFileName);
            while (FindNextFileW(h, &fd) && n < 7600);
            FindClose(h);
        }
    }
    swprintf(p, PATHN, L"%ls\\%ls.part", dir, made);
    swprintf(cmd + n, 8192 - n, phone ? L" android/libplus1.so android/libc.so android/libm.so -o \"%ls\"" : L" @link.rsp -o \"%ls\"", p);
    swprintf(lp, PATHN, L"%ls\\link.txt", logs);
    if (run_kid(phone ? L"Linking the phone's game file" : L"Linking InfinityPlus1.exe", cmd, kit, lp) != 0) { DeleteFileW(p); return -1; }
    if (phone) {                               /* its last 64 bytes: which app it fits (port/cmake/GameAbi.cmake) */
        char end[80], id[40];
        snprintf(id, sizeof id, "PLUS1GAME1 %s", abi);
        snprintf(end, sizeof end, "%-63s\n", id);
        FILE *a = _wfopen(p, L"ab");
        const int ok = a && fwrite(end, 1, 64, a) == 64;
        if (a && fclose(a) != 0) { DeleteFileW(p); return -1; }
        if (!ok) { logw(1, L"Cannot write %ls.", p); DeleteFileW(p); return -1; }
    }
    wchar_t exe[PATHN];
    swprintf(exe, PATHN, L"%ls\\%ls", dir, made);
    if (!MoveFileExW(p, exe, MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(p);
        logw(1, L"Cannot replace %ls: is the game running? Close it, then install again.", exe);
        return -1;
    }
    logw(0, L"%ls built (link %.1f s; the whole build %.1f s).", made, since(t), since(t0));
    write_file(stamp_path, stamp, strlen(stamp));
    /* the game code and its objects: not needed any more (about 500 MB); Zig's cache stays for the next build */
    delete_matching(gen, L"*.c");
    delete_matching(gen, L"*.h");
    delete_matching(obj, L"*.o");
    swprintf(p, PATHN, L"%ls\\EBOOT.BIN", work);
    DeleteFileW(p);
    progress(0.90);
    return 0;
}

/* Delete a folder and everything in it; adds the bytes removed to *bytes. */
static void remove_tree(const wchar_t *dir, uint64_t *bytes) {
    wchar_t pat[PATHN], p[PATHN];
    swprintf(pat, PATHN, L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L"..")) continue;
            swprintf(p, PATHN, L"%ls\\%ls", dir, fd.cFileName);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p, bytes);
            else {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(p, FILE_ATTRIBUTE_NORMAL);
                if (DeleteFileW(p)) *bytes += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(dir);
}

/* "Keep the build tools" unticked (/nobuildtools): Zig and its cache go once the game is built; an
 * update that must rebuild unpacks Zig from the setup again. */
static void drop_build_tools(const wchar_t *dir) {
    wchar_t p[PATHN];
    uint64_t bytes = 0;
    swprintf(p, PATHN, L"%ls\\build\\zig", dir);
    remove_tree(p, &bytes);
    swprintf(p, PATHN, L"%ls\\build\\work\\zigcache", dir);
    remove_tree(p, &bytes);
    swprintf(p, PATHN, L"%ls\\build\\zig", dir);
    if (dir_exists(p)) logw(1, L"Build tools: could not delete all of %ls (%.0f MB freed).", p, bytes / 1048576.0);
    else logw(0, L"Build tools: Zig and its cache deleted, as chosen (%.0f MB freed; an update that rebuilds unpacks them again).", bytes / 1048576.0);
}

/* The English disc in the install folder, after copy_disc / patch_disc. */
static int installed_iso(const job *j, wchar_t *out, size_t cap) {
    if (j->needs_patch) return find_patched_iso(j->dir, out, cap) ? 0 : -1;
    wchar_t gdir[PATHN];
    parent_of(j->game, gdir, PATHN);
    if (same_dir(gdir, j->dir)) swprintf(out, cap, L"%ls", j->game);
    else swprintf(out, cap, L"%ls\\%ls", j->dir, name_of(j->game));
    return file_exists(out) ? 0 : -1;
}

/* The PSP fonts (optional on Windows: else a Windows font). The real ones are
 * in PPSSPP's memory stick, PSP/NAND/flash0/font: PPSSPP takes them from a game
 * disc's firmware updater the first time it runs a game. Its assets/flash0/font
 * holds its own substitutes, which look different (the 3 and 1 of the time on the
 * save screen, the shapes of every letter): used only when no real ones are found,
 * and replaced by real ones on a later run. The real jpn0.pgf is REAL_JPN0 bytes.
 * PPSSPP is looked for where it installs, around the discs given (a disc in its Games
 * folder) and in Windows' list of programs the user has started (a portable copy). */
#define REAL_JPN0 1581700
static int real_fonts_in(const wchar_t *folder) {
    wchar_t f[PATHN];
    swprintf(f, PATHN, L"%ls\\jpn0.pgf", folder);
    return file_size(f) == REAL_JPN0;
}

static int copy_pgf(const wchar_t *from, const wchar_t *to, int replace) {
    wchar_t pat[PATHN], src[PATHN], dst[PATHN];
    WIN32_FIND_DATAW fd;
    swprintf(pat, PATHN, L"%ls\\*.pgf", from);
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    mkdirs(to);
    int n = 0;
    do {
        swprintf(src, PATHN, L"%ls\\%ls", from, fd.cFileName);
        swprintf(dst, PATHN, L"%ls\\%ls", to, fd.cFileName);
        if (CopyFileW(src, dst, !replace)) n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

/* The real fonts from <from>, when they are there, into <font>. 1 = copied. */
static int take_real(const wchar_t *from, const wchar_t *font) {
    if (!real_fonts_in(from)) return 0;
    const int n = copy_pgf(from, font, 1);
    logw(0, L"PSP fonts: %d copied from PPSSPP (the real fonts, %ls).", n, from);
    return 1;
}

/* A PPSSPP folder (the one with its exe in it): its memory stick fonts. */
static int take_real_ppsspp(const wchar_t *ppsspp, const wchar_t *font) {
    wchar_t f[PATHN];
    if (ppsspp[0] && ppsspp[1] == L':') {                     /* a drive that is not there (an old USB stick) */
        const wchar_t root[4] = { ppsspp[0], L':', L'\\', 0 };
        if (GetDriveTypeW(root) == DRIVE_NO_ROOT_DIR) return 0;
    }
    swprintf(f, PATHN, L"%ls\\memstick\\PSP\\NAND\\flash0\\font", ppsspp);
    return take_real(f, font);
}

/* A portable PPSSPP can be anywhere. Windows lists every program started from the
 * desktop or Explorer in MuiCache ("<folder>\PPSSPPWindows64.exe.FriendlyAppName"),
 * so each PPSSPP the user has run is found there. */
static int take_real_muicache(const wchar_t *font) {
    HKEY k;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Classes\\Local Settings\\Software\\Microsoft\\Windows\\Shell\\MuiCache",
                      0, KEY_READ, &k) != ERROR_SUCCESS)
        return 0;
    static const wchar_t suffix[] = L".exe.FriendlyAppName";
    const size_t ns = wcslen(suffix);
    wchar_t name[PATHN];
    int done = 0;
    for (DWORD i = 0; !done; i++) {
        DWORD len = PATHN;
        const LONG e = RegEnumValueW(k, i, name, &len, NULL, NULL, NULL, NULL);
        if (e == ERROR_NO_MORE_ITEMS) break;
        if (e != ERROR_SUCCESS) continue;
        const size_t n = wcslen(name);
        if (n <= ns || _wcsicmp(name + n - ns, suffix)) continue;
        name[n - ns] = 0;                                     /* <folder>\PPSSPPWindows64 */
        wchar_t *slash = wcsrchr(name, L'\\');
        if (!slash || _wcsnicmp(slash + 1, L"PPSSPP", 6)) continue;
        *slash = 0;
        done = take_real_ppsspp(name, font);
    }
    RegCloseKey(k);
    return done;
}

/* A disc given to setup may sit in PPSSPP's Games folder: its folder and the two above. */
static int take_real_near(const wchar_t *disc, const wchar_t *font) {
    wchar_t d[PATHN];
    wcsncpy_s(d, PATHN, disc, _TRUNCATE);
    for (int up = 0; up < 3; up++) {
        wchar_t *s = wcsrchr(d, L'\\');
        if (!s || s == d) return 0;
        *s = 0;
        if (take_real_ppsspp(d, font)) return 1;
    }
    return 0;
}

static void copy_fonts(const job *j) {
    wchar_t font[PATHN], base[PATHN];
    swprintf(font, PATHN, L"%ls\\GameData\\flash\\font", j->dir);          /* the game's flash0:/font/ */
    if (real_fonts_in(font)) return;                          /* the real fonts are there already */
    /* the real fonts: PPSSPP's memory stick (installed: Documents\PPSSPP; portable: next to it) */
    wchar_t docs[PATHN] = L"";
    PWSTR kf = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Documents, 0, NULL, &kf)) && kf) { swprintf(docs, PATHN, L"%ls", kf); }
    if (kf) CoTaskMemFree(kf);
    wchar_t real[3][PATHN];
    swprintf(real[0], PATHN, L"%ls\\PPSSPP\\PSP\\NAND\\flash0\\font", docs);
    ExpandEnvironmentStringsW(L"%ProgramFiles%\\PPSSPP\\memstick\\PSP\\NAND\\flash0\\font", real[1], PATHN);
    ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Programs\\PPSSPP\\memstick\\PSP\\NAND\\flash0\\font", real[2], PATHN);
    UINT old_mode = 0;                                        /* no "insert a disk" boxes for old paths */
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &old_mode);
    int found = 0;
    for (int r = 0; r < 3 && !found; r++)
        if (r || docs[0]) found = take_real(real[r], font);
    if (!found) found = take_real_near(j->game, font) || (j->us[0] && take_real_near(j->us, font));
    if (!found) found = take_real_muicache(font);
    SetThreadErrorMode(old_mode, NULL);
    if (found) return;
    wchar_t pat[PATHN];
    WIN32_FIND_DATAW fd;
    swprintf(pat, PATHN, L"%ls\\*.pgf", font);
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {                          /* fonts there, not the real ones, none found */
        FindClose(h);
        logw(0, L"PSP fonts: the ones in font\\ are PPSSPP's substitutes. The real ones are in PPSSPP's memstick\\PSP\\NAND\\flash0\\font once it has run a game: copy them into font\\.");
        return;
    }
    const wchar_t *subst[2] = { L"%ProgramFiles%\\PPSSPP\\assets\\flash0\\font", L"%LOCALAPPDATA%\\Programs\\PPSSPP\\assets\\flash0\\font" };
    for (int r = 0; r < 2; r++) {
        ExpandEnvironmentStringsW(subst[r], base, PATHN);
        const int n = copy_pgf(base, font, 0);
        if (!n) continue;
        logw(0, L"PSP fonts: %d of PPSSPP's substitute fonts copied (the real ones are in PPSSPP's PSP\\NAND\\flash0\\font once it has run a game).", n);
        return;
    }
}

/* The desktop shortcut "<name>.lnk", if it starts <dir>\<exe_name>: deleted (an install from
 * before the rename). Shortcuts to anything else are left alone. */
static void remove_old_shortcut(const wchar_t *dir, const wchar_t *exe_name, const wchar_t *name) {
    wchar_t exe[PATHN], lnk[PATHN], target[PATHN] = L"";
    PWSTR desk = NULL;
    swprintf(exe, PATHN, L"%ls\\%ls", dir, exe_name);
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desk))) return;
    swprintf(lnk, PATHN, L"%ls\\%ls.lnk", desk, name);
    CoTaskMemFree(desk);
    if (!file_exists(lnk)) return;
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl))) {
        if (SUCCEEDED(IShellLinkW_QueryInterface(sl, &IID_IPersistFile, (void **)&pf))) {
            if (SUCCEEDED(IPersistFile_Load(pf, lnk, STGM_READ))) IShellLinkW_GetPath(sl, target, PATHN, NULL, 0);
            IPersistFile_Release(pf);
        }
        IShellLinkW_Release(sl);
    }
    if (target[0] && !_wcsicmp(target, exe) && DeleteFileW(lnk)) logw(0, L"Removed the old %ls shortcut.", name);
}

/* Files of an older install that this one replaces: the programs from before the rename, and the
 * read-me text files of earlier setups (README.md is installed instead). Only these names, only in the
 * install folder itself: keys\README.txt and licenses\README.txt are ours. Settings, saves, voices and
 * keys stay. */
static void remove_old_names(const job *j) {
    static const wchar_t *const OLD[] = { L"psp2i.exe", L"psp2i.pdb", L"PSP2i Server.exe" };
    static const wchar_t *const OLD_README[] = { L"InfinityPlus1 - read me.txt", L"PSP2i Setup - read me.txt", L"README.txt" };
    wchar_t p[PATHN];
    for (size_t i = 0; i < sizeof OLD / sizeof OLD[0]; i++) {
        swprintf(p, PATHN, L"%ls\\%ls", j->dir, OLD[i]);
        if (!file_exists(p)) continue;
        if (DeleteFileW(p)) logw(0, L"Removed %ls (from before the rename to InfinityPlus1).", OLD[i]);
        else logw(1, L"Could not remove the old %ls: is it still running? Delete it by hand.", OLD[i]);
    }
    for (size_t i = 0; i < sizeof OLD_README / sizeof OLD_README[0]; i++) {
        swprintf(p, PATHN, L"%ls\\%ls", j->dir, OLD_README[i]);
        if (!file_exists(p)) continue;
        if (DeleteFileW(p)) logw(0, L"Removed the old \"%ls\": README.md replaces it.", OLD_README[i]);
        else logw(1, L"Could not remove the old \"%ls\": delete it by hand (README.md replaces it).", OLD_README[i]);
    }
    remove_old_shortcut(j->dir, L"psp2i.exe", L"PSP2i");
    remove_old_shortcut(j->dir, L"PSP2i Server.exe", L"PSP2i Server");
}

/* Movies were once decoded by Cisco's OpenH264 DLL, which the game downloaded or the setup
 * carried. psp2i_atrac.dll decodes them now (FFmpeg's H.264 decoder), so an old install's
 * openh264-*.dll (and a half-finished download of it) and its licence notes go; bzip2 was
 * only there to unpack Cisco's download. */
static void remove_old_movie_decoder(const job *j) {
    static const wchar_t *const PAT[] = { L"openh264-*.dll", L"openh264-*.dll.part" };
    for (size_t i = 0; i < sizeof PAT / sizeof PAT[0]; i++) {
        wchar_t p[PATHN];
        swprintf(p, PATHN, L"%ls\\%ls", j->dir, PAT[i]);
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(p, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            swprintf(p, PATHN, L"%ls\\%ls", j->dir, fd.cFileName);
            if (DeleteFileW(p)) logw(0, L"Removed %ls: movies are decoded by psp2i_atrac.dll now.", fd.cFileName);
            else logw(1, L"Could not remove the old %ls: is the game still running? Delete it by hand (it is not used any more).", fd.cFileName);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    static const wchar_t *const NOTES[] = { L"OpenH264-NOTICE.txt", L"OpenH264-LICENSE.txt", L"bzip2-LICENSE.txt" };
    for (size_t i = 0; i < sizeof NOTES / sizeof NOTES[0]; i++) {
        wchar_t p[PATHN];
        swprintf(p, PATHN, L"%ls\\licenses\\%ls", j->dir, NOTES[i]);
        if (file_exists(p) && DeleteFileW(p)) logw(0, L"Removed licenses\\%ls (no longer used).", NOTES[i]);
    }
}

/* The console server used to sit beside the game, where players took it for the server window;
 * it is now server\infinityplus1-server.exe. It reads its settings file (now Plus1_server.ini) and keeps server_data\ in
 * the folder it starts in, so an operator's ini and data move with it into server\ (never over
 * ones already there). */
static void move_console_server(const job *j) {
    wchar_t from[PATHN], to[PATHN];
    swprintf(from, PATHN, L"%ls\\infinityplus1-server.exe", j->dir);
    if (file_exists(from)) {
        if (DeleteFileW(from)) logw(0, L"Removed infinityplus1-server.exe beside the game: it is in server\\ now.");
        else logw(1, L"Could not remove the old infinityplus1-server.exe beside the game: is it still running? Delete it by hand; the new one is in server\\.");
    }
    static const wchar_t *const KEEP[] = { L"psp2i_server.ini", L"server_data" };
    for (size_t i = 0; i < sizeof KEEP / sizeof KEEP[0]; i++) {
        swprintf(from, PATHN, L"%ls\\%ls", j->dir, KEEP[i]);
        swprintf(to, PATHN, L"%ls\\server\\%ls", j->dir, KEEP[i]);
        if (GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES) continue;
        if (GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES)
            logw(1, L"Both %ls and server\\%ls are there: the console server now uses server\\%ls; the old one was left as it is.", KEEP[i], KEEP[i], KEEP[i]);
        else if (MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH))
            logw(0, L"Moved the console server's %ls into server\\ (it starts there now).", KEEP[i]);
        else
            logw(1, L"Could not move %ls into server\\ (error %lu): move it by hand, or start the console server with --config.", KEEP[i], GetLastError());
    }
}

/* The settings files were renamed after the project. An update renames the old ones (every setting
 * kept), never over a new one already there: then the old one is left as it is. The game and the
 * console server do the same when they start (for an update copied by hand). */
static void rename_old_settings(const job *j) {
    static const struct { const wchar_t *sub, *from, *to; } R[] = {
        { L"",        L"psp2i_display.ini", L"Plus1.ini" },
        { L"",        L"psp2i_online.ini",  L"Plus1_online.ini" },
        { L"server\\", L"psp2i_server.ini", L"Plus1_server.ini" },
        { L"server\\", L"server_window.ini", L"Plus1_window.ini" },
    };
    for (size_t i = 0; i < sizeof R / sizeof R[0]; i++) {
        wchar_t from[PATHN], to[PATHN];
        swprintf(from, PATHN, L"%ls\\%ls%ls", j->dir, R[i].sub, R[i].from);
        swprintf(to, PATHN, L"%ls\\%ls%ls", j->dir, R[i].sub, R[i].to);
        if (GetFileAttributesW(from) == INVALID_FILE_ATTRIBUTES) continue;
        if (GetFileAttributesW(to) != INVALID_FILE_ATTRIBUTES)
            logw(1, L"Both %ls%ls and %ls%ls are there: %ls is used; the old one was left as it is.", R[i].sub, R[i].from, R[i].sub, R[i].to, R[i].to);
        else if (MoveFileExW(from, to, MOVEFILE_WRITE_THROUGH))
            logw(0, L"Renamed %ls%ls to %ls (the new name; every setting kept).", R[i].sub, R[i].from, R[i].to);
        else
            logw(1, L"Could not rename %ls%ls to %ls (error %lu): rename it by hand.", R[i].sub, R[i].from, R[i].to, GetLastError());
    }
}

/* A desktop shortcut "<name>.lnk" to <dir>\<exe> <args>, started in <dir>. */
static void make_shortcut(const wchar_t *dir, const wchar_t *exe_name, const wchar_t *name, const wchar_t *args, const wchar_t *desc) {
    wchar_t exe[PATHN], lnk[PATHN];
    PWSTR desk = NULL;
    swprintf(exe, PATHN, L"%ls\\%ls", dir, exe_name);
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_Desktop, 0, NULL, &desk))) { logw(1, L"Could not find the desktop for the shortcut."); return; }
    swprintf(lnk, PATHN, L"%ls\\%ls.lnk", desk, name);
    CoTaskMemFree(desk);
    IShellLinkW *sl = NULL;
    IPersistFile *pf = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER, &IID_IShellLinkW, (void **)&sl);
    if (SUCCEEDED(hr)) {
        IShellLinkW_SetPath(sl, exe);
        if (args) IShellLinkW_SetArguments(sl, args);
        IShellLinkW_SetWorkingDirectory(sl, dir);
        IShellLinkW_SetIconLocation(sl, exe, 0);
        IShellLinkW_SetDescription(sl, desc);
        hr = IShellLinkW_QueryInterface(sl, &IID_IPersistFile, (void **)&pf);
        if (SUCCEEDED(hr)) { hr = IPersistFile_Save(pf, lnk, TRUE); IPersistFile_Release(pf); }
        IShellLinkW_Release(sl);
    }
    if (SUCCEEDED(hr)) logw(0, L"Made the %ls shortcut on the desktop.", name);
    else logw(1, L"Could not make the %ls desktop shortcut: start %ls in the folder instead.", name, exe_name);
}

static int do_install(const job *j) {
    wchar_t p[PATHN];
    InterlockedExchange(&g_cancel, 0);
    if (!mkdirs(j->dir)) { logw(1, L"Cannot make the folder %ls (error %lu). Pick another one.", j->dir, GetLastError()); return 1; }
    swprintf(p, PATHN, L"%ls\\logs", j->dir);
    mkdirs(p);
    swprintf(p, PATHN, L"%ls\\logs\\setup_log.txt", j->dir);
    g_logfile = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t l[400];
        swprintf(l, 400, L"---- InfinityPlus1_Setup %04d-%02d-%02d %02d:%02d (%hs, game build %hs)", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, PLUS1_VERSION, g_hdr.built);
        log_to_file(l);
    }
    logw(0, L"Installing into %ls", j->dir);
    swprintf(p, PATHN, L"%ls\\GameData", j->dir);
    mkdirs(p);
    int r = 0;
    if (unpack(j->dir) != 0) r = 1;
    if (!r && j->needs_patch) {
        if (patch_disc(j->game, j->patch, j->dir) != 0) r = 1;
        else note_other_discs(j->dir, ENGLISH_ISO);
    } else if (!r) {
        if (copy_disc(j->game, j->dir) != 0) r = 1;
        else note_other_discs(j->dir, name_of(j->game));
    }
    if (!r && !g_cancel) {
        wchar_t iso[PATHN];
        if (installed_iso(j, iso, PATHN) != 0) { logw(1, L"The English disc is not in %ls.", j->dir); r = 1; }
        else if (build_game(j->dir, iso, 0) != 0) r = 1;
        else if (j->phone && !g_cancel && build_game(j->dir, iso, 1) != 0) r = 1;
        else if (!j->keep_tools) drop_build_tools(j->dir);
        else logw(0, L"Build tools: Zig and its cache kept in %ls\\build, as chosen (faster rebuilds on updates).", j->dir);
    }
    progress(0.90);
    int warn = 0;
    if (!r && !g_cancel && j->us[0]) {
        char *u = to_acp(j->us), *d = to_acp(j->dir);
        if (!u || !d || voices_make(u, d, voices_line, NULL) != 0) { warn = 1; logw(1, L"The English voices could not be made: the game keeps its Japanese voices."); }
        free(u);
        free(d);
    }
    progress(0.95);
    if (!r && !g_cancel) {
        copy_fonts(j);
        remove_old_names(j);
        remove_old_movie_decoder(j);
        move_console_server(j);
        rename_old_settings(j);              /* after the move into server\ */
        if (j->shortcut) make_shortcut(j->dir, L"InfinityPlus1.exe", L"\x221E+1", NULL, L"Phantasy Star Portable 2 Infinity, recompiled (\x221E+1)");
        if (j->server_shortcut) {
            wchar_t sp[PATHN];
            swprintf(sp, PATHN, L"%ls\\InfinityPlus1 Server.exe", j->dir);
            if (GetFileAttributesW(sp) != INVALID_FILE_ATTRIBUTES)
                make_shortcut(j->dir, L"InfinityPlus1 Server.exe", L"\x221E+1 Server", NULL,
                              L"The \x221E+1 server for Internet Multi Mode: its console and settings in one window");
        }
    }
    if (g_cancel) { logw(1, L"Stopped."); r = 1; }
    else if (r) logw(1, L"The installation failed: the messages before this one say why.");
    else {
        progress(1.0);
        wchar_t iso[PATHN];
        if (j->phone) logw(0, L"For your phone: copy %ls and %ls from this folder to it, and choose them in the app.", PHONE_FILE,
                           installed_iso(j, iso, PATHN) == 0 ? name_of(iso) : L"the disc image");
        logw(0, L"Done%ls. Play with InfinityPlus1.exe in %ls%ls.", warn ? L", with the problem above" : L"", j->dir, j->shortcut ? L" or the desktop shortcut" : L"");
    }
    if (g_logfile != INVALID_HANDLE_VALUE) { CloseHandle(g_logfile); g_logfile = INVALID_HANDLE_VALUE; }
    return r;
}

static DWORD WINAPI install_thread(LPVOID arg) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    const int r = do_install((const job *)arg);
    CoUninitialize();
    if (!g_cli) PostMessageW(g_wnd, WM_APP_DONE, (WPARAM)r, 0);
    return (DWORD)r;
}

/* ---- the window ---- */

static void get_field(int i, wchar_t *out, size_t cap) {
    GetWindowTextW(g_edit[i], out, (int)cap);
    trim_path(out);
}

static void update_buttons(void) {
    EnableWindow(g_install, g_state == 1 ? FALSE : g_state == 2 ? TRUE : g_ok[F_GAME] && g_ok[F_PATCH] && g_ok[F_US] && g_ok[F_DIR]);
    for (int i = 0; i < NF; i++) { EnableWindow(g_edit[i], g_state != 1); EnableWindow(g_browse[i], g_state != 1); }
    EnableWindow(g_shortcut, g_state != 1);
    EnableWindow(g_srvshortcut, g_state != 1);
    EnableWindow(g_keeptools, g_state != 1);
    EnableWindow(g_phone, g_state != 1);
}

/* The game disc of the install already in `dir` (an update), into out: the English-patched disc this
 * build can use (find_patched_iso), else the first PSP2i disc there, as the game itself picks it
 * (port/host/prod.c find_iso_in). 0 if `dir` holds no install or no PSP2i disc. */
static int installed_disc(const wchar_t *dir, wchar_t *out, size_t cap) {
    wchar_t probe[PATHN];
    swprintf(probe, PATHN, L"%ls\\InfinityPlus1.exe", dir);
    int installed = file_exists(probe);
    swprintf(probe, PATHN, L"%ls\\psp2i.exe", dir);       /* an install from before the rename */
    installed = installed || file_exists(probe);
    if (!installed) return 0;
    if (find_patched_iso(dir, out, cap)) return 1;
    swprintf(probe, PATHN, L"%ls\\*.iso", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(probe, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        swprintf(probe, PATHN, L"%ls\\%ls", dir, fd.cFileName);
        char *a = to_acp(probe);
        if (a && disc_is_psp2i(a)) { wcsncpy_s(out, cap, probe, _TRUNCATE); found = 1; }
        free(a);
    } while (!found && FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static void validate(int i) {
    wchar_t p[PATHN], game[PATHN], us[PATHN], msg[600];
    get_field(i, p, PATHN);
    get_field(F_GAME, game, PATHN);
    get_field(F_US, us, PATHN);
    /* a folder that holds an install (an update) and an empty game box: the box gets that install's disc */
    if (i == F_DIR && !game[0] && p[0] && dir_exists(p) && path_is_ansi(p) && installed_disc(p, game, PATHN)) {
        SetWindowTextW(g_edit[F_GAME], game);
        validate(F_GAME);   /* checks the disc, then the patch box and this folder again */
        return;
    }
    int k, ok = 0;
    if (i == F_GAME) { k = check_game(p, &g_needs_patch, msg, 600); ok = k == K_OK; }
    else if (i == F_PATCH) k = check_patch(p, game, g_ok[F_GAME], g_needs_patch, &ok, msg, 600);
    else if (i == F_US) { k = check_us(p, msg, 600); ok = k != K_ERROR; }
    else { k = check_dir(p, game, g_needs_patch, g_ok[F_US] && us[0], msg, 600); ok = k == K_OK; }
    g_kind[i] = k;
    g_ok[i] = ok;
    SetWindowTextW(g_status[i], msg);
    InvalidateRect(g_status[i], NULL, TRUE);
    if (i == F_GAME) validate(F_PATCH);        /* whether the patch is needed, and fits, depends on the disc */
    if (i != F_DIR) validate(F_DIR);          /* the space needed depends on the discs */
    if (g_state == 2 || g_state == 3) { g_state = 0; SetWindowTextW(g_install, L"&Install"); ShowWindow(g_folder, SW_HIDE); }
    update_buttons();
}

static void browse_file(int i) {
    wchar_t file[PATHN];
    get_field(i, file, PATHN);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof ofn);
    ofn.lStructSize = sizeof ofn;
    ofn.hwndOwner = g_wnd;
    ofn.lpstrFilter = i == F_PATCH ? L"xdelta patches (*.xdelta)\0*.xdelta;*.vcdiff\0All files (*.*)\0*.*\0"
                                   : L"PSP disc images (*.iso)\0*.iso\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = PATHN;
    ofn.lpstrTitle = i == F_GAME ? L"Phantasy Star Portable 2 Infinity, English-patched or untranslated"
                   : i == F_PATCH ? L"The English patch for the untranslated disc" : L"Phantasy Star Portable 2, US release";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_EXPLORER;
    if (GetOpenFileNameW(&ofn)) { SetWindowTextW(g_edit[i], file); validate(i); }
}

static void browse_folder(void) {
    IFileOpenDialog *dlg = NULL;
    if (FAILED(CoCreateInstance(&CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER, &IID_IFileOpenDialog, (void **)&dlg))) return;
    DWORD opt = 0;
    IFileOpenDialog_GetOptions(dlg, &opt);
    IFileOpenDialog_SetOptions(dlg, opt | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IFileOpenDialog_SetTitle(dlg, L"Install \x221E+1 into this folder");
    wchar_t cur[PATHN];
    get_field(F_DIR, cur, PATHN);
    while (cur[0] && !dir_exists(cur) && wcslen(cur) > 3) { wchar_t up[PATHN]; parent_of(cur, up, PATHN); if (!wcscmp(up, cur)) break; wcscpy_s(cur, PATHN, up); }
    IShellItem *start = NULL;
    if (cur[0] && SUCCEEDED(SHCreateItemFromParsingName(cur, NULL, &IID_IShellItem, (void **)&start))) { IFileOpenDialog_SetFolder(dlg, start); IShellItem_Release(start); }
    if (SUCCEEDED(IFileOpenDialog_Show(dlg, g_wnd))) {
        IShellItem *it = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dlg, &it))) {
            PWSTR path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(it, SIGDN_FILESYSPATH, &path))) {
                /* an empty folder, or one with PSP2i in it: use it as it is; else a PSP2i folder in it */
                wchar_t pick[PATHN], probe[PATHN];
                swprintf(probe, PATHN, L"%ls\\*", path);
                WIN32_FIND_DATAW fd;
                HANDLE h = FindFirstFileW(probe, &fd);
                int empty = 1;
                if (h != INVALID_HANDLE_VALUE) {
                    do { if (wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..")) { empty = 0; break; } } while (FindNextFileW(h, &fd));
                    FindClose(h);
                }
                swprintf(probe, PATHN, L"%ls\\InfinityPlus1.exe", path);
                int installed = file_exists(probe);
                swprintf(probe, PATHN, L"%ls\\psp2i.exe", path);
                installed = installed || file_exists(probe);
                const size_t n = wcslen(path);
                if (empty || installed) wcscpy_s(pick, PATHN, path);
                else swprintf(pick, PATHN, L"%ls%lsInfinityPlus1", path, n && path[n - 1] == L'\\' ? L"" : L"\\");
                SetWindowTextW(g_edit[F_DIR], pick);
                validate(F_DIR);
                CoTaskMemFree(path);
            }
            IShellItem_Release(it);
        }
    }
    IFileOpenDialog_Release(dlg);
}

/* The boxes from the discs and the patch next to this exe, and a default folder: an
 * English-patched PSP2i disc if there is one, else the untranslated one with the patch. */
static void prefill(void) {
    wchar_t here[PATHN], pat[PATHN], path[PATHN], patched[PATHN] = L"", raw[PATHN] = L"", us[PATHN] = L"", xd[PATHN] = L"";
    parent_of(g_self, here, PATHN);
    swprintf(pat, PATHN, L"%ls\\*.iso", here);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            swprintf(path, PATHN, L"%ls\\%ls", here, fd.cFileName);
            char *a = to_acp(path), id[16], why[300];
            if (a && disc_id(a, id, sizeof id) == 0) {
                if (!us[0] && !strcmp(id, DISC_ID_PSP2US)) wcscpy_s(us, PATHN, path);
                else if (!strcmp(id, DISC_ID_PSP2I)) {
                    if (!patched[0] && disc_check_eboot(a, g_hdr.code_lo, g_hdr.code_hi, g_hdr.code_hash, why, sizeof why) == 0) wcscpy_s(patched, PATHN, path);
                    else if (!raw[0] && is_untranslated(a)) wcscpy_s(raw, PATHN, path);
                }
            }
            free(a);
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    swprintf(pat, PATHN, L"%ls\\*.xdelta", here);
    h = FindFirstFileW(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) { swprintf(xd, PATHN, L"%ls\\%ls", here, fd.cFileName); FindClose(h); }
    if (patched[0]) SetWindowTextW(g_edit[F_GAME], patched);
    else if (raw[0]) { SetWindowTextW(g_edit[F_GAME], raw); if (xd[0]) SetWindowTextW(g_edit[F_PATCH], xd); }
    if (us[0]) SetWindowTextW(g_edit[F_US], us);
    PWSTR prof = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(&FOLDERID_Profile, 0, NULL, &prof))) {
        swprintf(path, PATHN, L"%ls\\Games\\PSP2i", prof);
        CoTaskMemFree(prof);
        SetWindowTextW(g_edit[F_DIR], path);
    }
}

static HWND mk(const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id, HFONT f) {
    HWND c = CreateWindowExW(!wcscmp(cls, L"EDIT") && !(style & ES_READONLY) ? WS_EX_CLIENTEDGE : 0, cls, text,
                             WS_CHILD | WS_VISIBLE | style, x, y, w, h, g_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)f, TRUE);
    return c;
}

/* ---- the window's layout: resizable; the controls stretch to its width (down to a minimum)
 * and the contents scroll when the window is shorter than they are ---- */

static HWND g_title, g_desc, g_label[NF];
static int g_scroll;            /* how far the contents are scrolled up, in pixels */
static int g_in_layout;

#define WIN_STYLE (WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_CLIPCHILDREN)

static int min_width(void) { return S(600); }

/* The contents' height without the log (the steps layout() takes). */
static int base_height(void) {
    return S(16) + S(32) + S(30) + NF * (S(22) + S(29) + S(26)) + S(26) + S(26) + S(26) + S(30) + S(20) + S(28) + S(30) + S(16);
}

static void create_controls(void) {
    wchar_t desc[400];
    g_title = mk(L"STATIC", L"\x221E+1 \x2014 Setup", SS_NOPREFIX, 0, 0, 10, 10, -1, g_big);
    swprintf(desc, 400, L"%hs, game build %hs. Installs into a folder of its own; nothing else on this PC changes.", PLUS1_VERSION, g_hdr.built);
    g_desc = mk(L"STATIC", desc, SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX, 0, 0, 10, 10, -1, g_font);
    static const wchar_t *const labels[NF] = {
        L"1.  Phantasy Star Portable 2 Infinity (.iso): English-patched, or untranslated",
        L"2.  English patch (.xdelta)  \x2014  only for an untranslated disc in box 1",
        L"3.  Phantasy Star Portable 2, US release (.iso)  \x2014  optional: English voices in the story movies and clips",
        L"4.  Install to",
    };
    for (int i = 0; i < NF; i++) {
        g_label[i] = mk(L"STATIC", labels[i], SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX, 0, 0, 10, 10, -1, g_bold);
        g_edit[i] = mk(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10, ID_EDIT + i, g_font);
        g_browse[i] = mk(L"BUTTON", L"Browse\x2026", BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 10, 10, ID_BROWSE + i, g_font);
        g_status[i] = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX, 0, 0, 10, 10, -1, g_font);
    }
    g_shortcut = mk(L"BUTTON", L"Put a \x221E+1 shortcut on the desktop", BS_AUTOCHECKBOX | WS_TABSTOP, 0, 0, 10, 10, ID_SHORTCUT, g_font);
    SendMessageW(g_shortcut, BM_SETCHECK, BST_CHECKED, 0);
    g_srvshortcut = mk(L"BUTTON", L"Put a \x221E+1 Server shortcut on the desktop (to host Internet Multi Mode games)",
                       BS_AUTOCHECKBOX | WS_TABSTOP, 0, 0, 10, 10, ID_SRVSHORTCUT, g_font);
    SendMessageW(g_srvshortcut, BM_SETCHECK, BST_CHECKED, 0);   /* as without the window (/noservershortcut) */
    g_keeptools = mk(L"BUTTON", L"Keep the build tools (Zig and its cache, about 750 MB; faster rebuilds on updates)",
                     BS_AUTOCHECKBOX | WS_TABSTOP, 0, 0, 10, 10, ID_KEEPTOOLS, g_font);
    SendMessageW(g_keeptools, BM_SETCHECK, BST_CHECKED, 0);     /* as without the window (/nobuildtools) */
    g_phone = mk(L"BUTTON", L"Also make the game file for the Android app (a few minutes more)",
                 BS_AUTOCHECKBOX | WS_TABSTOP, 0, 0, 10, 10, ID_PHONE, g_font);
    g_progress = mk(PROGRESS_CLASSW, L"", 0, 0, 0, 10, 10, -1, g_font);
    SendMessageW(g_progress, PBM_SETRANGE32, 0, 1000);
    /* one line: what install is doing (its last message); the whole log is behind Show details */
    g_line = mk(L"STATIC", L"", SS_LEFT | SS_ENDELLIPSIS | SS_NOPREFIX, 0, 0, 10, 10, -1, g_font);
    g_log = mk(L"EDIT", L"", ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | WS_VSCROLL | WS_BORDER, 0, 0, 10, 10, -1, g_font);
    ShowWindow(g_log, SW_HIDE);
    g_details_btn = mk(L"BUTTON", L"Show &details", BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 10, 10, ID_DETAILS, g_font);
    g_folder = mk(L"BUTTON", L"Open the &folder", BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 10, 10, ID_FOLDER, g_font);
    ShowWindow(g_folder, SW_HIDE);
    g_install = mk(L"BUTTON", L"&Install", BS_DEFPUSHBUTTON | WS_TABSTOP, 0, 0, 10, 10, ID_INSTALL, g_font);
    g_close = mk(L"BUTTON", L"Close", BS_PUSHBUTTON | WS_TABSTOP, 0, 0, 10, 10, ID_CLOSE, g_font);
}

/* Every control placed for the window's size and the scroll position. With details on, the log
 * takes the height that is left (at least 100); the scroll bar shows when the contents are taller
 * than the window. */
static void layout(void) {
    if (g_in_layout || !g_wnd || !g_close) return;
    g_in_layout = 1;
    const int m = S(16), bw = S(100), gap = S(8), log_gap = S(10);
    RECT cr;
    GetClientRect(g_wnd, &cr);
    const int base = base_height();
    int log_h = 0, content = base;
    if (g_details) {
        log_h = cr.bottom - base - log_gap;
        if (log_h < S(80)) log_h = S(80);
        content = base + log_gap + log_h;
    }
    const int top = content > cr.bottom ? content - cr.bottom : 0;
    if (g_scroll > top) g_scroll = top;
    if (g_scroll < 0) g_scroll = 0;
    SCROLLINFO si;
    memset(&si, 0, sizeof si);
    si.cbSize = sizeof si;
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMax = content - 1;
    si.nPage = (UINT)(cr.bottom > 0 ? cr.bottom : 1);
    si.nPos = g_scroll;
    SetScrollInfo(g_wnd, SB_VERT, &si, TRUE);
    GetClientRect(g_wnd, &cr);                                  /* the scroll bar may have come or gone */
    const int W = cr.right < min_width() ? min_width() : cr.right, ew = W - 2 * m - bw - gap;
    int y = m - g_scroll;
    HDWP d = BeginDeferWindowPos(40);
#define PUT(c, x, yy, w, h) if (d) d = DeferWindowPos(d, (c), NULL, (x), (yy), (w), (h), SWP_NOZORDER | SWP_NOACTIVATE)
    PUT(g_title, m, y, W - 2 * m, S(30));
    y += S(32);
    PUT(g_desc, m, y, W - 2 * m, S(20));
    y += S(30);
    for (int i = 0; i < NF; i++) {
        PUT(g_label[i], m, y, W - 2 * m, S(20));
        y += S(22);
        PUT(g_edit[i], m, y, ew, S(25));
        PUT(g_browse[i], m + ew + gap, y - S(1), bw, S(27));
        y += S(29);
        PUT(g_status[i], m + S(2), y, W - 2 * m - S(2), S(20));
        y += S(26);
    }
    PUT(g_shortcut, m, y, W - 2 * m, S(22));
    y += S(26);
    PUT(g_srvshortcut, m, y, W - 2 * m, S(22));
    y += S(26);
    PUT(g_keeptools, m, y, W - 2 * m, S(22));
    y += S(26);
    PUT(g_phone, m, y, W - 2 * m, S(22));
    y += S(30);
    PUT(g_progress, m, y, W - 2 * m, S(16));
    y += S(20);
    PUT(g_line, m + S(2), y, W - 2 * m - S(2), S(20));
    y += S(28);
    if (g_details) {
        PUT(g_log, m, y, W - 2 * m, log_h);
        y += log_h + log_gap;
    }
    PUT(g_details_btn, m, y, S(120), S(30));
    PUT(g_folder, m + S(120) + gap, y, S(130), S(30));
    PUT(g_install, W - m - 2 * bw - gap, y, bw, S(30));
    PUT(g_close, W - m - bw, y, bw, S(30));
#undef PUT
    if (d) EndDeferWindowPos(d);
    ShowWindow(g_log, g_details ? SW_SHOW : SW_HIDE);
    SetWindowTextW(g_details_btn, g_details ? L"Hide &details" : L"Show &details");
    if (g_details) SendMessageW(g_log, EM_SCROLLCARET, 0, 0);
    InvalidateRect(g_wnd, NULL, TRUE);
    g_in_layout = 0;
}

/* The window's height for `content` (clamped to the screen; kept on it), unless maximized. */
static void fit_window(int content) {
    if (!IsZoomed(g_wnd)) {
        RECT wr, wa, r = { 0, 0, 100, content };
        GetWindowRect(g_wnd, &wr);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        AdjustWindowRect(&r, WIN_STYLE, FALSE);
        int h = r.bottom - r.top;
        if (h > wa.bottom - wa.top) h = wa.bottom - wa.top;
        int top = wr.top;
        if (top + h > wa.bottom) top = wa.bottom - h;
        if (top < wa.top) top = wa.top;
        SetWindowPos(g_wnd, NULL, wr.left, top, wr.right - wr.left, h, SWP_NOZORDER);
    }
    layout();
}

static void set_details(int on) {
    g_details = on;
    fit_window(on ? base_height() + S(10) + S(150) : base_height());
}

static void start_install(void) {
    for (int i = 0; i < NF; i++) validate(i);
    if (!(g_ok[F_GAME] && g_ok[F_PATCH] && g_ok[F_US] && g_ok[F_DIR])) return;
    get_field(F_GAME, g_job.game, PATHN);
    get_field(F_PATCH, g_job.patch, PATHN);
    get_field(F_US, g_job.us, PATHN);
    get_field(F_DIR, g_job.dir, PATHN);
    if (g_kind[F_US] != K_OK) g_job.us[0] = 0;
    g_job.needs_patch = g_needs_patch;
    g_job.shortcut = SendMessageW(g_shortcut, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_job.server_shortcut = SendMessageW(g_srvshortcut, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_job.keep_tools = SendMessageW(g_keeptools, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g_job.phone = SendMessageW(g_phone, BM_GETCHECK, 0, 0) == BST_CHECKED;
    wcscpy_s(g_done_dir, PATHN, g_job.dir);
    SetWindowTextW(g_log, L"");
    SetWindowTextW(g_line, L"");
    g_line_err = 0;
    SendMessageW(g_progress, PBM_SETPOS, 0, 0);
    g_state = 1;
    update_buttons();
    SetWindowTextW(g_close, L"Stop");
    HANDLE t = CreateThread(NULL, 0, install_thread, &g_job, 0, NULL);
    if (t) CloseHandle(t);
    else { g_state = 3; update_buttons(); }
}

/* ---- light or dark, like Windows' apps (Settings > Personalization > Colors); for tests,
 * PSP2I_SETUP_THEME=light or dark picks one. The system's dark control themes, checkboxes drawn
 * here (Windows draws their text black), the progress bar drawn here (the themed one has no dark
 * look). ---- */

static int g_dark;
static COLORREF C_BG, C_PANEL, C_TEXT, C_NOTE, C_GOOD, C_BAD, C_ACCENT;
static HBRUSH g_br_bg, g_br_panel;

static int apps_dark(void) {
    wchar_t v[16];
    if (GetEnvironmentVariableW(L"PSP2I_SETUP_THEME", v, 16)) return !_wcsicmp(v, L"dark");
    DWORD d = 1, n = sizeof d;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                        L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &d, &n) == ERROR_SUCCESS && d == 0;
}
static void set_colours(void) {
    if (g_dark) {
        C_BG = RGB(32, 32, 32); C_PANEL = RGB(43, 43, 43); C_TEXT = RGB(232, 232, 232); C_NOTE = RGB(158, 158, 158);
        C_GOOD = RGB(108, 203, 95); C_BAD = RGB(255, 125, 120); C_ACCENT = RGB(96, 165, 250);
    } else {
        C_BG = GetSysColor(COLOR_WINDOW); C_PANEL = GetSysColor(COLOR_WINDOW); C_TEXT = GetSysColor(COLOR_WINDOWTEXT);
        C_NOTE = RGB(100, 100, 100); C_GOOD = RGB(0, 120, 40); C_BAD = RGB(190, 20, 20); C_ACCENT = RGB(0, 103, 192);
    }
    if (g_br_bg) DeleteObject(g_br_bg);
    if (g_br_panel) DeleteObject(g_br_panel);
    g_br_bg = CreateSolidBrush(C_BG);
    g_br_panel = CreateSolidBrush(C_PANEL);
}
/* the progress bar, dark: drawn here (a quiet frame, the bar in the accent colour) */
static LRESULT CALLBACK progress_proc(HWND h, UINT m, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR ref) {
    (void)id; (void)ref;
    if (g_dark && m == WM_ERASEBKGND) return 1;
    if (g_dark && m == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        const int lo = (int)SendMessageW(h, PBM_GETRANGE, TRUE, 0), hi = (int)SendMessageW(h, PBM_GETRANGE, FALSE, 0);
        const int pos = (int)SendMessageW(h, PBM_GETPOS, 0, 0);
        HBRUSH frame = CreateSolidBrush(RGB(70, 70, 70)), bar = CreateSolidBrush(C_ACCENT);
        FillRect(dc, &r, g_br_panel);
        FrameRect(dc, &r, frame);
        RECT f = { r.left + 1, r.top + 1, r.left + 1 + MulDiv(r.right - r.left - 2, pos - lo, hi > lo ? hi - lo : 1), r.bottom - 1 };
        if (f.right > f.left) FillRect(dc, &f, bar);
        DeleteObject(frame);
        DeleteObject(bar);
        EndPaint(h, &ps);
        return 0;
    }
    return DefSubclassProc(h, m, wp, lp);
}
static void theme_control(HWND h) {
    wchar_t cls[32];
    GetClassNameW(h, cls, 32);
    if (!_wcsicmp(cls, L"Button")) SetWindowTheme(h, g_dark ? L"DarkMode_Explorer" : NULL, NULL);
    else if (!_wcsicmp(cls, L"Edit"))
        SetWindowTheme(h, g_dark ? ((GetWindowLongPtrW(h, GWL_STYLE) & ES_MULTILINE) ? L"DarkMode_Explorer" : L"DarkMode_CFD") : NULL, NULL);
    else if (!_wcsicmp(cls, PROGRESS_CLASSW)) {
        SetWindowSubclass(h, progress_proc, 1, 0);        /* dark: progress_proc paints it; light: the system */
        InvalidateRect(h, NULL, TRUE);
    }
}
static void apply_theme(HWND wnd) {
    g_dark = apps_dark();
    set_colours();
    BOOL d = g_dark;                                      /* the title bar (attribute 20; 19 before Windows 10 2004) */
    if (FAILED(DwmSetWindowAttribute(wnd, 20, &d, sizeof d))) DwmSetWindowAttribute(wnd, 19, &d, sizeof d);
    SetWindowTheme(wnd, g_dark ? L"DarkMode_Explorer" : NULL, NULL);   /* its scroll bar */
    for (HWND c = GetWindow(wnd, GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) theme_control(c);
    RedrawWindow(wnd, NULL, NULL, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
}
/* a checkbox, dark: the theme's box and the text in the text colour */
static LRESULT draw_check(NMCUSTOMDRAW *cd) {
    if (!g_dark || cd->dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND h = cd->hdr.hwndFrom;
    const LONG_PTR type = GetWindowLongPtrW(h, GWL_STYLE) & BS_TYPEMASK;
    if (type != BS_AUTOCHECKBOX && type != BS_CHECKBOX) return CDRF_DODEFAULT;
    const int checked = SendMessageW(h, BM_GETCHECK, 0, 0) == BST_CHECKED, off = !IsWindowEnabled(h);
    const int k = off ? 3 : (cd->uItemState & CDIS_SELECTED) ? 2 : (cd->uItemState & CDIS_HOT) ? 1 : 0;
    const int state = (checked ? CBS_CHECKEDNORMAL : CBS_UNCHECKEDNORMAL) + k;
    FillRect(cd->hdc, &cd->rc, g_br_bg);
    HTHEME th = OpenThemeData(h, L"Button");
    SIZE gs = { S(13), S(13) };
    if (th) GetThemePartSize(th, cd->hdc, BP_CHECKBOX, state, NULL, TS_DRAW, &gs);
    RECT g = { cd->rc.left, cd->rc.top + (cd->rc.bottom - cd->rc.top - gs.cy) / 2, 0, 0 };
    g.right = g.left + gs.cx;
    g.bottom = g.top + gs.cy;
    if (th) { DrawThemeBackground(th, cd->hdc, BP_CHECKBOX, state, &g, NULL); CloseThemeData(th); }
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
        DrawFocusRect(cd->hdc, &fr);
    }
    SelectObject(cd->hdc, of);
    return CDRF_SKIPDEFAULT;
}

static LRESULT CALLBACK wndproc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND: {
        const int id = LOWORD(wp), code = HIWORD(wp);
        if (id >= ID_EDIT && id < ID_EDIT + NF && code == EN_CHANGE) SetTimer(h, (UINT_PTR)(id - ID_EDIT + 1), 600, NULL);
        else if (id >= ID_BROWSE && id < ID_BROWSE + NF) { if (id - ID_BROWSE == F_DIR) browse_folder(); else browse_file(id - ID_BROWSE); }
        else if (id == ID_INSTALL) {
            if (g_state == 2) {
                wchar_t exe[PATHN];
                swprintf(exe, PATHN, L"%ls\\InfinityPlus1.exe", g_done_dir);
                ShellExecuteW(h, L"open", exe, NULL, g_done_dir, SW_SHOWNORMAL);
            } else if (g_state != 1) start_install();
        } else if (id == ID_FOLDER) ShellExecuteW(h, L"explore", g_done_dir, NULL, NULL, SW_SHOWNORMAL);
        else if (id == ID_DETAILS) set_details(!g_details);
        else if (id == ID_CLOSE || id == IDCANCEL) SendMessageW(h, WM_CLOSE, 0, 0);
        return 0;
    }
    case WM_SIZE:
        layout();
        return 0;
    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;
        RECT r = { 0, 0, min_width(), S(220) };
        AdjustWindowRect(&r, WIN_STYLE, FALSE);
        mm->ptMinTrackSize.x = r.right - r.left + GetSystemMetrics(SM_CXVSCROLL);
        mm->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_VSCROLL: {
        SCROLLINFO si;
        memset(&si, 0, sizeof si);
        si.cbSize = sizeof si;
        si.fMask = SIF_ALL;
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
        if (pos != g_scroll) { g_scroll = pos; layout(); }
        return 0;
    }
    case WM_MOUSEWHEEL:
        g_scroll -= GET_WHEEL_DELTA_WPARAM(wp) * S(48) / WHEEL_DELTA;
        layout();
        return 0;
    case WM_TIMER:
        if (wp == ID_UPDATE_TIMER) {
            if (g_wait_for && WaitForSingleObject(g_wait_for, 0) == WAIT_TIMEOUT && GetTickCount64() < g_wait_until) return 0;
            KillTimer(h, wp);
            if (g_wait_for) { CloseHandle(g_wait_for); g_wait_for = NULL; }
            start_install();
            return 0;
        }
        KillTimer(h, wp);
        if (wp >= 1 && wp <= NF && g_state != 1) validate((int)wp - 1);
        return 0;
    case WM_APP_LOG: {
        wchar_t *line = (wchar_t *)lp;
        const int n = GetWindowTextLengthW(g_log);
        SendMessageW(g_log, EM_SETSEL, n, n);
        SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)(n ? L"\r\n" : L""));
        SendMessageW(g_log, EM_REPLACESEL, FALSE, (LPARAM)line);
        {   /* the status line: the message, without the movie lists' indent */
            const wchar_t *t = line;
            while (*t == L' ') t++;
            g_line_err = wp != 0;
            SetWindowTextW(g_line, t);
            InvalidateRect(g_line, NULL, TRUE);
        }
        free(line);
        return 0;
    }
    case WM_APP_PROGRESS:
        SendMessageW(g_progress, PBM_SETPOS, wp, 0);
        return 0;
    case WM_APP_DONE:
        g_state = wp == 0 ? 2 : 3;
        SetWindowTextW(g_close, L"Close");
        SetWindowTextW(g_install, g_state == 2 ? L"&Play" : L"&Install");
        ShowWindow(g_folder, g_state == 2 ? SW_SHOW : SW_HIDE);
        update_buttons();
        if (g_state == 3 && !g_closing && !g_details) set_details(1);   /* a failure: show why */
        if (g_update && g_state == 2 && !g_closing) {     /* the game again; its own start removes this file */
            wchar_t exe[PATHN];
            swprintf(exe, PATHN, L"%ls\\InfinityPlus1.exe", g_done_dir);
            ShellExecuteW(h, L"open", exe, NULL, g_done_dir, SW_SHOWNORMAL);
            DestroyWindow(h);
            return 0;
        }
        g_update = 0;                                     /* it failed: from here on as any setup */
        if (g_closing) DestroyWindow(h);
        else if (g_state == 2) SetFocus(g_install);
        return 0;
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        HWND c = (HWND)lp;
        wchar_t cls[16];
        GetClassNameW(c, cls, 16);
        if (!_wcsicmp(cls, L"Edit")) {                     /* the log (read-only), or a box switched off */
            SetTextColor(dc, IsWindowEnabled(c) ? C_TEXT : C_NOTE);
            SetBkColor(dc, C_PANEL);
            return (LRESULT)g_br_panel;
        }
        SetBkMode(dc, TRANSPARENT);
        SetBkColor(dc, C_BG);
        SetTextColor(dc, C_TEXT);
        for (int i = 0; i < NF; i++)
            if (c == g_status[i]) SetTextColor(dc, g_kind[i] == K_OK ? C_GOOD : g_kind[i] == K_ERROR ? C_BAD : C_NOTE);
        if (c == g_line && g_line_err) SetTextColor(dc, C_BAD);
        return (LRESULT)g_br_bg;
    }
    case WM_CTLCOLOREDIT:
        SetTextColor((HDC)wp, C_TEXT);
        SetBkColor((HDC)wp, C_PANEL);
        return (LRESULT)g_br_panel;
    case WM_CTLCOLORBTN:
        SetBkColor((HDC)wp, C_BG);
        return (LRESULT)g_br_bg;
    case WM_ERASEBKGND: {
        RECT cr;
        GetClientRect(h, &cr);
        FillRect((HDC)wp, &cr, g_br_bg);
        return 1;
    }
    case WM_NOTIFY:
        if (((NMHDR *)lp)->code == NM_CUSTOMDRAW) {
            wchar_t cls[16];
            GetClassNameW(((NMHDR *)lp)->hwndFrom, cls, 16);
            if (!_wcsicmp(cls, L"Button")) return draw_check((NMCUSTOMDRAW *)lp);
        }
        break;
    case WM_SETTINGCHANGE:
        if (lp && !wcscmp((const wchar_t *)lp, L"ImmersiveColorSet")) apply_theme(h);
        break;
    case WM_CLOSE:
        if (g_state == 1) {
            if (MessageBoxW(h, L"Stop the installation? What is done so far stays in the folder; running setup again finishes it.",
                            L"\x221E+1 Setup", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                g_closing = 1;
                InterlockedExchange(&g_cancel, 1);
            }
            return 0;
        }
        DestroyWindow(h);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

/* ---- without the window ---- */

static int run_cli(int argc, wchar_t **argv) {
    g_cli = 1;
    job j;
    memset(&j, 0, sizeof j);
    j.shortcut = 1;
    j.server_shortcut = 1;
    j.keep_tools = 1;
    for (int i = 1; i < argc; i++) {
        if (!_wcsicmp(argv[i], L"/install")) continue;
        else if (!_wcsicmp(argv[i], L"/game") && i + 1 < argc) wcsncpy_s(j.game, PATHN, argv[++i], _TRUNCATE);
        else if (!_wcsicmp(argv[i], L"/patch") && i + 1 < argc) wcsncpy_s(j.patch, PATHN, argv[++i], _TRUNCATE);
        else if (!_wcsicmp(argv[i], L"/us") && i + 1 < argc) wcsncpy_s(j.us, PATHN, argv[++i], _TRUNCATE);
        else if (!_wcsicmp(argv[i], L"/dir") && i + 1 < argc) wcsncpy_s(j.dir, PATHN, argv[++i], _TRUNCATE);
        else if (!_wcsicmp(argv[i], L"/noshortcut")) j.shortcut = 0;
        else if (!_wcsicmp(argv[i], L"/noservershortcut")) j.server_shortcut = 0;
        else if (!_wcsicmp(argv[i], L"/nobuildtools")) j.keep_tools = 0;
        else if (!_wcsicmp(argv[i], L"/android")) j.phone = 1;
        else {
            out_cli(L"usage: InfinityPlus1_Setup.exe /install /game <psp2i.iso> [/patch <english.xdelta>] [/us <us.iso>] /dir <folder>\r\n"
                    L"                       [/noshortcut] [/noservershortcut] [/nobuildtools] [/android]");
            return 2;
        }
    }
    if (g_payload_err[0]) { logw(1, L"InfinityPlus1_Setup: %ls", g_payload_err); return 2; }
    trim_path(j.game);
    trim_path(j.patch);
    trim_path(j.us);
    trim_path(j.dir);
    wchar_t msg[600];
    int bad = 0, ok = 0;
    int k = check_game(j.game, &j.needs_patch, msg, 600);
    logw(k == K_ERROR, L"game: %ls", msg);
    bad |= k != K_OK;
    k = check_patch(j.patch, j.game, k == K_OK, j.needs_patch, &ok, msg, 600);
    logw(k == K_ERROR, L"patch: %ls", msg);
    bad |= !ok;
    k = check_us(j.us, msg, 600);
    logw(k == K_ERROR, L"US disc: %ls", msg);
    bad |= k == K_ERROR;
    k = check_dir(j.dir, j.game, j.needs_patch, j.us[0] != 0, msg, 600);
    logw(k == K_ERROR, L"folder: %ls", msg);
    bad |= k != K_OK;
    if (bad) return 2;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    const int r = do_install(&j);
    CoUninitialize();
    return r;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev;
    (void)cmd;
    int argc = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    load_payload();
    if (argc > 1 && argv && !_wcsicmp(argv[1], L"/install")) return run_cli(argc, argv);

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    if (g_payload_err[0]) {
        wchar_t m[400];
        swprintf(m, 400, L"\x221E+1 Setup cannot run: %ls.", g_payload_err);
        MessageBoxW(NULL, m, L"\x221E+1 Setup", MB_OK | MB_ICONERROR);
        return 1;
    }
    HDC dc = GetDC(NULL);
    g_dpi = GetDeviceCaps(dc, LOGPIXELSY);
    ReleaseDC(NULL, dc);
    NONCLIENTMETRICSW ncm;
    ncm.cbSize = sizeof ncm;
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    LOGFONTW lf = ncm.lfMessageFont;
    lf.lfWeight = FW_SEMIBOLD;
    g_bold = CreateFontIndirectW(&lf);
    lf.lfHeight = MulDiv(lf.lfHeight, 16, 9);
    g_big = CreateFontIndirectW(&lf);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = wc.hIcon;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.hbrBackground = NULL;                              /* WM_ERASEBKGND: light or dark */
    wc.lpszClassName = L"PSP2iSetup";
    RegisterClassExW(&wc);
    {
        RECT r = { 0, 0, S(720), S(600) };
        AdjustWindowRect(&r, WIN_STYLE, FALSE);
        g_wnd = CreateWindowExW(0, wc.lpszClassName, L"\x221E+1 Setup", WIN_STYLE,
                                CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, NULL, NULL, inst, NULL);
    }
    create_controls();
    apply_theme(g_wnd);
    fit_window(base_height());
    prefill();
    if (argc > 1 && argv && !_wcsicmp(argv[1], L"/update")) {
        wchar_t dir[PATHN] = L"", tools[PATHN + 16];
        DWORD pid = 0;
        for (int i = 2; i + 1 < argc; i += 2) {
            if (!_wcsicmp(argv[i], L"/dir")) wcsncpy_s(dir, PATHN, argv[i + 1], _TRUNCATE);
            else if (!_wcsicmp(argv[i], L"/wait")) pid = wcstoul(argv[i + 1], NULL, 10);
        }
        trim_path(dir);
        for (int i = 0; i < NF; i++) SetWindowTextW(g_edit[i], i == F_DIR ? dir : L"");
        swprintf(tools, PATHN + 16, L"%ls\\build\\zig", dir);
        SendMessageW(g_shortcut, BM_SETCHECK, BST_UNCHECKED, 0);          /* those there keep working */
        SendMessageW(g_srvshortcut, BM_SETCHECK, BST_UNCHECKED, 0);
        SendMessageW(g_keeptools, BM_SETCHECK, dir_exists(tools) ? BST_CHECKED : BST_UNCHECKED, 0);
        swprintf(tools, PATHN + 16, L"%ls\\%ls", dir, PHONE_FILE);
        SendMessageW(g_phone, BM_SETCHECK, file_exists(tools) ? BST_CHECKED : BST_UNCHECKED, 0);   /* made before: kept up to date */
        SetWindowTextW(g_wnd, L"\x221E+1 Update");
        g_update = 1;
        g_wait_for = pid ? OpenProcess(SYNCHRONIZE, FALSE, pid) : NULL;
        g_wait_until = GetTickCount64() + 60000;
        SetTimer(g_wnd, ID_UPDATE_TIMER, 300, NULL);
    }
    for (int i = 0; i < NF; i++) validate(i);
    {   /* centred on the screen */
        RECT r, wa;
        GetWindowRect(g_wnd, &r);
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
        SetWindowPos(g_wnd, NULL, wa.left + (wa.right - wa.left - (r.right - r.left)) / 2, wa.top + (wa.bottom - wa.top - (r.bottom - r.top)) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
    }
    ShowWindow(g_wnd, show);
    UpdateWindow(g_wnd);
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(g_wnd, &m)) { TranslateMessage(&m); DispatchMessageW(&m); }
    }
    CoUninitialize();
    return 0;
}
