
#include "font_win.h"

#include "psprecomp/font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define MAX_CHOICES 64
#define NFALLBACK   4

#define CAP_PX   14
#define CJK_EM   18
#define LINE_PX  18

enum { CH_SYSTEM, CH_PSP, CH_FILE };
typedef struct {
    int     kind;
    char    name[40];
    char    key[MAX_PATH];
    wchar_t path[MAX_PATH];
    int     added;
    wchar_t family[LF_FACESIZE];
} choice;

static choice g_ch[MAX_CHOICES];
static int    g_n;

static const wchar_t *const FALLBACK[NFALLBACK] = { L"Yu Gothic UI", L"Meiryo", L"MS Gothic", L"Malgun Gothic" };

static HDC   g_dc;
static HFONT g_font[1 + NFALLBACK];
static int   g_nfont;

static int has_ext(const wchar_t *s, const wchar_t *ext) {
    const size_t n = wcslen(s), e = wcslen(ext);
    return n > e && !_wcsicmp(s + n - e, ext);
}

static void menu_name(const wchar_t *file, char *out, size_t cap) {
    size_t o = 0;
    const wchar_t *dot = wcsrchr(file, L'.');
    for (const wchar_t *p = file; *p && p != dot && o + 1 < cap; p++) {
        wchar_t c = *p;
        if (c >= L'a' && c <= L'z') c = (wchar_t)(c - 32);
        out[o++] = c < 0x80 ? (char)c : '?';
    }
    out[o] = '\0';
}

int font_win_init(const char *fonts_dir, const char *pgf_dir) {
    g_n = 0;
    choice *c = &g_ch[g_n++];
    memset(c, 0, sizeof *c);
    c->kind = CH_SYSTEM;
    snprintf(c->name, sizeof c->name, "SYSTEM");
    snprintf(c->key, sizeof c->key, "system");

    char p[MAX_PATH + 32];
    snprintf(p, sizeof p, "%s/jpn0.pgf", pgf_dir);
    if (GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES) {
        c = &g_ch[g_n++];
        memset(c, 0, sizeof *c);
        c->kind = CH_PSP;
        snprintf(c->name, sizeof c->name, "PSP");
        snprintf(c->key, sizeof c->key, "psp");
    }

    wchar_t dir[MAX_PATH], pat[MAX_PATH + 4];
    if (!MultiByteToWideChar(CP_UTF8, 0, fonts_dir, -1, dir, MAX_PATH)) return g_n;
    _snwprintf(pat, MAX_PATH + 4, L"%ls\\*", dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return g_n;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!has_ext(fd.cFileName, L".ttf") && !has_ext(fd.cFileName, L".otf") && !has_ext(fd.cFileName, L".ttc")) continue;
        if (g_n >= MAX_CHOICES) break;
        c = &g_ch[g_n];
        memset(c, 0, sizeof *c);
        c->kind = CH_FILE;
        _snwprintf(c->path, MAX_PATH, L"%ls\\%ls", dir, fd.cFileName);
        c->path[MAX_PATH - 1] = 0;
        menu_name(fd.cFileName, c->name, sizeof c->name);
        if (!WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, c->key, sizeof c->key, NULL, NULL)) continue;
        g_n++;
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    fprintf(stderr, "font: %d choice(s); extra fonts from %s\n", g_n, fonts_dir);
    return g_n;
}

int font_win_count(void) { return g_n; }
const char *font_win_name(int i) { return i >= 0 && i < g_n ? g_ch[i].name : "?"; }
const char *font_win_key(int i)  { return i >= 0 && i < g_n ? g_ch[i].key : "system"; }

int font_win_find(const char *key) {
    char k[MAX_PATH];
    snprintf(k, sizeof k, "%s", key);
    k[strcspn(k, "\r\n")] = '\0';
    for (int i = 0; i < g_n; i++)
        if (!_stricmp(g_ch[i].key, k)) return i;
    return -1;
}

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return (uint32_t)be16(p) << 16 | be16(p + 2); }

