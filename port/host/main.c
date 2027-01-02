

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>   /* swprintf: the window title (local players) */

#include <psprecomp/cpu.h>
#include <psprecomp/mem.h>
#include <psprecomp/hle.h>
#include <psprecomp/chnnlsv.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/vfpu.h>
#include <signal.h>
#include <time.h>
#include <psprecomp/render.h>

/* Not the generated recomp_funcs.h: our code builds without the game's (the setup's build kit). */
#include <psprecomp/recomp_rt.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/vfpu.h>
void psp_recomp_register(void);   /* the generated code's dispatch table (gen/recomp_funcs.c) */
#include "input_sdl.h"
#include "audio_sdl.h"
#include "atrac_at3.h"
#include "video_h264.h"
#include "framerate.h"
#include "menu.h"
#include "font_win.h"
#include "web_overlay.h"
#include "winkeys.h"      /* key and message numbers: Windows' own, also on Linux */
#ifndef _WIN32
#include "win_sdl.h"   /* the window on Linux */
#endif
#include "adhoc_link.h"
#include "online/online.h"
#include "join_prompt.h"
#include "choice_prompt.h"
#include "achievements.h"
#include "ui_layer.h"
#include "update.h"
#include "boss_fade.h"
#include "list_page.h"
#include "camera.h"
#include "lockon.h"
#include "fpview.h"
#include "stickykeys.h"
#include "typing_keys.h"
#include "cursor_hide.h"
#include "gamelog.h"
#include "logfile.h"
#include "plus1_version.h"   /* from VERSION (cmake/Version.cmake) */
#include "functrace.h"
#include "gametrace.h"
#include "fadelog.h"
#include "rateaudit.h"
#include "lifetime.h"
#include "ini_rename.h"
#include "prod.h"
#include "present.h"
#include "plugins.h"
#include "psp2i_plugin.h"
#include "voices.h"
#include "discs.h"
#include "notice.h"   /* messages on screen (saves, keys) */
#include "snapshot.h" /* the snapshot key (d3d11.c) */
#include "saves.h"    /* save messages; the earlier install's saves copied in */
#include "dlc_notice.h"
#include "texture_pack.h" /* texture packs */
#include "texscale.h"     /* TEXTURE SCALING */

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  include <direct.h>
#  include <dbghelp.h>
#  include <mmsystem.h>
#  include <psapi.h>
#  define host_mkdir(p) _mkdir(p)
#else
#  include <sys/stat.h>
#  include <dirent.h>
#  include <strings.h>
#  include <unistd.h>
#  define host_mkdir(p) mkdir(p, 0777)
#endif

#define PSP2I_BUILD_NAME "2026-12-15i (GE thread: lists copied when queued, draws overlap the next frame)"
#define USER_PARTITION_TOP 0x0A000000u
#define SCREEN_W 480
#define SCREEN_H 272

#ifdef PSP2I_PROD
#define WINDOW_TITLE L"\x221E+1"                 /* the project name */
#else
#define WINDOW_TITLE L"\x221E+1 (recompiled)"
#endif

#pragma pack(push, 1)
typedef struct {
    uint8_t  ident[16];
    uint16_t type, machine;
    uint32_t version, entry, phoff, shoff, flags;
    uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
} Elf32_Ehdr;
typedef struct {
    uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
} Elf32_Phdr;
typedef struct {
    uint32_t name, type, flags, addr, offset, size, link, info, addralign, entsize;
} Elf32_Shdr;
#pragma pack(pop)

typedef struct {
    uint32_t entry;
    uint32_t gp;
    uint32_t load_lo, load_hi;
    uint32_t stub_lo, stub_hi;
    char     name[29];
} module_info;

void oracle_arm(uint32_t addr, uint32_t stub_lo, uint32_t stub_hi);
void oracle_arm_sweep(uint32_t stub_lo, uint32_t stub_hi);
void oracle_report(FILE *out);
void dump_arm(uint32_t addr, const char *path);
void args_arm(uint32_t addr, uint64_t flip);
void dump_on_bad_access(const char *path);
void ring_arm(void);
#ifdef _WIN32
int  d3d11_init(void);
void d3d11_report(FILE *out);
int  d3d11_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h);
void d3d11_set_render_scale(int s);
int  d3d11_render_scale(void);
int  d3d11_hd_frame(void **srv, int *w, int *h);
void d3d11_textures_refresh(void);
#endif
#include "gl_ge.h"
#include "modelx.h"
#include "extram.h"
#include "crash_memory.h"
#include "linux_log.h"
#include "touch.h"
#include "android.h"
#include "savelist.h"  /* the draw list while the game saves: its own memory */
#include "bubble_size.h"   /* smaller speech bubbles */
#include "hud_size.h"      /* a smaller HUD */
#include "effect_limit.h"  /* more technics and effects at once */

/* ---- Button prompts follow CIRCLE/CROSS (prompts.c, psprecomp font.c) ---- */
#include "prompts.h"
#include "icons.h"
#include "text_fix.h"
#include <psprecomp/font.h>
static void prompts_follow(int swap) {
    prompts_set_swap(swap);
    psp_font_set_prompt_swap(swap);
    gl_ge_textures_refresh();
#ifdef _WIN32
    d3d11_textures_refresh();
#endif
}
static int g_prompts;      /* BUTTON PROMPTS (button_prompts=) */
static int g_touch_color = TOUCH_DEFAULT, g_touch_alpha = TOUCH_ALPHA_DEFAULT;   /* touch_color=, touch_opacity= */
static int touch_wanted(void);
#ifndef _WIN32
static void touch_show(int cw, int ch);
#endif
static int g_touch_on;     /* the last input came from the touch screen (touch.h) */
static int g_by_keys = -1; /* the player's last input came from the keyboard or mouse; -1: none yet */
/* ---- end button prompts ---- */
static void exe_dir(char *out, size_t cap);
static void fps_choose(int menu_fps);

static int g_renderer = REN_D3D11;
static int g_gl_window;
static int g_ge_thread;
static int g_interp;
static int g_fps_fixes = 1;
static int g_ge_thread_arg = -1;
static int g_d3d_scale_arg;            /* --d3d11-scale N (0: the saved d3d11_scale=) */
static int g_load_models;

#ifdef _WIN32

static SRWLOCK g_pr_lock = SRWLOCK_INIT;
static struct { uint32_t addr, stride; int fmt, w, h; } g_pr_req;
static volatile int g_pr_queued, g_sh_queued;
static uint32_t *g_pr_buf, *g_pr_pub, *g_sh_buf, *g_sh_work, *g_sh_layer, *g_sh_layer_work;
static int g_pr_result;
static uint64_t g_pr_seq, g_pr_taken;
static struct { int w, h, x, y, vw, vh, cw, ch, scaled, fmt; uint32_t addr, stride; } g_sh_req;

static void present_job(void *p) {
    (void)p;
    AcquireSRWLockExclusive(&g_pr_lock);
    const uint32_t addr = g_pr_req.addr, stride = g_pr_req.stride;
    const int fmt = g_pr_req.fmt, w = g_pr_req.w, h = g_pr_req.h;
    g_pr_queued = 0;
    ReleaseSRWLockExclusive(&g_pr_lock);
    const int r = gl_ge_present(addr, stride, fmt, g_pr_buf, w, h);
    AcquireSRWLockExclusive(&g_pr_lock);
    if (r == 1) { memcpy(g_pr_pub, g_pr_buf, (size_t)w * (size_t)h * 4); g_pr_seq++; }
    g_pr_result = r;
    ReleaseSRWLockExclusive(&g_pr_lock);
}

static int gl_present_mt(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h) {
    if (!g_pr_buf) {
        g_pr_buf = (uint32_t *)calloc((size_t)w * h, 4);
        g_pr_pub = (uint32_t *)calloc((size_t)w * h, 4);
        if (!g_pr_buf || !g_pr_pub) return 0;
    }
    AcquireSRWLockExclusive(&g_pr_lock);
    g_pr_req.addr = addr; g_pr_req.stride = stride; g_pr_req.fmt = fmt; g_pr_req.w = w; g_pr_req.h = h;
    const int queue = !g_pr_queued;
    g_pr_queued = 1;
    int r = g_pr_result == 0 ? 0 : 2;
    if (g_pr_seq != g_pr_taken) { memcpy(out, g_pr_pub, (size_t)w * (size_t)h * 4); g_pr_taken = g_pr_seq; r = 1; }
    ReleaseSRWLockExclusive(&g_pr_lock);
    if (queue) psp_ge_call(present_job, NULL, 0);
    return r;
}

static void show_job(void *p) {
    (void)p;
    AcquireSRWLockExclusive(&g_pr_lock);
    const int w = g_sh_req.w, h = g_sh_req.h;
    memcpy(g_sh_work, g_sh_buf, (size_t)w * (size_t)h * 4);
    const int x = g_sh_req.x, y = g_sh_req.y, vw = g_sh_req.vw, vh = g_sh_req.vh, cw = g_sh_req.cw, ch = g_sh_req.ch;
    const int scaled = g_sh_req.scaled;
    const uint32_t addr = g_sh_req.addr, stride = g_sh_req.stride;
    const int fmt = g_sh_req.fmt;
    if (scaled) memcpy(g_sh_layer_work, g_sh_layer, (size_t)w * (size_t)h * 4);
    g_sh_queued = 0;
    ReleaseSRWLockExclusive(&g_pr_lock);
    if (scaled && addr && gl_ge_show_scaled(addr, stride, fmt, g_sh_layer_work, w, h, x, y, vw, vh, cw, ch)) {
        gl_draw_ui(x, y, vw, vh, ch);
        gl_ge_frame_mark();
        gl_platform_swap();
        return;
    }
    if (gl_blit_frame(g_sh_work, w, h, x, y, vw, vh, cw, ch) == 0) { gl_draw_ui(x, y, vw, vh, ch); gl_platform_swap(); }
}

static void gl_show_mt(const uint32_t *px, int w, int h, int x, int y, int vw, int vh, int cw, int ch,
                       const uint32_t *layer, uint32_t addr, uint32_t stride, int fmt) {
    if (!g_sh_buf) {
        g_sh_buf = (uint32_t *)calloc((size_t)w * h, 4);
        g_sh_work = (uint32_t *)calloc((size_t)w * h, 4);
        g_sh_layer = (uint32_t *)calloc((size_t)w * h, 4);
        g_sh_layer_work = (uint32_t *)calloc((size_t)w * h, 4);
        if (!g_sh_buf || !g_sh_work || !g_sh_layer || !g_sh_layer_work) return;
    }
    AcquireSRWLockExclusive(&g_pr_lock);
    memcpy(g_sh_buf, px, (size_t)w * (size_t)h * 4);
    g_sh_req.scaled = layer != NULL;
    if (layer) memcpy(g_sh_layer, layer, (size_t)w * (size_t)h * 4);
    g_sh_req.addr = addr; g_sh_req.stride = stride; g_sh_req.fmt = fmt;
    g_sh_req.w = w; g_sh_req.h = h; g_sh_req.x = x; g_sh_req.y = y;
    g_sh_req.vw = vw; g_sh_req.vh = vh; g_sh_req.cw = cw; g_sh_req.ch = ch;
    const int queue = !g_sh_queued;
    g_sh_queued = 1;
    ReleaseSRWLockExclusive(&g_pr_lock);
    if (queue) psp_ge_call(show_job, NULL, 0);
}

static void ge_thread_gl_init(void) {
    if (gl_platform_bind() != 0) fprintf(stderr, "gl: the GE thread could not take the context\n");
}
#endif

static int gpu_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h) {
#ifdef _WIN32
    if (g_renderer == REN_GL && psp_ge_threaded()) return gl_present_mt(addr, stride, fmt, out, w, h);
#endif
    if (g_renderer == REN_GL) return gl_ge_present(addr, stride, fmt, out, w, h);
#ifdef _WIN32
    if (g_renderer == REN_D3D11) return d3d11_present(addr, stride, fmt, out, w, h);
#endif
    return 0;
}

static uint8_t *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = (uint8_t *)malloc((size_t)n);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) { free(b); b = NULL; }
    fclose(f);
    if (b) *len = (size_t)n;
    return b;
}

static int load_elf_buf(uint8_t *b, size_t len, const char *path, module_info *mi);

static int load_elf(const char *path, module_info *mi) {
    size_t len = 0;
    uint8_t *b = read_file(path, &len);
    if (!b) { fprintf(stderr, "psp2i: cannot read %s\n", path); return -1; }
    return load_elf_buf(b, len, path, mi);
}

static int load_elf_buf(uint8_t *b, size_t len, const char *path, module_info *mi) {
    const Elf32_Ehdr *eh = (const Elf32_Ehdr *)b;
    if (len < sizeof *eh || memcmp(eh->ident, "\x7F" "ELF", 4) != 0 || eh->machine != 8) {
        fprintf(stderr, "psp2i: %s is not a decrypted MIPS ELF (encrypted EBOOTs must be decrypted first)\n", path);
        free(b);
        return -1;
    }
    memset(mi, 0, sizeof *mi);
    mi->entry = eh->entry;
    mi->load_lo = 0xFFFFFFFFu;

    for (unsigned i = 0; i < eh->phnum; i++) {
        const Elf32_Phdr *ph = (const Elf32_Phdr *)(b + eh->phoff + i * eh->phentsize);
        if (ph->type != 1) continue;
        if ((size_t)ph->offset + ph->filesz > len ||
            psp_mem_write_block(ph->vaddr, b + ph->offset, ph->filesz) != 0) {
            fprintf(stderr, "psp2i: cannot place segment at 0x%08X\n", ph->vaddr);
            free(b);
            return -1;
        }
        for (uint32_t a = ph->vaddr + ph->filesz; a < ph->vaddr + ph->memsz; a++) psp_write8(a, 0);
        if (ph->vaddr < mi->load_lo) mi->load_lo = ph->vaddr;
        if (ph->vaddr + ph->memsz > mi->load_hi) mi->load_hi = ph->vaddr + ph->memsz;
        printf("PT_LOAD 0x%08X..0x%08X (file %u bytes)\n", ph->vaddr, ph->vaddr + ph->memsz, ph->filesz);
    }

    if (eh->shoff && eh->shstrndx < eh->shnum) {
        const Elf32_Shdr *sh = (const Elf32_Shdr *)(b + eh->shoff);
        const char *strtab = (const char *)(b + sh[eh->shstrndx].offset);
        for (unsigned i = 0; i < eh->shnum; i++) {
            if (!strcmp(strtab + sh[i].name, ".sceStub.text")) {
                mi->stub_lo = sh[i].addr;
                mi->stub_hi = sh[i].addr + sh[i].size;
            }
            if (strcmp(strtab + sh[i].name, ".rodata.sceModuleInfo") != 0) continue;
            const uint8_t *m = b + sh[i].offset;
            memcpy(mi->name, m + 4, 28);
            memcpy(&mi->gp, m + 32, 4);
        }
    }
    free(b);
    if (!mi->gp) { fprintf(stderr, "psp2i: no module info, cannot find $gp\n"); return -1; }
    return 0;
}

void psp_syscall(uint32_t id) {

    fprintf(stderr, "psp2i: raw syscall 0x%05X reached\n", id);
    psp_ret(SCE_KERNEL_ERROR_NOTIMPLEMENTED);
}

#define UNIMPL_SITES 256
static struct { uint32_t addr; uint64_t hits; const char *what; } g_unimpl[UNIMPL_SITES];
static int g_unimpl_n;

void psp_unimplemented(uint32_t addr, const char *what) {
    for (int i = 0; i < g_unimpl_n; i++)
        if (g_unimpl[i].addr == addr) { g_unimpl[i].hits++; return; }
    if (g_unimpl_n < UNIMPL_SITES) {
        g_unimpl[g_unimpl_n].addr = addr;
        g_unimpl[g_unimpl_n].what = what;
        g_unimpl[g_unimpl_n].hits = 1;
        g_unimpl_n++;
    }
    fprintf(stderr, "psp2i: untranslated instruction at 0x%08X: %s\n", addr, what ? what : "?");
}

static int g_rscale = RS_NATIVE;
static int g_d3d_scale = 1;            /* the Direct3D 11 renderer's scale now (d3d11_set_render_scale) */
static uint32_t g_rgba[SCREEN_W * SCREEN_H];
static uint32_t g_frame[SCREEN_W * SCREEN_H];
static int      g_have_frame;

static int grab_frame(void) {
    uint32_t addr, stride, fmt;
    psp_display_get(&addr, &stride, &fmt);
    if (!addr) return 0;
    const int bpp = fmt == 3 ? 4 : 2;
    for (int y = 0; y < SCREEN_H; y++) {
        for (int x = 0; x < SCREEN_W; x++) {
            uint32_t at = addr + (uint32_t)(y * (int)stride + x) * (uint32_t)bpp;
            uint32_t p = bpp == 4 ? psp_read32(at) : psp_read16(at);
            uint32_t r, g, b;
            switch (fmt) {
            case 0:  r = (p & 0x1F) * 255 / 31; g = ((p >> 5) & 0x3F) * 255 / 63; b = ((p >> 11) & 0x1F) * 255 / 31; break;
            case 1:  r = (p & 0x1F) * 255 / 31; g = ((p >> 5) & 0x1F) * 255 / 31; b = ((p >> 10) & 0x1F) * 255 / 31; break;
            case 2:  r = (p & 0xF) * 17; g = ((p >> 4) & 0xF) * 17; b = ((p >> 8) & 0xF) * 17; break;
            default: r = p & 0xFF; g = (p >> 8) & 0xFF; b = (p >> 16) & 0xFF; break;
            }
            g_frame[y * SCREEN_W + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    return 1;
}

static void ctrl_commit(void);
static int g_dump_key;

static menu_state g_menu;
static join_prompt g_jp;

static choice_prompt g_cp;
enum { CP_PLUGINS, CP_PLUGIN_ASK };
static int g_cp_kind;
static int g_cp_who;
static char g_cp_lines[CP_BODY_MAX][48];

/* Buttons held when one of our windows (the join window, a choice) closes: kept from the game until
 * released. Without this, the Circle that chose CANCEL in the join window also reached the game's
 * Join Party screen, which joined again and opened the window again (the "lockout", 2026-12-18). */
static uint32_t g_pad_bits;   /* the controller's buttons now, as bound (poll_controllers): the game's */
static uint32_t g_pad_own;    /* the same by the controller's own layout: our menus and prompts */
static uint32_t g_swallow;
static void cp_answered(int r) {
    g_swallow = g_pad_bits;
    if (g_cp_kind == CP_PLUGINS) adhoc_link_plugins_answer(r == 1);
    else plugins_ask_answer(g_cp_who, r);
}
static fps_meter  g_fpsm;
static fps_meter  g_shownm;
static uint32_t   g_host_held, g_host_latched;
static uint32_t   g_keys_latched;
static void menu_mouse(int what, int cx, int cy);
static char       g_menu_key_name[8] = "F1";

/* The port's own windows: messages, unlocks, the menu, the prompts. */
static void draw_ui_into(menu_image *img) {
    menu_draw(&g_menu, img, framerate_game_fps(), g_menu_key_name);
    notice_draw(img, g_menu.open ? 9 : 36);              /* notice.c: saves, keys, sign-ins; over the menu's heading, or under the plugins' toasts */
    ach_draw(img, !g_menu.hide_hud && !g_menu.open);
    jp_draw(&g_jp, img);
    cp_draw(&g_cp, img);
}

/* 1: they are drawn into the PSP-sized overlay, where the window cannot show the sharp layer (GDI) and
 * for the pictures the tests take. */
static int g_ui_inline = 1;

/* The sharp layer (ui_layer.h) for a game picture w x h pixels large in the window; w 0: not possible.
 * Drawn only when something on it changed, and twice a second for what a plugin shows in the menu. */
static void ui_compose(int w, int h) {
    typedef struct { menu_state m; join_prompt jp; choice_prompt cp; int w, h, fps, notes, ach, hud, badges; char key[8]; } looks;
    static looks was, is;
    static int age;
    const int badges = ach_badges();                     /* every frame: takes the pictures that arrived */
    g_ui_inline = w <= 0 || h <= 0;
    const int moving = ach_drawing(!g_menu.hide_hud && !g_menu.open), notes = notice_showing();
    if (g_ui_inline || (!g_menu.open && !g_jp.open && !g_cp.open && !moving && !notes)) {
        ui_layer_hide();
        age = 0;
        return;
    }
    while (w > 2560) { w /= 2; h /= 2; }                 /* a 4K window: half its size, scaled evenly */
    memcpy(&is.m, &g_menu, sizeof is.m);
    memcpy(&is.jp, &g_jp, sizeof is.jp);
    memcpy(&is.cp, &g_cp, sizeof is.cp);
    is.m.prev = is.m.game_mask = is.jp.prev = is.jp.prev_psp = is.cp.prev = 0;
    is.m.hold = is.m.hold_x = is.m.pad_wait_n = 0;                     /* what counts and does not show */
    is.m.key_msg = is.m.key_msg > 0;
    is.m.pad_msg = is.m.pad_msg > 0;
    is.w = w; is.h = h; is.fps = framerate_game_fps(); is.notes = notes; is.ach = moving; is.hud = g_menu.hide_hud; is.badges = badges;
    memcpy(is.key, g_menu_key_name, sizeof is.key);
    if (age && age++ < 30 && moving != 2 && !memcmp(&is, &was, sizeof is)) return;
    menu_image im = { ui_layer_begin(w, h), w, h, 1 };
    if (!im.px) { g_ui_inline = 1; ui_layer_hide(); return; }
    draw_ui_into(&im);
    ui_layer_end();
    memcpy(&was, &is, sizeof was);
    age = 1;
}

static void draw_overlay_into(menu_image *im) {
    menu_image img = *im;
    if (g_menu.show_fps && !g_menu.hide_hud) fps_draw_both(&g_fpsm, gl_ge_interp() ? &g_shownm : NULL, &img);
#ifndef PSP2I_PROD
    {
        const char *ra = rateaudit_status();
        if (ra[0]) menu_text(&img, 4, SCREEN_H - 22, ra, 0xFFD040u);
    }
#endif
    plugins_compose(&img);
    if (g_ui_inline) draw_ui_into(&img);
    if (!g_cp.open && !g_jp.open && !g_menu.open) {
        const char *h;
        uint32_t rgb;
        for (int k = 0; k < 8 && plugins_overlay_line(k, &h, &rgb); k++) {
            const int x = (SCREEN_W - menu_text_width(h)) / 2, y = SCREEN_H - 40 - 10 * k;
            menu_text(&img, x + 1, y + 1, h, 0x000000u);
            menu_text(&img, x, y, h, rgb);
        }
    }
}

static void draw_overlay(void) {
    menu_image img = { g_rgba, SCREEN_W, SCREEN_H, 0 };
    draw_overlay_into(&img);
}

static void compose(void) {
    memcpy(g_rgba, g_frame, sizeof g_rgba);
    draw_overlay();
}
static void compose_shot(void) {   /* a test's picture: everything in it */
    const int was = g_ui_inline;
    g_ui_inline = 1;
    compose();
    g_ui_inline = was;
}
static void ui_window(void);       /* ui_compose for the window as it is now */

static uint64_t g_quit_at;
static int g_restart;                    /* 1: start the game again at the end; 2: start the update's setup */
static volatile long g_prof_keyed, g_prof_keyon;   /* (Windows: LONG, the same type) */
static volatile unsigned long long g_close_at;    /* (Windows: ULONGLONG, the same type) */
#ifdef _WIN32
static HWND g_wnd;
#else
static void *g_wnd;   /* Linux: the SDL window (win_sdl.c); the window code below is Windows' */
#endif
static int g_alt_enter;
static uint32_t g_keys;
static WPARAM g_menu_vk = VK_F1;

static uint32_t host_key(WPARAM vk) {
    if (vk == g_menu_vk) return MI_TOGGLE;
    if (vk == VK_ESCAPE || vk == VK_BACK) return MI_BACK;
    return 0;
}

static int g_swap_oc;
static float g_rs_saved;
static float g_rs_saved_y;
static int g_rs_on = 1;
static int g_deadzone_pct;
static int g_mouse_cam;
static int g_pc_typing = 1;   /* keyboard_typing=: PC typing into the game's own keyboard */
static int g_lockon;          /* enhanced_lock_on=: lockon.c */
static int g_plugins_menu;    /* plugins_menu=: the settings menu shows PLUGINS and PLUGIN SETTINGS */
static int g_snapshot_key;    /* snapshot_key=: F11 writes a snapshot (snapshot.h) */
static int g_effect_log;      /* effect_log=: how full the effect lists get (effect_limit.h) */
static pad_binds g_pad_binds;   /* pad_*=: the controller's buttons (pad_bind.h; display_load sets it, the defaults too) */

/* ---- Local players, game side: several copies on one PC ----
 * Which devices this copy reads (Plus1.ini input=; PSP2I_INPUT for one run): every one,
 * the keyboard and mouse only, the controllers only (all, or player 1..4's), or none.
 * The profile: this copy's own settings (Plus1.ini), saves (its ms\ folder, with the save
 * backups), logs and the game log: PSP2I_PROFILE, else the game folder. The game's files (disc,
 * voices, fonts, textures) stay shared. PSP2I_LOCAL_PLAYER=1..4: " - player N" in the window
 * title. Each profile has its own Plus1_online.ini, so each copy is its own player on servers
 * (oc_client.h oc_ini_seed makes the first one; player 1 is the PC's owner). */
enum { IN_ALL, IN_KEYBOARD, IN_PAD, IN_NONE };
static int g_input_saved = IN_ALL, g_input_slot_saved;   /* the file's */
static int g_input = IN_ALL, g_input_slot;               /* this run's */
static int input_parse(const char *s, int *slot) {
    char v[16] = "";
    size_t n = 0;
    while (*s == ' ' || *s == '\t') s++;
    while (*s && *s != '\r' && *s != '\n' && *s != ' ' && *s != ';' && n + 1 < sizeof v) v[n++] = (char)tolower((unsigned char)*s++);
    v[n] = 0;
    *slot = 0;
    if (!strcmp(v, "all") || !strcmp(v, "default") || !v[0]) return IN_ALL;
    if (!strcmp(v, "keyboard")) return IN_KEYBOARD;
    if (!strcmp(v, "none")) return IN_NONE;
    if (!strcmp(v, "pad")) return IN_PAD;
    if (!strncmp(v, "pad", 3) && v[3] >= '1' && v[3] <= '4' && !v[4]) { *slot = v[3] - '0'; return IN_PAD; }
    return -1;
}
static const char *input_key(int mode, int slot, char *buf, size_t cap) {
    if (mode == IN_PAD && slot) snprintf(buf, cap, "pad%d", slot);
    else snprintf(buf, cap, "%s", mode == IN_KEYBOARD ? "keyboard" : mode == IN_PAD ? "pad" : mode == IN_NONE ? "none" : "all");
    return buf;
}
static int keys_on(void) { return g_input == IN_ALL || g_input == IN_KEYBOARD; }
static char g_profile[600];
static int g_local_player;
static const wchar_t *player_suffix(void) {      /* the window title's " - player N" (local copies) */
    static const wchar_t *const S[] = { L"", L" - player 1", L" - player 2", L" - player 3", L" - player 4" };
    const wchar_t *s = S[g_local_player >= 0 && g_local_player <= 4 ? g_local_player : 0];
#ifndef PSP2I_PROD
    /* PSP2I_WINDOW_LABEL (test runs): " - <label>" after it, e.g. which copy the user should drive */
    static wchar_t lab[160];
    static int done;
    if (!done) {
        done = 1;
        const char *l = getenv("PSP2I_WINDOW_LABEL");
        if (l && *l) swprintf(lab, 160, L"%ls - %hs", s, l);
    }
    if (lab[0]) return lab;
#endif
    return s;
}
/* ---- end local players ---- */
static int g_psn_missions = 1;
static char g_plugins_off[1024];
static int g_test_ticks, g_test_logic;
static int g_draw_dist = 1;   /* draw_distance=: far unless Plus1.ini says otherwise */
static int g_vertex_arg = -1;
static int g_gpu_vertex = 1;

static void draw_dist_apply(void) {
    static uint64_t quiet_until;
    const uint64_t now = psp_sched_now_us();
    if (psp_utility_savedata_busy()) quiet_until = now + 3000000u;
#ifndef PSP2I_PROD   /* test: far stays on while saving, for the longest save-time lists (savelist.c) */
    static int keep = -1;
    if (keep < 0) { const char *e = getenv("PSP2I_TEST_FAR_IN_SAVE"); keep = e && atoi(e); }
    if (keep) quiet_until = 0;
#endif
    const uint8_t on = g_draw_dist && now >= quiet_until;
    if (psp_switch[0] != on) {
        psp_switch[0] = on;
        fprintf(stderr, "graphics: draw distance %s%s\n", on ? "far" : "normal",
                g_draw_dist && !on ? " (saving)" : "");
    }
}

/* NPC show distance. The game's visibility check (0x08A54640, a0 = the object) shows an object
 * when its distance to the player is under R - 50 and hides it at R (R at +476, R squared at
 * +480). R is worked out once, when the object is made (0x08A5649C: the area's draw distance,
 * 0x089FF210, or the object's own, the smaller). Some lobby and shop NPCs are made with the
 * area's shortest value, 200 (kind 2 with the byte 0x08ED4FF8 set while a script command makes
 * them: 0x08B79274), so they fade in only up close. DRAW DISTANCE's switch raises that to 3200,
 * but only for objects made while it is on: not for those made in the 3 s it is off around a
 * save (the game saves as it enters the online lobby), nor before it is turned on. So the check
 * itself raises R to at least 3200 while DRAW DISTANCE is far, or to npc_show_distance= (a dev
 * setting in Plus1.ini; 0: the game's own) when it is normal. Object fields only:
 * nothing reaches a save. */
#define FN_VISIBILITY 0x08A54640u
static float g_npc_show;
static unsigned long long g_npc_lifted;
static void show_lift(void) {
    const uint32_t obj = psp_cpu.r[4];
    const float lift = g_draw_dist ? 3200.0f : g_npc_show;
    if (lift > 0.0f && obj && psp_read_f32(obj + 476) < lift) {
        if (!g_npc_lifted++)
            fprintf(stderr, "graphics: an object's show distance %.0f -> %.0f (draw distance %s); more are counted at exit\n",
                    psp_read_f32(obj + 476), lift, g_draw_dist ? "far" : "normal, npc_show_distance");
        psp_write_f32(obj + 476, lift);
        psp_write_f32(obj + 480, lift * lift);
    }
}
static void hook_visibility(void (*original)(void)) { show_lift(); original(); }
/* The same radius decides when a far object's model is loaded (0x08A56C94, a0 = the object). */
#define FN_MODEL_NEAR 0x08A56C94u
static void hook_model_near(void (*original)(void)) { show_lift(); original(); }

/* ---- The PC keyboard in the game's own text keyboard (chat, names, searches) ----------------
 * The game draws its own keyboard (no PSP system keyboard). Two classes share one layout and one
 * per-frame input handler, 0x089A48E8 (vtable slot 22, a0 = the keyboard): the full keyboard
 * (made by 0x089A36F8) and the phone-style one (0x08CB7FEC), picked by the game's keyboard
 * setting. Its own keys go through 0x089A52DC(kb, character): a UTF-16 character (a few
 * Shift-JIS codes are the kana marks) goes in at the cursor and is committed at once outside
 * kana conversion. Backspace is cursor left (0x089A51F8) then delete at the cursor (0x089A5624),
 * as the game's own BS key; 0x089A5160 is cursor right. 0x089A5E04(kb, 1) is OK: it finishes a
 * pending kana conversion, or calls the owner's confirm callback (+364) with the text (+300),
 * which for chat sends the line; 0x089A5E04(kb, 0) calls the cancel callback (+368). Both close
 * the keyboard. All of it runs inside the hook, at the start of the keyboard's own input frame,
 * as the game's own keys do. While a keyboard was seen in the last 300 ms, typed characters go to
 * it and the game's keyboard-bound controls get no key presses (releases still pass); the
 * controller is untouched. Only printable ASCII is typed (the font's characters). Page Up/Down,
 * the arrows, Insert, Home, End and Delete press L/R, the D-pad, Circle, Triangle, Square and Cross there
 * (typing_keys.h): the tabs, the boxes, the bubble and Send, as on the controller. */
#define FN_KB_INPUT   0x089A48E8u
#define FN_KB_TYPE    0x089A52DCu
#define FN_KB_LEFT    0x089A51F8u
#define FN_KB_RIGHT   0x089A5160u
#define FN_KB_DELETE  0x089A5624u
#define FN_KB_FINISH  0x089A5E04u
#define FN_KB_FREE_A  0x089A89D8u
#define FN_KB_FREE_B  0x089A8B2Cu
enum { KBK_BACK = 8, KBK_ENTER = 13, KBK_ESC = 27, KBK_LEFT = 1, KBK_RIGHT = 2 };
static int g_chat_max = CHAT_MAX_DEFAULT;   /* chat_max_chars= (below) */
static typing_state g_typing;        /* the PSP buttons held by typing keys while the keyboard is open (typing_keys.h) */
/* PC typing into the game's keyboard: every system (Linux: the window's text from SDL, win_sdl.c) */
#ifdef _WIN32
static CRITICAL_SECTION g_kbq_lock;
static INIT_ONCE g_kbq_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK kbq_init(PINIT_ONCE o, PVOID p, PVOID *c) { (void)o; (void)p; (void)c; InitializeCriticalSection(&g_kbq_lock); return TRUE; }
#else   /* Linux: one mutex, ready from the start (the names below only up to this block's end) */
#include <pthread.h>
static pthread_mutex_t g_kbq_lock = PTHREAD_MUTEX_INITIALIZER;
#define InitOnceExecuteOnce(o, f, p, c) ((void)0)
#define EnterCriticalSection(m) pthread_mutex_lock(m)
#define LeaveCriticalSection(m) pthread_mutex_unlock(m)
#endif
static uint16_t g_kbq[64];
static int g_kbq_n;
static volatile uint32_t g_kb_obj;
static volatile uint64_t g_kb_seen_us;
static unsigned long long g_kb_typed;
static volatile int g_kb_closed;   /* the game's OK or cancel closed it (hook_kb_finish), though its object may live on */
static int kb_open(void) { return g_kb_obj && !g_kb_closed && psp_sched_now_us() - g_kb_seen_us < 300000u; }
/* The keyboard still exists but a submenu of its own has the input (Home on a chosen symbol): its handler
   does not run, so nothing is typed, but the typing keys still press buttons there (Delete = Cross backs
   out). Until the keyboard closes (hook_kb_finish) or the game frees it (hook_kb_free; a closed chat keyboard is
   not freed at once), at most 2 minutes after it last ran. */
static int kb_alive(void) { return g_kb_obj && !g_kb_closed && psp_sched_now_us() - g_kb_seen_us < 120000000u; }
static uint64_t g_kb_hold_us;   /* a sending OK is held since then (the game's chat cooldown) */
static void kbq_requeue(const uint16_t *k, int n) {   /* put keys back in front of any typed since */
    if (n <= 0) return;
    InitOnceExecuteOnce(&g_kbq_once, kbq_init, NULL, NULL);
    EnterCriticalSection(&g_kbq_lock);
    const int cap = (int)(sizeof g_kbq / sizeof g_kbq[0]);
    int keep = g_kbq_n;
    if (n > cap) n = cap;
    if (keep > cap - n) keep = cap - n;
    memmove(g_kbq + n, g_kbq, (size_t)keep * sizeof g_kbq[0]);
    memcpy(g_kbq, k, (size_t)n * sizeof g_kbq[0]);
    g_kbq_n = n + keep;
    LeaveCriticalSection(&g_kbq_lock);
}
static void kbq_push(uint16_t c) {
    InitOnceExecuteOnce(&g_kbq_once, kbq_init, NULL, NULL);
    EnterCriticalSection(&g_kbq_lock);
    if (g_kbq_n < (int)(sizeof g_kbq / sizeof g_kbq[0])) g_kbq[g_kbq_n++] = c;
    LeaveCriticalSection(&g_kbq_lock);
}
/* chat_max_chars= (20-70, 70 by default; the game's own is 20): the chat keyboard's typed text lives in a buffer of 21
   UTF-16 characters (+308, capacity +296 = 21, both keyboard classes; the typing at 0x089A5550 stops at
   +296 - 1) and its reset 0x089A5D58 cuts the shown text at +276 (20 for chat). For the chat keyboard (confirm
   callback 0x089A2CBC) the buffer is swapped once for a bigger one from the game's own heap (0x08D5D46C;
   the keyboard's destructor frees it with 0x08D5D5AC, as the original). The line sent is still wrapped to
   the speech bubble's two lines by the game (0x08B838B8): past that the rest is cut, nothing overflows. */
#define FN_GAME_ALLOC 0x08D5D46Cu
#define FN_GAME_FREE  0x08D5D5ACu
#define FN_CHAT_CB    0x089A2CBCu
static uint32_t g_chat_tried;   /* the keyboard last tried, and when (a refused allocation is retried once a second) */
static uint64_t g_chat_tried_us;
static void kb_grow_chat(uint32_t kb) {
    /* every chat keyboard, and the same one again after a send, while it has the game's capacity */
    if (g_chat_max <= CHAT_MAX_GAME || psp_read32(kb + 364) != FN_CHAT_CB) return;
    /* the keyboard stays open between messages: after a send the game may put its own
       limits back, so they are checked every frame */
    if (psp_read32(kb + 296) == (uint32_t)g_chat_max + 1) {
        if (psp_read32(kb + 276) == CHAT_MAX_GAME) psp_write32(kb + 276, (uint32_t)g_chat_max);
        return;
    }
    if (psp_read32(kb + 296) != CHAT_MAX_GAME + 1) return;
    if (kb == g_chat_tried && psp_sched_now_us() - g_chat_tried_us < 1000000u) return;   /* the heap said no: once a second */
    g_chat_tried_us = psp_sched_now_us();
    g_chat_tried = kb;
    /* Two buffers of 21 characters are sized by +296: +308 (the typed text) and +304 (a copy of it the game
       makes on every change, 0x089A5294). Both are swapped (a 70-character line crashed at the send
       when only +308 was: +304 overflowed into the heap). */
    const uint32_t cap = (uint32_t)g_chat_max + 1;   /* the text holds capacity - 1 (0x089A5598; 72 gave 71) */
    static const uint32_t FIELD[2] = { 308, 304 };
    uint32_t nb[2] = { 0, 0 };
    for (int k = 0; k < 2; k++) nb[k] = psp_call_guest(FN_GAME_ALLOC, cap * 2u, 32, 0);
    if (!nb[0] || !nb[1] || !psp_read32(kb + 308) || !psp_read32(kb + 304)) {
        for (int k = 0; k < 2; k++) if (nb[k]) psp_call_guest(FN_GAME_FREE, nb[k], 0, 0);
        fprintf(stderr, "keyboard: chat_max_chars %d: no memory for the bigger buffers, the game's 20 stay\n", g_chat_max);
        return;
    }
    for (int k = 0; k < 2; k++) {
        const uint32_t old = psp_read32(kb + FIELD[k]);
        for (uint32_t i = 0; i < cap; i++) psp_write16(nb[k] + 2u * i, i < CHAT_MAX_GAME + 1 ? psp_read16(old + 2u * i) : 0);
        psp_write32(kb + FIELD[k], nb[k]);
        psp_call_guest(FN_GAME_FREE, old, 0, 0);
    }
    psp_write32(kb + 296, cap);
    if (psp_read32(kb + 276) == CHAT_MAX_GAME) psp_write32(kb + 276, (uint32_t)g_chat_max);
    fprintf(stderr, "keyboard: chat lines up to %d characters (chat_max_chars)\n", g_chat_max);
}
/* The bubble experiment (dev builds, PSP2I_TEST_CHAT_LINES=3): the chat send 0x08B83BC0 wraps the line to 120 px
   and keeps only 2 lines (0x08B838B8(text, 2, 120), called at 0x08B83CD4): with the variable it keeps more, to
   see how the speech bubble and the chat log draw them. */
#define FN_TEXT_LINES   0x08B838B8u
#define RA_CHAT_LINES   0x08B83CDCu
#define RA_KB_RESET_LINES 0x089A5DA4u   /* the keyboard's commit/reset 0x089A5D58 trims its text to the box's lines (s0 = the keyboard) */
static int g_chat_lines;          /* lines a chat line keeps: 7 with chat_max_chars above 20 (PSP2I_TEST_CHAT_LINES in dev builds) */
static void hook_text_lines(void (*original)(void)) {
    if (g_chat_lines > 2 && psp_cpu.r[31] == RA_KB_RESET_LINES && psp_read32(psp_cpu.r[16] + 364) == FN_CHAT_CB) {
        psp_cpu.r[5] = (uint32_t)g_chat_lines;
        fprintf(stderr, "keyboard: the chat keyboard's commit keeps up to %d lines\n", g_chat_lines);
    }
    if (g_chat_lines > 2 && psp_cpu.r[31] == RA_CHAT_LINES) {
        psp_cpu.r[5] = (uint32_t)g_chat_lines;
        fprintf(stderr, "keyboard: the chat line keeps up to %d lines\n", g_chat_lines);
    }
    original();
}
/* Long chat lines on screen (chat_max_chars above 20). The text is laid out as the game's line limiter 0x08B838B8
   does: a character takes trunc(width(ch) * scale) + 2 px (width 0x08AD1360, scale = (12 - *0x08DFFE84) *
   *0x08E2CC3C, font size 12), a line breaks before the character that would pass the width, '\n' breaks too.
   - The chat log 0x089ABB78 gives every entry 24 px of text (two lines of 12, the loads at 0x089ABEB8 and
     0x089ABF78) and 36 px in all (0x089ABF88; the entry = s3 + s1 * 232, its text, already broken into
     lines by the sender, at +64): an entry of n > 2 lines gets 12 n and 12 + 12 n.
   - The text keyboard's box: see chat_site_box_y below. */
#define CHAT_LINES_LONG 7   /* 70 wide characters, 10 a line */
#define FN_GLYPH_W      0x08AD1360u
#define SITE_LOG_TEXT_A 0x089ABEB8u
#define SITE_LOG_TEXT_B 0x089ABF78u
#define SITE_LOG_ENTRY  0x089ABF88u
#define SITE_KB_TEXT_Y  0x089A7CCCu   /* the box's text y (+264) */
/* The box's background (a grey border and a dark inside, two rectangles from +264 y and +272 height): the phone
   keyboard's 0x08CB81A8 (keyboard in s1) and the full one's 0x089A6A00 (in s0) grow upward with the text. */
#define SITE_BOX_Y_P1 0x08CB8260u
#define SITE_BOX_H_P1 0x08CB8268u
#define SITE_BOX_Y_P2 0x08CB8300u
#define SITE_BOX_H_P2 0x08CB8304u
#define SITE_BOX_Y_F1 0x089A6AB8u
#define SITE_BOX_H_F1 0x089A6AC0u
#define SITE_BOX_Y_F2 0x089A6B58u
#define SITE_BOX_H_F2 0x089A6B5Cu
static int text_char_px(uint16_t ch) {
    const float scale = (12.0f - psp_read_f32(0x08DFFE84u)) * psp_read_f32(0x08E2CC3Cu);
    const int w = (int)psp_call_guest(FN_GLYPH_W, ch, 0, 0);
    return w > 0 ? (int)(int16_t)(int)((float)w * scale) + 2 : 0;
}
/* The index of each line's first character (at most max_lines); returns the number of lines. */
static int text_lines(uint32_t text, int width, uint32_t *starts, int max_lines) {
    int lines = 1, x = 0;
    if (max_lines > 0) starts[0] = 0;
    for (uint32_t i = 0; i < 256; i++) {
        const uint16_t ch = psp_read16(text + 2u * i);
        if (!ch) break;
        if (ch == '\n') { if (lines < max_lines) starts[lines] = i + 1; lines++; x = 0; continue; }
        const int px = text_char_px(ch);
        if (x + px > width && x > 0) { if (lines < max_lines) starts[lines] = i; lines++; x = 0; }
        x += px;
    }
    return lines;
}
static int chat_site_box_y(uint32_t addr, float *out);
static uint32_t g_box_kb;
static int g_box_up;               /* lines the chat box's text is moved up */
static int chat_site_f32(uint32_t site, uint32_t addr, float *out) {
    if (site == SITE_KB_TEXT_Y) return chat_site_box_y(addr, out);
    if (site == SITE_BOX_Y_P1 || site == SITE_BOX_Y_P2 || site == SITE_BOX_H_P1 || site == SITE_BOX_H_P2 ||
        site == SITE_BOX_Y_F1 || site == SITE_BOX_Y_F2 || site == SITE_BOX_H_F1 || site == SITE_BOX_H_F2) {
        const int phone = site == SITE_BOX_Y_P1 || site == SITE_BOX_Y_P2 || site == SITE_BOX_H_P1 || site == SITE_BOX_H_P2;
        const uint32_t kb = phone ? psp_cpu.r[17] : psp_cpu.r[16];
        if (kb != g_box_kb || g_box_up <= 0) return 0;
        const int is_y = site == SITE_BOX_Y_P1 || site == SITE_BOX_Y_P2 || site == SITE_BOX_Y_F1 || site == SITE_BOX_Y_F2;
        *out = psp_read_f32(addr) + (is_y ? -12.0f : 12.0f) * (float)g_box_up;
        return 1;
    }
    if (site != SITE_LOG_TEXT_A && site != SITE_LOG_TEXT_B && site != SITE_LOG_ENTRY) return 0;
    const uint32_t entry = psp_cpu.r[19] + psp_cpu.r[17] * 232u;
    int n = 1;
    for (uint32_t i = 0; i < 80; i++) {
        const uint16_t ch = psp_read16(entry + 64u + 2u * i);
        if (!ch) break;
        if (ch == '\n') n++;
    }
    if (n <= 2) return 0;
    const float game = psp_read_f32(addr);
    *out = site == SITE_LOG_ENTRY ? game + 12.0f * (float)(n - 2) : game * (float)n / 2.0f;
    return 1;
}
/* The box grows upward: the whole text is drawn, its first line moved up by 12 px for every
   line past two (the load of the text's y, +264, at 0x089A7CCC; s0 = the keyboard), so its last line stays in
   the box; the cursor and the highlight, placed by 0x089A4F74(kb, index), move up as much. */
#define FN_KB_POS 0x089A4F74u
static int chat_site_box_y(uint32_t addr, float *out) {
    const uint32_t kb = psp_cpu.r[16], text = psp_read32(kb + 300);
    if (!text || psp_read32(kb + 364) != FN_CHAT_CB) return 0;
    uint32_t starts[1];
    const int n = text_lines(text, (int)psp_read_f32(kb + 268), starts, 1);
    {   /* one line per keyboard and length step */
        static uint32_t seen_kb; static int seen_n;
        if (kb != seen_kb || n != seen_n) { seen_kb = kb; seen_n = n; gamelog_note("[typing] chat box: %d line(s)", n); }
    }
    g_box_kb = kb;
    g_box_up = n > 2 ? n - 2 : 0;
    if (!g_box_up) return 0;
    *out = psp_read_f32(addr) - 12.0f * (float)g_box_up;
    return 1;
}
static int chat_site_u32(uint32_t site, uint32_t addr, uint32_t *out) { (void)site; (void)addr; (void)out; return 0; }
static void hook_kb_pos(void (*original)(void)) {
    const uint32_t kb = psp_cpu.r[4];
    original();
    if (kb == g_box_kb && g_box_up > 0)
        psp_cpu.r[3] = psp_f32_to_bits(psp_bits_to_f32(psp_cpu.r[3]) - 12.0f * (float)g_box_up);
}
static void hook_kb_input(void (*original)(void)) {
    const uint32_t kb = psp_cpu.r[4];
    if (g_kb_obj != kb) { g_kb_obj = kb; fprintf(stderr, "keyboard: the game's keyboard is open (mode %u): PC typing goes to it\n", psp_read32(kb + 256)); }
    kb_grow_chat(kb);
    g_kb_closed = 0;
    g_kb_seen_us = psp_sched_now_us();
    uint16_t q[64];
    int n = 0;
    InitOnceExecuteOnce(&g_kbq_once, kbq_init, NULL, NULL);
    EnterCriticalSection(&g_kbq_lock);
    n = g_kbq_n;
    memcpy(q, g_kbq, (size_t)n * sizeof q[0]);
    g_kbq_n = 0;
    LeaveCriticalSection(&g_kbq_lock);
    for (int i = 0; i < n; i++) {
        const uint16_t c = q[i];
        if (c == KBK_ENTER || c == KBK_ESC) {
            /* The game sends at most one chat line a second (0x08B83E84: the chat object *0x08EDA684 keeps the last
               send's time and a 1.0 s interval at +8) and silently drops a line sent sooner (a fast 1-9
               run lost 2, 5 and 9). An OK that would send (nothing pending, +336 == 0) on the chat keyboard waits,
               with every key typed after it, until the game will take the line (at most 3 s). */
            if (c == KBK_ENTER && psp_read32(kb + 364) == FN_CHAT_CB && psp_read32(kb + 336) == 0) {
                const uint32_t chat = psp_read32(0x08EDA684u);
                if (chat && !psp_call_guest(0x08B83E84u, chat, 0, 0) && chat_hold_more(g_kb_hold_us, psp_sched_now_us())) {
                    if (!g_kb_hold_us) {   /* (was: the limit counted from 0, so the hold never started) */
                        g_kb_hold_us = psp_sched_now_us();
                        fprintf(stderr, "keyboard: chat line held: the game sends one a second\n");
                    }
                    kbq_requeue(q + i, n - i);
                    original();
                    return;
                }
            }
            if (g_kb_hold_us) fprintf(stderr, "keyboard: chat line released after %llu ms\n",
                                      (unsigned long long)((psp_sched_now_us() - g_kb_hold_us) / 1000u));
            g_kb_hold_us = 0;
            fprintf(stderr, "keyboard: %s from the PC keyboard (%llu character(s) typed)\n", c == KBK_ENTER ? "OK" : "cancel", g_kb_typed);
            psp_call_guest(FN_KB_FINISH, kb, c == KBK_ENTER, 0);
            kbq_requeue(q + i + 1, n - i - 1);   /* keys typed after it: the next frames (were dropped) */
            psp_cpu.r[2] = 1;      /* what the handler returns after its own OK */
            return;                /* the keyboard stays known (no g_kb_obj = 0): keys typed next queue for it */
        }
        if (c == KBK_BACK) { if (psp_call_guest(FN_KB_LEFT, kb, 0, 0) == 1) psp_call_guest(FN_KB_DELETE, kb, 0, 0); }
        else if (c == KBK_LEFT) psp_call_guest(FN_KB_LEFT, kb, 0, 0);
        else if (c == KBK_RIGHT) psp_call_guest(FN_KB_RIGHT, kb, 0, 0);
        else { psp_call_guest(FN_KB_TYPE, kb, c, 0); g_kb_typed++; }
    }
    original();
}
/* Commands typed in the game's chat (accounts; docs/protocol.md 4.10). FN_KB_FINISH(kb, 1) is the
 * keyboard's OK, from the pad or from the PC keyboard above. For the chat's keyboard, whose confirm
 * callback (+364) is 0x089A2CBC [traced: it sends the text it is given, *(kb + 300), UTF-16, as
 * chat through 0x08B83BC0], a line that starts with '/' goes to our server instead and the OK
 * becomes a cancel (FN_KB_FINISH(kb, 0)): the line never reaches the other players. Only while
 * connected to our server; Multi Mode chat is untouched. The answer shows in the overlay. */
#define FN_CHAT_CONFIRM 0x089A2CBCu
static void hook_kb_finish(void (*original)(void)) {
    const uint32_t kb = psp_cpu.r[4];
    if ((psp_cpu.r[5] & 0xFF) == 1 && kb && psp_read32(kb + 336) == 0 && psp_read32(kb + 364) == FN_CHAT_CONFIRM &&
        online_connected()) {
        const uint32_t t = psp_read32(kb + 300);
        char line[256];
        size_t n = 0;
        if (t >= 0x08800000u && t < 0x0A000000u)
            for (; n < sizeof line - 1; n++) {
                uint32_t c = psp_read16(t + 2u * (uint32_t)n);
                if (!c) break;
                if (c >= 0xFF01 && c <= 0xFF5E) c -= 0xFEE0;   /* full-width forms: their ASCII */
                if (c == 0x3000) c = ' ';
                line[n] = c >= 0x20 && c < 0x7F ? (char)c : '?';
            }
        line[n] = '\0';
        const char *p = line;
        while (*p == ' ') p++;
        if (*p == '/') {
            char first[24];
            snprintf(first, sizeof first, "%.*s", (int)strcspn(p, " "), p);   /* the log gets the command's name only */
            if (online_command(p) == 0) {
                fprintf(stderr, "chat: \"%s ...\" sent to the server as a command, not as chat\n", first);
                psp_cpu.r[5] = 0;                               /* OK -> cancel: the game sends nothing */
            } else fprintf(stderr, "chat: \"%s\" not sent (not connected): it goes as chat\n", first);
        }
    }
    const int closes = kb && kb_finish_closes((psp_cpu.r[5] & 0xFF) == 1, psp_read32(kb + 336), psp_read32(kb + 256));
    original();
    if (closes && kb == g_kb_obj && !g_kb_closed) { g_kb_closed = 1; fprintf(stderr, "keyboard: closed by the game's OK or cancel\n"); }
}
static void hook_kb_free(void (*original)(void)) {
    if (psp_cpu.r[4] == g_chat_tried) g_chat_tried = 0;
    if (psp_cpu.r[4] == g_kb_obj && g_kb_obj) { g_kb_obj = 0; fprintf(stderr, "keyboard: the game's keyboard closed\n"); }
    original();
}
/* A window of ours has the keyboard: the settings menu or one of the prompts. */
static int own_window_open(void) { return g_menu.open || g_jp.open || g_cp.open || plugins_choice_open(); }
/* A window message while the game's keyboard is open: 1 when it was taken for typing (the rules: typing_route). */
static int kb_text_msg(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg != WM_CHAR && msg != WM_KEYDOWN && msg != WM_KEYUP) return 0;
    const int on = g_pc_typing != 0;
    const uint32_t was = g_typing.pad;
    const int r = typing_route(&g_typing, own_window_open(), on && kb_open(), on && kb_alive(),
                               msg == WM_CHAR ? TYPING_CHAR : msg == WM_KEYDOWN ? TYPING_DOWN : TYPING_UP,
                               (unsigned)wp, (lp & (1 << 30)) != 0, (unsigned)g_menu_vk);
    if (g_typing.pad != was) ctrl_commit();
    if (r == TYPING_TYPE) {
        if (wp == '\b') kbq_push(KBK_BACK);
        else if (wp == '\r') kbq_push(KBK_ENTER);
        else if (wp == 27) kbq_push(KBK_ESC);
        else if (wp >= 0x20 && wp <= 0x7E) kbq_push((uint16_t)wp);
    }
    return r != TYPING_PASS;
}
#ifndef _WIN32
#undef InitOnceExecuteOnce
#undef EnterCriticalSection
#undef LeaveCriticalSection
#endif

static key_binds g_bind;     /* key_*=, key2_*=: the keys and mouse buttons (key_bind.h; display_load sets it, the defaults too) */
static key_held  g_key_held;

static unsigned g_kstick;
static void key_stick_apply(uint8_t *ax, uint8_t *ay) {
    if (!g_kstick) return;
    *ax = (uint8_t)(128 + 127 * (((g_kstick & 8) != 0) - ((g_kstick & 4) != 0)));
    *ay = (uint8_t)(128 + 127 * (((g_kstick & 2) != 0) - ((g_kstick & 1) != 0)));
}

/* A key down or up: the buttons and the stick from all the keys held. */
static void keys_held_set(WPARAM vk, int down) {
    key_held_set(&g_key_held, &g_bind, (unsigned)vk, down);
    g_keys = key_held_psp(&g_key_held);
    g_kstick = key_held_stick(&g_key_held);
}
static uint32_t key_bit(WPARAM vk) {   /* the PSP buttons one key presses */
    key_held one = { { 0 } };
    key_held_set(&one, &g_bind, (unsigned)vk, 1);
    return key_held_psp(&one);
}

static int g_keys_save;
/* The KEYBOARD/MOUSE page changed the keys: use them (nothing stays held) and save them. */
static void keys_from_menu(void) {
    g_bind = g_menu.keys;
    memset(&g_key_held, 0, sizeof g_key_held);
    g_keys = 0;
    g_kstick = 0;
    g_keys_save = 1;
}
static int key_capture(WPARAM vk, int first) {
    if (!g_menu.open || !g_menu.key_wait) return 0;
    if (!first) return 1;
    if (vk == VK_ESCAPE) { menu_key_done(&g_menu); return 1; }
    if (vk == g_menu_vk || vk == VK_BACK) return 1;
    const int row = g_menu.key_wait - MENU_KEY_FIRST;
    char l[48];
    if (!menu_key_take(&g_menu, (unsigned)vk)) return 1;
    keys_from_menu();
    key_binds_ini_text(&g_bind, row, g_menu.key_col, l, sizeof l);
    fprintf(stderr, "menu: %s\n", l);
    return 1;
}

/* SETTINGS > NETWORK: the values from where they live (the online ini, the direct link) */
static void net_to_menu(void) {
    char sv[300];
    online_server(sv, sizeof sv);
    snprintf(g_menu.net_server, sizeof g_menu.net_server, "%s", sv);
    memset(g_menu.net_saved, 0, sizeof g_menu.net_saved);
    memset(g_menu.net_saved_name, 0, sizeof g_menu.net_saved_name);
    int n = 0;
    for (; n < NET_SAVED; n++) {
        const char *v = online_saved_server(n), *nm = online_saved_name(n);
        if (!v) break;
        snprintf(g_menu.net_saved[n], sizeof g_menu.net_saved[n], "%s", v);
        snprintf(g_menu.net_saved_name[n], sizeof g_menu.net_saved_name[n], "%s", nm ? nm : "");
    }
    if (g_menu.net_saved_sel >= n) g_menu.net_saved_sel = n ? n - 1 : 0;
    /* ACCOUNT, PASSWORD: those of the Internet server shown (its saved entry) */
    g_menu.net_account[0] = g_menu.net_password[0] = '\0';
    for (int i = 0; i < n; i++)
        if (!strcmp(g_menu.net_saved[i], g_menu.net_server)) {
            const char *a = online_saved_account(i), *p = online_saved_password(i);
            snprintf(g_menu.net_account, sizeof g_menu.net_account, "%s", a ? a : "");
            snprintf(g_menu.net_password, sizeof g_menu.net_password, "%s", p ? p : "");
            break;
        }
    char a[256];
    int p = 27321;
    adhoc_link_get_address(a, sizeof a, &p);
    snprintf(g_menu.net_join, sizeof g_menu.net_join, "%s", a);
    snprintf(g_menu.net_port, sizeof g_menu.net_port, "%d", p);
}

static void update_from_menu(void);
static void net_changed(void) {
    switch (g_menu.net_changed) {
    case MENU_RA_SIGN:
        ach_from_menu(&g_menu);
        break;
    case MENU_UPD_GO: case MENU_UPD_AUTO:
        update_from_menu();
        break;
    case MENU_NET_SERVER:
        online_set_server(g_menu.net_server);
        g_menu.net_saved_sel = 0;   /* it is first in the list now */
        net_to_menu();
        break;
    case MENU_NET_SAVED:
        if (g_menu.net_action == NET_ACT_DELETE) online_forget_server(g_menu.net_target);
        else if (g_menu.net_action == NET_ACT_NAME)
            online_name_server(g_menu.net_target, g_menu.net_saved_name[g_menu.net_saved_sel]);
        net_to_menu();
        break;
    case MENU_NET_ACCOUNT: case MENU_NET_PASSWORD:
        online_set_account(g_menu.net_server, g_menu.net_account, g_menu.net_password);
        fprintf(stderr, "menu: the account for %s is \"%s\"%s (saved; used from the next connection)\n", g_menu.net_server,
                g_menu.net_account, g_menu.net_password[0] ? ", with a password" : "");
        net_to_menu();
        break;
    case MENU_NET_HOST_PORT: case MENU_NET_JOIN:
        adhoc_link_set_address(g_menu.net_join, atoi(g_menu.net_port));
        fprintf(stderr, "menu: Multi Mode join address \"%s\", host port %s (saved)\n", g_menu.net_join, g_menu.net_port);
        break;
    }
}

/* The join-window lockout check (lead, 2026-12-18): for 30 s after the join window opens or
 * closes, every change of input is logged (the controller, the keys, what the game gets, and what
 * blocks it: menu, prompts, a plugin's choice, a replay), and focus changes too. */
static ULONGLONG g_in_watch;
static int g_jp_by_key;
static void in_watch(const char *why) {
    g_in_watch = GetTickCount64() + 30000;
    gamelog_note("[input] %s: input logged for 30 s", why);
}
static void jp_answered(int r) {
    g_swallow = g_pad_bits;
    gamelog_note("[input] join window closed (%s, by %s)", r == 1 ? "accepted" : "cancelled", g_jp_by_key ? "the keyboard" : "the controller");
    in_watch("join window closed");
    if (g_jp.mode == JP_PASSWORD) adhoc_link_password_answer(r == 1, jp_pass(&g_jp));
    else adhoc_link_prompt_answer(r == 1, jp_addr(&g_jp), jp_port(&g_jp), jp_pass(&g_jp));
}

/* SETTINGS > NETWORK (adhoc-readdress): typed text goes to the field being edited. Keys typed
   while editing never reach the game (their key-ups still do, so nothing stays held). A
   character is taken only after a key went down during the edit: the Circle key's own 'x' that
   opened the editor is not typed in. */
static volatile LONG g_menu_char_fx;
static int g_edit_armed;

static int menu_edit_msg(UINT msg, WPARAM wp, LPARAM lp) {
    if (!menu_editing(&g_menu)) { g_edit_armed = 0; return 0; }
    if (msg == WM_KEYDOWN && wp != g_menu_vk && wp != VK_LBUTTON) {
        if (!(lp & (1 << 30))) g_edit_armed = 1;
        const int c = wp == VK_LEFT ? MENU_CH_LEFT : wp == VK_RIGHT ? MENU_CH_RIGHT : wp == VK_HOME ? MENU_CH_HOME
                    : wp == VK_END ? MENU_CH_END : wp == VK_DELETE ? MENU_CH_DELETE : 0;
        if (c) InterlockedOr(&g_menu_char_fx, menu_char(&g_menu, c));
        return 1;
    }
    if (msg == WM_CHAR) {
        if (g_edit_armed) InterlockedOr(&g_menu_char_fx, menu_char(&g_menu, (int)wp));
        return 1;
    }
    return 0;
}

/* ---- The snapshot key (STATUS 6aa; snapshot.h, d3d11.c): F11 (no controller combination), only with
 * snapshot_key=on in Plus1.ini.
 * F11: no code reads it (our tools use F1, the menu key, and F5-F9/F12 in test builds only),
 * unless the player made it the menu key or bound it to a game control: then it stays theirs.
 * Only on the Direct3D 11 renderer. ---- */
static void snapshot_done(const char *dir, const char *summary, int textures, int differ) {
    (void)textures; (void)differ;
    notice_post("snapshot saved", 4000);
    gamelog_note("[snapshot] saved in %s: %s", dir, summary);
    fprintf(stderr, "snapshot: saved in %s: %s\n", dir, summary);
}
static void snapshot_press(const char *how) {
#ifdef _WIN32
    if (g_renderer == REN_D3D11) {
        char name[64], dir[700];
        const time_t now = time(NULL);
        const struct tm *tmv = localtime(&now);
        if (!tmv || !strftime(name, sizeof name, "snapshot_%Y-%m-%d_%H-%M-%S", tmv)) snprintf(name, sizeof name, "snapshot_%llu", (unsigned long long)now);
        log_path(dir, sizeof dir, g_profile, name);
        const int r = d3d11_snapshot_request(dir, snapshot_done);
        if (r == 0) { gamelog_note("[snapshot] %s at game frame %llu: recording the next frame", how, (unsigned long long)psp_display_flips()); return; }
        if (r == -1) { notice_post("snapshot: still saving the last one", 3000); return; }
    }
#endif
    (void)how;
    notice_post("snapshot: only with renderer=d3d11", 4000);
    gamelog_note("[snapshot] %s: the snapshot works only with the Direct3D 11 renderer", how);
}
static int snapshot_key(WPARAM vk) {
    return snapshot_is_key(g_snapshot_key, (unsigned)vk, (unsigned)g_menu_vk, &g_bind.vk[0][0], 2 * KB_N);
}
/* ---- end of the snapshot key ---- */

/* HIDE HUD (hud_size.h): F4 switches what the menu's row switches, not while the game's text keyboard is open. */
static int hide_hud_key(WPARAM vk) {
    return key_is_free(VK_F4, (unsigned)vk, (unsigned)g_menu_vk, &g_bind.vk[0][0], 2 * KB_N) && !kb_alive();
}
static void hide_hud_apply(void) {   /* every frame */
    static int was;
    if (g_menu.hide_hud == was) return;
    was = g_menu.hide_hud;
    hud_hide_set(was);
    gamelog_note("[hud] %s", was ? "hidden" : "shown");
}

/* FIRST PERSON, on the controller or the keyboard: a press asks the game for it (fpview.c), not while a
 * window of ours is open. */
static void first_person_press(void) {
    if (!own_window_open()) fpview_press();
}

static void game_msg(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    (void)h;
    if (msg == WM_KEYDOWN) g_by_keys = 1;       /* the mouse's buttons come as keys too */
    if (menu_edit_msg(msg, wp, lp)) return;
    if (kb_text_msg(msg, wp, lp)) return;
    if (g_cp.open && msg == WM_KEYDOWN) {
        const int r = wp == VK_UP ? cp_key(&g_cp, 3) : wp == VK_DOWN ? cp_key(&g_cp, 4)
                    : wp == VK_RETURN ? cp_key(&g_cp, 13) : wp == VK_ESCAPE ? cp_key(&g_cp, 27) : 0;
        if (r) cp_answered(r);
        return;
    }
    if (g_cp.open && (msg == WM_CHAR || msg == WM_KEYUP)) return;
    if (g_jp.open && (msg == WM_CHAR || msg == WM_KEYDOWN || msg == WM_KEYUP)) {
        int r = 0;
        if (msg == WM_CHAR) r = jp_key(&g_jp, (int)wp);
        else if (msg == WM_KEYDOWN && wp == VK_UP) r = jp_key(&g_jp, 3);
        else if (msg == WM_KEYDOWN && wp == VK_DOWN) r = jp_key(&g_jp, 4);
        else if (msg == WM_KEYDOWN && (wp == VK_LEFT || wp == VK_RIGHT)) r = jp_key(&g_jp, wp == VK_LEFT ? 5 : 6);
        if (r) { g_jp_by_key = 1; jp_answered(r); ctrl_commit(); }   /* the game gets its input back at once, as on the pad */
        return;
    }
    switch (msg) {
    case WM_KEYDOWN: {
        const int first = !(lp & (1 << 30));
#ifndef PSP2I_PROD
        if (wp == VK_F12 && first) g_dump_key = 1;
        if (wp == VK_F9 && first && g_menu_vk != VK_F9) { functrace_toggle(); return; }
        if (wp == VK_F5 && first && g_menu_vk != VK_F5 && getenv("PSP2I_GAMETRACE") && strcmp(getenv("PSP2I_GAMETRACE"), "auto")) { gametrace_key(); return; }
        if (wp == VK_F7 && first && g_menu_vk != VK_F7) { rateaudit_start(); return; }
        if (wp == VK_F6 && first && g_menu_vk != VK_F6) { rateaudit_start_press(); return; }
        if (wp == VK_F8 && first && g_menu_vk != VK_F8) {
            g_prof_keyed = 1;
            g_prof_keyon = !g_prof_keyon;
            fprintf(stderr, "profile: F8 -- sampling %s\n", g_prof_keyon ? "on" : "off");
            gamelog_note("[profile] F8: sampling %s", g_prof_keyon ? "on (press F8 again to stop)" : "off");
            return;
        }
#endif
        if (key_capture(wp, first)) return;
        if (g_menu.open && (wp == VK_LBUTTON || wp == VK_RBUTTON)) {   /* in the menu the mouse is a mouse (its place: winq_mouse) */
            menu_mouse(wp == VK_LBUTTON ? PTR_LEFT : PTR_RIGHT, (int)(lp & 0x3FFF), (int)(lp >> 14 & 0x3FFF));
            return;
        }
        if (g_menu.open && g_menu.pad_wait) {   /* CONTROLLER waits for a button: Esc cancels, no other key counts */
            if (first && wp == VK_ESCAPE) menu_pad_cancel(&g_menu);
            return;
        }
        if (hide_hud_key(wp)) { if (first) g_menu.hide_hud = !g_menu.hide_hud; return; }
        if (snapshot_key(wp)) { if (first) snapshot_press("F11"); return; }
        const uint32_t hk = host_key(wp);
        if (hk) { g_host_held |= hk; if (first) g_host_latched |= hk; return; }
        if (first && key_row_is(&g_bind, KB_FIRST_PERSON, (unsigned)wp) && keys_on() && !kb_alive()) first_person_press();   /* not from the game's text keyboard */
        if (first) g_keys_latched |= key_bit(wp);
        keys_held_set(wp, 1); ctrl_commit(); return;
    }
    case WM_KEYUP:
        g_host_held &= ~host_key(wp); keys_held_set(wp, 0); ctrl_commit(); return;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN && (lp & (1 << 29))) {
            if (!(lp & (1 << 30))) g_alt_enter = 1;
            return;
        }
        break;
#ifdef _WIN32   /* (Linux sends no WM_SIZE: the SDL window is sized per frame) */
    case WM_SIZE: present_resized(); web_overlay_resize(); return;
    case WM_MOUSEWHEEL: menu_mouse(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? PTR_WHEEL_UP : PTR_WHEEL_DOWN, 0, 0); return;
#endif
    case WM_CLOSE: return;
    }
}

#ifdef _WIN32   /* the window and its messages (Linux: win_sdl.c) */
static void gdi_paint(void) {
    HDC dc = GetDC(g_wnd);
    if (!dc) return;
    RECT rc;
    GetClientRect(g_wnd, &rc);
    int x, y, w, hh;
    present_fit(rc.right, rc.bottom, SCREEN_W, SCREEN_H, &x, &y, &w, &hh);
    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RECT bar;
    if (x > 0) {
        SetRect(&bar, 0, 0, x, rc.bottom); FillRect(dc, &bar, black);
        SetRect(&bar, x + w, 0, rc.right, rc.bottom); FillRect(dc, &bar, black);
    }
    if (y > 0) {
        SetRect(&bar, 0, 0, rc.right, y); FillRect(dc, &bar, black);
        SetRect(&bar, 0, y + hh, rc.right, rc.bottom); FillRect(dc, &bar, black);
    }
    SetStretchBltMode(dc, COLORONCOLOR);
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = SCREEN_W;
    bi.bmiHeader.biHeight = -SCREEN_H;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    StretchDIBits(dc, x, y, w, hh, 0, 0, SCREEN_W, SCREEN_H, g_rgba, &bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(g_wnd, dc);
}

typedef struct { UINT msg; WPARAM wp; LPARAM lp; } win_msg;
#define WIN_QUEUE 512
static win_msg g_winq[WIN_QUEUE];
static unsigned g_winq_head, g_winq_tail;
static CRITICAL_SECTION g_winq_lock;

static void winq_push(UINT msg, WPARAM wp, LPARAM lp) {
    EnterCriticalSection(&g_winq_lock);
    if (g_winq_tail - g_winq_head < WIN_QUEUE) {
        win_msg *m = &g_winq[g_winq_tail++ % WIN_QUEUE];
        m->msg = msg; m->wp = wp; m->lp = lp;
    }
    LeaveCriticalSection(&g_winq_lock);
}

/* A click's place in the window, in a key message's lParam: 14 bits each, clear of the bits a key message uses. */
static LPARAM winq_mouse(LPARAM lp) {
    const int x = (short)LOWORD(lp), y = (short)HIWORD(lp);
    return (LPARAM)(x < 0 ? 0 : x & 0x3FFF) | (LPARAM)(y < 0 ? 0 : y & 0x3FFF) << 14;
}
static volatile LONG g_mouse_moved;
static volatile LPARAM g_mouse_place;

#define WM_APP_MOUSECAP (WM_APP + 7)

#define WM_APP_ACTIVATE (WM_APP + 8)
#define WM_APP_CURSOR   (WM_APP + 31)   /* controller input: hide the cursor (cursor_hide.h) */
static volatile LONG g_cursor_hidden;   /* hidden by controller input until the mouse moves or clicks */
static POINT g_cursor_at;               /* where the cursor was when it was hidden */
static int cursor_our_windows(void) { return g_menu.open || g_jp.open || g_cp.open || plugins_choice_open(); }
static void cursor_pad(int input) {     /* any thread: the controller was used */
    if (!cursor_next(g_cursor_hidden, input, 0) || g_cursor_hidden) return;
    InterlockedExchange(&g_cursor_hidden, 1);
    if (g_wnd) PostMessageW(g_wnd, WM_APP_CURSOR, 0, 0);
}
static volatile LONG g_mouse_dx, g_mouse_dy;
static volatile LONG g_mouse_held;
static int g_mouse_want;
static int g_sizemove;

static void mouse_hold(HWND h, int on) {
    if (on) {
        RECT r;
        GetClientRect(h, &r);
        POINT a = { r.left, r.top }, b = { r.right, r.bottom };
        ClientToScreen(h, &a);
        ClientToScreen(h, &b);
        const RECT s = { a.x, a.y, b.x, b.y };
        ClipCursor(&s);
        if (!g_mouse_held) while (ShowCursor(FALSE) >= 0) {}
    } else {
        ClipCursor(NULL);
        if (g_mouse_held) while (ShowCursor(TRUE) < 0) {}
    }
    InterlockedExchange(&g_mouse_held, on);
}

static int cursor_in_client(HWND h) {
    POINT pt;
    RECT r;
    if (!GetCursorPos(&pt) || !ScreenToClient(h, &pt) || !GetClientRect(h, &r)) return 0;
    return PtInRect(&r, pt);
}

static void mouse_hold_if_wanted(HWND h) {
    if (g_mouse_want && !g_sizemove && GetForegroundWindow() == h && cursor_in_client(h)) mouse_hold(h, 1);
}

#define STUCK_TIMER 1
static volatile LONG g_game_stopped;
static LRESULT CALLBACK wnd_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INPUT: {
        RAWINPUT ri;
        UINT sz = sizeof ri;
        if (g_mouse_held && GetRawInputData((HRAWINPUT)lp, RID_INPUT, &ri, &sz, sizeof(RAWINPUTHEADER)) != (UINT)-1
            && ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            InterlockedExchangeAdd(&g_mouse_dx, ri.data.mouse.lLastX);
            InterlockedExchangeAdd(&g_mouse_dy, ri.data.mouse.lLastY);
        }
        break;
    }
    case WM_APP_CURSOR:
        if (cursor_hide_now(g_cursor_hidden, cursor_our_windows()) && GetForegroundWindow() == h && cursor_in_client(h)) {
            GetCursorPos(&g_cursor_at);
            SetCursor(NULL);
        }
        return 0;
    case WM_APP_MOUSECAP:
        g_mouse_want = (int)wp;
        if (g_mouse_want) mouse_hold_if_wanted(h);
        else if (g_mouse_held) mouse_hold(h, 0);
        return 0;
    case WM_APP_ACTIVATE: {

        const HWND fg = GetForegroundWindow();
        const DWORD me = GetCurrentThreadId(), ft = fg ? GetWindowThreadProcessId(fg, NULL) : 0;
        const int attach = ft && ft != me && AttachThreadInput(me, ft, TRUE);
        BringWindowToTop(h);
        const BOOL ok = SetForegroundWindow(h);
        SetActiveWindow(h);
        SetFocus(h);
        if (attach) AttachThreadInput(me, ft, FALSE);
        fprintf(stderr, "window: made the active window at start%s\n", ok ? "" : " (Windows refused the foreground)");
        return 0;
    }
    case WM_ACTIVATE:
        if (g_in_watch && GetTickCount64() < g_in_watch)
            gamelog_note("[input] the game window %s", LOWORD(wp) == WA_INACTIVE ? "lost the focus" : "got the focus");

        if (LOWORD(wp) == WA_INACTIVE) { if (g_mouse_held) mouse_hold(h, 0); }
        else mouse_hold_if_wanted(h);
        stickykeys_focus(LOWORD(wp) != WA_INACTIVE);   /* the Shift x5 shortcut off only while we have the focus */
        break;
    case WM_MOUSEACTIVATE:   /* a click that brings the window to the front only does that: no Square, no Triangle */
        if (LOWORD(lp) == HTCLIENT) { gamelog_note("[keys] the click that activated the window was not passed to the game"); return MA_ACTIVATEANDEAT; }
        break;
    case WM_ENTERSIZEMOVE:
        g_sizemove = 1;
        if (g_mouse_held) mouse_hold(h, 0);
        break;
    case WM_EXITSIZEMOVE:
        g_sizemove = 0;
        mouse_hold_if_wanted(h);
        break;
    case WM_MOVE:
        if (g_mouse_held && !g_sizemove) mouse_hold(h, 1);
        break;
    case WM_SETCURSOR:
        if (g_mouse_held && LOWORD(lp) == HTCLIENT) { SetCursor(NULL); return TRUE; }
        if (g_cursor_hidden && LOWORD(lp) == HTCLIENT) {
            const UINT m = HIWORD(lp);
            int mouse = m == WM_LBUTTONDOWN || m == WM_RBUTTONDOWN || m == WM_MBUTTONDOWN || m == WM_XBUTTONDOWN;
            if (m == WM_MOUSEMOVE) { POINT p; if (GetCursorPos(&p) && (p.x != g_cursor_at.x || p.y != g_cursor_at.y)) mouse = 1; }
            if (!cursor_next(1, 0, mouse)) InterlockedExchange(&g_cursor_hidden, 0);   /* the mouse is back: shown */
            else if (cursor_hide_now(1, cursor_our_windows())) { SetCursor(NULL); return TRUE; }
        }
        break;
    case WM_CHAR: case WM_KEYDOWN: case WM_KEYUP:
        winq_push(msg, wp, lp);
        return 0;

    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: case WM_MBUTTONDOWN: case WM_XBUTTONDOWN:
    case WM_LBUTTONUP: case WM_RBUTTONUP: case WM_MBUTTONUP: case WM_XBUTTONUP: {
        const int down = msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN || msg == WM_XBUTTONDOWN;
        const WPARAM vk = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP ? VK_LBUTTON
                        : msg == WM_RBUTTONDOWN || msg == WM_RBUTTONUP ? VK_RBUTTON
                        : msg == WM_MBUTTONDOWN || msg == WM_MBUTTONUP ? VK_MBUTTON
                        : GET_XBUTTON_WPARAM(wp) == XBUTTON2 ? VK_XBUTTON2 : VK_XBUTTON1;
        winq_push(down ? WM_KEYDOWN : WM_KEYUP, vk, winq_mouse(lp));
        if (down && !g_mouse_held) mouse_hold_if_wanted(h);
        if (down) SetCapture(h);
        else if (!(GET_KEYSTATE_WPARAM(wp) & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON | MK_XBUTTON1 | MK_XBUTTON2))) ReleaseCapture();
        return msg == WM_XBUTTONDOWN || msg == WM_XBUTTONUP ? TRUE : 0;
    }
    case WM_MOUSEMOVE:                                   /* the last place is enough, however often it moves */
        if (g_menu.open) { g_mouse_place = winq_mouse(lp); InterlockedExchange(&g_mouse_moved, 1); }
        break;
    case WM_MOUSEWHEEL:
        if (g_menu.open && !g_menu.key_wait) { winq_push(WM_MOUSEWHEEL, wp, 0); return 0; }
        break;
    case WM_SYSKEYDOWN:
        if (wp == VK_RETURN && (lp & (1 << 29))) { winq_push(msg, wp, lp); return 0; }
        break;
    case WM_SYSCHAR:
        if (wp == '\r') return 0;
        break;
    case WM_SIZE:
        if (g_mouse_held) mouse_hold(h, 1);
        winq_push(msg, wp, lp);
        web_overlay_post(WEB_POST_RESIZE);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CLOSE:

        if (!g_close_at) {
            g_close_at = GetTickCount64();
            ShowWindow(h, SW_HIDE);
            audio_set_master(0.0f);
            psp_request_exit();
            winq_push(msg, wp, lp);
            web_overlay_post(WEB_POST_CLOSE);
            SetTimer(h, STUCK_TIMER, 10000, NULL);
        }
        return 0;
    case WM_TIMER:
        if (wp == STUCK_TIMER && !g_game_stopped) { stickykeys_restore(); TerminateProcess(GetCurrentProcess(), 1); }
        break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static HANDLE g_win_ready;

static DWORD WINAPI window_thread(LPVOID arg) {
    WNDCLASSW *wc = (WNDCLASSW *)arg;              /* a Unicode window, for the title */
    RegisterClassW(wc);
    g_wnd = CreateWindowW(L"psp2i", WINDOW_TITLE, WS_OVERLAPPEDWINDOW,
                          CW_USEDEFAULT, CW_USEDEFAULT, SCREEN_W * 2, SCREEN_H * 2,
                          NULL, NULL, wc->hInstance, NULL);
    SetEvent(g_win_ready);
    if (!g_wnd) return 1;
    if (g_local_player) { wchar_t t[96]; swprintf(t, 96, L"%ls%ls", WINDOW_TITLE, player_suffix()); SetWindowTextW(g_wnd, t); }   /* local players */
    {
        RAWINPUTDEVICE rid = { 0x01, 0x02, 0, g_wnd };
        RegisterRawInputDevices(&rid, 1, sizeof rid);
    }
    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    return 0;
}

static void window_apply_res(int mode) {
    if (!g_wnd) return;
    if (IsZoomed(g_wnd) || IsIconic(g_wnd)) ShowWindow(g_wnd, SW_RESTORE);
    MONITORINFO mi;
    memset(&mi, 0, sizeof mi);
    mi.cbSize = sizeof mi;
    GetMonitorInfoA(MonitorFromWindow(g_wnd, MONITOR_DEFAULTTONEAREST), &mi);
    int w, h;
    if (!menu_res_size(mode, &w, &h)) {
        const RECT m = mi.rcMonitor;
        SetWindowLongPtrW(g_wnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(g_wnd, HWND_TOP, m.left, m.top, m.right - m.left, m.bottom - m.top,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    } else {
        const RECT wa = mi.rcWork;
        RECT r = { 0, 0, w, h };
        AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        const int fw = (r.right - r.left) - w, fh = (r.bottom - r.top) - h;
        const int aw = (wa.right - wa.left) - fw, ah = (wa.bottom - wa.top) - fh;
        if (w > aw || h > ah) {
            int x, y;
            present_fit(aw, ah, w, h, &x, &y, &w, &h);
            fprintf(stderr, "window: %s does not fit this monitor; using %dx%d\n", menu_res_name(mode), w, h);
        }
        SetWindowLongPtrW(g_wnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(g_wnd, HWND_NOTOPMOST,
                     wa.left + ((wa.right - wa.left) - (w + fw)) / 2, wa.top + ((wa.bottom - wa.top) - (h + fh)) / 2,
                     w + fw, h + fh, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
    present_resized();
}

static void window_open(int res) {
    WNDCLASSW wc;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"psp2i";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.style = CS_OWNDC;

    wc.hIcon = (HICON)LoadImageW(wc.hInstance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                 GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
    InitializeCriticalSection(&g_winq_lock);
    g_win_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    HANDLE t = CreateThread(NULL, 0, window_thread, &wc, 0, NULL);
    if (t) { WaitForSingleObject(g_win_ready, INFINITE); CloseHandle(t); }
    {
        HICON sm_icon = (HICON)LoadImageA(wc.hInstance, MAKEINTRESOURCEA(1), IMAGE_ICON,
                                        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
        if (wc.hIcon) SendMessageA(g_wnd, WM_SETICON, ICON_BIG, (LPARAM)wc.hIcon);
        if (sm_icon) SendMessageA(g_wnd, WM_SETICON, ICON_SMALL, (LPARAM)sm_icon);
    }
    window_apply_res(res);
    PostMessageA(g_wnd, WM_APP_ACTIVATE, 0, 0);
    const char *e = getenv("PSP2I_PRESENT");
    if (e && !strcmp(e, "gdi")) fprintf(stderr, "present: PSP2I_PRESENT=gdi, scaling with GDI\n");
    else if (g_renderer != REN_GL) present_init(g_wnd);
}

#endif

/* The picture in an OpenGL window of cw x ch pixels (Windows: the client area; Linux: the SDL
 * window). 0, or -1 when OpenGL could not show it. */
static int gl_window_show(int cw, int ch) {
    if (cw <= 0 || ch <= 0) return 0;
    int x, y, w, h;
    present_fit(cw, ch, SCREEN_W, SCREEN_H, &x, &y, &w, &h);
    if (g_rscale != RS_NATIVE || gl_ge_interp()) {
        static uint32_t layer[SCREEN_W * SCREEN_H];
        memset(layer, 0, sizeof layer);
        menu_image li = { layer, SCREEN_W, SCREEN_H, 1 };
        draw_overlay_into(&li);
        uint32_t addr, stride, fmt;
        psp_display_get(&addr, &stride, &fmt);
#ifdef _WIN32
        if (psp_ge_threaded()) {
            gl_show_mt(g_rgba, SCREEN_W, SCREEN_H, x, y, w, h, cw, ch, layer, addr, stride, (int)fmt);
            return 0;
        }
#endif
        if (addr && gl_ge_show_scaled(addr, stride, (int)fmt, layer, SCREEN_W, SCREEN_H, x, y, w, h, cw, ch)) {
            gl_draw_ui(x, y, w, h, ch);
#ifndef _WIN32
            touch_show(cw, ch);
#endif
            gl_ge_frame_mark();
            gl_platform_swap();
            return 0;
        }
    }
#ifdef _WIN32
    if (psp_ge_threaded()) { gl_show_mt(g_rgba, SCREEN_W, SCREEN_H, x, y, w, h, cw, ch, NULL, 0, 0, 0); return 0; }
#endif
    if (gl_blit_frame(g_rgba, SCREEN_W, SCREEN_H, x, y, w, h, cw, ch) != 0) return -1;
    gl_draw_ui(x, y, w, h, ch);
#ifndef _WIN32
    touch_show(cw, ch);
#endif
    gl_ge_frame_mark();
    gl_platform_swap();
    return 0;
}

static int touch_wanted(void) {
#ifdef __ANDROID__
    return 1;
#elif !defined(PSP2I_PROD) && !defined(_WIN32)
    return getenv("PSP2I_TOUCH") != NULL;      /* to try it on a PC: the mouse is the finger */
#else
    return 0;
#endif
}

#ifndef _WIN32
static void sdl_button(unsigned vk, int down, int x, int y) {   /* as winq_mouse: where it was, 14 bits each */
    x = x < 0 ? 0 : x & 0x3FFF; y = y < 0 ? 0 : y & 0x3FFF;
    game_msg(g_wnd, down ? WM_KEYDOWN : WM_KEYUP, (WPARAM)vk, (LPARAM)x | (LPARAM)y << 14);
}
/* The touch screen: in our menu a finger is a mouse, whose wheel it turns as it goes up and down; else it is for the
 * buttons (touch.c), which also work the prompts. */
static void sdl_finger(int what, int64_t id, float x, float y) {
    static int64_t mine;
    static float x0, y0, at;
    static int held, went;
    g_touch_on = 1; g_by_keys = 0;
    if (!g_menu.open) { held = 0; touch_finger(what, id, x, y); return; }
    touch_let_go();
    if (what == TOUCH_DOWN && !held) { held = 1; mine = id; x0 = x; y0 = at = y; went = 0; return; }
    if (!held || id != mine) return;
    int cw = 0, ch = 0;
    win_sdl_size(&cw, &ch);
    const float step = (float)ch / 20.0f;
    if (fabsf(y - y0) > step * 0.6f || fabsf(x - x0) > step) went = 1;
    for (; y - at > step; at += step) menu_mouse(PTR_WHEEL_UP, (int)x0, (int)y0);
    for (; at - y > step; at -= step) menu_mouse(PTR_WHEEL_DOWN, (int)x0, (int)y0);
    if (what != TOUCH_UP) return;
    held = 0;
    if (went) return;
    menu_mouse(PTR_MOVE, (int)x, (int)y);
    menu_mouse(PTR_LEFT, (int)x, (int)y);
}
static void touch_show(int cw, int ch) {      /* over everything, while it is in use */
    int w, h, n;
    unsigned serial;
    float x, y, size;
    touch_size(cw, ch);
    if (!g_touch_on || g_menu.open) return;
    const uint32_t *px = touch_picture(g_menu.touch_color, g_menu.touch_alpha, &w, &h, &serial);
    if (px) gl_draw_layer(1, px, w, h, serial, 0, 0, cw, ch, ch);
    px = touch_knob(&n, &x, &y, &size);
    gl_draw_layer(2, px, n, n, 1, (int)x, (int)y, (int)size, (int)size, ch);
}

static void sdl_key(unsigned msg, unsigned vk, int repeat) {   /* win_sdl.c: a key, as Windows' message */
    if (vk == VK_BROWSER_BACK) {               /* a phone's Back: the menu, and back in our windows */
        vk = own_window_open() ? VK_ESCAPE : (unsigned)g_menu_vk;
        if (msg == WM_KEYDOWN && vk == VK_ESCAPE && g_jp.open) { game_msg(g_wnd, WM_CHAR, 27, 0); return; }
    }
    game_msg(g_wnd, msg, (WPARAM)vk, (repeat ? (LPARAM)1 << 30 : 0) | (msg == WM_SYSKEYDOWN ? (LPARAM)1 << 29 : 0));   /* bit 29: with Alt */
}
/* SDL on a phone asks Java, which looks at the stack it is called on (psp_sched_on_host_stack). */
typedef struct { int typing, quit, w, h, full; } sdl_call;
static void call_typing(void *p) { win_sdl_typing(((sdl_call *)p)->typing); }
static void call_pump(void *p) { ((sdl_call *)p)->quit = win_sdl_pump(sdl_key); }
static void call_show(void *p) { const sdl_call *c = (const sdl_call *)p; win_sdl_show(c->w, c->h, c->full); }
static void window_apply_res(int mode) {
    int w = SCREEN_W * 2, h = SCREEN_H * 2;
#ifdef __ANDROID__
    const int full = 1;
    (void)mode;
#else
    const int full = !menu_res_size(mode, &w, &h);
#endif
    sdl_call c = { .w = w, .h = h, .full = full };
    psp_sched_on_host_stack(call_show, &c);
}
static int gl_window_show_sdl(void) {
    int cw, ch;
    if (win_sdl_size(&cw, &ch) != 0) return 0;
    return gl_window_show(cw, ch);
}
#endif

#ifdef _WIN32
static int window_show_now(void);
static int window_show(void) {
    LARGE_INTEGER f, a, b;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&a);
    const int r = window_show_now();
    QueryPerformanceCounter(&b);
    uint64_t draws = 0, uploads = 0;
    if (g_gl_window) gl_ge_counts(&draws, &uploads);
    plugins_perf_note((uint32_t)((b.QuadPart - a.QuadPart) * 1000000 / f.QuadPart), draws, uploads, psp_io_bytes_read());
    return r;
}

static int window_show_now(void) {
    if (g_gl_window) {
        RECT rc;
        GetClientRect(g_wnd, &rc);
        return gl_window_show(rc.right, rc.bottom);
    }
    if (!present_active()) return -1;
    {   /* Direct3D 11 above 1x: its full-size frame, never read back; with FXAA: the game's picture.
         * The overlay goes over either as a layer of its own (FXAA keeps off it). */
        void *srv = NULL;
        int fw = 0, fh = 0;
        const int hd = g_renderer == REN_D3D11 && d3d11_hd_frame(&srv, &fw, &fh);
        if (hd || present_fxaa()) {
            static uint32_t layer[SCREEN_W * SCREEN_H];
            memset(layer, 0, sizeof layer);
            menu_image li = { layer, SCREEN_W, SCREEN_H, 1 };
            draw_overlay_into(&li);
            return hd ? present_frame_hd(srv, fw, fh, layer, SCREEN_W, SCREEN_H)
                      : present_frame_layer(g_frame, layer, SCREEN_W, SCREEN_H);
        }
    }
    return present_frame(g_rgba, SCREEN_W, SCREEN_H);
}

static void window_pump(void) {
    MSG m;
    if (InterlockedExchange(&g_mouse_moved, 0)) menu_mouse(PTR_MOVE, (int)(g_mouse_place & 0x3FFF), (int)(g_mouse_place >> 14 & 0x3FFF));
    while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
    for (;;) {
        win_msg w;
        EnterCriticalSection(&g_winq_lock);
        const int have = g_winq_head != g_winq_tail;
        if (have) w = g_winq[g_winq_head++ % WIN_QUEUE];
        LeaveCriticalSection(&g_winq_lock);
        if (!have) break;
        game_msg(g_wnd, w.msg, w.wp, w.lp);
    }
}
#endif

/* The game's picture in the window: its place and size in pixels. 0 when the window has none, or shows it with GDI. */
static int picture_in_window(int *x, int *y, int *w, int *h) {
    int cw = 0, ch = 0;
#ifdef _WIN32
    RECT rc;
    if (!g_wnd || !GetClientRect(g_wnd, &rc)) return 0;
    cw = rc.right; ch = rc.bottom;
    if (cw <= 0 || ch <= 0) return 0;
    if (!g_gl_window && present_active()) { present_fit_picture(cw, ch, SCREEN_W, SCREEN_H, x, y, w, h); return *w > 0 && *h > 0; }
#else
    if (win_sdl_size(&cw, &ch) != 0) return 0;
#endif
    present_fit(cw, ch, SCREEN_W, SCREEN_H, x, y, w, h);
    return *w > 0 && *h > 0;
}
static void ui_window(void) {
    int x, y, w = 0, h = 0;
    int sharp = g_gl_window;
#ifdef _WIN32
    if (!sharp) sharp = present_ui();
#endif
    if (!picture_in_window(&x, &y, &w, &h) || !sharp) w = h = 0;
    ui_compose(w, h);
}

/* The mouse in the settings menu: pointing picks a row, left click uses it, right click goes back, the wheel moves.
 * cx, cy: in the window's pixels. */
static void menu_mouse(int what, int cx, int cy) {
    int x, y, w, h;
    if (!g_menu.open || g_jp.open || g_cp.open || g_menu.key_wait || !picture_in_window(&x, &y, &w, &h)) return;
    switch (what) {
    case PTR_MOVE:       menu_hover(&g_menu, w, h, cx - x, cy - y); break;
    case PTR_LEFT:       InterlockedOr(&g_menu_char_fx, menu_touch(&g_menu, w, h, cx - x, cy - y)); break;
    case PTR_RIGHT:      g_host_latched |= MI_BACK; break;
    case PTR_WHEEL_UP:   g_host_latched |= MI_UP; break;
    case PTR_WHEEL_DOWN: g_host_latched |= MI_DOWN; break;
    }
}

static int      g_headless;
static double   g_seconds;
static uint32_t g_capture_every;
static char     g_capture_dir[512] = "captures";
#define MAX_OVERLAY_SHOT 16
static uint64_t g_overlay_shot[MAX_OVERLAY_SHOT];
static int      g_noverlay_shot;
static int      g_shot_by_flip;

#define MAX_PRESS 128
static struct { uint32_t bits; uint64_t at, len; } g_press[MAX_PRESS];
static int g_npress;
static uint32_t g_script_bits;
#define PRESS_MENU 0x80000000u

static int add_press(const char *spec) {
    static const struct { const char *name; uint32_t bit; } B[] = {
        { "select", 0x0001 }, { "start", 0x0008 }, { "up", 0x0010 }, { "right", 0x0020 },
        { "down", 0x0040 }, { "left", 0x0080 }, { "l", 0x0100 }, { "r", 0x0200 },
        { "triangle", 0x1000 }, { "circle", 0x2000 }, { "cross", 0x4000 }, { "square", 0x8000 },
        { "menu", PRESS_MENU },
    };
    char name[32];
    unsigned long long at = 0, len = 6;
    if (g_npress >= MAX_PRESS || sscanf(spec, "%31[a-z]@%llu+%llu", name, &at, &len) < 2) return -1;
    for (size_t i = 0; i < sizeof B / sizeof B[0]; i++) {
        if (strcmp(name, B[i].name)) continue;
        g_press[g_npress].bits = B[i].bit;
        g_press[g_npress].at = at;
        g_press[g_npress].len = len;
        g_npress++;
        return 0;
    }
    return -1;
}

#define MAX_STICK 32
static struct { uint8_t x, y; uint64_t at, len; } g_stick[MAX_STICK];
static int g_nstick;
static int g_script_stick = -1;
static struct { uint8_t x, y; uint64_t at, len; } g_rstick[MAX_STICK];
static int g_nrstick;

static int add_stick(const char *spec) {
    unsigned x, y;
    unsigned long long at = 0, len = 6;
    if (g_nstick >= MAX_STICK || sscanf(spec, "%u,%u@%llu+%llu", &x, &y, &at, &len) < 3 || x > 255 || y > 255)
        return -1;
    g_stick[g_nstick].x = (uint8_t)x; g_stick[g_nstick].y = (uint8_t)y;
    g_stick[g_nstick].at = at; g_stick[g_nstick].len = len;
    g_nstick++;
    return 0;
}

static FILE    *g_rec;
static uint32_t g_rec_bits = 0xFFFFFFFFu;
static uint8_t  g_rec_ax, g_rec_ay, g_rec_rx = 128, g_rec_ry = 128;

static void rec_open(const char *path, int fps) {
    g_rec = fopen(path, "w");
    if (!g_rec) { fprintf(stderr, "input: cannot write the recording %s\n", path); return; }
    fprintf(g_rec, "# psp2i input recording (see --replay-input)\nfps %d\n", fps);
    fflush(g_rec);
    fprintf(stderr, "input: recording to %s\n", path);
}

static void rec_pad(uint32_t bits, uint8_t ax, uint8_t ay) {
    if (!g_rec || (bits == g_rec_bits && ax == g_rec_ax && ay == g_rec_ay)) return;
    g_rec_bits = bits; g_rec_ax = ax; g_rec_ay = ay;
    fprintf(g_rec, "F %llu %04X %u %u\n", (unsigned long long)psp_display_flips(), bits, ax, ay);
    fflush(g_rec);
}

static void rec_cam(uint8_t rx, uint8_t ry) {
    if (!g_rec || (rx == g_rec_rx && ry == g_rec_ry)) return;
    g_rec_rx = rx; g_rec_ry = ry;
    fprintf(g_rec, "R %llu %u %u\n", (unsigned long long)psp_display_flips(), rx, ry);
    fflush(g_rec);
}

static void rec_fps(int fps) {
    if (!g_rec) return;
    fprintf(g_rec, "fps %d\n", fps);
    fflush(g_rec);
}

typedef struct { uint64_t flip; char kind; uint32_t a; uint8_t x, y; } rep_event;
static rep_event *g_rep;
static int      g_nrep, g_rep_pos, g_rep_on;
static uint32_t g_rep_bits;
static uint8_t  g_rep_ax = 128, g_rep_ay = 128, g_rep_rx = 128, g_rep_ry = 128;

static int replay_load(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) { fprintf(stderr, "input: cannot read the recording %s\n", path); return -1; }
    char line[128];
    int cap = 0, first_fps = 0;
    uint64_t last_flip = 0;
    while (fgets(line, sizeof line, f)) {
        rep_event e;
        memset(&e, 0, sizeof e);
        unsigned long long fl;
        unsigned a, x, y;
        int fps;
        if (line[0] == 'F' && sscanf(line + 1, "%llu %x %u %u", &fl, &a, &x, &y) == 4) { e.kind = 'F'; e.flip = fl; e.a = a; e.x = (uint8_t)x; e.y = (uint8_t)y; }
        else if (line[0] == 'R' && sscanf(line + 1, "%llu %u %u", &fl, &x, &y) == 3) { e.kind = 'R'; e.flip = fl; e.x = (uint8_t)x; e.y = (uint8_t)y; }
        else if (sscanf(line, "fps %d", &fps) == 1) { if (!first_fps && !g_nrep) { first_fps = fps; continue; } e.kind = 'S'; e.flip = last_flip; e.a = (uint32_t)fps; }
        else continue;
        last_flip = e.flip;
        if (g_nrep == cap) {
            cap = cap ? cap * 2 : 1024;
            rep_event *n = (rep_event *)realloc(g_rep, sizeof *g_rep * (size_t)cap);
            if (!n) { fclose(f); return -1; }
            g_rep = n;
        }
        g_rep[g_nrep++] = e;
    }
    fclose(f);
    g_rep_on = 1;
    fprintf(stderr, "input: replaying %s (%d events, to game frame %llu)\n", path, g_nrep,
            g_nrep ? (unsigned long long)g_rep[g_nrep - 1].flip : 0ull);
    return first_fps;
}

static void ctrl_commit(void);
static void replay_step(void) {
    if (!g_rep_on) return;
    const uint64_t f = psp_display_flips();
    {
        static long long every = -2;
        static uint64_t last;
        if (every == -2) { const char *e = getenv("PSP2I_FLIP_MARKS"); every = e ? atoll(e) : -1; }
        if (every > 0 && f / (uint64_t)every != last / (uint64_t)every) {
            fprintf(stderr, "flip-mark: frame %llu at %.3f s\n", (unsigned long long)f, psp_sched_now_us() / 1e6);
            last = f;
        }
    }
    int pad = 0;
    while (g_rep_pos < g_nrep && g_rep[g_rep_pos].flip <= f) {
        const rep_event *e = &g_rep[g_rep_pos++];
        if (e->kind == 'F') { g_rep_bits = e->a; g_rep_ax = e->x; g_rep_ay = e->y; pad = 1; }
        else if (e->kind == 'R') { g_rep_rx = e->x; g_rep_ry = e->y; }
        else if (e->kind == 'S') { fps_choose((int)e->a); g_menu.fps = (int)e->a; fprintf(stderr, "input: replay sets %u fps\n", e->a); }
    }
    if (pad) ctrl_commit();
    if (g_rep_pos == g_nrep && g_nrep) {
        fprintf(stderr, "input: replay finished at game frame %llu (vblank %llu)\n",
                (unsigned long long)f, (unsigned long long)psp_sched_vblank_count());
        g_nrep = 0;
        /* online-core: after the replay, live input again (the replay's last stick position kept
         * overriding the keyboard and pad sticks for the rest of the session). */
        g_rep_on = 0;
        ctrl_commit();
    }
}

#define MAX_RAMDUMP 8
static struct { uint64_t at; char path[512]; } g_ramdump[MAX_RAMDUMP];
static int g_nramdump;

static void dump_ram_now(uint64_t vb) {
#ifndef PSP2I_PROD
    {   /* a crash on purpose, as the game's jump to address 0: PSP2I_TEST_CRASH=<vblank> */
        static long long at = -1;
        if (at < 0) { const char *e = getenv("PSP2I_TEST_CRASH"); at = e ? atoll(e) : 0; }
        if (at > 0 && vb >= (unsigned long long)at) psp_dispatch(0);
    }
#endif
    for (int i = 0; i < g_nramdump; i++) {
        if (g_ramdump[i].at != vb) continue;
        FILE *f = fopen(g_ramdump[i].path, "wb");
        if (f) { fwrite(psp_mem.ram, 1, PSP_LOW_RAM_SIZE, f); fclose(f); }
        fprintf(stderr, "ram: dumped at vblank %llu -> %s\n", (unsigned long long)vb, g_ramdump[i].path);
    }
}

static uint32_t g_logf_addr, g_logf_count, g_logf_every;

#define LATE_REFRESH_VB2 (40u * 60u)
#define LATE_POLL_VB     30u
static uint64_t g_late_refresh[2];
static int g_late_slot = -1;

#define MEMBER_NOTICE   0x08A71C1Cu
#define NOTICE_JOINED   14u
#define PLAY_SE         0x08D5EE58u
#define SE_JOINED       0x00390262u
#define MEMBER_TABLE    0x08ED5A28u
#define MEMBERS_SETTLE_US 10000000ull
static int g_late_notice_slot;
static struct { uint32_t table; uint64_t since; uint32_t sig[4]; } g_members;

static uint32_t member_sig(uint32_t table, uint32_t slot) {
    const uint32_t r = table + 44u + slot * 116u;
    if (psp_read8(r + 2) != 0x12 || !psp_read8(r + 8)) return 0;
    const uint32_t s = psp_read32(r + 4) ^ psp_read32(r + 8) * 31u ^ psp_read32(r + 12) * 131u;
    return s ? s : 1;
}

static void watch_members(void) {
    const uint32_t table = psp_read32(0x08ED59D4u) == 1 ? psp_read32(MEMBER_TABLE) : 0;
    const uint64_t t = psp_sched_now_us();
    if (table != g_members.table) {
        memset(&g_members, 0, sizeof g_members);
        g_members.table = table;
        g_members.since = t;
    }
    if (table < 0x08800000u || table >= 0x0A000000u) return;
    const int settled = t - g_members.since >= MEMBERS_SETTLE_US;
    for (uint32_t slot = 0; slot < 4; slot++) {
        const uint32_t sig = member_sig(table, slot);
        if (sig == g_members.sig[slot]) continue;
        if (sig && settled) {
            psp_sched_call_interrupt(MEMBER_NOTICE, NOTICE_JOINED, slot);
            const uint32_t se[5] = { SE_JOINED, 127, 1, 0, 0 };
            psp_sched_call_interrupt5(PLAY_SE, se);
            gamelog_note("[adhoc] member slot %u joined late: notice shown", slot);
        }
        g_members.sig[slot] = sig;
    }
}

static void adhoc_late_refresh(uint64_t vb) {
    watch_members();
    if (g_late_slot > 0 && vb % LATE_POLL_VB == 0) {
        const uint32_t room = psp_read32(0x08EE0FC0u);
        const uint32_t client = room ? psp_sched_call_interrupt(0x08D1A3F4u, room, (uint32_t)g_late_slot) : 0;
        if (client) {
            gamelog_note("[adhoc] the late player is in (slot %d, client 0x%08X)", g_late_slot, client);
            g_late_slot = -1;
            g_late_refresh[0] = vb + 60;
        }
    }
    for (int k = 0; k < 2; k++) {
        if (!g_late_refresh[k] || vb < g_late_refresh[k]) continue;
        g_late_refresh[k] = 0;
        const uint32_t room = psp_read32(0x08EE0FC0u);
        if (!room) continue;

        int sent = 0;
        for (uint32_t slot = 0; slot < 4; slot++) {
            if ((int)slot == g_late_notice_slot && slot > 0) continue;
            const uint32_t host = psp_sched_call_interrupt(0x08D1A3F4u, room, slot);
            if (!host) continue;

            static uint32_t buf;
            if (!buf) buf = psp_sysmem_alloc(704, 1);
            const uint32_t vt = psp_read32(host), send = vt ? psp_read32(vt + 44) : 0;
            if (!buf || !send) { gamelog_note("[adhoc] party refresh: cannot send (buffer 0x%08X, method 0x%08X)", buf, send); continue; }
            for (uint32_t b = 0; b < 704; b += 4) psp_write32(buf + b, 0);
            psp_sched_call_interrupt(0x08D1D0B0u, buf, 0);
            psp_sched_call_interrupt(0x08D1720Cu, room, buf);
            psp_write32(buf, 652);
            psp_write8(buf + 4, 0x10);
            psp_write8(buf + 5, 0x05);
            psp_write8(buf + 6, 3);
            psp_write8(buf + 28, (uint8_t)slot);
            psp_sched_call_interrupt(send, host, buf);
            sent++;
        }
        gamelog_note("[adhoc] party refresh: the party (C:10 S:05) sent to %d member(s) (room 0x%08X)", sent, room);
    }
}

static void apply_script(uint64_t vb) {
    replay_step();
    adhoc_late_refresh(vb);
    dump_ram_now(vb);
    if (g_logf_every && vb % g_logf_every == 0) {
        fprintf(stderr, "floats: vblank %llu flip %llu", (unsigned long long)vb, (unsigned long long)psp_display_flips());
        for (uint32_t i = 0; i < g_logf_count; i++) {
            uint32_t w = psp_read32(g_logf_addr + i * 4);
            float v;
            memcpy(&v, &w, 4);
            fprintf(stderr, " %.3f", v);
        }
        fprintf(stderr, "\n");
    }
    if (g_nstick) {
        int k = -1;
        for (int i = 0; i < g_nstick; i++)
            if (vb >= g_stick[i].at && vb < g_stick[i].at + g_stick[i].len) k = i;
        if (k != g_script_stick) {
            g_script_stick = k;
            if (k >= 0) fprintf(stderr, "input: stick %u,%u at vblank %llu\n", g_stick[k].x, g_stick[k].y, (unsigned long long)vb);
            else fprintf(stderr, "input: stick centred at vblank %llu\n", (unsigned long long)vb);
            ctrl_commit();
        }
    }

    static const char *press_file = (const char *)1;
    if (press_file == (const char *)1) press_file = getenv("PSP2I_PRESS_FILE");
    if (press_file && vb % 15 == 0) {
        FILE *pf = fopen(press_file, "r");
        if (pf) {
            char word[32], spec[64];
            uint64_t at = vb + 2;
            while (fscanf(pf, "%31s", word) == 1) {
                if (!strcmp(word, "trace")) { psp_hle_trace_for(10000); continue; }
                if (!strcmp(word, "hidehud")) { g_menu.hide_hud = !g_menu.hide_hud; continue; }   /* F4, for tests */
                if (!strcmp(word, "functrace")) { functrace_toggle(); continue; }
                if (!strcmp(word, "fpbutton")) { fpview_press(); continue; }   /* the first-person button, for tests */
                {   /* lsX,Y@delay+len: the left stick, for tests */
                    unsigned lx, ly;
                    unsigned long long d = 0, n = 30;
                    if (sscanf(word, "ls%u,%u@%llu+%llu", &lx, &ly, &d, &n) >= 2 && g_nstick < MAX_STICK && lx < 256 && ly < 256) {
                        g_stick[g_nstick].x = (uint8_t)lx; g_stick[g_nstick].y = (uint8_t)ly;
                        g_stick[g_nstick].at = vb + 2 + d; g_stick[g_nstick].len = n;
                        g_nstick++;
                        fprintf(stderr, "input: left stick %u,%u at vblank %llu for %llu\n", lx, ly, (unsigned long long)(vb + 2 + d), n);
                        continue;
                    }
                }
                {   /* rsX,Y@delay+len: the right stick, for tests */
                    unsigned rx, ry;
                    unsigned long long d = 0, n = 30;
                    if (sscanf(word, "rs%u,%u@%llu+%llu", &rx, &ry, &d, &n) >= 2 && g_nrstick < MAX_STICK && rx < 256 && ry < 256) {
                        g_rstick[g_nrstick].x = (uint8_t)rx; g_rstick[g_nrstick].y = (uint8_t)ry;
                        g_rstick[g_nrstick].at = vb + 2 + d; g_rstick[g_nrstick].len = n;
                        g_nrstick++;
                        fprintf(stderr, "input: right stick %u,%u at vblank %llu for %llu\n", rx, ry, (unsigned long long)(vb + 2 + d), n);
                        continue;
                    }
                }
                if (!strcmp(word, "dumpram")) {
                    char path[600];
                    snprintf(path, sizeof path, "%s.ram_%llu.bin", press_file, (unsigned long long)vb);
                    FILE *f = fopen(path, "wb");
                    if (f) { fwrite(psp_mem.ram, 1, PSP_LOW_RAM_SIZE, f); fclose(f); }
                    fprintf(stderr, "ram: dumped at vblank %llu -> %s\n", (unsigned long long)vb, path);
                    continue;
                }
                {   /* name@delay+len: a press that starts <delay> vblanks from now and lasts <len>, so
                     * buttons can overlap (L held while the D-pad is pressed); it does not move the
                     * running start of the next plain word */
                    char nm[32];
                    unsigned long long d = 0, n = 8;
                    if (strchr(word, '@') && sscanf(word, "%31[a-z]@%llu+%llu", nm, &d, &n) >= 2) {
                        snprintf(spec, sizeof spec, "%s@%llu+%llu", nm, (unsigned long long)(vb + 2 + d), n);
                        fprintf(stderr, "input: %s from %s at vblank %llu%s\n", spec, press_file, (unsigned long long)(vb + 2 + d),
                                add_press(spec) == 0 ? "" : " (unknown button)");
                        continue;
                    }
                }
                snprintf(spec, sizeof spec, "%s@%llu+8", word, (unsigned long long)at);
                fprintf(stderr, "input: %s from %s at vblank %llu%s\n", word, press_file, (unsigned long long)at,
                        add_press(spec) == 0 ? "" : " (unknown button)");
                at += 20;
            }
            fclose(pf);
            remove(press_file);
        }
    }
    if (!g_npress) return;
    uint32_t bits = 0;
    for (int i = 0; i < g_npress; i++)
        if (vb >= g_press[i].at && vb < g_press[i].at + g_press[i].len) bits |= g_press[i].bits;
    if (bits != g_script_bits) {
        fprintf(stderr, "input: buttons 0x%04X at vblank %llu\n", bits, (unsigned long long)vb);
        g_script_bits = bits;
        ctrl_commit();
    }
}

static int      g_sdl_on;
static uint32_t g_pad_bits;
static uint8_t  g_pad_ax = 128, g_pad_ay = 128;

static void ctrl_commit(void) {
    uint32_t live = g_pad_bits;
    if (!kb_alive() || own_window_open()) g_typing.pad = 0;   /* typing keys press buttons only in the game's text keyboard (and its submenus) */
    if (keys_on()) live |= g_keys | g_typing.pad;   /* local players: not with input=pad or none */
    uint8_t ax = g_pad_ax, ay = g_pad_ay;
    if (keys_on()) key_stick_apply(&ax, &ay);
    /* A replay ends as soon as live input arrives (a controller or keyboard button, or the stick off
     * centre after the dead zone): while it ran, the replay's stick replaced the live one, so a player
     * who got ahead of the recording (the login route ends ~126 s in) could use menus but not walk
     * until it ended (online-timing, 2026-12-17). */
    if (g_rep_on && ((live & ~PRESS_MENU) || ax != 128 || ay != 128)) {
        fprintf(stderr, "input: replay ended early at game frame %llu: live input (buttons 0x%04X, stick %u,%u)\n",
                (unsigned long long)psp_display_flips(), live, ax, ay);
        g_rep_on = 0;
        g_nrep = 0;
    }
    g_swallow &= live;          /* a button let go is the game's again */
    live &= ~g_swallow;
    uint32_t bits = g_script_bits | live;
    if (g_script_stick >= 0) { ax = g_stick[g_script_stick].x; ay = g_stick[g_script_stick].y; }
    if (g_rep_on) { bits |= g_rep_bits; ax = g_rep_ax; ay = g_rep_ay; }

    bits = menu_filter_game(&g_menu, bits & ~PRESS_MENU);
    if (g_menu.open) ax = ay = 128;
    if (g_jp.open || g_cp.open) { bits = 0; ax = ay = 128; }
    if (plugins_choice_open()) { bits = 0; ax = ay = 128; }
    plugins_pad(&bits, &ax, &ay, NULL, NULL);
    if (!g_rep_on) rec_pad(bits, ax, ay);
    psp_ctrl_set(bits, ax, ay);
#ifdef _WIN32
    if (g_in_watch && GetTickCount64() < g_in_watch) {   /* the lockout check (in_watch) */
        static uint32_t last_pad = ~0u, last_keys = ~0u, last_bits = ~0u, last_state = ~0u;
        const uint32_t state = (uint32_t)(g_menu.open != 0) | (uint32_t)(g_jp.open != 0) << 1 | (uint32_t)(g_cp.open != 0) << 2 |
                               (uint32_t)(plugins_choice_open() != 0) << 3 | (uint32_t)(g_rep_on != 0) << 4;
        const uint32_t keys = keys_on() ? g_keys : 0;
        if (g_pad_bits != last_pad || keys != last_keys || bits != last_bits || state != last_state)
            gamelog_note("[input] pad 0x%04X stick %u,%u keys 0x%04X -> game 0x%04X stick %u,%u (menu %u, join window %u, choice %u, plugin choice %u, replay %u)",
                         g_pad_bits, g_pad_ax, g_pad_ay, keys, bits, ax, ay, state & 1, state >> 1 & 1, state >> 2 & 1, state >> 3 & 1, state >> 4 & 1);
        last_pad = g_pad_bits; last_keys = keys; last_bits = bits; last_state = state;
    }
#endif
}

static uint32_t menu_inputs(uint32_t psp, uint8_t ax, uint8_t ay) {
    return menu_inputs_from_psp(psp, ax, ay) | ((psp & PRESS_MENU) ? MI_TOGGLE : 0);
}

static char g_display_ini[600];
static int  g_last_windowed = RES_DEFAULT;

static int g_res_saved = RES_DEFAULT;
static int g_ren_saved = REN_D3D11;
#ifdef __ANDROID__
static int g_rscale_saved = RS_720P;     /* a phone's screen shows the PSP's pixels too well */
#else
static int g_rscale_saved = RS_NATIVE;
#endif
static int g_d3d_scale_saved = 1;      /* d3d11_scale= (GRAPHICS > D3D11 SCALE) */
static int g_bubbles = 100;            /* speech_bubbles= (HUD > SPEECH BUBBLES): their size in percent */
static int g_hud = 100;                /* hud_size= (HUD > HUD SIZE): the same for the HUD */
static int g_multipliers = 1;          /* multiplier_text= (HUD > MULTIPLIER TEXT): the missions' "Drop Multiplier 200%" */
static int g_timer = 1;                /* mission_timer= (HUD > TIMER): a mission's timer */
static int g_fxaa_saved;               /* fxaa= (GRAPHICS > FXAA) */
static int g_crop_saved = 1;           /* crop_16_9= (GRAPHICS > CROP TO 16:9): present_set_crop */
static int g_tscale_saved = 1;         /* texture_scaling= (GRAPHICS > TEXTURE SCALING): texscale.c, Direct3D 11 and OpenGL */

#ifdef _WIN32
/* AUTO HDR: Windows' Auto HDR (Direct3D 11 and 12 games on an HDR screen) for this exe. Windows
 * keeps one entry per program in HKCU\Software\Microsoft\DirectX\UserGpuPreferences: the value
 * named by the exe's full path, a string of settings such as "AutoHDREnable=2097;" (what Settings
 * > Display > Graphics writes when Auto HDR is switched on for a program; other settings in the
 * same string, such as GpuPreference, are kept). Windows reads it when the game makes its window's
 * swap chain, so a change counts from the next start. There is no ini key: the entry is the
 * setting, as in Windows' own Graphics settings (a moved game folder is a new program to Windows). */
#define AUTOHDR_KEY L"Software\\Microsoft\\DirectX\\UserGpuPreferences"
#define AUTOHDR_ON  L"AutoHDREnable=2097;"

static int autohdr_exe(wchar_t *exe, DWORD n) {
    const DWORD k = GetModuleFileNameW(NULL, exe, n);
    return k > 0 && k < n;
}

/* 1 when this exe's entry has Auto HDR on (an odd AutoHDREnable= value). */
static int autohdr_get(void) {
    wchar_t exe[MAX_PATH * 2], v[1024];
    DWORD sz = sizeof v;
    if (!autohdr_exe(exe, MAX_PATH * 2)) return 0;
    if (RegGetValueW(HKEY_CURRENT_USER, AUTOHDR_KEY, exe, RRF_RT_REG_SZ, NULL, v, &sz) != ERROR_SUCCESS) return 0;
    const wchar_t *p = wcsstr(v, L"AutoHDREnable=");
    return p && (wcstoul(p + 14, NULL, 10) & 1u);
}

/* Switch it on (our AutoHDREnable= setting in the entry) or off (that setting taken out; the
 * entry removed when nothing else is left in it). 0, or -1 if it could not be written. */
static int autohdr_set(int on) {
    wchar_t exe[MAX_PATH * 2], v[1024] = L"", out[1100] = L"";
    DWORD sz = sizeof v;
    if (!autohdr_exe(exe, MAX_PATH * 2)) return -1;
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, AUTOHDR_KEY, 0, NULL, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, NULL, &k, NULL) != ERROR_SUCCESS)
        return -1;
    if (RegGetValueW(k, NULL, exe, RRF_RT_REG_SZ, NULL, v, &sz) != ERROR_SUCCESS) v[0] = 0;
    for (wchar_t *ctx = NULL, *t = wcstok(v, L";", &ctx); t; t = wcstok(NULL, L";", &ctx))   /* the other settings */
        if (*t && wcsncmp(t, L"AutoHDREnable=", 14)) { wcsncat(out, t, 1099 - wcslen(out)); wcsncat(out, L";", 1099 - wcslen(out)); }
    if (on) wcsncat(out, AUTOHDR_ON, 1099 - wcslen(out));
    LSTATUS r = out[0] ? RegSetValueExW(k, exe, 0, REG_SZ, (const BYTE *)out, (DWORD)((wcslen(out) + 1) * sizeof(wchar_t)))
                       : RegDeleteValueW(k, exe);
    if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;            /* off, and there was no entry */
    RegCloseKey(k);
    return r == ERROR_SUCCESS ? 0 : -1;
}
#endif
static int g_fps_saved;
static int g_fps_from_key;                /* frame_rate= was read: it wins over an old build's fps= */
static int g_update_test;                 /* update_test=on, only by hand and until the file is next saved: update_as_old */
static int g_update_check = 1;            /* update_check=: ask for a new version at every start */
static int g_fps_counter_saved;           /* fps_counter= (menu GRAPHICS > FPS COUNTER): on/off, off when missing */
static int g_vol_saved[VOL_N] = { VOL_STEPS, VOL_STEPS, VOL_STEPS, VOL_STEPS, VOL_STEPS };
static int g_att_saved = ATT_DEFAULT;

enum { ATT_EFFECTS, ATT_VOICE, ATT_MUSIC, ATT_KINDS };
static int g_att_db[ATT_KINDS] = { -20, -12, -4 };
static const char *const ATT_INI[ATT_KINDS] = { "attenuation_effects_db=", "attenuation_voice_db=", "attenuation_music_db=" };
static int att_db_parse(const char *s) { const int v = atoi(s); return v > 0 ? 0 : v < -60 ? -60 : v; }
static int g_english_voices = 1;            /* english_voices=on/off: use english_voices\ when it is there (voices.c) */
static int g_texture_pack = 1;   /* texture_pack=on|off (texture_pack.c) */
static char g_font_key[260] = "system";
#define WEBSITE_DEFAULT "http://www.psp2infinity.jp/psp/"
static char g_website_url[512] = WEBSITE_DEFAULT;
static char g_adhoc_addr[256] = "";
static int  g_adhoc_port = 27321;
static char g_adhoc_name[32] = "PLAYER";

static int vol_parse(const char *s) {
    const int v = atoi(s);
    return v < 0 ? 0 : v > 100 ? VOL_STEPS : (v + 5) / 10;
}

static void display_save(int res);

/* The loaded plugins for the server's login check (online/oc_client.h's oc_plugin: the same
 * fields as plugin_id). */
struct oc_plugin { char name[32]; char version[16]; uint8_t sha256[32]; };
static int report_plugins(struct oc_plugin *out, int max) {
    plugin_id ids[32];
    int n = plugins_list(ids, max < 32 ? max : 32);
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        memcpy(out[i].name, ids[i].name, sizeof out[i].name);
        memcpy(out[i].version, ids[i].version, sizeof out[i].version);
        memcpy(out[i].sha256, ids[i].sha256, 32);
    }
    return n < 0 ? 0 : n;
}

static void adhoc_chosen(const char *addr, int port) {
    snprintf(g_adhoc_addr, sizeof g_adhoc_addr, "%s", addr ? addr : "");
    if (port > 0 && port < 65536) g_adhoc_port = port;
    display_save(g_res_saved);
}

/* Movement updates online: movement_* in Plus1.ini. */
static int g_move_on = 1, g_move_rate = 10, g_move_hold = 150, g_move_correct = 30, g_move_aim = 6;
static float g_move_drift = 3.0f, g_move_turn = 10.0f;

static int display_load(void) {
    key_ini keys;
    pad_binds_default(&g_pad_binds);
    key_binds_ini_begin(&g_bind, &keys);
    FILE *f = g_display_ini[0] ? fopen(g_display_ini, "r") : NULL;
    if (!f) return -1;
    char line[128];
    int res = -1;
    pad_binds_ini_begin(&g_pad_binds);
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, "resolution=", 11)) res = menu_res_parse(line + 11);
        else if (!strncmp(line, "renderer=", 9)) { const int r = menu_ren_parse(line + 9); if (r >= 0) g_ren_saved = r; }
        else if (!strncmp(line, "render_scale=", 13))
            g_rscale_saved = menu_render_scale_parse(line + 13);
        else if (!strncmp(line, "speech_bubbles=", 15)) g_bubbles = menu_bubbles_parse(line + 15);
        else if (!strncmp(line, "hud_size=", 9)) g_hud = menu_hud_parse(line + 9);
        else if (menu_ini_switch(line, "multiplier_text=", &g_multipliers)) { }
        else if (menu_ini_switch(line, "mission_timer=", &g_timer)) { }
        else if (!strncmp(line, "fxaa=", 5)) g_fxaa_saved = !strncmp(line + 5, "on", 2);
        else if (!strncmp(line, "crop_16_9=", 10)) g_crop_saved = strncmp(line + 10, "off", 3) != 0;
        else if (!strncmp(line, "texture_scaling=", 16)) g_tscale_saved = strncmp(line + 16, "off", 3) != 0;
        else if (!strncmp(line, "update_test=", 12)) g_update_test = !strncmp(line + 12, "on", 2);
        else if (!strncmp(line, "update_check=", 13)) g_update_check = strncmp(line + 13, "off", 3) != 0;
        else if (!strncmp(line, "fps_counter=", 12)) g_fps_counter_saved = !strncmp(line + 12, "on", 2);
        else if (!strncmp(line, "d3d11_scale=", 12)) {
            const int v = atoi(line + 12);
            g_d3d_scale_saved = v < 1 ? 1 : v > D3D_SCALE_MAX ? D3D_SCALE_MAX : v;
        }
        else if (!strncmp(line, "frame_rate=", 11)) {
            const char *v = line + 11;
            g_fps_from_key = 1;
            g_fps_saved = !strncmp(v, "120exp", 6) ? 120 : !strncmp(v, "60exp", 5) ? 60
                        : atoi(v) == 120 ? 120 : atoi(v) == 60 ? 60
                        : atoi(v) == 30 ? 30 : 0;
        }
        else if (!strncmp(line, "fps=", 4) && !g_fps_from_key) {   /* the old build's key: its frame rate carried over */
            const int v = atoi(line + 4);
            g_fps_saved = v >= 120 ? 120 : v == 60 ? 60 : v == 30 ? 30 : 0;
        }
        else if (!strncmp(line, "master_volume=", 14)) g_vol_saved[VOL_MASTER] = vol_parse(line + 14);
        else if (!strncmp(line, "music_volume=", 13))  g_vol_saved[VOL_MUSIC] = vol_parse(line + 13);
        else if (!strncmp(line, "voice_volume=", 13))  g_vol_saved[VOL_VOICE] = vol_parse(line + 13);
        else if (!strncmp(line, "movie_volume=", 13))  g_vol_saved[VOL_MOVIE] = vol_parse(line + 13);
        else if (!strncmp(line, "sfx_volume=", 11))    g_vol_saved[VOL_SFX] = vol_parse(line + 11);
        else if (!strncmp(line, "attenuation=", 12))
            g_att_saved = !strncmp(line + 12, "on", 2) || atoi(line + 12) < 0 ? ATT_ON : ATT_OFF;
        else if (!strncmp(line, ATT_INI[ATT_EFFECTS], strlen(ATT_INI[ATT_EFFECTS]))) g_att_db[ATT_EFFECTS] = att_db_parse(line + strlen(ATT_INI[ATT_EFFECTS]));
        else if (!strncmp(line, ATT_INI[ATT_VOICE], strlen(ATT_INI[ATT_VOICE])))     g_att_db[ATT_VOICE] = att_db_parse(line + strlen(ATT_INI[ATT_VOICE]));
        else if (!strncmp(line, ATT_INI[ATT_MUSIC], strlen(ATT_INI[ATT_MUSIC])))     g_att_db[ATT_MUSIC] = att_db_parse(line + strlen(ATT_INI[ATT_MUSIC]));
        else if (!strncmp(line, "texture_pack=", 13))  g_texture_pack = strncmp(line + 13, "off", 3) != 0;
        else if (!strncmp(line, "english_voices=", 15)) g_english_voices = strncmp(line + 15, "off", 3) != 0;
        else if (!strncmp(line, "swap_circle_cross=", 18)) g_swap_oc = !strncmp(line + 18, "on", 2);
        else if (!strncmp(line, "touch_color=", 12)) { char c[24]; snprintf(c, sizeof c, "%.*s", (int)strcspn(line + 12, "\r\n"), line + 12); const int v = menu_touch_color_parse(c); if (v >= 0) g_touch_color = v; }
        else if (!strncmp(line, "touch_opacity=", 14)) { const int v = atoi(line + 14) / 10; g_touch_alpha = v < TOUCH_ALPHA_MIN ? TOUCH_ALPHA_MIN : v > 10 ? 10 : v; }
        else if (!strncmp(line, "button_prompts=", 15)) g_prompts = menu_prompts_parse(line + 15);
        else if (!strncmp(line, "rs_speed=", 9))       g_rs_saved = (float)atof(line + 9);
        else if (!strncmp(line, "rs_speed_y=", 11))    g_rs_saved_y = (float)atof(line + 11);
        else if (!strncmp(line, "right_stick=", 12))   g_rs_on = strncmp(line + 12, "off", 3) != 0;
        else if (!strncmp(line, "stick_deadzone=", 15)) g_deadzone_pct = atoi(line + 15);
        else if (!strncmp(line, "mouse_camera=", 13))  g_mouse_cam = !strncmp(line + 13, "on", 2);
        else if (!strncmp(line, "keyboard_typing=", 16)) g_pc_typing = strncmp(line + 16, "off", 3) != 0;
        else if (!strncmp(line, "chat_max_chars=", 15)) g_chat_max = chat_max_clamp(atoi(line + 15));
        else if (!strncmp(line, "enhanced_lock_on=", 17)) g_lockon = !strncmp(line + 17, "on", 2);
        else if (pad_binds_ini_line(&g_pad_binds, line)) { }
        else if (!strncmp(line, "input=", 6)) {   /* local players */
            int sl, m = input_parse(line + 6, &sl);
            if (m >= 0) { g_input_saved = m; g_input_slot_saved = sl; }
            else fprintf(stderr, "input: Plus1.ini input=%s is not all, keyboard, pad, pad1..pad4 or none\n", line + 6);
        }
        else if (!strncmp(line, "adhoc_psn_missions=", 19)) g_psn_missions = strncmp(line + 19, "off", 3) != 0;
        else if (menu_ini_switch(line, "plugins_menu=", &g_plugins_menu)) { }
        else if (menu_ini_switch(line, "snapshot_key=", &g_snapshot_key)) { }
        else if (menu_ini_switch(line, "effect_log=", &g_effect_log)) { }
        else if (!strncmp(line, "plugins_off=", 12)) {
            snprintf(g_plugins_off, sizeof g_plugins_off, "%s", line + 12);
            g_plugins_off[strcspn(g_plugins_off, "\r\n")] = 0;
        }
        else if (key_binds_ini_line(&g_bind, &keys, line)) { }
        else if (!strncmp(line, "test_tick_pacing=", 17)) g_test_ticks = !strncmp(line + 17, "on", 2);
        else if (!strncmp(line, "movement_updates=", 17)) g_move_on = strncmp(line + 17, "off", 3) != 0;
        else if (!strncmp(line, "movement_max_rate=", 18)) { const int v = atoi(line + 18); if (v >= 2 && v <= 30) g_move_rate = v; }
        else if (!strncmp(line, "movement_drift=", 15)) { const float v = (float)atof(line + 15); if (v >= 0.5f && v <= 50.0f) g_move_drift = v; }
        else if (!strncmp(line, "movement_turn=", 14)) { const float v = (float)atof(line + 14); if (v >= 1.0f && v <= 90.0f) g_move_turn = v; }
        else if (!strncmp(line, "movement_aim=", 13)) { const int v = atoi(line + 13); if (v >= 3 && v <= 8) g_move_aim = v; }
        else if (!strncmp(line, "movement_correct=", 17)) { const int v = atoi(line + 17); if (v >= 0 && v <= 100) g_move_correct = v; }
        else if (!strncmp(line, "movement_stop_hold=", 19)) { const int v = atoi(line + 19); if (v >= 0 && v <= 500) g_move_hold = v; }
        else if (!strncmp(line, "draw_distance=", 14))    g_draw_dist = !strncmp(line + 14, "far", 3);
        else if (!strncmp(line, "npc_show_distance=", 18)) { g_npc_show = (float)atof(line + 18); if (g_npc_show < 0.0f || g_npc_show > 100000.0f) g_npc_show = 0.0f; }
        else if (!strncmp(line, "vertex_work=", 12))      g_gpu_vertex = strncmp(line + 12, "cpu", 3) != 0;
        else if (!strncmp(line, "load_models=", 12))      g_load_models = !strncmp(line + 12, "on", 2);
        else if (!strncmp(line, "ge_thread=", 10))        g_ge_thread = !strncmp(line + 10, "on", 2);
        else if (!strncmp(line, "interpolation=", 14))    g_interp = !strncmp(line + 14, "on", 2);
        else if (!strncmp(line, "fps_fixes=", 10))        g_fps_fixes = strncmp(line + 10, "off", 3) != 0;
        else if (!strncmp(line, "test_30hz_logic=", 16))  g_test_logic = !strncmp(line + 16, "on", 2);
        else if (!strncmp(line, "font=", 5)) {
            snprintf(g_font_key, sizeof g_font_key, "%s", line + 5);
            g_font_key[strcspn(g_font_key, "\r\n")] = '\0';
        }
        else if (!strncmp(line, "website_url=", 12)) {
            snprintf(g_website_url, sizeof g_website_url, "%s", line + 12);
            g_website_url[strcspn(g_website_url, "\r\n")] = '\0';
            if (!g_website_url[0]) snprintf(g_website_url, sizeof g_website_url, "%s", WEBSITE_DEFAULT);
        }
        else if (!strncmp(line, "adhoc_address=", 14)) {
            snprintf(g_adhoc_addr, sizeof g_adhoc_addr, "%s", line + 14);
            g_adhoc_addr[strcspn(g_adhoc_addr, "\r\n")] = '\0';
        }
        else if (!strncmp(line, "adhoc_port=", 11)) {
            const int v = atoi(line + 11);
            if (v > 0 && v < 65536) g_adhoc_port = v;
        }
        else if (!strncmp(line, "adhoc_name=", 11)) {
            snprintf(g_adhoc_name, sizeof g_adhoc_name, "%s", line + 11);
            g_adhoc_name[strcspn(g_adhoc_name, "\r\n")] = '\0';
            if (!g_adhoc_name[0]) snprintf(g_adhoc_name, sizeof g_adhoc_name, "PLAYER");
        }
    }
    fclose(f);
    pad_binds_ini_end(&g_pad_binds);
    key_binds_ini_end(&g_bind, &keys);
    online_move_config(g_move_on, g_move_rate, g_move_drift, g_move_turn, g_move_hold, g_move_correct, g_move_aim);
    if (res >= 0) g_res_saved = res;
    return res;
}