static int family_from_file(const wchar_t *path, wchar_t *out, size_t cap) {
    FILE *f = _wfopen(path, L"rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = n > 12 ? (uint8_t *)malloc((size_t)n) : NULL;
    if (!d || fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); fclose(f); return -1; }
    fclose(f);
    const size_t size = (size_t)n;
    int rc = -1;
    size_t font = 0;
    if (!memcmp(d, "ttcf", 4) && size >= 16) font = be32(d + 12);
    if (font + 12 > size) goto done;
    const unsigned ntab = be16(d + font + 4);
    size_t name = 0, name_len = 0;
    for (unsigned t = 0; t < ntab && font + 12 + (t + 1) * 16 <= size; t++) {
        const uint8_t *r = d + font + 12 + t * 16;
        if (!memcmp(r, "name", 4)) { name = be32(r + 8); name_len = be32(r + 12); }
    }
    if (!name || name + 6 > size || name + name_len > size) goto done;
    const unsigned count = be16(d + name + 2), strings = be16(d + name + 4);
    int best = -1, best_score = 0;
    for (unsigned i = 0; i < count && name + 6 + (i + 1) * 12 <= size; i++) {
        const uint8_t *r = d + name + 6 + i * 12;
        if (be16(r) != 3 || be16(r + 6) != 1) continue;
        const int score = be16(r + 4) == 0x409 ? 2 : 1;
        if (score > best_score) { best = (int)i; best_score = score; }
    }
    if (best >= 0) {
        const uint8_t *r = d + name + 6 + (size_t)best * 12;
        const size_t len = be16(r + 8), off = name + strings + be16(r + 10);
        if (off + len <= size) {
            size_t o = 0;
            for (size_t k = 0; k + 1 < len && o + 1 < cap; k += 2) out[o++] = (wchar_t)be16(d + off + k);
            out[o] = 0;
            rc = o ? 0 : -1;
        }
    }
done:
    free(d);
    return rc;
}

static HFONT make_font(const wchar_t *face, int em_px) {
    HFONT f = CreateFontW(-em_px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
                          CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
    if (!f) return NULL;
    wchar_t got[LF_FACESIZE] = L"";
    HGDIOBJ old = SelectObject(g_dc, f);
    GetTextFaceW(g_dc, LF_FACESIZE, got);
    SelectObject(g_dc, old);
    if (_wcsicmp(got, face) != 0) { DeleteObject(f); return NULL; }
    return f;
}

static const MAT2 IDENTITY = { { 0, 1 }, { 0, 0 }, { 0, 0 }, { 0, 1 } };

static int em_for_caps(const wchar_t *face) {
    HFONT f = make_font(face, 100);
    if (!f) return CJK_EM;
    HGDIOBJ old = SelectObject(g_dc, f);
    GLYPHMETRICS gm;
    int em = CJK_EM;
    WORD gi = 0;
    if (GetGlyphIndicesW(g_dc, L"H", 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) == 1 && gi != 0xFFFF &&
        GetGlyphOutlineW(g_dc, L'H', GGO_METRICS, &gm, 0, NULL, &IDENTITY) != GDI_ERROR && gm.gmBlackBoxY > 20)
        em = (int)((CAP_PX * 100 + gm.gmBlackBoxY / 2) / gm.gmBlackBoxY);
    SelectObject(g_dc, old);
    DeleteObject(f);
    return em < 12 ? 12 : em > 26 ? 26 : em;
}

static void fonts_free(void) {
    for (int i = 0; i < g_nfont; i++) DeleteObject(g_font[i]);
    g_nfont = 0;
}

static int fonts_load(const wchar_t *face) {
    fonts_free();
    HFONT f = make_font(face, em_for_caps(face));
    if (!f) return -1;
    g_font[g_nfont++] = f;
    for (int i = 0; i < NFALLBACK; i++)
        if (_wcsicmp(face, FALLBACK[i]) != 0 && (f = make_font(FALLBACK[i], CJK_EM)) != NULL) g_font[g_nfont++] = f;
    return 0;
}

static int host_glyph(uint32_t code, psp_pgf_glyph *g, uint8_t *px, size_t cap) {
    if (code > 0xFFFF || !g_dc) return -1;
    const wchar_t wc = (wchar_t)code;
    for (int k = 0; k < g_nfont; k++) {
        SelectObject(g_dc, g_font[k]);
        WORD gi = 0;
        if (GetGlyphIndicesW(g_dc, &wc, 1, &gi, GGI_MARK_NONEXISTING_GLYPHS) != 1 || gi == 0xFFFF) continue;
        if (gi == 0 && code != 0x20) continue;
        GLYPHMETRICS gm;
        const DWORD need = GetGlyphOutlineW(g_dc, wc, GGO_GRAY4_BITMAP, &gm, 0, NULL, &IDENTITY);
        if (need == GDI_ERROR) continue;
        const int w = need ? (int)gm.gmBlackBoxX : 0, h = need ? (int)gm.gmBlackBoxY : 0;
        g->w = w;
        g->h = h;
        g->left = w ? gm.gmptGlyphOrigin.x : 0;
        g->top  = h ? gm.gmptGlyphOrigin.y : 0;
        g->flags = 1;
        g->dimension[0] = w * 64;          g->dimension[1] = h * 64;
        g->x_adjust[0]  = g->left * 64;    g->x_adjust[1]  = -(w * 64) / 2;
        g->y_adjust[0]  = g->top * 64;     g->y_adjust[1]  = 0;
        g->advance[0]   = gm.gmCellIncX * 64;
        g->advance[1]   = LINE_PX * 64;
        if (!px || !need) return 0;
        if (cap < (size_t)w * (size_t)h) return -1;
        uint8_t *buf = (uint8_t *)malloc(need);
        if (!buf) return -1;
        if (GetGlyphOutlineW(g_dc, wc, GGO_GRAY4_BITMAP, &gm, need, buf, &IDENTITY) == GDI_ERROR) { free(buf); return -1; }
        const int pitch = (w + 3) & ~3;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t v = buf[y * pitch + x];
                px[y * w + x] = (uint8_t)(v > 15 ? 15 : v);
            }
        free(buf);
        return 0;
    }
    return -1;
}