static void display_write(FILE *f, int res) {
    fprintf(f, "; psp2i display settings (the settings menu changes this)\n");
    fprintf(f, "resolution=%s\n", menu_res_name(res));
    fprintf(f, "; renderer: d3d11 or opengl (used from the next start)\n");
    fprintf(f, "renderer=%s\n", menu_ren_key(g_ren_saved));
    fprintf(f, "; render scale (OpenGL): native, 720p, 1080p, 1440p or 4k -- the game drawn at that height, not the window (used from the next start)\n");
    fprintf(f, "render_scale=%s\n", menu_render_scale_key(g_rscale_saved));
    fprintf(f, "; Direct3D 11 scale, 1..8: the game drawn at that many times the PSP's 480x272, 4 = 1920x1088 (used from the next start)\n");
    fprintf(f, "d3d11_scale=%d\n", g_d3d_scale_saved);
    fprintf(f, "; FXAA (Direct3D 11 and software): smoother edges on the game's picture, never on the menus: on/off\n");
    fprintf(f, "fxaa=%s\n", g_fxaa_saved ? "on" : "off");
    fprintf(f, "; crop_16_9 (Direct3D 11 and software): on = the picture's top and bottom row (2 of 272) just off a 16:9 screen,\n"
               ";   so it scales by a whole number (1080p exactly 4x) and every edge lands on a screen pixel; off = all 272 rows\n");
    fprintf(f, "crop_16_9=%s\n", g_crop_saved ? "on" : "off");
    fprintf(f, "; texture_scaling (Direct3D 11 and OpenGL): on = the game's textures a texture pack does not replace are smoothed to 4x (xBR), off = as they are (used from the next start)\n");
    fprintf(f, "texture_scaling=%s\n", g_tscale_saved ? "on" : "off");
    fprintf(f, "; speech_bubbles (menu HUD > SPEECH BUBBLES): the size of the speech bubbles and their text in percent, 100 (the game's own), 90, 80, 70, 60, 50, 40, 30, 25 or 20; only on your screen\n");
    fprintf(f, "speech_bubbles=%d\n", g_bubbles);
    fprintf(f, "; hud_size (menu HUD > HUD SIZE): the size of the HUD during play, numbers and text included, in percent: 100 (the game's own) down to 50 in steps of 5; only on your screen\n");
    fprintf(f, "hud_size=%d\n", g_hud);
    fprintf(f, "; multiplier_text (menu HUD > MULTIPLIER TEXT): on = missions with an XP or drop multiplier show it at the right edge (the game's own); off = the text is hidden, the multipliers still count; only on your screen\n");
    fprintf(f, "multiplier_text=%s\n", g_multipliers ? "on" : "off");
    fprintf(f, "; mission_timer (menu HUD > TIMER): on = missions with a timer show it (the game's own); off = it is hidden, the time still counts; only on your screen\n");
    fprintf(f, "mission_timer=%s\n", g_timer ? "on" : "off");
    fprintf(f, "; the FPS counter in the corner (menu GRAPHICS > FPS COUNTER): on, or off (the default); --show-fps / --hide-fps override it for one run\n");
    fprintf(f, "fps_counter=%s\n", g_fps_counter_saved ? "on" : "off");
    fprintf(f, "; update_check (menu UPDATES > LOOK AT EVERY START): on = the game asks GitHub at every start whether there is a newer version of this fork; it downloads nothing by itself\nupdate_check=%s\n", g_update_check ? "on" : "off");
    if (g_fps_saved) {
        fprintf(f, "; frame rate at start (menu FRAME RATE): 30 or 60; 120 only with interpolation= (the game itself crashes at 120); --fps overrides\n");
        fprintf(f, "frame_rate=%s\n", g_fps_saved == 120 ? "120"
                                      : g_fps_saved == 60 ? "60" : "30");
    }
    fprintf(f, "; volumes 0..100 (%%); 100 is an eighth of the PSP's full output (the game is loud): master 100 plays as loud as 50 did before 2026-12-19\n");
    fprintf(f, "; music: the game's music; voice: its voice clips; movie: the movies' sound\n");
    fprintf(f, "master_volume=%d\nmusic_volume=%d\nvoice_volume=%d\nmovie_volume=%d\nsfx_volume=%d\n",
            g_vol_saved[VOL_MASTER] * 10, g_vol_saved[VOL_MUSIC] * 10, g_vol_saved[VOL_VOICE] * 10, g_vol_saved[VOL_MOVIE] * 10,
            g_vol_saved[VOL_SFX] * 10);
    fprintf(f, "; attenuation: on = the game gets quieter while another program plays sound (the game's own sound never counts); off by default;\n"
               "; how far each kind drops, in dB (0 = not at all, down to -60): sound effects, spoken voice, music\n");
    fprintf(f, "attenuation=%s\n", g_att_saved == ATT_OFF ? "off" : "on");
    for (int k = 0; k < ATT_KINDS; k++) fprintf(f, "%s%d\n", ATT_INI[k], g_att_db[k]);
    fprintf(f, "; texture pack (PPSSPP's format, TEXTURES\\NPJH50332\\textures.ini next to InfinityPlus1.exe): on, or off = the game's own textures (used from the next start)\n");
    fprintf(f, "texture_pack=%s\n", g_texture_pack ? "on" : "off");
    fprintf(f, "; English voices from the US PSP2 disc (the english_voices folder): on, or off = Japanese voices (F1 > AUDIO > ENGLISH VOICES)\n");
    fprintf(f, "english_voices=%s\n", g_english_voices ? "on" : "off");
    fprintf(f, "; the game's text font: system (Windows' font), psp (flash/font, if there), or a .ttf/.otf/.ttc in the fonts folder\n");
    fprintf(f, "font=%s\n", g_font_key);
    fprintf(f, "; the game's \"open website\" page, shown in the game window (default: SEGA's site, " WEBSITE_DEFAULT ")\n");
    fprintf(f, "website_url=%s\n", g_website_url);
    fprintf(f, "; ad hoc play: the host address last joined, the port (the host's and the joiners' must match), your name\n");
    fprintf(f, "adhoc_address=%s\n", g_adhoc_addr);
    fprintf(f, "adhoc_port=%d\n", g_adhoc_port);
    fprintf(f, "adhoc_name=%s\n", g_adhoc_name);
    fprintf(f, "; on = Circle and Cross exchanged (keys X/Z and controllers)\n");
    fprintf(f, "swap_circle_cross=%s\n", g_swap_oc ? "on" : "off");
    fprintf(f, "button_prompts=%s\n", menu_prompts_key(g_prompts));
    if (touch_wanted()) fprintf(f, "touch_color=%s\ntouch_opacity=%d\n", menu_touch_color_name(g_touch_color), g_touch_alpha * 10);
    fprintf(f, "; the right stick: on = it turns the camera, off = it does nothing; rs_speed (left/right) and rs_speed_y (up/down) 1.00..2.00\n");
    fprintf(f, "right_stick=%s\nrs_speed=%.2f\nrs_speed_y=%.2f\n", g_rs_on ? "on" : "off", (double)menu_rs_speed(&g_menu), (double)menu_rs_speed_y(&g_menu));
    fprintf(f, "; controller sticks: dead zone in %% (0 = the game's own); the mouse turns the camera (on/off)\n");
    fprintf(f, "stick_deadzone=%d\nmouse_camera=%s\n", g_deadzone_pct, g_mouse_cam ? "on" : "off");
    fprintf(f, "; on = while the game's own keyboard is open (chat, names), typing on the PC keyboard goes into it: Enter OK, Esc cancel\nkeyboard_typing=%s\n", g_pc_typing ? "on" : "off");
    fprintf(f, "; the longest chat line you can type, %d-%d (default %d; the game's own is %d)\nchat_max_chars=%d\n", CHAT_MAX_GAME, CHAT_MAX_CAP, CHAT_MAX_DEFAULT, CHAT_MAX_GAME, g_chat_max);
    fprintf(f, "; on = with the game's lock-on set to HOLD, releasing the button while locked keeps the lock until the enemy is gone (docs/lockon.md)\nenhanced_lock_on=%s\n", g_lockon ? "on" : "off");
    fprintf(f, "; the controller's buttons (menu CONTROLS > CONTROLLER): two for each of the PSP's controls, for first person on and off\n"
               ";   (as the game's lock-on button + D-pad) and for the settings menu (never without one). Names, on every controller:\n"
               ";   up, down, left, right, triangle, circle, cross, square, l1, r1, l2, r2, start, select, l3, r3, share,\n"
               ";   touchpad, paddle1..paddle4, none. Circle/Cross swapped (above) counts after these.\n");
    for (int i = 0; i < PADR_N; i++)
        fprintf(f, "pad_%s=%s,%s\n", pad_row_key(i), pad_input_key(g_pad_binds.in[i][0]), pad_input_key(g_pad_binds.in[i][1]));
    {   /* local players: the devices this copy reads */
        char k[16];
        fprintf(f, "; input: which devices this copy reads (not in the menu: set it here, then start the game)\n"
                   ";   all       the keyboard, the mouse and every controller (the default; also: default)\n"
                   ";   keyboard  the keyboard and the mouse only (no controller library loaded)\n"
                   ";   pad       every controller, no keyboard or mouse\n"
                   ";   pad1..pad4  only player 1, 2, 3 or 4's controller (SDL's player number, on Windows the XInput\n"
                   ";             slot: the lit LED on an Xbox controller; else the 1st..4th controller found)\n"
                   ";   none      no input\n"
                   "; For several copies on one PC, each on its own controller or the keyboard, each with its own\n"
                   "; profile folder (PSP2I_PROFILE). PSP2I_INPUT overrides this line for one run.\n");
        fprintf(f, "input=%s\n", input_key(g_input_saved, g_input_slot_saved, k, sizeof k));
    }
    fprintf(f, "; ad hoc offers the missions PSN mode has (on/off)\nadhoc_psn_missions=%s\n", g_psn_missions ? "on" : "off");
    fprintf(f, "; on = the settings menu shows PLUGINS and PLUGIN SETTINGS (used from the next start); it changes nothing about which plugins load\nplugins_menu=%s\n", g_plugins_menu ? "on" : "off");
    fprintf(f, "; plugins switched off (menu PLUGINS, with plugins_menu=on): their files in plugins/, separated by |\nplugins_off=%s\n", g_plugins_off);
    fprintf(f, "; for bug reports: on = F11 writes a snapshot of the picture's textures to the logs folder (Direct3D 11 only)\nsnapshot_key=%s\n", g_snapshot_key ? "on" : "off");
    fprintf(f, "; for bug reports: on = logs/game_log.txt says how many technics and effects are in play at most, and each one there was no room for\neffect_log=%s\n", g_effect_log ? "on" : "off");
    fprintf(f, "; the keys on the PSP's controls (menu CONTROLS > KEYBOARD): a letter, a digit, F1.., UP, ENTER, SPACE, NUM 5, MOUSE LEFT/RIGHT/MIDDLE/4/5, ...; none = no key; key2_ = a second key for the same control\n");
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < KB_N; i++) {
            char l[48];
            key_binds_ini_text(&g_bind, i, c, l, sizeof l);
            fprintf(f, "%s\n", l);
        }
    fprintf(f, "; menu TESTS at 60 / 120 fps (off by default): the game's tick counters paced as at 30; frame-counted logic at 30 Hz\n");
    fprintf(f, "test_tick_pacing=%s\ntest_30hz_logic=%s\n", g_test_ticks ? "on" : "off", g_test_logic ? "on" : "off");
    fprintf(f, "; online, other players' walking (docs/movement.md): movement_updates on = an update whenever the others' guess of\n"
               ";   where you are drifts (smoother), off = the game's own, one every 0.75 s; at most movement_max_rate a second (2-30;\n"
               ";   a server can allow fewer); movement_drift in game units (0.5-50), movement_turn in degrees (1-90);\n"
               ";   movement_stop_hold: ms a walk's stop waits, so a sharp turn through the stick's centre shows no stop (0-500, 0 = off);\n"
               ";   movement_correct: percent of the way others' characters move to their true position at each update (0-100, 0 = off);\n"
               ";   movement_aim: how far ahead others' characters steer, times the game's guess (3-8; 3 = the game's own)\n");
    fprintf(f, "movement_updates=%s\nmovement_max_rate=%d\nmovement_drift=%g\nmovement_turn=%g\nmovement_stop_hold=%d\nmovement_correct=%d\nmovement_aim=%d\n",
            g_move_on ? "on" : "off", g_move_rate, (double)g_move_drift, (double)g_move_turn, g_move_hold, g_move_correct, g_move_aim);
    fprintf(f, "; far = the longer draw distance (the default; off while saving), normal = the game's\n");
    fprintf(f, "draw_distance=%s\n", g_draw_dist ? "far" : "normal");
    if (g_npc_show > 0.0f) fprintf(f, "; dev: people and objects show from at least this far (game units) while draw_distance is normal; 0 = the game's own\nnpc_show_distance=%.0f\n", g_npc_show);
    fprintf(f, "; gpu = 3D vertices transformed and lit on the graphics card, cpu = on the processor (as before)\n");
    fprintf(f, "vertex_work=%s\n", g_gpu_vertex ? "gpu" : "cpu");
    fprintf(f, "; OpenGL: on = drawing and presenting run on a thread of their own, beside the game (used from the next start)\n");
    fprintf(f, "ge_thread=%s\n", g_ge_thread ? "on" : "off");
    fprintf(f, "; 60 / 120 FPS as the game at 30 / 60 with a blended frame between (OpenGL, ge_thread=off): on/off\ninterpolation=%s\n",
            g_interp ? "on" : "off");
    fprintf(f, "; frame-rate fixes above 30 fps (port/fps30.txt): on/off\nfps_fixes=%s\n", g_fps_fixes ? "on" : "off");
    fprintf(f, "; on = models in the Data folder (EXTRACT MODELS writes them) replace the game's as they load\n");
    fprintf(f, "load_models=%s\n", g_load_models ? "on" : "off");
}

static void display_save(int res) {
    g_res_saved = res;
    FILE *f = g_display_ini[0] ? fopen(g_display_ini, "w") : NULL;
    if (!f) { fprintf(stderr, "display: cannot write %s\n", g_display_ini); return; }
    display_write(f, res);
    fclose(f);
}

/* The first start: Plus1.ini with the defaults, so the settings that are only in the file
 * (plugins_menu=, snapshot_key=) have a place. Right after display_load, before a command line or
 * the environment changes a setting for this run. "x": only a file that is not there is made; one
 * that is (empty or odd as it may be) is left alone. Not in a --headless run, which saves nothing. */
static void display_first(void) {
    if (g_headless) return;
    FILE *f = fopen(g_display_ini, "wx");
    if (!f) {
        if (errno != EEXIST)
            fprintf(stderr, "settings: cannot make %s (%s): the defaults are used\n", g_display_ini, strerror(errno));
        return;
    }
    display_write(f, g_res_saved);
    const int bad = ferror(f);
    if (fclose(f) != 0 || bad) {   /* half a file is no use: the next start tries again */
        fprintf(stderr, "settings: cannot write %s: the defaults are used\n", g_display_ini);
        remove(g_display_ini);
        return;
    }
    fprintf(stderr, "settings: first start: made %s with the defaults\n", g_display_ini);
}