static void system_face(wchar_t *out, size_t cap) {
    NONCLIENTMETRICSW ncm;
    memset(&ncm, 0, sizeof ncm);
    ncm.cbSize = sizeof ncm;
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0) && ncm.lfMessageFont.lfFaceName[0])
        _snwprintf(out, cap, L"%ls", ncm.lfMessageFont.lfFaceName);
    else
        _snwprintf(out, cap, L"Segoe UI");
    out[cap - 1] = 0;
}

int font_win_select(int i) {
    if (!g_dc) g_dc = CreateCompatibleDC(NULL);
    if (i < 0 || i >= g_n) i = 0;
    choice *c = &g_ch[i];
    if (c->kind == CH_PSP) {
        psp_font_set_host(NULL);
        fonts_free();
        fprintf(stderr, "font: the PSP fonts\n");
        return i;
    }
    wchar_t face[LF_FACESIZE];
    if (c->kind == CH_FILE) {
        if (!c->added) {
            c->added = AddFontResourceExW(c->path, FR_PRIVATE, NULL) > 0 ? 1 : -1;
            if (c->added > 0 && family_from_file(c->path, c->family, LF_FACESIZE) != 0) c->added = -1;
        }
        if (c->added > 0 && fonts_load(c->family) == 0) {
            psp_font_set_host(host_glyph);
            fprintf(stderr, "font: %s (family \"%ls\"), %d fallback(s)\n", c->key, c->family, g_nfont - 1);
            return i;
        }
        fprintf(stderr, "font: cannot use %s; using the system font\n", c->key);
        i = 0;
    }
    system_face(face, LF_FACESIZE);
    if (fonts_load(face) != 0) {
        fprintf(stderr, "font: system font \"%ls\" unavailable\n", face);
        const wchar_t *def = fonts_load(L"Segoe UI") == 0 ? L"Segoe UI" : fonts_load(FALLBACK[0]) == 0 ? FALLBACK[0] : L"none";
        _snwprintf(face, LF_FACESIZE, L"%ls", def);
    }
    psp_font_set_host(g_nfont ? host_glyph : NULL);
    fprintf(stderr, "font: system (\"%ls\"), %d fallback(s)\n", face, g_nfont ? g_nfont - 1 : 0);
    return i;
}