static void display_set(int res) {
    if (res != RES_FULLSCREEN) g_last_windowed = res;
    if (g_headless) { fprintf(stderr, "menu: resolution %s (headless: not saved)\n", menu_res_name(res)); return; }
#ifndef _WIN32
    if (g_gl_window)
#endif
    window_apply_res(res);
    display_save(res);
    fprintf(stderr, "menu: resolution %s (saved)\n", menu_res_name(res));
}

static void audio_apply(void) {
    audio_set_master((float)g_vol_saved[VOL_MASTER] / VOL_STEPS);
    atrac_at3_set_gain(AT3_MUSIC, (float)g_vol_saved[VOL_MUSIC] / VOL_STEPS);
    atrac_at3_set_gain(AT3_VOICE, (float)g_vol_saved[VOL_VOICE] / VOL_STEPS);
    atrac_at3_set_gain(AT3_MOVIE, (float)g_vol_saved[VOL_MOVIE] / VOL_STEPS);
    psp_sas_set_gain((float)g_vol_saved[VOL_SFX] / VOL_STEPS);
    audio_set_attenuation(g_att_saved == ATT_ON, g_att_db[ATT_EFFECTS], g_att_db[ATT_VOICE], g_att_db[ATT_MUSIC]);
}

/* 120 only with interpolation, where the game itself runs at 60: at 120 it crashes (menu.h, fps120). A --fps or a
 * replay for a test still runs at what it asks for. */
static int interp_possible(void);
static int g_fps_test;
static void fps_guard(void) {
    g_menu.fps120 = g_interp && interp_possible();
    if (g_menu.fps != 120 || g_menu.fps120 || g_fps_test) return;
    g_menu.fps = 60;
    fps_choose(60);
    g_fps_saved = 60;
    if (!g_headless) display_save(g_res_saved);
    fprintf(stderr, "framerate: 120 fps is switched off (the game crashes at it): 60 now (saved)\n");
}

static int setup_prepare(const char *setup);
static update_info g_update;
static void update_from_menu(void) {
    if (g_menu.net_changed == MENU_UPD_AUTO) {
        g_update_check = g_menu.upd_auto;
        if (!g_headless) display_save(g_res_saved);
        return;
    }
    if (g_update.state == UP_FOUND || (g_update.state == UP_FAILED && g_update.retry == UP_LOADING)) update_download();
    else if (g_update.state == UP_READY) {
        const char *setup = update_ready();
        if (setup && setup_prepare(setup)) { g_restart = 2; g_menu.open = 0; gamelog_note("exit: installing the update %s", g_update.next); }
    } else update_check(0);
}
static void updates_step(void) {
    if (update_step(&g_update)) {
        char line[120];
        snprintf(line, sizeof line, "Version %s is out: %s > Updates", g_update.next, g_menu_key_name);
        notice_post(line, 9000);
    }
    g_menu.upd_state = g_update.state;
    g_menu.upd_percent = g_update.percent;
    g_menu.upd_auto = g_update_check;
    snprintf(g_menu.upd_now, sizeof g_menu.upd_now, "%s", g_update.now);
    snprintf(g_menu.upd_next, sizeof g_menu.upd_next, "%s", g_update.next);
    snprintf(g_menu.upd_why, sizeof g_menu.upd_why, "%s", g_update.why);
    g_menu.upd_notes = g_update.notes;
}

/* The prompts show what the player uses: the buttons of the controller, or the keys, that work each of the PSP's
 * buttons now, whatever is bound and swapped. The PlayStation's are the game's own pictures. */
static void prompts_step(void) {
    static const uint8_t PAD_ROW[PB_N] = { PADR_CIRCLE, PADR_CROSS, PADR_TRIANGLE, PADR_SQUARE, PADR_L, PADR_R, PADR_START, PADR_SELECT };
    static const uint8_t KEY_ROW[PB_N] = { KB_CIRCLE, KB_CROSS, KB_TRIANGLE, KB_SQUARE, KB_L, KB_R, KB_START, KB_SELECT };
    static int swapped = -1, shown = -1;
    const int pad = input_sdl_kind();
    const int kind = menu_prompts_kind(g_prompts, g_touch_on ? IC_PS5 : pad < 0 || g_by_keys > 0 ? IC_KEYS : pad);   /* (the touch buttons are the PSP's) */
    const int swap = g_swap_oc && kind != IC_KEYS;          /* the keyboard is never swapped */
    g_menu.kind = kind;
    g_menu.touch = g_touch_on;
    g_menu.pad_kind = menu_prompts_kind(g_prompts == PROMPTS_KEYS ? PROMPTS_AUTO : g_prompts, pad < 0 ? IC_XBOX : pad);
    int icon[PB_N] = { 0 };
    for (int b = 0; b < PB_N && !IC_IS_PS(kind); b++) {
        const int from = swap && b <= PB_CROSS ? PB_CROSS - b : b;
        for (int c = 0; c < 2 && !icon[b]; c++)
            icon[b] = kind == IC_KEYS ? icon_of_key(g_bind.vk[KEY_ROW[b]][c], 1) : icon_of_pad(kind, g_pad_binds.in[PAD_ROW[from]][c]);
    }
    const int changed = prompts_set_icons(icon);
    if (changed || swap != swapped) prompts_follow(swap);
    swapped = swap;
    if (kind != shown) { shown = kind; gamelog_note("[input] button prompts: kind %d (setting %s), in the game's text %s", kind, menu_prompts_key(g_prompts), prompts_text_on() ? "too" : "not"); }
}

static void menu_step(void) {
    static uint32_t menu_block;
    uint32_t psp = g_script_bits | g_pad_own, latched = g_host_latched;   /* the controller's own layout, whatever is bound */
    psp |= g_keys;
    latched |= menu_inputs(g_keys_latched, 128, 128);
    g_keys_latched = 0;
    g_host_latched = 0;
    if (g_alt_enter) {
        g_alt_enter = 0;
        g_menu.res = g_menu.res == RES_FULLSCREEN ? g_last_windowed : RES_FULLSCREEN;
        display_set(g_menu.res);
    }
    uint8_t ax = g_pad_ax, ay = g_pad_ay;
    key_stick_apply(&ax, &ay);
    if (g_script_stick >= 0) { ax = g_stick[g_script_stick].x; ay = g_stick[g_script_stick].y; }
    static int stick;
    menu_stick(&stick, &ax, &ay);
    fps_guard();
    updates_step();
    g_menu.rate = psp_sched_vblank_rate();
    uint32_t held = menu_inputs(psp, ax, ay) | g_host_held;
    if (pad_menu_held(&g_menu.pad, input_sdl_held(), g_jp.open || g_cp.open || plugins_choice_open() ? 2 : g_menu.open, &menu_block)) held |= MI_TOGGLE;
    plugins_input(((held | latched) & MI_UP ? PSP2I_BTN_UP : 0) | ((held | latched) & MI_DOWN ? PSP2I_BTN_DOWN : 0)
                  | ((held | latched) & MI_LEFT ? PSP2I_BTN_LEFT : 0) | ((held | latched) & MI_RIGHT ? PSP2I_BTN_RIGHT : 0)
                  | ((held | latched) & MI_CONFIRM ? PSP2I_BTN_CONFIRM : 0) | ((held | latched) & MI_BACK ? PSP2I_BTN_BACK : 0));

    /* Multi Mode's in-game prompts (adhoc_link.c) and plugin questions: every system */
    {
        char asked[256];
        int host = 0, port = 0;
        if (!g_jp.open && adhoc_link_prompt_wanted(&host, asked, sizeof asked, &port)) {
            if (host && plugins_option("adhoc.auto_host")) {
                adhoc_link_prompt_answer(1, asked, port > 0 ? port : g_adhoc_port, NULL);
                fprintf(stderr, "adhoc: hosting on port %d without the prompt (a plugin's adhoc.auto_host)\n", port > 0 ? port : g_adhoc_port);
            } else {
                jp_open(&g_jp, host, asked, port);
                in_watch("join window opened");
                if (!host) adhoc_link_last_error(g_jp.error, sizeof g_jp.error);
                ctrl_commit();
            }
        }
        int wrong = 0;
        if (!g_jp.open && adhoc_link_password_wanted(&wrong)) { jp_open_password(&g_jp, wrong); ctrl_commit(); }
        if (!g_jp.open && !g_cp.open) {
            const int n = adhoc_link_plugins_wanted(g_cp_lines, CP_BODY_MAX);
            if (n > 0) {
                const char *lines[CP_BODY_MAX];
                for (int i = 0; i < n; i++) lines[i] = g_cp_lines[i];
                cp_open(&g_cp, "The host runs these plugins", "Join", "Only your plugins the host also has stay on.",
                        "Cancel", "Do not join this room.");
                cp_set_body(&g_cp, lines, n);
                g_cp_kind = CP_PLUGINS;
                ctrl_commit();
            }
        }
    }
    if (!g_cp.open && !g_jp.open) {
        const char *t, *o1, *d1, *o2, *d2;
        int who;
        if (plugins_ask_next(&who, &t, &o1, &d1, &o2, &d2)) {
            cp_open(&g_cp, t, o1, d1, o2, d2);
            g_cp_kind = CP_PLUGIN_ASK;
            g_cp_who = who;
            ctrl_commit();
        }
    }
    if (g_cp.open) {
        const int r = cp_update(&g_cp, held & ~MI_TOGGLE, latched & ~MI_TOGGLE);
        if (r) { cp_answered(r); ctrl_commit(); }
        return;
    }
    if (g_jp.open) {
        const int r = jp_update(&g_jp, held & ~MI_TOGGLE, latched & ~MI_TOGGLE, psp);
        if (r) { g_jp_by_key = 0; jp_answered(r); ctrl_commit(); }
        return;
    }

    prompts_step();
    int fx = menu_update(&g_menu, held, latched);
    {   /* CONTROLS > CONTROLLER waiting for a button: the press it takes reaches nothing else until released */
        uint32_t taken;
        fx |= menu_pad_step(&g_menu, input_sdl_held(), &taken);
        if (taken) input_sdl_hold_back(taken);
    }
    fx |= (int)InterlockedExchange(&g_menu_char_fx, 0);
    if (fx & MFX_NETWORK) net_changed();
    {
        static int was_open;
        if (g_menu.open != was_open) { was_open = g_menu.open; plugins_menu_open(was_open); }
    }
    if (fx & MFX_FPS_CHANGED) {
        fps_choose(g_menu.fps);
        rec_fps(g_menu.fps);
        g_fps_saved = g_menu.fps;
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: frame rate %d fps%s\n", g_menu.fps,
                g_menu.fps >= 60 && g_interp ? " (interpolation: the game at half that, a blended frame between)" : " (the game at that rate)");
    }
    if (fx & MFX_FPS_FIXES) {
        g_fps_fixes = g_menu.fps_fixes;
        framerate_set_fps_fixes(g_fps_fixes);
        if (!g_headless) display_save(g_res_saved);
    }
    if (fx & MFX_INTERP) {
        g_interp = g_menu.interp;
        fps_choose(g_menu.fps);
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: interpolation %s (saved)\n", g_interp ? "on: 60 / 120 are the game at 30 / 60 with a blended frame between"
                                                                     : "off: the game runs at the frame rate chosen");
    }
    if (fx & MFX_RES_CHANGED) display_set(g_menu.res);
    if (fx & MFX_AUDIO) {
        for (int k = 0; k < VOL_N; k++) g_vol_saved[k] = g_menu.vol[k];
        g_att_saved = g_menu.att;
        audio_apply();
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: volume master %d%%, music %d%%, voices %d%%, movies %d%%, effects %d%%; attenuation %s (effects %d, voice %d, music %d dB)\n",
                g_vol_saved[VOL_MASTER] * 10, g_vol_saved[VOL_MUSIC] * 10, g_vol_saved[VOL_VOICE] * 10, g_vol_saved[VOL_MOVIE] * 10,
                g_vol_saved[VOL_SFX] * 10,
                g_att_saved == ATT_ON ? "on" : "off", g_att_db[ATT_EFFECTS], g_att_db[ATT_VOICE], g_att_db[ATT_MUSIC]);
    }
    if (fx & MFX_RENDER_SCALE) {
        const int d3d_changed = g_menu.d3d_scale != g_d3d_scale_saved, fxaa_changed = g_menu.fxaa != g_fxaa_saved;
        const int crop_changed = g_menu.crop != g_crop_saved;
        const int tscale_changed = g_menu.tex_scale != g_tscale_saved, bubbles_changed = g_menu.bubbles != g_bubbles;
        const int hud_changed = g_menu.hud_size != g_hud, multipliers_changed = g_menu.multipliers != g_multipliers, timer_changed = g_menu.timer != g_timer;
        g_bubbles = g_menu.bubbles;
        bubble_size_set(g_bubbles);
        g_hud = g_menu.hud_size;
        hud_size_set(g_hud);
        g_multipliers = g_menu.multipliers;
        hud_multipliers_set(g_multipliers);
        g_timer = g_menu.timer;
        hud_timer_set(g_timer);
        g_tscale_saved = g_menu.tex_scale;
        g_rscale_saved = g_menu.render_scale;
        g_d3d_scale_saved = g_menu.d3d_scale;
        g_fxaa_saved = g_menu.fxaa;
        g_crop_saved = g_menu.crop;
        int hdr_changed = 0, hdr_failed = 0;
#ifdef _WIN32
        present_set_fxaa(g_fxaa_saved);
        present_set_crop(g_crop_saved);
        if (g_menu.auto_hdr != autohdr_get()) {
            hdr_changed = 1;
            hdr_failed = autohdr_set(g_menu.auto_hdr) != 0;
            if (hdr_failed) g_menu.auto_hdr = autohdr_get();     /* not written: show what Windows has */
        }
#endif
        if (!g_headless) display_save(g_res_saved);
        if (hdr_changed) fprintf(stderr, "menu: Auto HDR %s (Windows' graphics settings entry for this exe; from the next start)%s\n",
                                 g_menu.auto_hdr ? "on" : "off", hdr_failed ? " -- could not write it" : "");
        else if (bubbles_changed) fprintf(stderr, "menu: speech bubbles %d%% (saved)\n", g_bubbles);
        else if (hud_changed) { fprintf(stderr, "menu: HUD size %d%% (saved)\n", g_hud); gamelog_note("[hud] size %d%%", g_hud); }
        else if (multipliers_changed) { fprintf(stderr, "menu: multiplier text %s (saved)\n", g_multipliers ? "on" : "off"); gamelog_note("[hud] multiplier text %s", g_multipliers ? "on" : "off"); }
        else if (timer_changed) { fprintf(stderr, "menu: mission timer %s (saved)\n", g_timer ? "on" : "off"); gamelog_note("[hud] timer %s", g_timer ? "on" : "off"); }
        else if (tscale_changed) fprintf(stderr, "menu: texture scaling %s (saved; used from the next start)\n", g_tscale_saved ? "on" : "off");
        else if (crop_changed) fprintf(stderr, "menu: crop to 16:9 %s (saved)\n", g_crop_saved ? "on" : "off");
        else if (fxaa_changed) fprintf(stderr, "menu: FXAA %s (saved)\n", g_fxaa_saved ? "on" : "off");
        else if (d3d_changed) fprintf(stderr, "menu: D3D11 scale %dx (saved; used from the next start)\n", g_d3d_scale_saved);
        else fprintf(stderr, "menu: render scale %s (saved; used from the next start)\n", menu_render_scale_name(g_menu.render_scale));
    }
    if (fx & MFX_VOICES) {
        g_english_voices = g_menu.en_voices;
        voices_set(g_english_voices);
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: English voices %s (saved; from the next movie on)\n", g_english_voices ? "on" : "off");
    }
    if (fx & MFX_RENDERER) {
        g_ren_saved = g_menu.renderer;
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: renderer %s (saved; used from the next start)\n", menu_ren_key(g_menu.renderer));
    }
    if (fx & MFX_SWAP_OC) {
        g_swap_oc = g_menu.swap_oc;
        input_sdl_set_swap_circle_cross(g_swap_oc);
        g_prompts = g_menu.prompts;                        /* prompts_step shows both */
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: Circle/Cross %s, button prompts %s (saved)\n", g_swap_oc ? "swapped" : "normal", menu_prompts_key(g_prompts));
    }
    if (fx & MFX_TOUCH) {
        g_touch_color = g_menu.touch_color;
        g_touch_alpha = g_menu.touch_alpha;
        if (!g_headless) display_save(g_res_saved);
    }
    if (fx & MFX_FONT) {
        g_menu.font = font_win_select(g_menu.font);
        snprintf(g_menu.font_name, sizeof g_menu.font_name, "%s", font_win_name(g_menu.font));
        snprintf(g_font_key, sizeof g_font_key, "%s", font_win_key(g_menu.font));
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: font %s (saved; text drawn from now on)\n", g_font_key);
    }
    if (fx & MFX_SHOW_FPS) {
        g_fps_counter_saved = g_menu.show_fps;
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: FPS counter %s (saved)\n", g_menu.show_fps ? "on" : "off");
    }
    if (fx & MFX_LOAD_MODELS) {
        g_load_models = g_menu.load_models;
        modelx_set_load(g_load_models);
        if (!g_headless) display_save(g_res_saved);
    }
    if (fx & MFX_EXTRACT) {
        char dir[600];
        exe_dir(dir, sizeof dir);
        snprintf(g_menu.model_note, sizeof g_menu.model_note, "WORKING...");
        modelx_extract(dir, g_menu.model_note, sizeof g_menu.model_note);
    }
    if (g_restart == 2 && !g_quit_at) fx |= MFX_QUIT;    /* UPDATES > INSTALL (update_from_menu) */
    if (fx & MFX_QUIT) {

        g_quit_at = psp_sched_now_us() ? psp_sched_now_us() : 1;
        audio_set_master(0.0f);
#ifdef _WIN32
        if (g_wnd) ShowWindow(g_wnd, SW_HIDE);
#endif
        if (g_restart != 2) g_restart = (fx & MFX_RESTART) != 0;
        fprintf(stderr, "menu: %s game\n", g_restart ? "restart" : "quit");
        gamelog_note(g_restart ? "exit: RESTART GAME from the engine menu" : "exit: QUIT GAME from the engine menu");
        psp_request_exit();
    }
    if (fx & MFX_VERTEX) {
        g_gpu_vertex = g_menu.gpu_vertex;
        psp_gpu_set_gpu_transform(g_gpu_vertex);
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: vertex work on the %s (saved)\n", g_gpu_vertex ? "GPU" : "CPU");
    }
    if (fx & MFX_DRAW_DIST) {
        g_draw_dist = g_menu.draw_dist;
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: draw distance %s (saved)\n", g_draw_dist ? "far" : "normal");
    }
    if (fx & MFX_TESTS) {
        g_test_ticks = g_menu.test_ticks;
        g_test_logic = g_menu.test_logic;
        framerate_set_tests(g_test_ticks, g_test_logic);
        if (!g_headless) display_save(g_res_saved);
    }
    if (fx & MFX_RS_ON) {
        g_rs_on = g_menu.rs_on;
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: right stick %s (saved)\n", g_rs_on ? "turns the camera" : "off");
    }
    if (fx & MFX_DEADZONE) {
        g_deadzone_pct = menu_deadzone_pct(&g_menu);
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: stick dead zone %d%% (saved)\n", g_deadzone_pct);
    }
    if (fx & MFX_MOUSE_CAM) {   /* a CONTROLS toggle: the mouse camera or keyboard typing */
        g_mouse_cam = g_menu.mouse_cam;
        g_pc_typing = g_menu.pc_typing;
        if (g_lockon != g_menu.lockon) { g_lockon = g_menu.lockon; lockon_set(g_lockon); fprintf(stderr, "menu: enhanced lock on %s (saved)\n", g_lockon ? "on" : "off"); }
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: mouse camera %s, keyboard typing %s (saved)\n", g_mouse_cam ? "on" : "off", g_pc_typing ? "on" : "off");
    }
    if (fx & MFX_PAD) {
        for (int i = 0; i < PADR_N; i++)
            if (memcmp(g_pad_binds.in[i], g_menu.pad.in[i], 2))
                gamelog_note("menu: pad_%s=%s,%s (saved)", pad_row_key(i), pad_input_key(g_menu.pad.in[i][0]), pad_input_key(g_menu.pad.in[i][1]));
        g_pad_binds = g_menu.pad;
        input_sdl_set_binds(&g_pad_binds);
        if (!g_headless) display_save(g_res_saved);
    }
    if (fx & MFX_PSN_MISSIONS) {
        g_psn_missions = g_menu.psn_missions;
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: ad hoc PSN missions %s (saved)\n", g_psn_missions ? "on" : "off");
    }
    if (fx & MFX_PLUGIN_PAGE) plugins_settings_open(g_menu.plugin_settings);
    if (fx & MFX_PLUGINS) {
        const int k = g_menu.plugin_changed;
        plugins_enable(k, !plugins_enabled(k));
        plugins_off_list(g_plugins_off, sizeof g_plugins_off);
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: plugin %s %s (saved)\n", plugins_label(k), plugins_enabled(k) ? "on" : "off");
    }
    if (fx & MFX_KEYS) {
        keys_from_menu();
        fprintf(stderr, "menu: %s\n", g_menu.sel == MENU_KEYS_RESET ? "keyboard back to the default keys" : "a key cleared");
    }
    if (g_keys_save) {
        g_keys_save = 0;
        if (!g_headless) display_save(g_res_saved);
    }
    if (fx & MFX_RS_SPEED) {
        camera_set_speed(menu_rs_speed(&g_menu));
        camera_set_speed_y(menu_rs_speed_y(&g_menu));
        if (!g_headless) display_save(g_res_saved);
        fprintf(stderr, "menu: right-stick sensitivity x %.2fx, y %.2fx\n", (double)menu_rs_speed(&g_menu), (double)menu_rs_speed_y(&g_menu));
    }
    if (fx & (MFX_OPENED | MFX_CLOSED)) {
        fprintf(stderr, "menu: %s at vblank %llu\n", (fx & MFX_OPENED) ? "opened" : "closed",
                (unsigned long long)psp_sched_vblank_count());
        ctrl_commit();
    }
}

#ifdef _WIN32

static int g_mousecap_asked = -1;
static void mouse_camera_step(void) {
    static uint64_t last_us;
    const int want = g_menu.mouse_cam && !g_menu.open && !g_headless && keys_on();
    if (want != g_mousecap_asked && g_wnd) { PostMessageA(g_wnd, WM_APP_MOUSECAP, (WPARAM)want, 0); g_mousecap_asked = want; }
    const uint64_t now = psp_sched_now_us();
    const LONG dx = InterlockedExchange(&g_mouse_dx, 0), dy = InterlockedExchange(&g_mouse_dy, 0);
    const int on = want && g_mouse_held;
    camera_mouse(on ? (int)dx : 0, on ? (int)dy : 0, last_us ? (double)(now - last_us) / 1e6 : 0.0);
    last_us = now;
}
#else
static float g_touch_dx, g_touch_dy;
static void mouse_camera_step(void) {
    static uint64_t last_us;
    const int want = g_menu.mouse_cam && !g_touch_on && !own_window_open() && !g_headless && keys_on();
    win_sdl_mouse_hold(want);
    const uint64_t now = psp_sched_now_us();
    int dx, dy;
    int on = win_sdl_mouse_moved(&dx, &dy);
    if (g_touch_on && !own_window_open()) { dx = (int)g_touch_dx; dy = (int)g_touch_dy; on = 1; }   /* a finger beside the buttons */
    camera_mouse(on ? dx : 0, on ? dy : 0, last_us ? (double)(now - last_us) / 1e6 : 0.0);
    last_us = now;
}
#endif

static void update_camera_stick(uint64_t vb) {
    uint8_t rx = 128, ry = 128;
    if (g_sdl_on) {
        input_sdl_right_stick(&rx, &ry);
        stick_deadzone(&rx, &ry, g_deadzone_pct);
#ifdef _WIN32
        cursor_pad(cursor_pad_input(0, 128, 128, rx, ry));
#endif
    }
    mouse_camera_step();
    for (int i = 0; i < g_nrstick; i++)
        if (vb >= g_rstick[i].at && vb < g_rstick[i].at + g_rstick[i].len) { rx = g_rstick[i].x; ry = g_rstick[i].y; }
    if (g_rep_on) { rx = g_rep_rx; ry = g_rep_ry; }
    if (g_menu.open || !g_menu.rs_on) rx = ry = 128;
    if (!g_rep_on) rec_cam(rx, ry);
    fpview_right_stick(rx, ry);
    if (fpview_view_active()) rx = ry = 128;   /* a model view (Square + stick): the right stick turns the model, not the camera */
    camera_set_stick(rx, ry);
}

static void remove_party_mac(uint32_t count_at, uint32_t list_at, const uint8_t mac[6]) {
    uint32_t n = psp_read32(count_at);
    if (n > 4) n = 4;
    for (uint32_t i = 1; i < n; i++) {
        int same = 1;
        for (int b = 0; b < 6; b++) same &= psp_read8(list_at + i * 8 + (uint32_t)b) == mac[b];
        if (!same) continue;
        for (uint32_t k = i; k + 1 < n; k++)
            for (int b = 0; b < 8; b++) psp_write8(list_at + k * 8 + (uint32_t)b, psp_read8(list_at + (k + 1) * 8 + (uint32_t)b));
        psp_write32(count_at, n - 1);
        return;
    }
}

static void add_party_mac(uint32_t count_at, uint32_t list_at, const uint8_t mac[6]) {
    const uint32_t n = psp_read32(count_at);
    for (uint32_t i = 0; i < n && i < 4; i++) {
        int same = 1;
        for (int b = 0; b < 6; b++) same &= psp_read8(list_at + i * 8 + (uint32_t)b) == mac[b];
        if (same) return;
    }
    if (n >= 4) return;
    for (int b = 0; b < 8; b++) psp_write8(list_at + n * 8 + (uint32_t)b, b < 6 ? mac[b] : 0);
    psp_write32(count_at, n + 1);
}

#define PARTY_COUNT   0x08EDAF30u
#define PARTY_COUNT2  0x08EDAF38u
#define PARTY_ENTRIES 0x08EDAF3Cu
#define PARTY_ENTRY   180u

static void party_entry_add(const uint8_t mac[6], const uint8_t *join, uint32_t joinlen) {
    uint32_t n = psp_read32(PARTY_COUNT);
    if (joinlen != PARTY_ENTRY || n >= 4) return;
    for (uint32_t i = 1; i < n; i++) {
        int same = 1;
        for (int b = 0; b < 6; b++) same &= psp_read8(PARTY_ENTRIES + i * PARTY_ENTRY + 2 + (uint32_t)b) == mac[b];
        if (same) return;
    }
    for (uint32_t b = 0; b < PARTY_ENTRY; b++) psp_write8(PARTY_ENTRIES + n * PARTY_ENTRY + b, join[b]);
    psp_write32(PARTY_COUNT, n + 1);
    psp_write32(PARTY_COUNT2, n + 1);
}

static void party_entry_remove(const uint8_t mac[6]) {
    uint32_t n = psp_read32(PARTY_COUNT);
    if (n > 4) n = 4;
    for (uint32_t i = 1; i < n; i++) {
        int same = 1;
        for (int b = 0; b < 6; b++) same &= psp_read8(PARTY_ENTRIES + i * PARTY_ENTRY + 2 + (uint32_t)b) == mac[b];
        if (!same) continue;
        for (uint32_t k = i; k + 1 < n; k++)
            for (uint32_t b = 0; b < PARTY_ENTRY; b++)
                psp_write8(PARTY_ENTRIES + k * PARTY_ENTRY + b, psp_read8(PARTY_ENTRIES + (k + 1) * PARTY_ENTRY + b));
        for (uint32_t b = 0; b < PARTY_ENTRY; b++) psp_write8(PARTY_ENTRIES + (n - 1) * PARTY_ENTRY + b, 0);
        psp_write32(PARTY_COUNT, n - 1);
        psp_write32(PARTY_COUNT2, n - 1);
        return;
    }
}

#define FN_IS_INFRA_MODE  0x08957690u
#define FN_SCRIPT_RETURN  0x08D341ACu
#define GAME_MODE_WORD    0x08ED59D4u
static void hook_is_infra_mode(void (*original)(void)) {
    const psp_fn_t ret = psp_lookup(FN_SCRIPT_RETURN);
    if (!g_psn_missions || psp_read32(GAME_MODE_WORD) != 1 || !ret) { original(); return; }
    psp_cpu.r[4] = 1;
    ret();
}

static void adhoc_late_member(const uint8_t mac[6], int joined, const uint8_t *join, uint32_t joinlen) {
    if (joined) {
        add_party_mac(0x08EDAD40u, 0x08EDAD44u, mac);
        add_party_mac(0x08EE0FF4u, 0x08EE0FF8u, mac);
        party_entry_add(mac, join, joinlen);
        g_late_slot = (int)psp_read32(PARTY_COUNT) - 1;
        g_late_notice_slot = g_late_slot;
        g_late_refresh[1] = psp_sched_vblank_count() + LATE_REFRESH_VB2;

        const uint32_t room = psp_read32(0x08EE0FC0u);
        if (room) {
            psp_sched_call_interrupt(0x08D15F94u, room, 0);
            gamelog_note("[adhoc] the host's member slots rebuilt (0x08D15F94, room 0x%08X)", room);
        }

    } else {
        remove_party_mac(0x08EDAD40u, 0x08EDAD44u, mac);
        remove_party_mac(0x08EE0FF4u, 0x08EE0FF8u, mac);
        party_entry_remove(mac);
    }
    gamelog_note("[adhoc] player %02X:%02X:%02X:%02X:%02X:%02X %s the party lists (now %u / %u, party %u)",
                 mac[0], mac[1], mac[2], mac[3], mac[4], mac[5], joined ? "added to" : "removed from",
                 psp_read32(0x08EDAD40u), psp_read32(0x08EE0FF4u), psp_read32(PARTY_COUNT));
}

typedef struct { uint32_t *b; uint8_t *ax, *ay; } poll_call;
static void call_poll(void *p) { const poll_call *c = (const poll_call *)p; input_sdl_poll(c->b, c->ax, c->ay); }
static void poll_controllers(void) {
    if (!g_sdl_on) return;
    uint32_t b;
    uint8_t ax, ay;
    poll_call c = { &b, &ax, &ay };
    psp_sched_on_host_stack(call_poll, &c);
    if (input_sdl_used_now()) { g_by_keys = 0; g_touch_on = 0; }
    uint32_t own = input_sdl_own_buttons();
#ifndef _WIN32
    {
        uint32_t t;
        uint8_t tx, ty;
        int menu;
        if (touch_read(&t, &tx, &ty, &g_touch_dx, &g_touch_dy, &menu) && g_touch_on) {
            b |= t; own |= t;
            if (tx != 128 || ty != 128) { ax = tx; ay = ty; }
            if (menu) g_host_latched |= MI_TOGGLE;
        }
    }
#endif
    {   /* CONTROLLER > FIRST PERSON: a press asks the game for first person on or off (fpview.c) */
        static int was;
        const int now = pad_row_held(&g_menu.pad, PADR_FIRST_PERSON, input_sdl_held());
        if (now && !was) first_person_press();
        was = now;
    }
#ifdef _WIN32
    if (adhoc_link_pad(own)) { b = own = 0; ax = ay = 128; }
#endif
    g_pad_own = own;
    stick_deadzone(&ax, &ay, g_deadzone_pct);
#ifdef _WIN32
    cursor_pad(cursor_pad_input(b | own, ax, ay, 128, 128));
#endif
    if (b != g_pad_bits || ax != g_pad_ax || ay != g_pad_ay) {
        g_pad_bits = b; g_pad_ax = ax; g_pad_ay = ay;
        ctrl_commit();
    }
}

#define FPS_MAX_WIN 4096
static double   g_fps_win[FPS_MAX_WIN];
static int      g_fps_n;
static uint64_t g_fps_last_flips, g_fps_last_us;
static int      g_fps_log = -1;

static void perf_minute(double fps) {
    static double sum, mn = 1e9;
    static int n;
    static uint64_t last_fb[6], last_ge, last_idle, last_us;
    static int lines;
    sum += fps; n++;
    if (fps < mn) mn = fps;
    if (n < (lines < 4 ? 15 : 60)) return;             /* a short session says something too */
    lines++;
    const uint64_t now = psp_sched_now_us(), ge = psp_ge_host_us(), idle = psp_sched_idle_us();
    uint64_t fb[6];
    psp_display_frame_busy(fb);
    const double span = last_us ? (double)(now - last_us) : (double)now;
    double mb = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc)) mb = (double)pmc.PagefileUsage / (1024.0 * 1024.0);
#endif
    char ge_line[300] = "";
    {
        static uint64_t lw, lwu, lj, lvn, lvu;
        uint64_t w, wu, j, vn, vu;
        char top[96];
        psp_ge_thread_stats(&w, &wu, &j);
        gl_ge_vram_waits(&vn, &vu, top, sizeof top);
        if (psp_ge_threaded())
            snprintf(ge_line, sizeof ge_line, "; GE thread: waits %llu (%.0f ms), of which VRAM %llu (%.0f ms; %s), host work %.1f%%",
                     (unsigned long long)(w - lw), (wu - lwu) / 1000.0, (unsigned long long)(vn - lvn), (vu - lvu) / 1000.0, top,
                     (last_us ? 100.0 * (double)(j - lj) / (double)(now - last_us) : 0.0));
        lw = w; lwu = wu; lj = j; lvn = vn; lvu = vu;
        static uint64_t lm, ls;
        uint64_t m, sk;
        gl_ge_state_counts(&m, &sk);
        if (g_renderer == REN_GL) {
            const size_t len = strlen(ge_line);
            snprintf(ge_line + len, sizeof ge_line - len, "; GL state calls %llu, skipped %llu",
                     (unsigned long long)(m - lm), (unsigned long long)(sk - ls));
        }
        lm = m; ls = sk;
    }
    gamelog_note("perf: %.1f min, fps avg %.1f min %.1f; frames <8ms %llu, <16.7 %llu, <25 %llu, <33 %llu, <50 %llu, 50+ %llu; "
               "GE %.1f%%, idle %.1f%%; memory %.0f MB%s",
               now / 60e6, sum / n, mn,
               (unsigned long long)(fb[0] - last_fb[0]), (unsigned long long)(fb[1] - last_fb[1]), (unsigned long long)(fb[2] - last_fb[2]),
               (unsigned long long)(fb[3] - last_fb[3]), (unsigned long long)(fb[4] - last_fb[4]),
               (unsigned long long)(fb[5] - last_fb[5]),
               span > 0 ? 100.0 * (double)(ge - last_ge) / span : 0.0,
               span > 0 ? 100.0 * (double)(idle - last_idle) / span : 0.0, mb, ge_line);
    if (g_renderer == REN_GL && gl_ge_draw_times(ge_line, sizeof ge_line)) gamelog_note("perf: %s", ge_line);
    memcpy(last_fb, fb, sizeof fb);
    last_ge = ge; last_idle = idle; last_us = now;
    sum = 0; n = 0; mn = 1e9;
}

static void sample_fps(uint64_t vb) {
    if (vb % 60) return;
    uint64_t now = psp_sched_now_us(), flips = psp_display_flips();
    if (g_fps_last_us) {
        double fps = (double)(flips - g_fps_last_flips) * 1e6 / (double)(now - g_fps_last_us);
        if (g_fps_n < FPS_MAX_WIN) g_fps_win[g_fps_n++] = fps;
        if (g_fps_log < 0) g_fps_log = getenv("PSP2I_FPS_LOG") != NULL;
        if (g_fps_log) fprintf(stderr, "fps: %5.1f at vblank %llu (counter shows %.1f)\n", fps,
                               (unsigned long long)vb, fps_meter_value(&g_fpsm));
        if (!g_headless) perf_minute(fps);
    }
    g_fps_last_flips = flips;
    g_fps_last_us = now;
}

static void report_fps(void) {
    int from = g_fps_n > 10 ? 5 : 0, n = 0, below = 0;
    double sum = 0, mn = 1e9;
    for (int i = from; i < g_fps_n; i++) {
        sum += g_fps_win[i]; n++;
        if (g_fps_win[i] < mn) mn = g_fps_win[i];
        if (g_fps_win[i] < 29.0) below++;
    }
    if (!n) return;
    double run = psp_sched_now_us() / 1e6;
    fprintf(stderr, "  frame rate          avg %.1f fps, min %.1f fps over %d 1-s windows (%d below 29)\n",
            sum / n, mn, n, below);
    {
        uint64_t sp[4];
        psp_display_flip_spacing(sp);
        fprintf(stderr, "  flip spacing        1 vblank: %llu, 2: %llu, 3: %llu, 4+: %llu\n",
                (unsigned long long)sp[0], (unsigned long long)sp[1], (unsigned long long)sp[2], (unsigned long long)sp[3]);
        uint64_t fb[6];
        psp_display_frame_busy(fb);
        fprintf(stderr, "  frame busy time     <8ms %llu, <16.7 %llu, <25 %llu, <33.3 %llu, <50 %llu, 50+ %llu\n",
                (unsigned long long)fb[0], (unsigned long long)fb[1], (unsigned long long)fb[2],
                (unsigned long long)fb[3], (unsigned long long)fb[4], (unsigned long long)fb[5]);
    }
    fprintf(stderr, "  display flips       %llu at vblank %llu\n",
            (unsigned long long)psp_display_flips(), (unsigned long long)psp_sched_vblank_count());
    fprintf(stderr, "  host time          GE lists %.1f%%, of which rasterizing %.1f%%; idle %.1f%%\n",
            100.0 * psp_ge_host_us() / 1e6 / run, 100.0 * psp_gpu_host_us() / 1e6 / run,
            100.0 * psp_sched_idle_us() / 1e6 / run);
}

static uint32_t g_watch_late_addr;
static uint64_t g_watch_late_flip;

static uint32_t g_find_value;
static uint64_t g_find_vblank;
static void find_word(void) {
    int n = 0;
    for (uint32_t off = 0; off + 4 <= PSP_LOW_RAM_SIZE && n < 64; off += 4) {
        uint32_t w;
        memcpy(&w, psp_mem.ram + off, 4);
        if (w == g_find_value) {
            fprintf(stderr, "find-word: 0x%08X at 0x%08X\n", w, PSP_RAM_BASE + off);
            n++;
        }
    }
    fprintf(stderr, "find-word: %d match(es) for 0x%08X at vblank %llu\n", n, g_find_value,
            (unsigned long long)psp_sched_vblank_count());
}

static void exe_dir(char *out, size_t cap);

static int dir_exists(const char *p) {
#ifdef _WIN32
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static void find_iso(const char *dir, const char *root, char *out, size_t cap) {
#ifdef _WIN32
    char parent[700];
    snprintf(parent, sizeof parent, "%s/..", root);
    const char *const where[3] = { dir, root, parent };
    /* The first image that is PSP2i (NPJH-50332): other discs in the folder, such as the US
     * PSP2 one that makes the English voices, are skipped. With none, the first *.iso. */
    char first[760] = "";
    for (int i = 0; i < 3; i++) {
        char pat[760];
        snprintf(pat, sizeof pat, "%s\\*.iso", where[i]);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pat, &fd);
        if (h == INVALID_HANDLE_VALUE) continue;
        do {
            char path[760];
            snprintf(path, sizeof path, "%s\\%s", where[i], fd.cFileName);
            if (!first[0]) snprintf(first, sizeof first, "%s", path);
            if (disc_is_psp2i(path)) { FindClose(h); snprintf(out, cap, "%s", path); return; }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    if (first[0]) snprintf(out, cap, "%s", first);
#else
    char parent[700];
    snprintf(parent, sizeof parent, "%s/..", root);
    const char *const where[3] = { dir, root, parent };
    char first[760] = "";   /* as on Windows: the first PSP2i image, else the first *.iso */
    for (int i = 0; i < 3; i++) {
        DIR *d = opendir(where[i]);
        if (!d) continue;
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            const size_t l = strlen(e->d_name);
            if (l < 5 || strcasecmp(e->d_name + l - 4, ".iso") != 0) continue;
            char path[760];
            snprintf(path, sizeof path, "%s/%s", where[i], e->d_name);
            if (!first[0]) snprintf(first, sizeof first, "%s", path);
            if (disc_is_psp2i(path)) { closedir(d); snprintf(out, cap, "%s", path); return; }
        }
        closedir(d);
    }
    if (first[0]) snprintf(out, cap, "%s", first);
#endif
}

static void take_dump(uint64_t vb) {
    char dir[600], path[700];
    exe_dir(dir, sizeof dir);
    snprintf(path, sizeof path, "%s/dumps", dir);
    host_mkdir(path);
    snprintf(path, sizeof path, "%s/dumps/frame_%06llu.ppm", dir, (unsigned long long)vb);
    psp_display_capture(path);
    fprintf(stderr, "dump: F12 at vblank %llu (game frame %llu) -> %s\n", (unsigned long long)vb, (unsigned long long)psp_display_flips(), path);
    if (g_renderer == REN_GL) {
        snprintf(path, sizeof path, "%s/dumps/shown_%06llu", dir, (unsigned long long)vb);
        gl_platform_shot(path, 4);
    }
    snprintf(path, sizeof path, "%s/dumps/draws_%06llu.txt", dir, (unsigned long long)vb);
    psp_gpu_dump_next_frame(path);
}

static volatile long g_prof_on = 0;   /* (Windows: LONG, the same type) */
static uint64_t g_prof_from, g_prof_to;

static int g_ip_want;
static int g_ip_step;
static uint64_t g_shown;

static int interp_possible(void) {
#ifdef _WIN32
    return g_renderer == REN_GL && !psp_ge_threaded() && !g_headless;
#else
    return 0;
#endif
}

static int game_fps_of(int menu_fps) {
    if (menu_fps == FPS_120_EXPERIMENTAL) menu_fps = 120;
    if (menu_fps == FPS_60_EXPERIMENTAL) menu_fps = 60;
    if ((menu_fps == 60 || menu_fps == 120) && g_interp && interp_possible()) return menu_fps / 2;
    return menu_fps;
}

static int ip_want_of(int menu_fps) { return g_interp && menu_fps >= 60 ? 1 : 0; }

static void fps_choose(int menu_fps) {
    g_ip_want = ip_want_of(menu_fps);
    framerate_set(game_fps_of(menu_fps));
}

static void movie_closed(void) {
    fprintf(stderr, "movie: player closed; frame rate settings re-applied\n");
    framerate_reapply();
}

static uint64_t g_ip_t0;
static uint64_t g_ip_period = 33333;
static int      g_ip_shown_pic;
static uint64_t g_ip_last_show;
static uint64_t g_ipp_gap[6];
static uint64_t g_ipp_flip[3];
static uint64_t g_ipp_skip, g_ipp_cut, g_ipp_max_gap;

static void ip_note_show(void) {
    const uint64_t now = psp_wall_us();
    if (g_ip_last_show) {
        const uint64_t d = now - g_ip_last_show;
        g_ipp_gap[d < 4000 ? 0 : d < 7000 ? 1 : d < 10000 ? 2 : d < 13000 ? 3 : d < 20000 ? 4 : 5]++;
        if (d > g_ipp_max_gap) g_ipp_max_gap = d;
    }
    g_ip_last_show = now;
}

static int ip_pick(int new_frame) {
    const int n = gl_ge_interp();
    if (!n) return -1;
    const uint64_t now = psp_wall_us();
    if (new_frame) {
        if (g_ip_t0) {
            const uint64_t d = now - g_ip_t0;
            g_ipp_flip[d < 30000 ? 0 : d < 37000 ? 1 : 2]++;
            if (d > 20000 && d < 70000) g_ip_period = (g_ip_period * 7 + d) / 8;
        }
        if (g_ip_step) g_ipp_cut++;
        g_ip_t0 = now;
        g_ip_shown_pic = 0;
        g_ip_step = 1;
    }
    if (!g_ip_step) return -1;
    const uint64_t slot = g_ip_period / (uint64_t)(n + 1);
    int k = (int)((now - g_ip_t0 + slot / 2) / slot) + 1;
    if (k <= g_ip_shown_pic) k = g_ip_shown_pic + 1;
    if (k > n + 1) k = n + 1;
    if (k > g_ip_shown_pic + 1) g_ipp_skip += (uint64_t)(k - g_ip_shown_pic - 1);
    g_ip_shown_pic = k;
    g_ip_step = k > n ? 0 : k + 1;
    return k > n ? 0 : k;
}

static void on_half_vblank(void) {
#ifdef _WIN32
    if (g_headless || !g_have_frame) return;
    const int pic = ip_pick(0);
    if (pic < 0) return;
    gl_ge_show_twin(pic);
    window_show();
    gl_ge_show_twin(0);
    g_shown++;
    ip_note_show();
#endif
}

static void interp_update(uint64_t vb) {
#ifdef _WIN32
    const int can = interp_possible();
    const int want = can ? g_ip_want : 0;
    static int said_cannot;
    if (want != gl_ge_interp() && g_renderer == REN_GL) {
        gl_ge_set_interp(want);
        psp_sched_set_half_vblank_hook(want && g_menu.fps >= 120 ? on_half_vblank : NULL);
        g_ip_step = 0;
        g_ip_t0 = 0;
        if (want) fprintf(stderr, "interp: on: the game runs at %d; each frame is shown twice, first blended halfway from the frame before\n",
                          g_menu.fps / 2);
        else fprintf(stderr, "interp: off\n");
    }
    if (g_ip_want && !can && !said_cannot) {
        said_cannot = 1;
        fprintf(stderr, "interp: interpolation needs the OpenGL renderer with ge_thread=off; the game runs at the frame rate chosen\n");
    }
    if (!g_ip_want) said_cannot = 0;
    if (want && vb % 1800 == 0) {
        char s[512];
        gl_ge_interp_stats(s, sizeof s);
        fprintf(stderr, "interp: %s\n", s);
    }
    if (want && vb % 600 == 0) {
        fprintf(stderr, "interp pacing: gaps between pictures <4 ms %llu, 4-7 %llu, 7-10 %llu, 10-13 %llu, 13-20 %llu, >=20 %llu (longest %.1f ms); "
                        "game frames <30 ms %llu, 30-37 %llu, >=37 %llu (avg %.1f ms); pictures skipped as late %llu, frames cut short %llu\n",
                (unsigned long long)g_ipp_gap[0], (unsigned long long)g_ipp_gap[1], (unsigned long long)g_ipp_gap[2],
                (unsigned long long)g_ipp_gap[3], (unsigned long long)g_ipp_gap[4], (unsigned long long)g_ipp_gap[5],
                (double)g_ipp_max_gap / 1000.0, (unsigned long long)g_ipp_flip[0], (unsigned long long)g_ipp_flip[1],
                (unsigned long long)g_ipp_flip[2], (double)g_ip_period / 1000.0, (unsigned long long)g_ipp_skip, (unsigned long long)g_ipp_cut);
        memset(g_ipp_gap, 0, sizeof g_ipp_gap); memset(g_ipp_flip, 0, sizeof g_ipp_flip);
        g_ipp_skip = g_ipp_cut = g_ipp_max_gap = 0;
    }
#else
    (void)vb;
#endif
}

/* RetroAchievements: its rules expect the original game, so they rest while a plugin is on or the
 * server's rates are not the game's own. */
static void achievements_step(uint64_t vb) {
    int plugin = 0;
    for (int i = 0; i < plugins_count() && !plugin; i++) plugin = plugins_enabled(i);
    ach_pause(plugin ? ACH_PAUSE_PLUGINS : online_rates_changed() ? ACH_PAUSE_RATES : ACH_PAUSE_NONE);
    ach_vblank();
    if (!g_menu.open) return;
    if (g_menu.page == MENU_PAGE_RA_LIST && vb % 60 == 0) ach_list_refresh();   /* the progress of counted ones */
    ach_to_menu(&g_menu);
}

static void on_vblank(void) {
    uint64_t vb = psp_sched_vblank_count();
    online_vblank();   /* online-core: matching and NP callbacks, the room relay */
    interp_update(vb);
    g_prof_on = g_prof_keyed ? g_prof_keyon : vb >= g_prof_from && (!g_prof_to || vb < g_prof_to);
    {
        static long long at = -2;
        if (at == -2) { const char *e = getenv("PSP2I_DRAW_DUMP_AT"); at = e ? atoll(e) : -1; }
        if (at >= 0 && vb == (uint64_t)at) g_dump_key = 1;
        /* PSP2I_DRAW_DUMP_AT_FLIP: the same at a game frame (a replayed route lines up by game
         * frames on every system; vblanks differ with the loading times) */
        static long long at_flip = -2;
        static uint64_t flip_seen;
        if (at_flip == -2) { const char *e = getenv("PSP2I_DRAW_DUMP_AT_FLIP"); at_flip = e ? atoll(e) : -1; }
        if (at_flip >= 0 && psp_display_flips() >= (uint64_t)at_flip && flip_seen < (uint64_t)at_flip) g_dump_key = 1;
        flip_seen = psp_display_flips();
#ifndef PSP2I_PROD
        /* PSP2I_SNAPSHOT_TRIGGER_FILE (test builds): the snapshot key without a key press, when
         * that file appears (checked twice a second; it is deleted) */
        static const char *snap_trig = (const char *)1;
        if (snap_trig == (const char *)1) snap_trig = getenv("PSP2I_SNAPSHOT_TRIGGER_FILE");
        if (snap_trig && vb % 30 == 15) {
            FILE *tf = fopen(snap_trig, "rb");
            if (tf) { fclose(tf); remove(snap_trig); snapshot_press("trigger file"); }
        }
#endif
        /* PSP2I_DUMP_TRIGGER_FILE: the F12 dump without a key press -- when that file appears
         * (checked twice a second), the dump starts and the file is deleted. */
        static const char *trig = (const char *)1;
        if (trig == (const char *)1) trig = getenv("PSP2I_DUMP_TRIGGER_FILE");
        if (trig && vb % 30 == 0) {
            FILE *tf = fopen(trig, "rb");
            if (tf) { fclose(tf); remove(trig); g_dump_key = 1; fprintf(stderr, "dump: trigger file %s\n", trig); }
        }
    }
    if (g_dump_key) { g_dump_key = 0; take_dump(vb); }
#ifndef PSP2I_PROD
    gametrace_vblank();
    fadelog_vblank();
#endif
    {
        static long long at = -2;
        if (at == -2) { const char *e = getenv("PSP2I_EXTRACT_AT"); at = e ? atoll(e) : -1; }
        if (at >= 0 && vb == (uint64_t)at) {
            char dir[600], note[32];
            exe_dir(dir, sizeof dir);
            modelx_extract(dir, note, sizeof note);
        }
    }
#ifndef PSP2I_PROD
    rateaudit_vblank();
#endif
    draw_dist_apply();
    hide_hud_apply();
    modelx_vblank();
    plugins_vblank();
    if (g_find_vblank && vb == g_find_vblank) find_word();
    if (g_watch_late_addr && psp_display_flips() >= g_watch_late_flip) {
        psp_mem_watch_write(g_watch_late_addr);
        g_watch_late_addr = 0;
    }
    apply_script(vb);
    poll_controllers();
    if (!g_headless) achievements_step(vb);
    menu_step();
    update_camera_stick(vb);
    fps_meter_sample(&g_fpsm, psp_sched_now_us(), psp_display_flips());
    fps_meter_sample(&g_shownm, psp_sched_now_us(), g_shown);
    sample_fps(vb);

    int have_frame = 0;
    {
        uint32_t addr, stride, fmt;
        psp_display_get(&addr, &stride, &fmt);
#if defined(_WIN32) || defined(__linux__)
        const int p = addr ? gpu_present(addr, stride, (int)fmt, g_frame, SCREEN_W, SCREEN_H) : 0;
        if (p == 1) have_frame = 1;
        if (p == 1 && getenv("PSP2I_PRESENT_VERIFY")) {

            static uint32_t keep[SCREEN_W * SCREEN_H];
            static uint64_t frames, bad_frames, bad_px;
            memcpy(keep, g_frame, sizeof keep);
            grab_frame();
            uint64_t bad = 0;
            for (int i = 0; i < SCREEN_W * SCREEN_H; i++) bad += keep[i] != g_frame[i];
            frames++; if (bad) { bad_frames++; bad_px += bad; }
            if (frames % 600 == 0 || (bad && bad_frames <= 5))
                fprintf(stderr, "present-verify: %llu frames, %llu differ (%llu pixels)\n",
                        (unsigned long long)frames, (unsigned long long)bad_frames, (unsigned long long)bad_px);
        }
        else if (p == 0 && !g_headless) {

            static uint64_t grabbed_flip = (uint64_t)-1;
            const uint64_t fl = psp_display_flips();
            if (fl != grabbed_flip || (vb & 3) == 0) { grabbed_flip = fl; have_frame = grab_frame(); }
        }
#endif
    }
#ifndef _WIN32
    if (!g_headless && g_gl_window) {   /* Linux: the SDL window */
        if (have_frame) g_have_frame = 1;
        if (g_have_frame) {
            ui_window();
            compose();
            if (gl_window_show_sdl() == 0) g_shown++;
        }
#ifndef PSP2I_PROD
        if ((vb % 30) == 0) {
            char title[160];
            const char *lab = getenv("PSP2I_WINDOW_LABEL");   /* test runs: which window to drive */
            snprintf(title, sizeof title, WIN_SDL_TITLE " (recompiled)%s%s - vblank %llu, GE cmds %llu", lab && *lab ? " - " : "",
                     lab && *lab ? lab : "", (unsigned long long)vb, (unsigned long long)psp_ge_command_count());
            win_sdl_title(title);
        }
#endif
        win_sdl_on_mouse(menu_mouse, sdl_button);
        if (touch_wanted()) {
            static int first = 1;
            if (first) g_touch_on = 1;           /* until a controller or key is used */
            first = 0;
            win_sdl_on_touch(sdl_finger);
            sdl_call c = { .typing = menu_editing(&g_menu) || g_jp.open || (kb_open() && !own_window_open()) };
            psp_sched_on_host_stack(call_typing, &c);
        }
        sdl_call c = { 0 };
        psp_sched_on_host_stack(call_pump, &c);
        if (c.quit && !g_close_at) {   /* the close button: as Windows' WM_CLOSE */
            g_close_at = psp_sched_now_us() ? psp_sched_now_us() : 1;
            audio_set_master(0.0f);
            gamelog_note("exit: the window was closed");
            psp_request_exit();
        }
    }
#endif
#ifdef _WIN32
    if (!g_headless) {
        if (have_frame) g_have_frame = 1;
        if (g_have_frame) {

            static uint32_t shown[SCREEN_W * SCREEN_H];
            static int shown_ok;
            static unsigned shown_ui;
            ui_window();
            compose();
            const unsigned ui_now = ui_layer_serial();
            if (!shown_ok || ui_now != shown_ui || have_frame || g_ip_step || memcmp(shown, g_rgba, sizeof shown)) {
                const int pic = g_renderer == REN_GL ? ip_pick(have_frame) : -1;
                if (pic > 0) gl_ge_show_twin(pic);
                if (window_show() != 0) gdi_paint();
                if (pic > 0) gl_ge_show_twin(0);
                g_shown++;
                if (pic >= 0) ip_note_show();
                memcpy(shown, g_rgba, sizeof shown);
                shown_ok = 1;
                shown_ui = ui_now;
            }
        }
#ifndef PSP2I_PROD
        if ((vb % 30) == 0) {
            wchar_t title[160];
            swprintf(title, 160, WINDOW_TITLE L"%ls - vblank %llu, GE cmds %llu",
                     player_suffix(), (unsigned long long)vb, (unsigned long long)psp_ge_command_count());
            SetWindowTextW(g_wnd, title);
        }
#endif
        window_pump();
    }
#endif
    for (int i = 0; i < g_noverlay_shot; i++) {
        const uint64_t at = g_shot_by_flip ? psp_display_flips() : vb;
        if (!g_overlay_shot[i] || g_overlay_shot[i] != at || !grab_frame()) continue;
        g_overlay_shot[i] = 0;
        compose_shot();
        char path[700];
        snprintf(path, sizeof path, "%s/overlay_%06llu.ppm", g_capture_dir, (unsigned long long)at);
        FILE *f = fopen(path, "wb");
        if (f) {
            fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
            for (int k = 0; k < SCREEN_W * SCREEN_H; k++) {
                const uint8_t rgb[3] = { (uint8_t)(g_rgba[k] >> 16), (uint8_t)(g_rgba[k] >> 8), (uint8_t)g_rgba[k] };
                fwrite(rgb, 1, 3, f);
            }
            fclose(f);
            fprintf(stderr, "overlay-shot: vblank %llu -> %s\n", (unsigned long long)vb, path);
        }
    }
    if (g_capture_every && vb % g_capture_every == 0) {
        char path[700];
        snprintf(path, sizeof path, "%s/frame_%06llu.ppm", g_capture_dir, (unsigned long long)vb);
        psp_display_capture(path);

        static const char *fbenv = (const char *)1;
        if (fbenv == (const char *)1) fbenv = getenv("PSP2I_CAPTURE_FB");
        if (fbenv) {
            const uint32_t a = (uint32_t)strtoul(fbenv, NULL, 0);
            const psp_gpu_backend *be = psp_gpu_get_backend();
            if (be) be->sync_vram(a, 272u * 512u * 4u);
            snprintf(path, sizeof path, "%s/fb_%06llu.ppm", g_capture_dir, (unsigned long long)vb);
            FILE *f = fopen(path, "wb");
            if (f) {
                fprintf(f, "P6\n480 272\n255\n");
                for (uint32_t y = 0; y < 272; y++)
                    for (uint32_t x = 0; x < 480; x++) {
                        uint32_t p = psp_read32(a + (y * 512u + x) * 4u);
                        uint8_t rgb[3] = { (uint8_t)p, (uint8_t)(p >> 8), (uint8_t)(p >> 16) };
                        fwrite(rgb, 1, 3, f);
                    }
                fclose(f);
            }
        }
    }
    if (g_seconds > 0 && psp_sched_now_us() >= (uint64_t)(g_seconds * 1e6)) psp_request_exit();
}

#ifdef _WIN32
static void prof_report(void);
#endif
static void report(void) {
    fprintf(stderr, "\n==== psp2i report ====\n");
    fprintf(stderr, "  run time            %.2f s\n", psp_sched_now_us() / 1e6);
    report_fps();
    camera_report(stderr);
    if (g_npc_lifted) fprintf(stderr, "graphics: show distance raised %llu time(s)\n", g_npc_lifted);
    savelist_report();
    effect_limit_report();
#ifndef PSP2I_PROD
    lifetime_finish();
#endif
#ifdef _WIN32
    d3d11_report(stderr);
    {
        uint64_t shown = 0, dropped = 0;
        present_stats(&shown, &dropped);
        if (shown || dropped)
            fprintf(stderr, "window: %llu pictures shown, %llu dropped (the one before was not taken yet)\n",
                    (unsigned long long)shown, (unsigned long long)dropped);
    }
#endif
    gl_ge_report(stderr);
    psp_ge_thread_report(stderr);
#ifdef _WIN32
    prof_report();
#endif
    fprintf(stderr, "  vblanks             %llu\n", (unsigned long long)psp_sched_vblank_count());
    fprintf(stderr, "  framebuffer         0x%08X\n", psp_display_framebuffer());
    fprintf(stderr, "  GE commands         %llu\n", (unsigned long long)psp_ge_command_count());
    fprintf(stderr, "  GE vertices         %llu\n", (unsigned long long)psp_ge_vertex_count());
    fprintf(stderr, "  GE pixels written   %llu\n", (unsigned long long)psp_ge_pixels());
    fprintf(stderr, "  bytes read (sceIo)  %llu\n", (unsigned long long)psp_io_bytes_read());
    fprintf(stderr, "  audio buffers       %llu\n", (unsigned long long)psp_audio_blocks());
    fprintf(stderr, "  bad memory accesses %llu\n", (unsigned long long)psp_mem_bad_access);
    fprintf(stderr, "  VFPU traps          %llu\n", (unsigned long long)psp_vfpu_trap_count());
    fprintf(stderr, "  untranslated sites  %d\n", g_unimpl_n);
    for (int i = 0; i < g_unimpl_n && i < 40; i++)
        fprintf(stderr, "    0x%08X %-10s x%llu\n", g_unimpl[i].addr, g_unimpl[i].what,
                (unsigned long long)g_unimpl[i].hits);
    oracle_report(stderr);
    psp_hle_dump_calls(stderr, 30);
    psp_ge_dump_stats(stderr);
    psp_hle_dump_unimplemented(stderr);
    psp_sched_dump(stderr);
}

#ifdef _WIN32
#define PROF_SLOTS (1 << 16)
static struct { DWORD64 ip; uint32_t n; } g_prof[PROF_SLOTS];
static volatile LONG g_prof_run;
static uint64_t g_prof_total;
static HANDLE g_prof_target;

#define PROF_DEPTH 96
typedef struct { DWORD64 ip; uint32_t n; } prof_slot;
static prof_slot g_prof_incl[PROF_SLOTS], g_prof_wait[PROF_SLOTS];

static struct { DWORD64 leaf, caller, caller2; uint32_t n; } g_prof_pair[PROF_SLOTS];

static void prof_pair(DWORD64 leaf, DWORD64 caller, DWORD64 caller2) {
    uint32_t h = (uint32_t)(((leaf >> 2) ^ (caller * 31) ^ (caller2 * 131)) * 2654435761u) & (PROF_SLOTS - 1);
    for (int k = 0; k < 64; k++, h = (h + 1) & (PROF_SLOTS - 1)) {
        if (g_prof_pair[h].leaf == leaf && g_prof_pair[h].caller == caller && g_prof_pair[h].caller2 == caller2) { g_prof_pair[h].n++; return; }
        if (!g_prof_pair[h].leaf) {
            g_prof_pair[h].leaf = leaf; g_prof_pair[h].caller = caller; g_prof_pair[h].caller2 = caller2;
            g_prof_pair[h].n = 1; return;
        }
    }
}
static DWORD64 g_exe_lo, g_exe_hi;

static void prof_count(DWORD64 ip, prof_slot *t) {
    uint32_t h = (uint32_t)((ip >> 2) * 2654435761u) & (PROF_SLOTS - 1);
    for (int k = 0; k < 64; k++, h = (h + 1) & (PROF_SLOTS - 1)) {
        if (t[h].ip == ip) { t[h].n++; return; }
        if (!t[h].ip) { t[h].ip = ip; t[h].n = 1; return; }
    }
}

static void prof_stack(CONTEXT *c) {
    DWORD64 seen[PROF_DEPTH];
    int nseen = 0, outside = c->Rip < g_exe_lo || c->Rip >= g_exe_hi;
    const DWORD64 leaf = c->Rip;
    DWORD64 caller1 = 0;
    for (int d = 0; d < PROF_DEPTH && c->Rip; d++) {
        const DWORD64 ip = c->Rip;
        if (ip >= g_exe_lo && ip < g_exe_hi) {
            if (outside) { prof_count(ip, g_prof_wait); outside = 0; }
            int dup = 0;
            for (int k = 0; k < nseen && !dup; k++) dup = seen[k] == ip;
            if (!dup) { seen[nseen++] = ip; prof_count(ip, g_prof_incl); }
        }
        DWORD64 base = 0;
        PRUNTIME_FUNCTION fe = RtlLookupFunctionEntry(ip, &base, NULL);
        if (!fe) {
            c->Rip = *(DWORD64 *)c->Rsp;
            c->Rsp += 8;
        } else {
            void *hd = NULL;
            DWORD64 est = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, ip, fe, c, &hd, &est, NULL);
        }
        if (d == 0 && c->Rip != ip) caller1 = c->Rip;
        if (d == 1 && caller1) prof_pair(leaf, caller1, c->Rip != ip ? c->Rip : 0);
        if (c->Rip == ip) break;
    }
}