#else

/* Linux: the same choices as on Windows. SYSTEM is a TrueType font from the system (no PSP
 * fonts needed), drawn with stb_truetype (port/third_party/stb); PSP when GameData/flash/font
 * has them; and any .ttf/.otf/.ttc in the game's fonts/ folder. Sizes as on Windows: a capital H
 * of CAP_PX pixels, CJK fallbacks at CJK_EM. */
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "../third_party/stb/stb_truetype.h"

#define MAX_CHOICES 64
#define NFALLBACK   4
#define CAP_PX   14
#define CJK_EM   18
#define LINE_PX  18

enum { CH_SYSTEM, CH_PSP, CH_FILE };
typedef struct {
    int  kind;
    char name[40];
    char key[256];
    char path[1024];
} choice;
static choice g_ch[MAX_CHOICES];
static int    g_n;

/* the system font: the first of these that is there (Debian/Ubuntu, Arch/SteamOS, Fedora paths) */
static const char *const SYSTEM_FONTS[] = {
    "/system/fonts/Roboto-Regular.ttf", "/system/fonts/RobotoStatic-Regular.ttf", "/system/fonts/NotoSans-Regular.ttf",   /* Android */
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
    "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", "/usr/share/fonts/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf", "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/ubuntu/Ubuntu-R.ttf", NULL };
/* fallbacks for characters the first font lacks (Japanese, Korean) */
static const char *const FALLBACK_FONTS[] = {
    "/system/fonts/NotoSansCJK-Regular.ttc", "/system/fonts/NotoSansSymbols-Regular-Subsetted.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc", "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
    "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc", "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
    "/usr/share/fonts/truetype/fonts-japanese-gothic.ttf", "/usr/share/fonts/OTF/NotoSansCJK-Regular.ttc", NULL };

typedef struct { unsigned char *data; stbtt_fontinfo info; float scale; int em_px; } face;
static face g_font[1 + NFALLBACK];
static int  g_nfont;
static char g_face_path[1024];

static int has_ext(const char *s, const char *ext) {
    const size_t n = strlen(s), e = strlen(ext);
    return n > e && !strcasecmp(s + n - e, ext);
}
static int is_file(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISREG(st.st_mode); }

static void menu_name(const char *file, char *out, size_t cap) {
    size_t o = 0;
    const char *dot = strrchr(file, '.');
    for (const char *p = file; *p && p != dot && o + 1 < cap; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        out[o++] = (unsigned char)c < 0x80 ? c : '?';
    }
    out[o] = '\0';
}

int font_win_init(const char *fonts_dir, const char *pgf_dir) {
    g_n = 0;
    choice *c = &g_ch[g_n++];
    memset(c, 0, sizeof *c);
    c->kind = CH_SYSTEM;
    snprintf(c->name, sizeof c->name, "SYSTEM");
    snprintf(c->key, sizeof c->key, "system");
    char p[1100];
    snprintf(p, sizeof p, "%s/jpn0.pgf", pgf_dir);
    if (is_file(p)) {
        c = &g_ch[g_n++];
        memset(c, 0, sizeof *c);
        c->kind = CH_PSP;
        snprintf(c->name, sizeof c->name, "PSP");
        snprintf(c->key, sizeof c->key, "psp");
    }
    DIR *d = opendir(fonts_dir);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL && g_n < MAX_CHOICES) {
            if (!has_ext(e->d_name, ".ttf") && !has_ext(e->d_name, ".otf") && !has_ext(e->d_name, ".ttc")) continue;
            c = &g_ch[g_n];
            memset(c, 0, sizeof *c);
            c->kind = CH_FILE;
            snprintf(c->path, sizeof c->path, "%s/%s", fonts_dir, e->d_name);
            if (!is_file(c->path)) continue;
            menu_name(e->d_name, c->name, sizeof c->name);
            snprintf(c->key, sizeof c->key, "%s", e->d_name);
            g_n++;
        }
        closedir(d);
    }
    fprintf(stderr, "font: %d choice(s); extra fonts from %s\n", g_n, fonts_dir);
    return g_n;
}
int font_win_count(void) { return g_n; }
const char *font_win_name(int i) { return i >= 0 && i < g_n ? g_ch[i].name : "?"; }
const char *font_win_key(int i)  { return i >= 0 && i < g_n ? g_ch[i].key : "system"; }