static DWORD WINAPI prof_thread(LPVOID unused) {
    (void)unused;
    timeBeginPeriod(1);
    while (g_prof_run) {
        Sleep(1);
        if (!g_prof_on) continue;
        if (SuspendThread(g_prof_target) == (DWORD)-1) continue;
        CONTEXT ctx;
        memset(&ctx, 0, sizeof ctx);
        ctx.ContextFlags = CONTEXT_FULL;
        if (GetThreadContext(g_prof_target, &ctx)) {
            DWORD64 ip = ctx.Rip;
            uint32_t h = (uint32_t)((ip >> 2) * 2654435761u) & (PROF_SLOTS - 1);
            for (int k = 0; k < 64; k++, h = (h + 1) & (PROF_SLOTS - 1)) {
                if (g_prof[h].ip == ip) { g_prof[h].n++; break; }
                if (!g_prof[h].ip) { g_prof[h].ip = ip; g_prof[h].n = 1; break; }
            }
            g_prof_total++;
            prof_stack(&ctx);
        }
        ResumeThread(g_prof_target);
    }
    timeEndPeriod(1);
    return 0;
}

static void prof_start(void) {
    {
        const uint8_t *b = (const uint8_t *)GetModuleHandleA(NULL);
        const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
        g_exe_lo = (DWORD64)(uintptr_t)b;
        g_exe_hi = g_exe_lo + nt->OptionalHeader.SizeOfImage;
    }
    DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &g_prof_target,
                    THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
    g_prof_run = 1;
    CreateThread(NULL, 0, prof_thread, NULL, 0, NULL);
}

typedef struct { char name[160]; uint32_t n; } prof_row;
static int prof_cmp(const void *a, const void *b) {
    return (int)((const prof_row *)b)->n - (int)((const prof_row *)a)->n;
}

static void prof_report(void) {
    if (!g_prof_run) return;
    g_prof_run = 0;
    Sleep(5);
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(proc, NULL, TRUE);
    static prof_row fn[8192], ln[8192];
    int nfn = 0, nln = 0;
    for (int i = 0; i < PROF_SLOTS; i++) {
        if (!g_prof[i].ip) continue;
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 d = 0;
        char name[160] = "?", line[160] = "?";
        if (SymFromAddr(proc, g_prof[i].ip, &d, si)) snprintf(name, sizeof name, "%s", si->Name);
        IMAGEHLP_LINE64 L;
        DWORD dl = 0;
        memset(&L, 0, sizeof L);
        L.SizeOfStruct = sizeof L;
        if (SymGetLineFromAddr64(proc, g_prof[i].ip, &dl, &L)) {
            const char *f = strrchr(L.FileName, '\\');
            snprintf(line, sizeof line, "%s:%lu (%s)", f ? f + 1 : L.FileName, (unsigned long)L.LineNumber, name);
        } else snprintf(line, sizeof line, "%s", name);
        int k;
        for (k = 0; k < nfn && strcmp(fn[k].name, name); k++) {}
        if (k == nfn && nfn < 8192) { snprintf(fn[nfn].name, sizeof fn[nfn].name, "%s", name); fn[nfn++].n = 0; }
        if (k < 8192) fn[k].n += g_prof[i].n;
        for (k = 0; k < nln && strcmp(ln[k].name, line); k++) {}
        if (k == nln && nln < 8192) { snprintf(ln[nln].name, sizeof ln[nln].name, "%s", line); ln[nln++].n = 0; }
        if (k < 8192) ln[k].n += g_prof[i].n;
    }
    qsort(fn, (size_t)nfn, sizeof fn[0], prof_cmp);
    qsort(ln, (size_t)nln, sizeof ln[0], prof_cmp);
    fprintf(stderr, "  profile: %llu samples\n  top functions:\n", (unsigned long long)g_prof_total);
    const char *topenv = getenv("PSP2I_PROF_TOP");
    const int top = topenv && atoi(topenv) > 0 ? atoi(topenv) : 25;
    for (int i = 0; i < nfn && i < top; i++)
        fprintf(stderr, "    %5.1f%%  %s\n", 100.0 * fn[i].n / (double)g_prof_total, fn[i].name);
    fprintf(stderr, "  top lines:\n");
    for (int i = 0; i < nln && i < 40; i++)
        fprintf(stderr, "    %5.1f%%  %s\n", 100.0 * ln[i].n / (double)g_prof_total, ln[i].name);

    for (int pass = 0; pass < 2; pass++) {
        const prof_slot *t = pass ? g_prof_wait : g_prof_incl;
        nfn = 0;
        for (int i = 0; i < PROF_SLOTS; i++) {
            if (!t[i].ip) continue;
            char buf[sizeof(SYMBOL_INFO) + 256];
            SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
            si->SizeOfStruct = sizeof(SYMBOL_INFO);
            si->MaxNameLen = 255;
            DWORD64 d = 0;
            char name[160] = "?";
            if (SymFromAddr(proc, t[i].ip, &d, si)) snprintf(name, sizeof name, "%s", si->Name);
            int k;
            for (k = 0; k < nfn && strcmp(fn[k].name, name); k++) {}
            if (k == nfn && nfn < 8192) { snprintf(fn[nfn].name, sizeof fn[nfn].name, "%s", name); fn[nfn++].n = 0; }
            if (k < 8192) fn[k].n += t[i].n;
        }
        qsort(fn, (size_t)nfn, sizeof fn[0], prof_cmp);
        fprintf(stderr, pass ? "  outside the exe (waits, driver, CRT), by nearest caller in the exe:\n"
                             : "  inclusive (function and everything it calls):\n");
        for (int i = 0; i < nfn && i < (pass ? 25 : 3 * top); i++)
            fprintf(stderr, "    %5.1f%%  %s\n", 100.0 * fn[i].n / (double)g_prof_total, fn[i].name);
    }

    nfn = 0;
    for (int i = 0; i < PROF_SLOTS; i++) {
        if (!g_prof_pair[i].leaf) continue;
        char names[3][160] = { "?", "?", "?" };
        for (int w = 0; w < 3; w++) {
            char buf[sizeof(SYMBOL_INFO) + 256];
            SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
            si->SizeOfStruct = sizeof(SYMBOL_INFO);
            si->MaxNameLen = 255;
            DWORD64 d = 0;
            const DWORD64 a = w == 0 ? g_prof_pair[i].leaf : w == 1 ? g_prof_pair[i].caller : g_prof_pair[i].caller2;
            if (a && SymFromAddr(proc, a, &d, si)) snprintf(names[w], 160, "%s", si->Name);
        }
        char name[160];
        snprintf(name, sizeof name, "%.48s <- %.48s <- %.48s", names[0], names[1], names[2]);
        int k;
        for (k = 0; k < nfn && strcmp(fn[k].name, name); k++) {}
        if (k == nfn && nfn < 8192) { snprintf(fn[nfn].name, sizeof fn[nfn].name, "%s", name); fn[nfn++].n = 0; }
        if (k < 8192) fn[k].n += g_prof_pair[i].n;
    }
    qsort(fn, (size_t)nfn, sizeof fn[0], prof_cmp);
    fprintf(stderr, "  leaf <- caller:\n");
    for (int i = 0; i < nfn && i < 40; i++)
        fprintf(stderr, "    %5.1f%%  %s\n", 100.0 * fn[i].n / (double)g_prof_total, fn[i].name);
}
#endif

#ifdef _WIN32

static volatile LONG     g_sym_ready;
static CRITICAL_SECTION  g_sym_lock;

static DWORD WINAPI sym_preload(LPVOID arg) {
    (void)arg;
    EnterCriticalSection(&g_sym_lock);
    HANDLE proc = GetCurrentProcess();
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitialize(proc, NULL, TRUE);
    char buf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
    si->SizeOfStruct = sizeof(SYMBOL_INFO);
    si->MaxNameLen = 255;
    DWORD64 d = 0;
    SymFromAddr(proc, (DWORD64)(uintptr_t)&sym_preload, &d, si);
    LeaveCriticalSection(&g_sym_lock);
    InterlockedExchange(&g_sym_ready, 1);
    return 0;
}

static void sym_start(void) {
    InitializeCriticalSection(&g_sym_lock);
    HANDLE t = CreateThread(NULL, 0, sym_preload, NULL, 0, NULL);
    if (t) CloseHandle(t);
}

#define SYM_CACHE 8192
static struct { uintptr_t pc; uint32_t fn; uint8_t kind, used; } g_sym_cache[SYM_CACHE];

static int sym_kind(HANDLE proc, uintptr_t pc, uint32_t *fn) {
    uint32_t h = (uint32_t)((pc >> 2) * 2654435761u) & (SYM_CACHE - 1);
    for (int probe = 0; probe < 16; probe++, h = (h + 1) & (SYM_CACHE - 1)) {
        if (!g_sym_cache[h].used) break;
        if (g_sym_cache[h].pc == pc) { *fn = g_sym_cache[h].fn; return g_sym_cache[h].kind; }
    }
    char buf[sizeof(SYMBOL_INFO) + 256];
    SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
    si->SizeOfStruct = sizeof(SYMBOL_INFO);
    si->MaxNameLen = 255;
    DWORD64 d = 0;
    int kind = 0;
    unsigned a = 0;
    if (SymFromAddr(proc, (DWORD64)pc, &d, si)) {
        if (!strcmp(si->Name, "thread_body")) kind = 2;
        else if (sscanf(si->Name, "psp_body_%8X", &a) == 1 || sscanf(si->Name, "psp_func_%8X", &a) == 1) kind = 1;
    }
    for (int probe = 0; probe < 16; probe++, h = (h + 1) & (SYM_CACHE - 1))
        if (!g_sym_cache[h].used) {
            g_sym_cache[h].pc = pc; g_sym_cache[h].fn = a; g_sym_cache[h].kind = (uint8_t)kind; g_sym_cache[h].used = 1;
            break;
        }
    *fn = a;
    return kind;
}

int game_stack(char *out, size_t cap, int max_frames) {
    out[0] = '\0';
    if (!InterlockedCompareExchange(&g_sym_ready, 0, 0)) return 0;
    HANDLE proc = GetCurrentProcess();
    void *frames[48];
    const USHORT n = CaptureStackBackTrace(1, 48, frames, NULL);
    size_t used = 0;
    int k = 0;
    uint32_t last = 0, seen[48];
    EnterCriticalSection(&g_sym_lock);
    for (USHORT i = 0; i < n && k < max_frames; i++) {
        uint32_t a;
        const int kind = sym_kind(proc, (uintptr_t)frames[i], &a);
        if (kind == 2) break;
        if (kind == 1 && a != last) {

            int dup = 0;
            for (int j = 0; j < k && !dup; j++) dup = seen[j] == a;
            last = a;
            if (dup) continue;
            if (k < 48) seen[k] = a;
            used += (size_t)snprintf(out + used, used < cap ? cap - used : 0, "%s%08X", k ? " < " : "", a);
            k++;
        }
    }
    LeaveCriticalSection(&g_sym_lock);
    return k;
}

static void stack_names(void *const *frames, USHORT n, char *line, size_t cap) {
    HANDLE proc = GetCurrentProcess();
    size_t len = 0;
    line[0] = '\0';
    if (!InterlockedCompareExchange(&g_sym_ready, 0, 0)) { snprintf(line, cap, " (symbols still loading)"); return; }
    EnterCriticalSection(&g_sym_lock);
    for (USHORT i = 0; i < n; i++) {
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 d = 0;
        if (SymFromAddr(proc, (DWORD64)(uintptr_t)frames[i], &d, si)) {
            if (!strncmp(si->Name, "psp_", 4) && strncmp(si->Name, "psp_write", 9) && strncmp(si->Name, "psp_read", 8) &&
                len + strlen(si->Name) + 2 < cap)
                len += (size_t)snprintf(line + len, cap - len, " %s", si->Name);
            if (!strcmp(si->Name, "thread_body")) break;
        }
    }
    LeaveCriticalSection(&g_sym_lock);
}

static void read_watch_hit(uint32_t watched, uint32_t addr) {
    static struct { uint64_t key; uint32_t hits; } seen[64];
    static int nseen, busy;
    if (busy) return;
    void *frames[16];
    const USHORT n = CaptureStackBackTrace(1, 16, frames, NULL);
    uint64_t key = watched;
    for (USHORT i = 0; i < n; i++) key = key * 1000003u ^ (uint64_t)(uintptr_t)frames[i];
    int k = 0;
    while (k < nseen && seen[k].key != key) k++;
    if (k < nseen) {
        if (++seen[k].hits % 600 == 0)
            gamelog_note("[rwatch] 0x%08X: stack #%d read %u times", watched, k, seen[k].hits);
        return;
    }
    if (nseen == 64) return;
    seen[k].key = key; seen[k].hits = 1; nseen++;
    busy = 1;
    char line[900];
    stack_names(frames, n, line, sizeof line);
    gamelog_note("[rwatch] 0x%08X read (at 0x%08X, value %u) at vblank %llu, stack #%d:%s", watched, addr,
                 psp_read32(watched), (unsigned long long)psp_sched_vblank_count(), k, line);
    busy = 0;
}

static void bad_access_hit(uint32_t addr, int write, int width) {
    static struct { uint64_t key; uint32_t hits; } seen[48];
    static int nseen;
    void *frames[16];
    const USHORT n = CaptureStackBackTrace(1, 16, frames, NULL);
    uint64_t key = (uint64_t)write;
    for (USHORT i = 0; i < n; i++) key = key * 1000003u ^ (uint64_t)(uintptr_t)frames[i];
    int k = 0;
    while (k < nseen && seen[k].key != key) k++;
    if (k < nseen) {
        if (++seen[k].hits % 1000 == 0) gamelog_note("[bad] stack #%d: %u accesses", k, seen[k].hits);
        return;
    }
    if (nseen == 48) return;
    seen[k].key = key; seen[k].hits = 1; nseen++;
    char line[900];
    stack_names(frames, n, line, sizeof line);
    gamelog_note("[bad] %s%d at 0x%08X at vblank %llu, stack #%d:%s", write ? "write" : "read", width * 8, addr,
                 (unsigned long long)psp_sched_vblank_count(), k, line);
}

static uint32_t g_tv_value;
static uint64_t g_tv_from;
static void value_trace(uint32_t addr, uint32_t width, uint32_t value) {
    static uint32_t last_at;
    if (width != 4 && last_at && addr >= last_at && addr < last_at + 4) {
        static int n;
        if (n++ < 40) {
            void *frames[62];
            const USHORT k = CaptureStackBackTrace(1, 62, frames, NULL);
            char line[900];
            stack_names(frames, k, line, sizeof line);
            fprintf(stderr, "value-trace:   then %u-byte 0x%X to 0x%08X at vblank %llu; stack:%s\n", width, value, addr,
                    (unsigned long long)psp_sched_vblank_count(), line);
        }
        last_at = 0;
        return;
    }
    if (width != 4 || (value & 0xFFFFFFu) != g_tv_value || psp_sched_vblank_count() < g_tv_from) return;
    last_at = addr;
    static uint64_t keys[32];
    static int nkeys;
    void *frames[62];
    const USHORT n = CaptureStackBackTrace(1, 62, frames, NULL);
    uint64_t key = 0;
    for (USHORT i = 0; i < n; i++) key = key * 1000003u ^ (uint64_t)(uintptr_t)frames[i];
    for (int k = 0; k < nkeys; k++) if (keys[k] == key) return;
    if (nkeys == 32) return;
    keys[nkeys++] = key;
    char line[900];
    stack_names(frames, n, line, sizeof line);
    fprintf(stderr, "value-trace: 0x%08X to 0x%08X at vblank %llu; stack:%s\n", value, addr,
            (unsigned long long)psp_sched_vblank_count(), line);
}
static void value_trace_init(void) {
    const char *v = getenv("PSP2I_TRACE_VALUE"), *f = getenv("PSP2I_TRACE_FROM");
    if (!v) return;
    g_tv_value = (uint32_t)strtoul(v, NULL, 0) & 0xFFFFFFu;
    g_tv_from = f ? strtoull(f, NULL, 0) : 0;
    psp_mem_trace_writes(value_trace);
}

static void watch_backtrace(uint32_t addr, uint32_t value) {
    void *frames[24];
    const USHORT n = CaptureStackBackTrace(1, 24, frames, NULL);
    char line[900];
    stack_names(frames, n, line, sizeof line);
    fprintf(stderr, "    stack:%s\n", line);
    gamelog_note("[watch] write 0x%08X to 0x%08X at vblank %llu; stack:%s", value, addr,
                 (unsigned long long)psp_sched_vblank_count(), line);
}

#else
/* Linux: no symbolised stacks in the game log yet (Windows: dbghelp). */
int game_stack(char *out, size_t cap, int max_frames) { (void)max_frames; if (out && cap) out[0] = '\0'; return 0; }
#endif

#ifdef _WIN32
#include <dbghelp.h>

static char g_crash_path[700];
static DWORD g_crash_tid;

static void crash_walk_stack(HANDLE proc, CONTEXT ctx) {
    HANDLE th = OpenThread(THREAD_ALL_ACCESS, FALSE, g_crash_tid);
    STACKFRAME64 sf;
    memset(&sf, 0, sizeof sf);
    sf.AddrPC.Offset = ctx.Rip;    sf.AddrPC.Mode = AddrModeFlat;
    sf.AddrFrame.Offset = ctx.Rsp; sf.AddrFrame.Mode = AddrModeFlat;
    sf.AddrStack.Offset = ctx.Rsp; sf.AddrStack.Mode = AddrModeFlat;
    fprintf(stderr, "  call stack (innermost first):\n");
    for (int i = 0; i < 60; i++) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, proc, th ? th : GetCurrentThread(), &sf, &ctx, NULL,
                         SymFunctionTableAccess64, SymGetModuleBase64, NULL) || !sf.AddrPC.Offset)
            break;
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 disp = 0;
        const unsigned long long rva = sf.AddrPC.Offset - (DWORD64)(uintptr_t)GetModuleHandleA(NULL);
        if (SymFromAddr(proc, sf.AddrPC.Offset, &disp, si))
            fprintf(stderr, "    #%-2d %s+0x%llx  (exe+0x%llx)\n", i, si->Name, (unsigned long long)disp, rva);
        else
            fprintf(stderr, "    #%-2d exe+0x%llx\n", i, rva);
    }
    if (th) CloseHandle(th);
}

/* A file next to crash_log.txt. */
static void crash_sibling(char *out, size_t cap, const char *name) {
    snprintf(out, cap, "%s", g_crash_path);
    char *s = strrchr(out, '/');
    snprintf(s ? s + 1 : out, cap - (size_t)(s ? s + 1 - out : 0), "%s", name);
}

static void crash_report(EXCEPTION_POINTERS *ep) {

    if (g_crash_path[0]) {
        crash_memory_rotate(g_crash_path, 1024 * 1024);
        fprintf(stderr, "\n==== host exception: report written to %s ====\n", g_crash_path);
        if (freopen(g_crash_path, "a", stderr)) {
            time_t now = time(NULL);
            fprintf(stderr, "\n==== crash %.24s, InfinityPlus1 " PLUS1_VERSION "\n", ctime(&now));
        }
    }
    const EXCEPTION_RECORD *er = ep->ExceptionRecord;
    fprintf(stderr, "\n==== host exception 0x%08lX at %p ====\n",
            (unsigned long)er->ExceptionCode, er->ExceptionAddress);
    if (er->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && er->NumberParameters >= 2)
        fprintf(stderr, "  %s of %p\n", er->ExceptionInformation[0] ? "write" : "read",
                (void *)er->ExceptionInformation[1]);
    HANDLE proc = GetCurrentProcess();
    const uintptr_t base = (uintptr_t)GetModuleHandleA(NULL);
    fprintf(stderr, "  exe base %p, fault at exe+0x%llx\n", (void *)base,
            (unsigned long long)((uintptr_t)er->ExceptionAddress - base));

    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    SymInitialize(proc, NULL, TRUE);
    {
        char buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO *si = (SYMBOL_INFO *)buf;
        si->SizeOfStruct = sizeof(SYMBOL_INFO);
        si->MaxNameLen = 255;
        DWORD64 disp = 0;
        if (SymFromAddr(proc, (DWORD64)(uintptr_t)er->ExceptionAddress, &disp, si))
            fprintf(stderr, "  in %s+0x%llx\n", si->Name, (unsigned long long)disp);
        crash_walk_stack(proc, *ep->ContextRecord);
    }
    fprintf(stderr, "  last recompiled function entered: 0x%08X\n", psp_trace_last());
    uint32_t r[32];
    crash_memory_regs(r);
    for (int i = 0; i < 32; i += 4)
        fprintf(stderr, "  %-4s 0x%08X  %-4s 0x%08X  %-4s 0x%08X  %-4s 0x%08X\n",
                psp_reg_names[i], r[i], psp_reg_names[i + 1], r[i + 1],
                psp_reg_names[i + 2], r[i + 2], psp_reg_names[i + 3], r[i + 3]);
    psp_sched_dump(stderr);
    crash_memory_text(stderr);
    fflush(stderr);
    if (g_crash_path[0]) {
        char path[720];
        const char *why;
        crash_sibling(path, sizeof path, "crash_memory.bin");
        if (crash_memory_save(path, &why) == 0) fprintf(stderr, "  the game's memory: written to %s\n", path);
        else fprintf(stderr, "  the game's memory: not kept: %s\n", why);
        fflush(stderr);
    }
}

static void crash_minidump(EXCEPTION_POINTERS *ep) {
    if (!g_crash_path[0]) return;
    char path[720];
    crash_sibling(path, sizeof path, "crash_dump.dmp");
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    MINIDUMP_EXCEPTION_INFORMATION mei;
    mei.ThreadId = g_crash_tid;
    mei.ExceptionPointers = ep;
    mei.ClientPointers = FALSE;
    MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), f,
                      (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
                      &mei, NULL, NULL);
    CloseHandle(f);
    if (crash_memory_clean_file(path) < 0) remove(path);   /* no save keys in it */
}

static DWORD WINAPI crash_report_thread(LPVOID p) { crash_report((EXCEPTION_POINTERS *)p); return 0; }

static LONG WINAPI on_crash(EXCEPTION_POINTERS *ep) {
    static int once;
    if (once++) return EXCEPTION_CONTINUE_SEARCH;
    stickykeys_restore();   /* the user's Sticky Keys shortcut back first */
    g_crash_tid = GetCurrentThreadId();
    crash_minidump(ep);
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_STACK_OVERFLOW) {

        HANDLE t = CreateThread(NULL, 1u << 20, crash_report_thread, ep, 0, NULL);
        if (t) { WaitForSingleObject(t, 60000); CloseHandle(t); }
    } else {
        crash_report(ep);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI on_vectored(EXCEPTION_POINTERS *ep) {
    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code == 0xC0000374u || code == 0xC0000409u) on_crash(ep);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void crash_from_here(DWORD code, const char *what) {
    CONTEXT ctx;
    RtlCaptureContext(&ctx);
    EXCEPTION_RECORD er;
    memset(&er, 0, sizeof er);
    er.ExceptionCode = code;
    er.ExceptionAddress = (void *)(uintptr_t)ctx.Rip;
    EXCEPTION_POINTERS ep = { &er, &ctx };
    fprintf(stderr, "psp2i: %s\n", what);
    on_crash(&ep);
}

static void on_invalid_parameter(const wchar_t *expr, const wchar_t *fn, const wchar_t *file, unsigned line, uintptr_t r) {
    (void)expr; (void)fn; (void)file; (void)line; (void)r;
    crash_from_here(0xC0000417u, "the C runtime was given an invalid parameter");
}

static void on_abort_signal(int sig) {
    (void)sig;
    crash_from_here(0xC0000409u, "abort()");
}

static void crash_handlers_install(void) {
    SetUnhandledExceptionFilter(on_crash);
    atexit(stickykeys_restore);
    AddVectoredExceptionHandler(1, on_vectored);
    _set_invalid_parameter_handler(on_invalid_parameter);
    signal(SIGABRT, on_abort_signal);
}
#endif

static int g_reboot;

static void loadexec_host(const char *path, uint32_t argsize, uint32_t argp) {
    (void)argp;
    gamelog_note("game: sceKernelLoadExec(%s, %u argument bytes)", path, argsize);
#ifdef _WIN32
    if (g_headless || !g_wnd) return;
    const size_t n = strlen(path);
    if (n >= 11 && !_stricmp(path + n - 11, "browser.prx")) {
        audio_set_master(0.0f);
        PostMessageA(g_wnd, WM_APP_MOUSECAP, 0, 0);
        g_mousecap_asked = 0;
        web_overlay_show(g_wnd, g_website_url);
        if (psp_exit_requested()) return;
    }
    g_reboot = 1;
#endif
}

#ifdef _WIN32
#include <io.h>

#define TEE_RING (1u << 20)
static HANDLE g_tee_console, g_tee_wake;
static FILE  *g_tee_file;
static char   g_tee_ring[TEE_RING];
static size_t g_tee_head, g_tee_tail, g_tee_lost;
static CRITICAL_SECTION g_tee_cs;
static DWORD WINAPI tee_console_thread(LPVOID arg) {
    (void)arg;
    static char buf[16384];
    for (;;) {
        WaitForSingleObject(g_tee_wake, INFINITE);
        for (;;) {
            size_t n = 0, lost;
            EnterCriticalSection(&g_tee_cs);
            while (g_tee_tail != g_tee_head && n < sizeof buf) buf[n++] = g_tee_ring[g_tee_tail++ % TEE_RING];
            lost = g_tee_lost;
            g_tee_lost = 0;
            LeaveCriticalSection(&g_tee_cs);
            DWORD w;
            if (lost) {
                char note[80];
                const int k = snprintf(note, sizeof note, "\n[console fell behind: %zu bytes not shown; all in the log file]\n", lost);
                WriteFile(g_tee_console, note, (DWORD)k, &w, NULL);
            }
            if (!n) break;
            WriteFile(g_tee_console, buf, (DWORD)n, &w, NULL);
        }
    }
}
static DWORD WINAPI tee_thread(LPVOID arg) {
    HANDLE rd = (HANDLE)arg;
    char buf[4096];
    DWORD n;
    while (ReadFile(rd, buf, sizeof buf, &n, NULL) && n) {
        fwrite(buf, 1, n, g_tee_file);
        fflush(g_tee_file);
        if (!g_tee_console) continue;
        EnterCriticalSection(&g_tee_cs);
        if (g_tee_head - g_tee_tail + n > TEE_RING) g_tee_lost += n;
        else for (DWORD i = 0; i < n; i++) g_tee_ring[g_tee_head++ % TEE_RING] = buf[i];
        LeaveCriticalSection(&g_tee_cs);
        SetEvent(g_tee_wake);
    }
    return 0;
}
static void restart_self(void) {
    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH)) return;
    char pid[16];
    snprintf(pid, sizeof pid, "%lu", (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableA("PSP2I_RESTART_PID", pid);
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessW(exe, GetCommandLineW(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

/* The downloaded setup on this folder: it waits for this program to end, updates, and starts the game again. */
static wchar_t g_setup_cmd[2400];
static int setup_prepare(const char *setup) {
    wchar_t exe[MAX_PATH], path[1100];
    if (!GetModuleFileNameW(NULL, exe, MAX_PATH) || !MultiByteToWideChar(CP_ACP, 0, setup, -1, path, 1100)) return 0;
    wchar_t *s = wcsrchr(exe, L'\\');
    if (!s) return 0;
    *s = 0;
    for (s = path; *s; s++) if (*s == L'/') *s = L'\\';
    swprintf(g_setup_cmd, 2400, L"\"%ls\" /update /dir \"%ls\" /wait %lu", path, exe, (unsigned long)GetCurrentProcessId());
    return 1;
}
static void setup_start(void) {
    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof si);
    si.cb = sizeof si;
    if (CreateProcessW(NULL, g_setup_cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    } else gamelog_note("[update] the setup did not start (error %lu)", GetLastError());
}

static void wait_for_restarted_parent(void) {
    char v[16];
    const DWORD n = GetEnvironmentVariableA("PSP2I_RESTART_PID", v, sizeof v);
    if (!n || n >= sizeof v) return;
    SetEnvironmentVariableA("PSP2I_RESTART_PID", NULL);
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)strtoul(v, NULL, 10));
    if (!h) return;
    WaitForSingleObject(h, 15000);
    CloseHandle(h);
}

static void stderr_to_log(const char *dir, const char *name) {
    char path[700];
    log_path(path, sizeof path, dir, name);
    g_tee_file = log_open_rotated(path);
    if (!g_tee_file) return;
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, NULL, 1u << 20)) return;

    if (_fileno(stderr) < 0 || !GetConsoleWindow()) freopen("NUL", "w", stderr);
    if (_fileno(stdout) < 0 || !GetConsoleWindow()) freopen("NUL", "w", stdout);
    fflush(stderr);
    const int old = _dup(_fileno(stderr));
    g_tee_console = old >= 0 && GetConsoleWindow() ? (HANDLE)_get_osfhandle(old) : NULL;
    if (g_tee_console == INVALID_HANDLE_VALUE) g_tee_console = NULL;
    const int fd = _open_osfhandle((intptr_t)wr, 0);
    if (fd < 0 || _dup2(fd, _fileno(stderr)) != 0) return;
    setvbuf(stderr, NULL, _IONBF, 0);
    if (g_tee_console) {
        fflush(stdout);
        if (_dup2(fd, _fileno(stdout)) == 0) setvbuf(stdout, NULL, _IONBF, 0);
        InitializeCriticalSection(&g_tee_cs);
        g_tee_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
        HANDLE c = g_tee_wake ? CreateThread(NULL, 0, tee_console_thread, NULL, 0, NULL) : NULL;
        if (c) CloseHandle(c); else g_tee_console = NULL;
    }
    HANDLE t = CreateThread(NULL, 0, tee_thread, rd, 0, NULL);
    if (t) CloseHandle(t);
}
#endif

static void exe_dir(char *out, size_t cap) {
#ifdef _WIN32
    GetModuleFileNameA(NULL, out, (DWORD)cap);
    char *s = strrchr(out, '\\');
    if (s) *s = '\0';
#elif defined(__ANDROID__)
    snprintf(out, cap, "%s", android_dir());
#else
    /* the program's own folder (the .desktop entry and Steam may start it from anywhere) */
    char p[1024];
    const ssize_t n = readlink("/proc/self/exe", p, sizeof p - 1);
    if (n <= 0) { snprintf(out, cap, "."); return; }
    p[n] = '\0';
    char *s = strrchr(p, '/');
    if (s && s != p) *s = '\0';
    snprintf(out, cap, "%s", p);
#endif
}

static int exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

#ifndef _WIN32
/* The game again, or the downloaded setup, in this very process: Steam goes on counting it as the same game. The
 * setup (linux_sh_header.sh, setup_linux.c --update) starts the game when it is done. */
static char g_setup_file[1100];
static char **g_argv;
static int setup_prepare(const char *setup) {
    snprintf(g_setup_file, sizeof g_setup_file, "%s", setup);
#ifdef __ANDROID__
    if (!android_install(setup)) { notice_post("Android did not take the update. See the log.", 8000); return 0; }
#endif
    return 1;
}
static void setup_start(void) {
#ifdef __ANDROID__
    return;                                        /* setup_prepare handed it to Android */
#endif
    char dir[1100];
    exe_dir(dir, sizeof dir);
    execl("/bin/sh", "sh", g_setup_file, "--update", "--dir", dir, (char *)NULL);
    gamelog_note("[update] the setup did not start: %s", strerror(errno));
}
static void restart_self(void) {
#ifdef __ANDROID__
    android_restart();
    return;
#endif
    execv("/proc/self/exe", g_argv);
    gamelog_note("exit: the game did not start again: %s", strerror(errno));
}
#endif

static const char BOOT_PATH[] = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";

static int boot_guest(const char *eboot, const char *iso, const char *root, const char *ms_dir,
                      module_info *mi, uint32_t *argp) {
    if (!psp_mem.ram) {
        if (psp_mem_init() != 0) { fprintf(stderr, "psp2i: psp_mem_init failed\n"); return 1; }
    } else {
        memset(psp_mem.ram, 0, PSP_LOW_RAM_SIZE);
        if (extram_top() > PSP_GE_RAM_TOP) memset(psp_mem.ram + PSP_LOW_RAM_SIZE, 0, extram_top() - PSP_GE_RAM_TOP);
        memset(psp_mem.vram, 0, PSP_VRAM_SIZE);
        memset(psp_mem.scratch, 0, PSP_SCRATCH_SIZE);
    }
    psp_cpu_reset();
    if (eboot[0]) {
        if (load_elf(eboot, mi) != 0) return 1;
    } else {
        uint32_t len = 0;
        uint8_t *b = psp_io_disc_file("PSP_GAME/SYSDIR/EBOOT.BIN", &len);
        if (!b) { fprintf(stderr, "psp2i: %s has no PSP_GAME/SYSDIR/EBOOT.BIN\n", iso); return 1; }
        if (load_elf_buf(b, len, "the disc image's EBOOT.BIN", mi) != 0) return 1;
    }
    text_fix_apply();   /* texts the fan translation left in Japanese: our English (text_fix.c) */
    printf("module '%s': entry 0x%08X, gp 0x%08X, image 0x%08X..0x%08X\n",
           mi->name, mi->entry, mi->gp, mi->load_lo, mi->load_hi);

    psp_hle_init();
    online_register();   /* online-core: Internet Multi Mode through a PSP2i server */
    psp_io_set_root(root);
    {
        const char *e = getenv("PSP2I_VFPU_NOINLINE");
        if (e && *e == '1') { psp_vfpu_force_runtime(1); printf("vfpu: inline operations disabled (PSP2I_VFPU_NOINLINE=1)\n"); }
    }
    if (ms_dir[0]) { psp_io_set_ms_root(ms_dir); printf("ms:    %s\n", ms_dir); }
    psp_sysmem_set_heap(mi->load_hi, USER_PARTITION_TOP);
    psp_recomp_register();

    *argp = psp_sysmem_alloc(0x100, 1);
    psp_mem_write_block(*argp, BOOT_PATH, (uint32_t)sizeof BOOT_PATH);
    return 0;
}

#ifdef _WIN32
/* Draw at the screen's real resolution. Without this, at a display scaling above 100 % Windows
 * gives the game a smaller, virtual screen (1280x720 for 1920x1080 at 150 %) and stretches the
 * picture up, blurring everything, menus and text included. Per-monitor (V2, Windows 10 1703 and
 * later), else the whole-system setting of Vista and later. */
static void dpi_aware(void) {
    typedef BOOL(WINAPI * set_ctx_fn)(HANDLE);
    HMODULE u = GetModuleHandleA("user32.dll");
    set_ctx_fn set_ctx = u ? (set_ctx_fn)(void *)GetProcAddress(u, "SetProcessDpiAwarenessContext") : NULL;
    if (set_ctx && set_ctx((HANDLE)(INT_PTR)-4)) return;          /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
    SetProcessDPIAware();
}
#endif

int main(int argc, char **argv) {
#ifdef _WIN32
    dpi_aware();
#else
    g_argv = argv;
#  ifdef __ANDROID__
    android_start(argc, argv);
#  endif
#endif
    char dir[512], root[600] = "", eboot[700] = "", ms_dir[600] = "";
    char iso[700] = "";
    int extracted = 0;
    uint32_t oracle_addr = 0;
    const char *renderer = NULL;
    int res_arg = -1;
    int oracle_all = 0;
    int want_sdl = -1;
    int want_audio = -1;
    int fps = 60, fps_arg = 0;             /* 60 by default: at 30 a press shows up about twice as late */
    const char *replay_path = NULL;
    int show_fps = -1;                     /* --show-fps / --hide-fps; -1: Plus1.ini fps_counter= */
    float rs_speed = 1.0f;
    int rs_arg = 0;
    uint32_t dump_addr = 0, args_addr = 0;
    uint64_t args_flip = 0;
    const char *dump_path = NULL;
    exe_dir(dir, sizeof dir);
    {   /* local players: this copy's profile folder and player number */
        const char *p = getenv("PSP2I_PROFILE"), *lp = getenv("PSP2I_LOCAL_PLAYER");
        if (p && *p) { snprintf(g_profile, sizeof g_profile, "%s", p); host_mkdir(g_profile); }
        else snprintf(g_profile, sizeof g_profile, "%s", dir);
        g_local_player = lp ? atoi(lp) : 0;
        if (g_local_player < 1 || g_local_player > 4) g_local_player = 0;
    }
#ifdef _WIN32
    wait_for_restarted_parent();
    log_path(g_crash_path, sizeof g_crash_path, g_profile, "crash_log.txt");
#else
#  ifdef PSP2I_PROD
    linux_console_log(g_profile);
#  endif
    linux_crash_log(g_profile);
#endif
#ifdef _WIN32

    const char *log_name = "console_log.txt";

#ifdef PSP2I_PROD
    int want_console = 0;
#else
    int want_console = 1;
#endif
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--console")) want_console = 1;
        if (!strcmp(argv[i], "--no-console")) want_console = 0;
        if (!strcmp(argv[i], "--log") && i + 1 < argc && argv[i + 1][0] && !strpbrk(argv[i + 1], "\\/:"))
            log_name = argv[i + 1];
    }

    if (want_console && (AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole())) {
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
        SetConsoleTitleW(WINDOW_TITLE L" - console");
    }
#endif
#ifndef PSP2I_PROD
    const int no_args = argc == 1;
#endif
#ifdef PSP2I_PROD
    argc = 1;
#endif
#ifdef _WIN32
    stderr_to_log(g_profile, log_name);                  /* the profile's logs\ (local players) */
#endif

    for (int i = 1; i < argc; i++) {
        if      (!strcmp(argv[i], "--root") && i + 1 < argc)          snprintf(root, sizeof root, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--eboot") && i + 1 < argc)         snprintf(eboot, sizeof eboot, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--iso") && i + 1 < argc)           snprintf(iso, sizeof iso, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--extracted"))                     extracted = 1;
        else if (!strcmp(argv[i], "--ms") && i + 1 < argc)            snprintf(ms_dir, sizeof ms_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--headless"))                      g_headless = 1;
        else if (!strcmp(argv[i], "--console") || !strcmp(argv[i], "--no-console")) ;
        else if (!strcmp(argv[i], "--log") && i + 1 < argc)           i++;
        else if (!strcmp(argv[i], "--sdl"))                           want_sdl = 1;
        else if (!strcmp(argv[i], "--no-sdl"))                        want_sdl = 0;
        else if (!strcmp(argv[i], "--fps") && i + 1 < argc)           { fps = atoi(argv[++i]); fps_arg = 1; }
        else if (!strcmp(argv[i], "--replay-input") && i + 1 < argc)  replay_path = argv[++i];
        else if (!strcmp(argv[i], "--show-fps"))                      show_fps = 1;
        else if (!strcmp(argv[i], "--rs-speed") && i + 1 < argc)      { rs_speed = (float)atof(argv[++i]); rs_arg = 1; }
        else if (!strcmp(argv[i], "--rstick") && i + 1 < argc && g_nrstick < MAX_STICK) {
            unsigned x, y; unsigned long long at = 0, len = 6;
            if (sscanf(argv[++i], "%u,%u@%llu+%llu", &x, &y, &at, &len) < 3 || x > 255 || y > 255) {
                fprintf(stderr, "bad --rstick %s (want e.g. 255,128@4000+60)\n", argv[i]); return 1;
            }
            g_rstick[g_nrstick].x = (uint8_t)x; g_rstick[g_nrstick].y = (uint8_t)y;
            g_rstick[g_nrstick].at = at; g_rstick[g_nrstick].len = len;
            g_nrstick++;
        }
        else if (!strcmp(argv[i], "--hide-fps"))                      show_fps = 0;
        else if (!strcmp(argv[i], "--shot-by-flip"))                  g_shot_by_flip = 1;
        else if (!strcmp(argv[i], "--vertex-work") && i + 1 < argc)   g_vertex_arg = strcmp(argv[++i], "cpu") != 0;
        else if (!strcmp(argv[i], "--ge-thread") && i + 1 < argc)     g_ge_thread_arg = strcmp(argv[++i], "off") != 0;
        else if (!strcmp(argv[i], "--d3d11-scale") && i + 1 < argc)   g_d3d_scale_arg = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--overlay-shot") && i + 1 < argc && g_noverlay_shot < MAX_OVERLAY_SHOT)
            g_overlay_shot[g_noverlay_shot++] = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--menu-key") && i + 1 < argc) {
            const char *k = argv[++i];
            const int n = (k[0] == 'F' || k[0] == 'f') ? atoi(k + 1) : 0;
            if (n < 1 || n > 11 || n == 10) { fprintf(stderr, "bad --menu-key %s (want F1..F9 or F11)\n", k); return 1; }
            snprintf(g_menu_key_name, sizeof g_menu_key_name, "F%d", n);
#ifdef _WIN32
            g_menu_vk = (WPARAM)(VK_F1 + n - 1);
#endif
        }
        else if (!strcmp(argv[i], "--audio"))                         want_audio = 1;
        else if (!strcmp(argv[i], "--no-audio"))                      want_audio = 0;
        else if (!strcmp(argv[i], "--log-floats") && i + 3 < argc) {
            g_logf_addr = (uint32_t)strtoul(argv[i + 1], NULL, 0);
            g_logf_count = (uint32_t)strtoul(argv[i + 2], NULL, 0);
            g_logf_every = (uint32_t)strtoul(argv[i + 3], NULL, 0);
            if (g_logf_count > 16) g_logf_count = 16;
            i += 3;
        }
        else if (!strcmp(argv[i], "--stick") && i + 1 < argc) {
            if (add_stick(argv[++i]) != 0) { fprintf(stderr, "bad --stick %s (want e.g. 255,128@4000+60)\n", argv[i]); return 1; }
        }
        else if (!strcmp(argv[i], "--dump-ram-at") && i + 2 < argc && g_nramdump < MAX_RAMDUMP) {
            g_ramdump[g_nramdump].at = strtoull(argv[i + 1], NULL, 0);
            snprintf(g_ramdump[g_nramdump].path, sizeof g_ramdump[g_nramdump].path, "%s", argv[i + 2]);
            g_nramdump++;
            i += 2;
        }
        else if (!strcmp(argv[i], "--find-word") && i + 2 < argc) {
            g_find_value = (uint32_t)strtoul(argv[i + 1], NULL, 0);
            g_find_vblank = strtoull(argv[i + 2], NULL, 0);
            i += 2;
        }
        else if (!strcmp(argv[i], "--watch-from-flip") && i + 2 < argc) {
            g_watch_late_addr = (uint32_t)strtoul(argv[i + 1], NULL, 0);
            g_watch_late_flip = strtoull(argv[i + 2], NULL, 0);
            i += 2;
        }
        else if (!strcmp(argv[i], "--renderer") && i + 1 < argc)      renderer = argv[++i];
        else if (!strcmp(argv[i], "--resolution") && i + 1 < argc) {
            res_arg = menu_res_parse(argv[++i]);
            if (res_arg < 0) { fprintf(stderr, "bad --resolution %s (want e.g. 1920x1080 or fullscreen)\n", argv[i]); return 1; }
        }
        else if (!strcmp(argv[i], "--press") && i + 1 < argc) {
            if (add_press(argv[++i]) != 0) { fprintf(stderr, "bad --press %s (want e.g. cross@600+6)\n", argv[i]); return 1; }
        }
        else if (!strcmp(argv[i], "--oracle-all"))                    oracle_all = 1;
#ifdef _WIN32
        else if (!strcmp(argv[i], "--profile"))                       prof_start();
        else if (!strcmp(argv[i], "--profile-from") && i + 1 < argc)  g_prof_from = strtoull(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--profile-to") && i + 1 < argc)    g_prof_to = strtoull(argv[++i], NULL, 0);
#endif
        else if (!strcmp(argv[i], "--label-ring"))                    ring_arm();
        else if (!strcmp(argv[i], "--dump-on-bad") && i + 1 < argc)   dump_on_bad_access(argv[++i]);
        else if (!strcmp(argv[i], "--dump-at") && i + 2 < argc)       { dump_addr = (uint32_t)strtoul(argv[i + 1], NULL, 0); dump_path = argv[i + 2]; i += 2; }
        else if (!strcmp(argv[i], "--args-from-flip") && i + 2 < argc) {
            args_addr = (uint32_t)strtoul(argv[i + 1], NULL, 0);
            args_flip = strtoull(argv[i + 2], NULL, 0);
            i += 2;
        }
        else if (!strcmp(argv[i], "--oracle") && i + 1 < argc)        oracle_addr = (uint32_t)strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--watch") && i + 1 < argc)         psp_mem_watch_write((uint32_t)strtoul(argv[++i], NULL, 0));
        else if (!strcmp(argv[i], "--seconds") && i + 1 < argc)       g_seconds = atof(argv[++i]);
        else if (!strcmp(argv[i], "--capture-every") && i + 1 < argc) g_capture_every = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--capture-dir") && i + 1 < argc)   snprintf(g_capture_dir, sizeof g_capture_dir, "%s", argv[++i]);
        else if (!strcmp(argv[i], "--english-voices") && i + 1 < argc) return voices_make(argv[i + 1], dir, NULL, NULL);   /* english_voices\ from the US disc */
        else { fprintf(stderr, "usage: %s [--root DIR] [--iso FILE | --extracted] [--eboot FILE] [--headless] [--seconds N] "
                               "[--capture-every N] [--capture-dir DIR]\n", argv[0]); return 2; }
    }
#ifdef __ANDROID__
    {
        const char *why;
        snprintf(root, sizeof root, "%s/GameData", dir);
        host_mkdir(root);
        snprintf(iso, sizeof iso, "%s", android_disc(&why));
        if (why) { android_say(why); return 1; }
        android_requests_init();
    }
#elif defined(PSP2I_PROD)
    if (prod_check(dir, root, sizeof root, eboot, sizeof eboot, iso, sizeof iso) != 0) return 1;
#else
    if (no_args) {

        char parent[1100];
        snprintf(parent, sizeof parent, "%s/../GameData", dir);
        snprintf(root, sizeof root, "%s/GameData", dir);
        if (dir_exists(root) || !dir_exists(parent)) {
            if (prod_check(dir, root, sizeof root, eboot, sizeof eboot, iso, sizeof iso) != 0) return 1;
        } else {
            snprintf(root, sizeof root, "%s", parent);
        }
    }
#endif
    if (!root[0]) {
        snprintf(root, sizeof root, "%s/GameData", dir);
        if (!dir_exists(root)) snprintf(root, sizeof root, "GameData");
    }
    if (!iso[0] && !extracted) find_iso(dir, root, iso, sizeof iso);
    if (extracted) iso[0] = '\0';
    if (!eboot[0]) {
        snprintf(eboot, sizeof eboot, "%s/EBOOT.BIN", dir);
        if (!exists(eboot)) {
            if (iso[0]) eboot[0] = '\0';
            else snprintf(eboot, sizeof eboot, "%s/disc/PSP_GAME/SYSDIR/EBOOT.BIN", root);
        }
    }
    if (!ms_dir[0] && getenv("PSP2I_PROFILE") && *getenv("PSP2I_PROFILE"))   /* local players: the profile's own saves */
        snprintf(ms_dir, sizeof ms_dir, "%s/ms", g_profile);
    if (g_capture_every || g_noverlay_shot) host_mkdir(g_capture_dir);
    {
        char ms[700];
        if (ms_dir[0]) {
            host_mkdir(ms_dir);
            snprintf(ms, sizeof ms, "%s/PSP", ms_dir);          host_mkdir(ms);
            snprintf(ms, sizeof ms, "%s/PSP/SAVEDATA", ms_dir); host_mkdir(ms);
        } else {
            snprintf(ms, sizeof ms, "%s/ms", root);          host_mkdir(ms);
            snprintf(ms, sizeof ms, "%s/ms/PSP", root);      host_mkdir(ms);
            snprintf(ms, sizeof ms, "%s/ms/PSP/SAVEDATA", root); host_mkdir(ms);
        }
    }

#ifdef _WIN32
    crash_handlers_install();

    timeBeginPeriod(1);

    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
    sym_start();
#ifndef PSP2I_PROD
    psp_mem_set_watch_hook(watch_backtrace);
    value_trace_init();
    { const char *rw = getenv("PSP2I_READ_WATCH"); if (rw) psp_mem_watch_read((uint32_t)strtoul(rw, NULL, 0)); }
    psp_mem_set_read_watch_hook(read_watch_hit);
    psp_mem_set_bad_hook(bad_access_hit);
#endif
    psp_set_loadexec_hook(loadexec_host);
#endif
    printf("build: %s\n", PSP2I_BUILD_NAME);
    printf("root:  %s\ndisc:  %s\neboot: %s\n", root, iso[0] ? iso : "extracted (root/disc)",
           eboot[0] ? eboot : "from the disc image");

    module_info mi;
    if (iso[0] && psp_io_open_disc_image(iso) != 0) {
        fprintf(stderr, "psp2i: %s is not a PSP disc image (.iso)\n", iso);
        return 1;
    }
    uint32_t argp = 0;
    if (boot_guest(eboot, iso, root, ms_dir, &mi, &argp) != 0) return 1;
    if (dump_addr) dump_arm(dump_addr, dump_path);
    if (args_addr) args_arm(args_addr, args_flip);
    if (oracle_addr || oracle_all) {
#ifndef PSPRECOMP_TRACE
        fprintf(stderr, "psp2i: --oracle needs a trace build (-DPSP2I_TRACE=ON); ignored\n");
#else
        if (oracle_addr) oracle_arm(oracle_addr, mi.stub_lo, mi.stub_hi);
        if (oracle_all)  oracle_arm_sweep(mi.stub_lo, mi.stub_hi);
#endif
    }

    char ini_note[400];                    /* ini_rename.h: psp2i_display.ini -> Plus1.ini (logged again once the log is open) */
    ini_rename_old(g_profile, "psp2i_display.ini", "Plus1.ini", ini_note, sizeof ini_note);
    if (ini_note[0]) fprintf(stderr, "%s\n", ini_note);
    snprintf(g_display_ini, sizeof g_display_ini, "%s/Plus1.ini", g_profile);
    int res = display_load();
    display_first();
    {   /* local players: the devices this run reads: PSP2I_INPUT, else the file's input= */
        g_input = g_input_saved; g_input_slot = g_input_slot_saved;
        const char *e = getenv("PSP2I_INPUT");
        int sl, m = e && *e ? input_parse(e, &sl) : -1;
        if (e && *e && m < 0) fprintf(stderr, "input: PSP2I_INPUT=%s is not all, keyboard, pad, pad1..pad4 or none\n", e);
        if (m >= 0) { g_input = m; g_input_slot = sl; }
        char k[16];
        if (g_input != IN_ALL || g_local_player || strcmp(g_profile, dir))
            fprintf(stderr, "input: %s%s; profile %s; local player %d (0: a normal copy)\n", input_key(g_input, g_input_slot, k, sizeof k),
                    m >= 0 ? " (PSP2I_INPUT)" : "", g_profile, g_local_player);
    }
    voices_init(dir, g_english_voices);                    /* english_voices\: the US release's English audio */
    if (res_arg >= 0) res = res_arg;
#ifndef _WIN32
    const int no_res = res < 0;            /* the first start: nobody has chosen a window yet */
#endif
    if (res < 0) res = RES_DEFAULT;
    if (res != RES_FULLSCREEN) g_last_windowed = res;

    g_renderer = renderer ? menu_ren_parse(renderer) : g_ren_saved;
    if (renderer && !strcmp(renderer, "software")) g_renderer = REN_SOFTWARE;
    if (g_renderer < 0) { fprintf(stderr, "psp2i: unknown renderer '%s'; using d3d11\n", renderer); g_renderer = REN_D3D11; }
#ifndef _WIN32
    if (g_renderer == REN_D3D11) g_renderer = REN_GL;   /* Linux: OpenGL (no Direct3D) */
#endif
    if (g_renderer == REN_GL) {
        g_rscale = g_rscale_saved;
        gl_ge_set_render_rows(menu_render_scale_rows(g_rscale));
        if (g_rscale != RS_NATIVE) fprintf(stderr, "gl: render scale %s (%d rows)\n", menu_render_scale_name(g_rscale), menu_render_scale_rows(g_rscale));
    }
    texscale_enable(g_tscale_saved);       /* TEXTURE SCALING: before the renderer starts (its shader) */
    if (g_renderer == REN_GL && (gl_platform_init() != 0 || gl_ge_init() != 0)) {
#ifdef _WIN32
        fprintf(stderr, "psp2i: OpenGL unavailable; falling back to Direct3D 11\n");
        g_renderer = REN_D3D11;
#else
        fprintf(stderr, "psp2i: OpenGL unavailable; falling back to the software renderer\n");
        g_renderer = REN_SOFTWARE;
#endif
    }
#ifdef _WIN32
    if (!g_headless) window_open(res);
    if (g_ge_thread_arg >= 0) g_ge_thread = g_ge_thread_arg;
    if (g_renderer == REN_GL && g_wnd) {
        g_gl_window = gl_platform_attach(g_wnd) == 0;
        if (!g_gl_window) present_init(g_wnd);
    }
    if (g_renderer == REN_GL && g_ge_thread) {
        gl_platform_release();
        if (psp_ge_thread_start(ge_thread_gl_init) != 0) { gl_platform_bind(); fprintf(stderr, "gl: no GE thread\n"); }
    }
    if (g_renderer == REN_D3D11)
        d3d11_set_render_scale(g_d3d_scale_arg > 0 ? g_d3d_scale_arg : g_d3d_scale_saved);
    if (g_renderer == REN_D3D11 && d3d11_init() != 0) {
        fprintf(stderr, "psp2i: falling back to the software renderer\n");
        g_renderer = REN_SOFTWARE;
    }
    if (g_renderer == REN_D3D11) g_d3d_scale = d3d11_render_scale();
#else   /* Linux: OpenGL in an SDL window (win_sdl.c); the renderer stays on this thread for now */
    if (!g_headless && g_renderer == REN_GL) {
        {
            int w = 0, h = 0;
            if (no_res && menu_res_size(res, &w, &h) && win_sdl_small_screen(w, h)) { res = g_res_saved = RES_FULLSCREEN; display_save(res); }
        }
        window_apply_res(res);
        g_wnd = win_sdl_window();
        g_gl_window = gl_platform_attach(g_wnd) == 0;
    }
#endif
    fprintf(stderr, "renderer: %s\n", g_renderer == REN_GL ? "OpenGL" : g_renderer == REN_D3D11 ? "Direct3D 11" : "software");
    input_sdl_set_player(g_input == IN_PAD ? g_input_slot : 0);   /* local players: one controller */
    if ((want_sdl == 1 || (want_sdl < 0 && !g_headless)) && g_input != IN_KEYBOARD && g_input != IN_NONE)
        g_sdl_on = input_sdl_init() == 0;
    audio_init(want_audio == 1 || (want_audio < 0 && !g_headless));
    audio_set_tap(plugins_audio_feed);
    atrac_at3_init(dir);
    {
        char kpath[1100], err[256];
        int krc = 0;
#ifdef _WIN32
        snprintf(kpath, sizeof kpath, "%s\\keys\\psp_keys.txt", dir);
#else
        snprintf(kpath, sizeof kpath, "%s/keys/psp_keys.txt", dir);   /* Linux: a "\" would be part of the file's name */
#endif
        if (!exists(kpath)) {
            fprintf(stderr, "savedata: no keys\\psp_keys.txt -- saves are written unencrypted\n");
        } else if ((krc = psp_chnnlsv_load_key_file(kpath, err, sizeof err)) == 1) {
            /* only comments or placeholders (a copy of keys\README.txt's example): no keys, no error */
            fprintf(stderr, "savedata: no keys in keys\\psp_keys.txt (only comments or placeholders) -- saves are written unencrypted\n");
        } else if (krc != 0) {
            fprintf(stderr, "savedata: %s -- saves are written unencrypted\n", err);
            notice_post("keys\\psp_keys.txt is wrong: saves stay unencrypted. See the log.", 15000);
        } else {
            psp_savedata_set_crypto(psp_savedata_chnnlsv());
            fprintf(stderr, "savedata: keys loaded; saves are read and written encrypted\n");
        }
    }
    video_h264_init(dir);
    if (!fps_arg && g_fps_saved) fps = g_fps_saved;
    if (show_fps < 0) show_fps = g_fps_counter_saved;   /* off unless the ini says on */
    if (replay_path) {
        const int rf = replay_load(replay_path);
        if (rf < 0) return 1;
        if (rf > 0 && !fps_arg) fps = rf;
    }
    {
        const char *rp = getenv("PSP2I_INPUT_RECORD");
        if (rp && *rp && !replay_path) rec_open(rp, fps);
    }
    menu_init(&g_menu, fps, show_fps);
    g_menu.res = res;
    g_menu.renderer = g_ren_saved;
    g_menu.renderer_now = g_renderer;
    if (g_renderer != REN_GL) g_rscale = RS_NATIVE;
    g_menu.render_scale = g_rscale_saved;
    g_menu.render_scale_now = g_rscale;
    if (g_renderer != REN_GL) menu_hide(&g_menu, MENU_RENDER_SCALE);
    g_menu.d3d_scale = g_d3d_scale_saved;
    g_menu.d3d_scale_now = g_renderer == REN_D3D11 ? g_d3d_scale : g_d3d_scale_saved;
    if (g_renderer == REN_D3D11) g_menu.hidden[MENU_D3D_SCALE] = 0;   /* GRAPHICS > D3D11 SCALE: while Direct3D 11 runs */
    g_menu.fxaa = g_fxaa_saved;
    g_menu.crop = g_crop_saved;
    g_menu.bubbles = g_bubbles;
    g_menu.hud_size = g_hud;
    g_menu.multipliers = g_multipliers;
    g_menu.timer = g_timer;
    g_menu.tex_scale = g_menu.tex_scale_now = g_tscale_saved;
    if (g_renderer == REN_D3D11 || g_renderer == REN_GL) g_menu.hidden[MENU_TEX_SCALE] = 0;   /* TEXTURE SCALING: both GPU renderers */
#ifdef _WIN32
    present_set_fxaa(g_fxaa_saved);
    present_set_crop(g_crop_saved);
    g_menu.auto_hdr = g_menu.auto_hdr_now = autohdr_get();
    if (present_active()) {                 /* GRAPHICS > FXAA, CROP TO 16:9, AUTO HDR: the window output does them (not OpenGL's) */
        g_menu.hidden[MENU_FXAA] = 0;
        g_menu.hidden[MENU_CROP] = 0;
        g_menu.hidden[MENU_AUTO_HDR] = 0;
    }
#endif
    for (int k = 0; k < VOL_N; k++) g_menu.vol[k] = g_vol_saved[k];
    g_menu.att = g_att_saved;
    g_menu.swap_oc = g_swap_oc;
    input_sdl_set_swap_circle_cross(g_swap_oc);
    g_menu.prompts = g_prompts;
    prompts_follow(g_swap_oc);
    prompts_text_init();
    audio_apply();
    {
        char fonts_dir[700], pgf_dir[700];
        snprintf(fonts_dir, sizeof fonts_dir, "%s/fonts", dir);
        snprintf(pgf_dir, sizeof pgf_dir, "%s/flash/font", root);
#ifdef _WIN32
        CreateDirectoryA(fonts_dir, NULL);
#endif
        g_menu.font_n = font_win_init(fonts_dir, pgf_dir);
        int fi = font_win_find(g_font_key);
        if (fi < 0) { fprintf(stderr, "font: \"%s\" not found; using the system font\n", g_font_key); fi = 0; }
        g_menu.font = font_win_select(fi);
        snprintf(g_menu.font_name, sizeof g_menu.font_name, "%s", font_win_name(g_menu.font));
    }
    fps_meter_init(&g_fpsm);
    fps_meter_init(&g_shownm);
    g_fps_test = fps_arg || replay_path;
    if (g_menu.fps == 120 && !g_fps_test && !(g_interp && interp_possible())) g_menu.fps = g_fps_saved = 60;   /* fps_guard; saved with the next change */
    framerate_init(game_fps_of(g_menu.fps));
    psp_mpeg_set_end_hook(movie_closed);
    g_menu.interp = g_interp;
    g_menu.fps_fixes = g_fps_fixes;
    framerate_set_fps_fixes(g_fps_fixes);
    g_ip_want = ip_want_of(g_menu.fps);
    framerate_set_log(gamelog_note);
    menu_set_rs_speed(&g_menu, !rs_arg && g_rs_saved > 0.0f ? g_rs_saved : rs_speed);
    menu_set_rs_speed_y(&g_menu, !rs_arg && g_rs_saved_y > 0.0f ? g_rs_saved_y : menu_rs_speed(&g_menu));
    g_menu.rs_on = g_rs_on;
    menu_set_deadzone_pct(&g_menu, g_deadzone_pct);
    g_menu.mouse_cam = g_mouse_cam;
    g_menu.pc_typing = g_pc_typing;
    g_menu.lockon = g_lockon;
    g_menu.pad = g_pad_binds;
    input_sdl_set_binds(&g_pad_binds);
    g_menu.psn_missions = g_psn_missions;
    g_menu.keys = g_bind;

    g_menu.test_ticks = g_test_ticks;
    g_menu.en_voices = g_english_voices;
    g_menu.en_voices_have = voices_present();
    if (g_menu.en_voices_have) g_menu.hidden[MENU_EN_VOICES] = 0;   /* AUDIO > ENGLISH VOICES: only with english_voices\ */
    if (g_plugins_menu) g_menu.hidden[MENU_PLUGINS] = g_menu.hidden[MENU_PLUGIN_SETTINGS] = 0;
    g_menu.draw_dist = g_draw_dist;
    if (g_vertex_arg >= 0) g_gpu_vertex = g_vertex_arg;
    g_menu.gpu_vertex = g_gpu_vertex;
    psp_gpu_set_gpu_transform(g_gpu_vertex);
    g_menu.test_logic = g_test_logic;
#ifdef PSP2I_PROD
    menu_hide(&g_menu, MENU_TESTS);
#ifndef _WIN32                              /* what only Windows has */
    menu_hide(&g_menu, MENU_RENDERER);
    menu_hide(&g_menu, MENU_ATTENUATION);
    menu_hide(&g_menu, MENU_INTERP);
    g_menu.touch_color = g_touch_color;
    g_menu.touch_alpha = g_touch_alpha;
    if (touch_wanted()) g_menu.hidden[MENU_TOUCH_COLOR] = g_menu.hidden[MENU_TOUCH_ALPHA] = 0;
#  ifdef __ANDROID__
    menu_hide(&g_menu, MENU_RESOLUTION);
    menu_hide(&g_menu, MENU_MOUSE_CAM);
    menu_hide(&g_menu, MENU_KEYS);
    menu_hide(&g_menu, MENU_PC_TYPING);
    menu_hide(&g_menu, MENU_VERTEX_WORK);      /* OpenGL ES 3.0 cannot do that on the GPU */
    menu_hide(&g_menu, MENU_EXTRACT_MODELS);
    menu_hide(&g_menu, MENU_LOAD_MODELS);
#  endif
#endif
    g_test_ticks = g_test_logic = 0;
#endif
    framerate_set_tests(g_test_ticks, g_test_logic);
    camera_init(menu_rs_speed(&g_menu));
    lockon_init(g_lockon, gamelog_note);
    boss_fade_init(gamelog_note);
    list_page_init(gamelog_note);
    fpview_init(gamelog_note);
    {   /* the controller's bindings and the first-person key, in the log */
        char l[400], k[24], k2[24];
        size_t n = 0;
        for (int i = 0; i < PADR_N && n < sizeof l; i++)
            n += (size_t)snprintf(l + n, sizeof l - n, " %s=%s,%s", pad_row_key(i), pad_input_key(g_pad_binds.in[i][0]), pad_input_key(g_pad_binds.in[i][1]));
        key_name(g_bind.vk[KB_FIRST_PERSON][0], k, sizeof k);
        key_name(g_bind.vk[KB_FIRST_PERSON][1], k2, sizeof k2);
        gamelog_note("controls:%s; key_first_person=%s, key2_first_person=%s", l, k[0] ? k : "none", k2[0] ? k2 : "none");
    }
    camera_set_speed_y(menu_rs_speed_y(&g_menu));

    gamelog_init(g_profile);
    if (ini_note[0]) gamelog_note("%s", ini_note);
    saves_init(g_profile);                                     /* saves.c: save messages; <game folder>\NPJH50332 copied in */
    dlc_notice_init();                                 /* dlc_notice.c: a save with DLC items, their files not installed */
    tpack_init(dir, g_texture_pack);                   /* texture_pack.c: the texture pack, if there is one */
    online_setup(g_profile, dir, g_local_player == 1, gamelog_note);   /* online-core */
    online_set_notice(notice_post_rgb);   /* server-admin: announcements, kicks, refusals on screen */
    online_set_plugins(report_plugins);   /* reported at login: the server may refuse some (its plugins setting) */
    {
        /* Multi Mode always connects the players directly (zmbkilla's link, docs/multimode-direct.md);
         * only Internet Multi Mode uses a server. */
        psp_adhoc_set_link(adhoc_link_init(g_wnd, g_adhoc_addr, g_adhoc_port, g_adhoc_name, adhoc_chosen, gamelog_note));
        psp_adhoc_set_late_member(adhoc_late_member);
        psp_adhoc_set_join_gate(adhoc_link_join_gate);
        adhoc_link_use_prompt(1);
        net_to_menu();   /* SETTINGS > NETWORK starts from these */
    }
    psp_hook_set(FN_IS_INFRA_MODE, hook_is_infra_mode);
    psp_hook_set(FN_VISIBILITY, hook_visibility);
    psp_hook_set(FN_MODEL_NEAR, hook_model_near);
    savelist_init();
    effect_limit_init(g_effect_log, gamelog_note);
    bubble_size_init(g_bubbles);
    hud_size_init(g_hud);
    hud_multipliers_set(g_multipliers);
    hud_timer_set(g_timer);
    /* PC typing into the game's keyboard, and longer chat lines: every system */
    psp_hook_set(FN_KB_INPUT, hook_kb_input);
#ifndef PSP2I_PROD
    if (getenv("PSP2I_TEST_CHAT_LINES")) g_chat_lines = atoi(getenv("PSP2I_TEST_CHAT_LINES"));
#endif
    if (!g_chat_lines && g_chat_max > CHAT_MAX_GAME) g_chat_lines = CHAT_LINES_LONG;
    if (g_chat_lines > 2) { psp_hook_set(FN_TEXT_LINES, hook_text_lines); psp_hook_set(FN_KB_POS, hook_kb_pos); framerate_set_site_extra(chat_site_f32, chat_site_u32); }
    psp_hook_set(FN_KB_FINISH, hook_kb_finish);
    psp_hook_set(FN_KB_FREE_A, hook_kb_free);
    psp_hook_set(FN_KB_FREE_B, hook_kb_free);
    modelx_init();
    {
        char xd[600];
        exe_dir(xd, sizeof xd);
        modelx_start(xd, g_load_models);
        modelx_set_gpu_clips(g_renderer != REN_SOFTWARE);
        g_menu.load_models = g_load_models;
        if (g_renderer == REN_GL) gl_ge_set_texture_source(modelx_texture, modelx_texture_gen);
    }
    functrace_init(g_profile);
#ifndef PSP2I_PROD
    rateaudit_init(dir);
    lifetime_init(g_profile);
    gametrace_init(g_profile);
    fadelog_init(g_profile);
#endif
    {
        char xd[600];
        exe_dir(xd, sizeof xd);
        plugins_set_off(g_plugins_off);
        plugins_load(xd, PSP2I_BUILD_NAME);
        g_menu.plugin_n = plugins_count();
        g_menu.plugin_label = plugins_label;
        g_menu.plugin_enabled = plugins_enabled;
        g_menu.plugin_has_settings = plugins_has_settings;
    }
    if (g_headless) menu_hide(&g_menu, MENU_RA);
    else ach_init(g_profile, iso, gamelog_note);       /* achievements.c: RetroAchievements */
#ifdef PSP2I_PROD
    if (!g_headless && g_local_player <= 1) {          /* update.c: only an install made by the setup can update itself */
        update_init(dir, PLUS1_VERSION, NULL, gamelog_note);
        if (g_update_test) update_as_old();
        update_step(&g_update);
        if (g_update.state != UP_OFF) {
            g_menu.hidden[MENU_UPDATE] = 0;
            if (g_update_check) update_check(5000);
        }
    }
#endif
    psp_sched_set_vblank_hook(on_vblank);

    int rc;
    for (;;) {
        printf("starting module_start at 0x%08X\n", mi.entry);
        fflush(stdout);
        rc = psp_sched_run(mi.entry, (uint32_t)sizeof BOOT_PATH, argp, 0x20, 0x40000, mi.gp);
#ifdef _WIN32
        if (g_close_at) g_game_stopped = 1;
#endif
        if (!g_reboot || g_close_at || g_quit_at) break;
        g_reboot = 0;
        gamelog_note("game: booting the game again (after the website)");
        if (boot_guest(eboot, iso, root, ms_dir, &mi, &argp) != 0) { rc = 1; break; }
        plugins_after_boot();
        ach_reboot();
        audio_apply();
    }

#ifdef _WIN32
    const ULONGLONG t_stop = GetTickCount64();
    if (g_close_at) gamelog_note("exit: window closed; the game stopped after %llu ms", t_stop - g_close_at);
    else if (g_quit_at) gamelog_note("exit: QUIT GAME; the game stopped after %llu ms",
                                   (unsigned long long)((psp_sched_now_us() - g_quit_at) / 1000));
#endif
    if (!g_headless) { ach_shutdown(); update_shutdown(); }
    plugins_shutdown();
    tpack_shutdown();                                  /* the texture pack's numbers into the game log */
    report();
#ifdef _WIN32
    timeEndPeriod(1);
    const ULONGLONG t_report = GetTickCount64();
#endif

    audio_shutdown();
    if (g_sdl_on) input_sdl_shutdown();
#ifdef _WIN32
    const ULONGLONG t_devices = GetTickCount64();
#endif
    psp_mem_free();
#ifdef _WIN32
    if (g_close_at || g_quit_at)
        gamelog_note("exit: report %llu ms, controllers and sound %llu ms, memory %llu ms",
                   t_report - t_stop, t_devices - t_report, GetTickCount64() - t_devices);

    fflush(NULL);
    stickykeys_restore();
    if (g_restart == 2) setup_start();
    else if (g_restart) restart_self();
    if (g_close_at || g_quit_at) TerminateProcess(GetCurrentProcess(), (UINT)rc);
#else
    fflush(NULL);
    if (g_restart == 2) setup_start();
    else if (g_restart) restart_self();
#endif
    return rc;
}