int font_win_find(const char *key) {
    char k[256];
    snprintf(k, sizeof k, "%s", key);
    k[strcspn(k, "\r\n")] = '\0';
    for (int i = 0; i < g_n; i++)
        if (!strcasecmp(g_ch[i].key, k)) return i;
    return -1;
}

static void fonts_free(void) {
    for (int i = 0; i < g_nfont; i++) free(g_font[i].data);
    g_nfont = 0;
}

/* em_px 0: sized so that a capital H is CAP_PX pixels (12..26 px em, as on Windows) */
static int face_load(const char *path, int em_px) {
    if (g_nfont >= 1 + NFALLBACK) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    const long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = n > 12 ? (unsigned char *)malloc((size_t)n) : NULL;
    const int ok = b && fread(b, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    face *fc = &g_font[g_nfont];
    const int off = ok ? stbtt_GetFontOffsetForIndex(b, 0) : -1;
    if (!ok || off < 0 || !stbtt_InitFont(&fc->info, b, off)) { free(b); return -1; }
    fc->data = b;
    if (!em_px) {
        int x0, y0, x1, y1;
        em_px = CJK_EM;
        const float s100 = stbtt_ScaleForMappingEmToPixels(&fc->info, 100.0f);
        if (stbtt_FindGlyphIndex(&fc->info, 'H') && stbtt_GetCodepointBox(&fc->info, 'H', &x0, &y0, &x1, &y1)) {
            const int cap100 = (int)((float)(y1 - y0) * s100 + 0.5f);
            if (cap100 > 20) em_px = (CAP_PX * 100 + cap100 / 2) / cap100;
        }
        em_px = em_px < 12 ? 12 : em_px > 26 ? 26 : em_px;
    }
    fc->scale = stbtt_ScaleForMappingEmToPixels(&fc->info, (float)em_px);
    fc->em_px = em_px;
    g_nfont++;
    return 0;
}

static int fonts_load(const char *path) {
    fonts_free();
    if (face_load(path, 0) != 0) return -1;
    snprintf(g_face_path, sizeof g_face_path, "%s", path);
    for (int i = 0; FALLBACK_FONTS[i] && g_nfont < 1 + NFALLBACK; i++)
        if (strcmp(path, FALLBACK_FONTS[i]) != 0 && is_file(FALLBACK_FONTS[i])) face_load(FALLBACK_FONTS[i], CJK_EM);
    return 0;
}

/* any .ttf under /usr/share/fonts, when none of the known ones is there */
static int find_any_ttf(const char *dir, char *out, size_t cap, int depth) {
    DIR *d = opendir(dir);
    if (!d) return -1;
    struct dirent *e;
    int found = -1;
    while (found != 0 && (e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (stat(p, &st) != 0) continue;
        if (S_ISDIR(st.st_mode) && depth < 4) found = find_any_ttf(p, out, cap, depth + 1);
        else if (S_ISREG(st.st_mode) && has_ext(e->d_name, ".ttf")) { snprintf(out, cap, "%s", p); found = 0; }
    }
    closedir(d);
    return found;
}

static int host_glyph(uint32_t code, psp_pgf_glyph *g, uint8_t *px, size_t cap) {
    if (code > 0xFFFF) return -1;
    for (int k = 0; k < g_nfont; k++) {
        face *fc = &g_font[k];
        if (!stbtt_FindGlyphIndex(&fc->info, (int)code) && code != 0x20) continue;
        int x0 = 0, y0 = 0, x1 = 0, y1 = 0, adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&fc->info, (int)code, &adv, &lsb);
        stbtt_GetCodepointBitmapBox(&fc->info, (int)code, fc->scale, fc->scale, &x0, &y0, &x1, &y1);
        const int w = x1 > x0 ? x1 - x0 : 0, h = y1 > y0 ? y1 - y0 : 0;
        const int has = w && h;
        g->w = has ? w : 0;
        g->h = has ? h : 0;
        g->left = has ? x0 : 0;
        g->top  = has ? -y0 : 0;
        g->flags = 1;
        g->dimension[0] = g->w * 64;       g->dimension[1] = g->h * 64;
        g->x_adjust[0]  = g->left * 64;    g->x_adjust[1]  = -(g->w * 64) / 2;
        g->y_adjust[0]  = g->top * 64;     g->y_adjust[1]  = 0;
        g->advance[0]   = (int32_t)((float)adv * fc->scale + 0.5f) * 64;
        g->advance[1]   = LINE_PX * 64;
        if (!px || !has) return 0;
        if (cap < (size_t)w * (size_t)h) return -1;
        unsigned char *buf = (unsigned char *)malloc((size_t)w * (size_t)h);
        if (!buf) return -1;
        stbtt_MakeCodepointBitmap(&fc->info, buf, w, h, w, fc->scale, fc->scale, (int)code);
        for (int i = 0; i < w * h; i++) {   /* 0..255 to the PSP's 4-bit levels (0..15) */
            const int v = (buf[i] * 16 + 127) / 255;
            px[i] = (uint8_t)(v > 15 ? 15 : v);
        }
        free(buf);
        return 0;
    }
    /* A space the fonts lack (U+3000, the full-width space the game indents and centres with,
     * is not in DejaVu): blank, as wide as in a Japanese font (U+3000: one em), never the
     * game's stand-in character (an underscore) */
    const int is_space = code == 0x3000 || code == 0x00A0 || (code >= 0x2000 && code <= 0x200B) || code == 0x202F || code == 0x205F;
    if (is_space && g_nfont) {
        int adv = 0, lsb = 0;
        stbtt_GetCodepointHMetrics(&g_font[0].info, ' ', &adv, &lsb);
        memset(g, 0, sizeof *g);
        g->flags = 1;
        g->advance[0] = (code == 0x3000 ? g_font[0].em_px : (int)((float)adv * g_font[0].scale + 0.5f)) * 64;
        g->advance[1] = LINE_PX * 64;
        return 0;
    }
    /* any other character no font has: said once in the log (it is drawn as the game's stand-in) */
    static uint8_t told[0x10000 / 8];
    if (!(told[code >> 3] & (1u << (code & 7)))) {
        told[code >> 3] |= (uint8_t)(1u << (code & 7));
        fprintf(stderr, "font: no glyph for U+%04X in the system font(s)%s\n", (unsigned)code, g_nfont > 1 ? "" : " (a CJK font, such as Noto Sans CJK, would have it)");
    }
    return -1;
}

int font_win_select(int i) {
    if (i < 0 || i >= g_n) i = 0;
    choice *c = &g_ch[i];
    if (c->kind == CH_PSP) {
        psp_font_set_host(NULL);
        fonts_free();
        fprintf(stderr, "font: the PSP fonts\n");
        return i;
    }
    if (c->kind == CH_FILE) {
        if (fonts_load(c->path) == 0) {
            psp_font_set_host(host_glyph);
            fprintf(stderr, "font: %s, %d fallback(s)\n", c->key, g_nfont - 1);
            return i;
        }
        fprintf(stderr, "font: cannot use %s; using the system font\n", c->key);
        i = 0;
    }
    int ok = -1;
    for (int k = 0; SYSTEM_FONTS[k] && ok != 0; k++) if (is_file(SYSTEM_FONTS[k])) ok = fonts_load(SYSTEM_FONTS[k]);
    if (ok != 0) {
        char any[1024];
#ifdef __ANDROID__
        if (find_any_ttf("/system/fonts", any, sizeof any, 0) == 0) ok = fonts_load(any);
#endif
        if (ok != 0 && find_any_ttf("/usr/share/fonts", any, sizeof any, 0) == 0) ok = fonts_load(any);
    }
    psp_font_set_host(ok == 0 ? host_glyph : NULL);
    if (ok == 0) fprintf(stderr, "font: system (%s), %d fallback(s)\n", g_face_path, g_nfont - 1);
    else fprintf(stderr, "font: no system font found (no .ttf under /usr/share/fonts): text needs the PSP fonts\n");
    return i;
}

#endif
