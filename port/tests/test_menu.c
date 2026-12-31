

#include "menu.h"
#include "update.h"
#include "framerate.h"
#include <psprecomp/hle.h>
#include "camera.h"
#include "bubble_size.h"
#include "hud_size.h"
#include "lockon.h"
#include "fpview.h"
#include "snapshot.h"
#include "stickykeys.h"
#include "typing_keys.h"
#include "cursor_hide.h"
#include "oc_client.h"
#include "ini_rename.h"
#include "private_file.h"
#include "alt_enter.h"
#ifdef _WIN32
#include <direct.h>
#define mkdir_here(p) (void)_mkdir(p)
#define rmdir_here(p) (void)_rmdir(p)
#else
#define mkdir_here(p) (void)!mkdir(p, 0755)
#define rmdir_here(p) (void)!rmdir(p)
#endif

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <string.h>

static int g_fail, g_run;
#define CHECK(c) do { g_run++; if (!(c)) { g_fail++; fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const char *t_plugin_label(int i) { return i == 0 ? "first" : "another"; }
static int t_plugin_enabled(int i) { return i == 0; }

/* The plugins rows as with plugins_menu=on in Plus1.ini (menu_init hides them). */
static void show_plugins(menu_state *m) { m->hidden[MENU_PLUGINS] = m->hidden[MENU_PLUGIN_SETTINGS] = 0; }

static void test_open_close(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    CHECK(!m.open && m.fps == 30 && m.show_fps == 1);

    CHECK(menu_update(&m, MI_DOWN, 0) == 0);
    CHECK(menu_update(&m, 0, 0) == 0);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == MFX_OPENED);
    CHECK(m.open && m.sel == MENU_GRAPHICS);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == 0);
    CHECK(m.open);
    CHECK(menu_update(&m, 0, 0) == 0);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == MFX_CLOSED);
    CHECK(!m.open);

    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, 0, MI_TOGGLE) == MFX_OPENED);
    CHECK(menu_update(&m, MI_BACK, 0) == MFX_CLOSED);
    menu_update(&m, 0, 0);

    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CLOSE);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_CLOSED && !m.open);

    menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_QUIT);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.open && m.confirm == MENU_QUIT);          /* asks first */
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && !m.confirm && m.sel == MENU_QUIT);   /* no */
    menu_update(&m, 0, 0);
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);                                        /* moved on: asks again */
    CHECK(!m.confirm && m.sel == MENU_RESTART);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == (MFX_CLOSED | MFX_QUIT) && !m.open);

    menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    for (int i = 0; i < 3; i++) { menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_RESTART);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.open && m.confirm == MENU_RESTART);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == (MFX_CLOSED | MFX_QUIT | MFX_RESTART) && !m.open);

    /* L and R: the categories, round, from a page inside one too; FONT, RESTART.. are passed over */
    menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    CHECK(m.page == MENU_PAGE_GRAPHICS);
    static const int NEXT[] = { MENU_PAGE_HUD, MENU_PAGE_AUDIO, MENU_PAGE_NETWORK, MENU_PAGE_RA, MENU_PAGE_CONTROLS, MENU_PAGE_TESTS, MENU_PAGE_GRAPHICS };
    for (int i = 0; i < 7; i++) { menu_update(&m, MI_R, 0); menu_update(&m, 0, 0); CHECK(m.page == NEXT[i] && menu_page_of(m.sel) == m.page); }
    menu_update(&m, MI_L, 0); menu_update(&m, 0, 0);
    CHECK(m.page == MENU_PAGE_TESTS);
    m.page = MENU_PAGE_KEYS; m.sel = MENU_KEY_FIRST;
    menu_update(&m, MI_L, 0); menu_update(&m, 0, 0);
    CHECK(m.page == MENU_PAGE_RA);
}

static void test_values(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    show_plugins(&m);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);

    CHECK(m.sel == MENU_GRAPHICS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_GRAPHICS && m.sel == MENU_FRAME_RATE);
    menu_update(&m, 0, 0);

    for (int i = 0; i < 4; i++) {                          /* 120 is switched off: only 30 and 60 */
        CHECK(menu_update(&m, i & 1 ? MI_LEFT : MI_RIGHT, 0) == MFX_FPS_CHANGED && m.fps == (i & 1 ? 30 : 60));
        menu_update(&m, 0, 0);
    }
    {
        float x, y, w, h;
        CHECK(menu_item_rect(&m, MENU_FRAME_RATE, &x, &y, &w, &h));
        const int ty = (int)(y + h / 2), at = (int)(MENU_VALUE_X + MENU_FPS_W / 2);
        CHECK(menu_touch(&m, 480, 272, at + (int)MENU_FPS_W, ty) == MFX_FPS_CHANGED && m.fps == 60);
        CHECK(menu_touch(&m, 480, 272, at + 2 * (int)MENU_FPS_W, ty) == 0 && m.fps == 60);
        CHECK(menu_touch(&m, 480, 272, at, ty) == MFX_FPS_CHANGED && m.fps == 30);
        m.fps120 = 1;
        CHECK(menu_touch(&m, 480, 272, at + 2 * (int)MENU_FPS_W, ty) == MFX_FPS_CHANGED && m.fps == 120);
        m.fps120 = 0;                                      /* at 120 when it goes: to one that is there */
        CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FPS_CHANGED && m.fps == 30);
        menu_update(&m, 0, 0);
    }
    m.fps120 = 1;                                          /* with interpolation: all three */

    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FPS_CHANGED && m.fps == 60);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_FPS_CHANGED && m.fps == 120);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FPS_CHANGED && m.fps == 30);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FPS_CHANGED && m.fps == 120);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FPS_CHANGED && m.fps == 60);
    menu_update(&m, 0, 0);

    CHECK(menu_update(&m, MI_DOWN, 0) == 0 && m.sel == MENU_FPS_FIXES && m.fps_fixes);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FPS_FIXES && !m.fps_fixes);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_FPS_FIXES && m.fps_fixes);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_DOWN, 0) == 0 && m.sel == MENU_FPS_COUNTER);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_SHOW_FPS && m.show_fps == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_SHOW_FPS && m.show_fps == 1);
    menu_update(&m, 0, 0);

    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RESOLUTION);
    CHECK(m.res == RES_DEFAULT && m.res == RES_1920x1080);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RES_CHANGED && m.res == RES_2560x1440);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RES_CHANGED && m.res == RES_1920x1080);
    menu_update(&m, 0, 0);
    m.res = RES_FULLSCREEN;
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RES_CHANGED && m.res == RES_960x544);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RES_CHANGED && m.res == RES_FULLSCREEN);
    menu_update(&m, 0, 0);
    m.res = RES_DEFAULT;
    {
        int w = 0, h = 0;
        CHECK(menu_res_size(RES_1920x1080, &w, &h) == 1 && w == 1920 && h == 1080);
        CHECK(menu_res_size(RES_FULLSCREEN, &w, &h) == 0 && w == 0 && h == 0);
        CHECK(menu_res_parse("1920x1080") == RES_1920x1080);
        CHECK(menu_res_parse("FULLSCREEN") == RES_FULLSCREEN);
        CHECK(menu_res_parse("fullscreen\r\n") == RES_FULLSCREEN);
        CHECK(menu_res_parse("1920x1081") == -1);
        CHECK(strcmp(menu_res_name(RES_3840x2160), "3840X2160") == 0);
    }
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RENDER_SCALE && m.render_scale == RS_NATIVE);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_720P);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_1080P);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_1440P);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_4K);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && m.render_scale == RS_NATIVE);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.render_scale == RS_4K);
    menu_update(&m, 0, 0);
    for (int i = 0; i < RS_CHOICES; i++) CHECK(menu_render_scale_parse(menu_render_scale_key(i)) == i);
    CHECK(menu_render_scale_rows(RS_4K) == 2160 && menu_render_scale_rows(99) == 272 && menu_render_scale_parse("x\n") == RS_NATIVE && menu_render_scale_parse("1080p\n") == RS_1080P);
    CHECK(menu_render_scale_rows(RS_NATIVE) == 272 && menu_render_scale_rows(RS_720P) == 720 &&
          menu_render_scale_rows(RS_1080P) == 1080 && !strcmp(menu_render_scale_name(RS_720P), "720P"));
    m.render_scale = RS_NATIVE;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RENDERER && m.renderer == REN_D3D11);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDERER && m.renderer == REN_GL);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDERER && m.renderer == REN_D3D11);
    menu_update(&m, 0, 0);
    CHECK(menu_ren_parse("opengl") == REN_GL && menu_ren_parse("gl\r\n") == REN_GL && menu_ren_parse("OPENGL") == REN_GL);
    CHECK(menu_ren_parse("d3d11") == REN_D3D11 && menu_ren_parse("software") == REN_SOFTWARE && menu_ren_parse("vulkan") == -1);
    CHECK(strcmp(menu_ren_key(REN_GL), "opengl") == 0 && strcmp(menu_ren_key(REN_D3D11), "d3d11") == 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_DRAW_DIST && !m.draw_dist);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_DRAW_DIST && m.draw_dist);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_DRAW_DIST && !m.draw_dist);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_VERTEX_WORK && m.gpu_vertex);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_VERTEX && !m.gpu_vertex);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_VERTEX && m.gpu_vertex);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_INTERP && !m.interp);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_INTERP && m.interp);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_INTERP && !m.interp);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_EXTRACT_MODELS);                   /* the models at the bottom of GRAPHICS (2026-12-22) */
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_EXTRACT && m.open);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_LOAD_MODELS && !m.load_models);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_LOAD_MODELS && m.load_models);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_LOAD_MODELS && !m.load_models);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_GRAPHICS_BACK);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_FRAME_RATE);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_MAIN && m.sel == MENU_GRAPHICS);
    menu_update(&m, 0, 0);

    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);     /* HUD: a page of its own (the user, 2026-12-26) */
    CHECK(m.sel == MENU_HUD && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_HUD && m.open);
    menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_HUD_SIZE && m.hud_size == 100);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.hud_size == 100);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.hud_size == 95 && m.bubbles == 100);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.hud_size == 100);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_HIDE_HUD && !m.hide_hud);           /* shown at every start; nothing to save */
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.hide_hud && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && !m.hide_hud);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_MULTIPLIERS && m.multipliers);      /* MULTIPLIER TEXT: on unless switched off, saved */
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && !m.multipliers && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.multipliers && m.hud_size == 100 && !m.hide_hud);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TIMER && m.timer);                  /* TIMER: the same */
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && !m.timer && m.multipliers && m.open);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.timer);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_BUBBLES && m.bubbles == 100);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.bubbles == 100);         /* 100 is the largest */
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.bubbles == 90);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.bubbles == 100);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_HUD_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_HUD);
    menu_update(&m, 0, 0);

    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_AUDIO && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_AUDIO && m.sel == MENU_MASTER_VOL && m.open);
    menu_update(&m, 0, 0);
    for (int k = 0; k < VOL_N; k++) {
        if (k) { menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0); }
        CHECK(m.sel == MENU_MASTER_VOL + k && m.vol[k] == VOL_STEPS);
        CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.vol[k] == VOL_STEPS);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_LEFT, 0) == MFX_AUDIO && m.vol[k] == VOL_STEPS - 1);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_AUDIO && m.vol[k] == VOL_STEPS);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_AUDIO && m.vol[k] == 0);
        menu_update(&m, 0, 0);
        CHECK(menu_update(&m, MI_LEFT, 0) == 0 && m.vol[k] == 0);
        menu_update(&m, 0, 0);
        m.vol[k] = VOL_STEPS;
    }
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_ATTENUATION && m.att == ATT_DEFAULT && m.att == ATT_OFF);   /* off by default (2026-12-16) */
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_AUDIO && m.att == ATT_ON);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_AUDIO && m.att == ATT_OFF);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_AUDIO && m.att == ATT_ON);
    menu_update(&m, 0, 0);
    m.att = ATT_DEFAULT;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_AUDIO_BACK);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_MASTER_VOL);                       /* the page wraps */
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_AUDIO);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_AUDIO);   /* in again: Back key, then cancel */
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_MAIN && m.sel == MENU_AUDIO);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_NETWORK);                                   /* test_network has its page */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RA);                                        /* test_achievements.c has its page */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_FONT && m.font == 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.font == 0);
    menu_update(&m, 0, 0);
    m.font_n = 3;
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FONT && m.font == 1);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_FONT && m.font == 2);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_FONT && m.font == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_FONT && m.font == 2);
    menu_update(&m, 0, 0);
    m.font = 0; m.font_n = 0;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CONTROLS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_RS_ON && m.open);
    menu_update(&m, 0, 0);
    CHECK(m.rs_on && menu_update(&m, MI_RIGHT, 0) == MFX_RS_ON && !m.rs_on);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RS_ON && m.rs_on);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_SPEED);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_SPEED_Y && menu_rs_speed_y(&m) == 1.0f);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RS_SPEED && menu_rs_speed_y(&m) == 1.25f && menu_rs_speed(&m) == 1.0f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RS_SPEED && menu_rs_speed_y(&m) == 1.0f);
    menu_update(&m, 0, 0);
    menu_set_rs_speed_y(&m, 1.75f); CHECK(menu_rs_speed_y(&m) == 1.75f && menu_rs_speed(&m) == 1.0f);
    menu_set_rs_speed_y(&m, 1.0f);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_DEADZONE && m.deadzone == 0 && menu_deadzone_pct(&m) == 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && m.deadzone == 0);
    menu_update(&m, 0, 0);
    for (int i = 1; i < MENU_DZ_STEPS; i++) {
        CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_DEADZONE && menu_deadzone_pct(&m) == 5 * i);
        menu_update(&m, 0, 0);
    }
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && menu_deadzone_pct(&m) == 30);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_DEADZONE && m.deadzone == 0);
    menu_update(&m, 0, 0);
    menu_set_deadzone_pct(&m, 14); CHECK(menu_deadzone_pct(&m) == 15);
    menu_set_deadzone_pct(&m, 99); CHECK(menu_deadzone_pct(&m) == 30);
    menu_set_deadzone_pct(&m, -3); CHECK(menu_deadzone_pct(&m) == 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_MOUSE_CAM && !m.mouse_cam);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_MOUSE_CAM && m.mouse_cam);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_MOUSE_CAM && !m.mouse_cam);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_KEYS && m.sel == MENU_KEY_FIRST + KB_UP);
    menu_update(&m, 0, 0);
    {
        menu_line l[MENU_MAX_LINES];
        CHECK(menu_layout(&m, l) == 19);                       /* 17 keys (FIRST PERSON the last), DEFAULT KEYS, BACK */
    }
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && !m.key_wait && m.key_col == 1);   /* test_keys_page has the rest */
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && !m.key_wait && m.key_col == 0);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEY_FIRST + KB_DOWN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_KEY_WAIT && m.key_wait == MENU_KEY_FIRST + KB_DOWN);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEY_FIRST + KB_DOWN && m.key_wait && m.open);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && !m.key_wait && m.open && m.page == MENU_PAGE_KEYS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_KEY_WAIT);
    menu_update(&m, 0, 0);
    menu_key_done(&m);
    CHECK(!m.key_wait);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS_BACK);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS_RESET && menu_update(&m, MI_RIGHT, 0) == 0);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_KEYS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_KEYS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.page == MENU_PAGE_KEYS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_KEYS_BACK && menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_KEYS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PAD);                                       /* test_pad_page has its page */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_SWAP_OC && !m.swap_oc);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_SWAP_OC && m.swap_oc);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_SWAP_OC && !m.swap_oc);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_SWAP_OC && m.swap_oc);
    menu_update(&m, 0, 0);
    m.swap_oc = 0;
    /* BUTTON PROMPTS: Auto first, both ways round */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PROMPTS && m.prompts == PROMPTS_AUTO);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_SWAP_OC && m.prompts == PROMPTS_KEYS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_SWAP_OC && m.prompts == PROMPTS_AUTO);
    menu_update(&m, 0, 0);
    /* KEYBOARD TYPING: on by default; a CONTROLS toggle reported as MFX_MOUSE_CAM (no bit is free) */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PC_TYPING && m.pc_typing);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_MOUSE_CAM && !m.pc_typing);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_MOUSE_CAM && m.pc_typing);
    menu_update(&m, 0, 0);
    /* ENHANCED LOCK ON: off by default; a CONTROLS toggle reported as MFX_MOUSE_CAM too */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_LOCKON && !m.lockon);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_MOUSE_CAM && m.lockon);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_MOUSE_CAM && !m.lockon);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CONTROLS_BACK);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_ON);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.open && m.page == MENU_PAGE_MAIN && m.sel == MENU_CONTROLS);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && m.page == MENU_PAGE_CONTROLS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CONTROLS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_CONTROLS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TESTS);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_TESTS && m.sel == MENU_TEST_TICKS);
    menu_update(&m, 0, 0);
    CHECK(!m.test_ticks && !m.test_logic);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_TESTS && m.test_ticks);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TEST_LOGIC && menu_update(&m, MI_CONFIRM, 0) == MFX_TESTS && m.test_logic);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_TESTS_BACK);
    CHECK(menu_update(&m, MI_BACK, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_TESTS);
    menu_update(&m, 0, 0);
    m.test_ticks = m.test_logic = 0;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGINS && m.page == MENU_PAGE_MAIN);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_PLUGINS && m.sel == MENU_PLUGIN_FIRST);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGINS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_PLUGINS);
    menu_update(&m, 0, 0);
    m.plugin_n = 2; m.plugin_label = t_plugin_label; m.plugin_enabled = t_plugin_enabled;
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_PLUGINS && m.sel == MENU_PLUGIN_FIRST);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_PLUGINS && m.plugin_changed == 0);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST + 1);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_PLUGINS && m.plugin_changed == 1);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGINS_BACK);
    m.plugin_n = MENU_PLUGIN_ROWS + 5;
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST + MENU_PLUGIN_ROWS - 1 && m.plugin_first == 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST + MENU_PLUGIN_ROWS - 1 && m.plugin_first == 1);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_PLUGINS && m.plugin_changed == MENU_PLUGIN_ROWS);
    menu_update(&m, 0, 0);
    for (int i = 0; i < 5; i++) { menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0); }
    CHECK(m.plugin_first == 5 && m.sel == MENU_PLUGINS_BACK);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    for (int i = 0; i < MENU_PLUGIN_ROWS - 1; i++) { menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_PLUGIN_FIRST && m.plugin_first == 5);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_FIRST && m.plugin_first == 4);
    m.plugin_n = 2; m.plugin_first = 0;
    for (int i = 0; i < 2; i++) { menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_PLUGINS_BACK);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_PLUGINS);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_PLUGIN_SETTINGS);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RESTART);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_QUIT);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CLOSE);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_GRAPHICS);

    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    CHECK(m.open && m.sel == MENU_GRAPHICS && m.page == MENU_PAGE_MAIN && m.fps == 60 && m.show_fps == 1);

    menu_state d;
    menu_init(&d, 45, 0);
    CHECK(d.fps == 30 && d.show_fps == 0);
    menu_init(&d, 120, 0);
    CHECK(d.fps == 120);
    menu_init(&d, FPS_120_EXPERIMENTAL, 0);
    CHECK(d.fps == 120);
    menu_init(&d, FPS_60_EXPERIMENTAL, 0);
    CHECK(d.fps == 60);
}

static void test_repeat(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    int moves = 0, sel = m.sel;
    for (int i = 0; i < 20 + 6 * 3; i++) {
        menu_update(&m, MI_DOWN, 0);
        if (m.sel != sel) { moves++; sel = m.sel; }
    }
    CHECK(moves == 4);
    menu_update(&m, 0, 0);
    CHECK(m.hold == 0);

    m.rate = 2;                                            /* called twice as often: as fast as before */
    moves = 0; sel = m.sel;
    for (int i = 0; i < 2 * (20 + 6 * 3); i++) {
        menu_update(&m, MI_DOWN, 0);
        if (m.sel != sel) { moves++; sel = m.sel; }
    }
    CHECK(moves == 4);
    menu_update(&m, 0, 0);
    m.rate = 0;

    m.page = MENU_PAGE_AUDIO; m.sel = MENU_MUSIC_VOL;      /* a slider goes on while left is held */
    int n = 0;
    for (int i = 0; i < 20 + 6 * 3; i++) n += menu_update(&m, MI_LEFT, 0) == MFX_AUDIO;
    CHECK(n == 4 && m.vol[VOL_MUSIC] == VOL_STEPS - 4);
    menu_update(&m, 0, 0);
    m.sel = MENU_ATTENUATION;                              /* a switch does not flicker */
    n = 0;
    for (int i = 0; i < 60; i++) n += menu_update(&m, MI_LEFT, 0) != 0;
    CHECK(n == 1);
    menu_update(&m, 0, 0);

    m.sel = MENU_MUSIC_VOL;                                /* down, and the thumb rolls to the side: nothing changes */
    CHECK(menu_update(&m, MI_DOWN, 0) == 0 && m.sel == MENU_VOICE_VOL);
    CHECK(menu_update(&m, MI_DOWN | MI_LEFT, 0) == 0 && m.vol[VOL_VOICE] == VOL_STEPS);
    menu_update(&m, 0, 0);
}

/* The stick in a menu: menu_stick. */
static uint32_t stick_at(int *dir, int x, int y) {
    uint8_t ax = (uint8_t)x, ay = (uint8_t)y;
    menu_stick(dir, &ax, &ay);
    return menu_inputs_from_psp(0, ax, ay);
}
static void test_stick(void) {
    int d = 0;
    CHECK(stick_at(&d, 128, 128) == 0 && stick_at(&d, 128, 190) == 0);     /* a light push is none */
    CHECK(stick_at(&d, 128, 255) == MI_DOWN && stick_at(&d, 60, 230) == MI_DOWN);   /* down, a little to the left: only down */
    CHECK(stick_at(&d, 128, 200) == MI_DOWN && stick_at(&d, 128, 180) == MI_DOWN);  /* no flutter at the edge */
    CHECK(stick_at(&d, 128, 165) == 0 && stick_at(&d, 128, 180) == 0);
    CHECK(stick_at(&d, 0, 100) == MI_LEFT && stick_at(&d, 40, 30) == MI_LEFT);      /* near the diagonal: stays */
    CHECK(stick_at(&d, 100, 0) == MI_UP && stick_at(&d, 255, 128) == MI_RIGHT && stick_at(&d, 128, 128) == 0);
}

static void test_filter(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    const uint32_t CROSS = 0x4000, UP = 0x0010, CIRCLE = 0x2000;
    CHECK(menu_filter_game(&m, CROSS | UP) == (CROSS | UP));

    menu_update(&m, MI_TOGGLE, 0);
    CHECK(menu_filter_game(&m, CROSS | UP) == 0);
    CHECK(menu_filter_game(&m, CIRCLE) == 0);

    menu_update(&m, MI_BACK, 0);
    CHECK(!m.open);
    CHECK(menu_filter_game(&m, CIRCLE) == 0);
    CHECK(menu_filter_game(&m, CIRCLE | UP) == UP);
    CHECK(menu_filter_game(&m, UP) == UP);
    CHECK(menu_filter_game(&m, CIRCLE | UP) == (CIRCLE | UP));
}

static void test_buttons(void) {
    const uint32_t CIRCLE = 0x2000, CROSS = 0x4000, START = 0x0008, UP = 0x0010, DOWN = 0x0040,
                   LEFT = 0x0080, RIGHT = 0x0020, TRIANGLE = 0x1000, SQUARE = 0x8000;
    CHECK(menu_inputs_from_psp(CIRCLE, 128, 128) == MI_CONFIRM);
    CHECK(menu_inputs_from_psp(CROSS, 128, 128) == MI_BACK);
    CHECK(menu_inputs_from_psp(START, 128, 128) == MI_CONFIRM);
    CHECK(menu_inputs_from_psp(TRIANGLE | SQUARE, 128, 128) == (MI_ALT | MI_SQUARE));
    CHECK(menu_inputs_from_psp(UP | LEFT, 128, 128) == (MI_UP | MI_LEFT));
    CHECK(menu_inputs_from_psp(DOWN | RIGHT, 128, 128) == (MI_DOWN | MI_RIGHT));
    CHECK(menu_inputs_from_psp(0, 128, 0) == MI_UP);
    CHECK(menu_inputs_from_psp(0, 255, 128) == MI_RIGHT);
    CHECK(menu_inputs_from_psp(0, 150, 100) == 0);

    menu_state m;
    menu_init(&m, 30, 1);

#define STEP(psp) (menu_filter_game(&m, (psp)), menu_update(&m, menu_inputs_from_psp((psp), 128, 128) | toggle, 0))
    uint32_t toggle = MI_TOGGLE;
    CHECK(STEP(0) == MFX_OPENED);
    toggle = 0;
    CHECK(STEP(0) == 0);
    CHECK(STEP(CIRCLE) == 0 && m.page == MENU_PAGE_GRAPHICS);
    CHECK(STEP(0) == 0);
    CHECK(STEP(CIRCLE) == MFX_FPS_CHANGED && m.fps == 60);
    CHECK(STEP(CIRCLE) == 0 && m.fps == 60);
    CHECK(STEP(0) == 0);
    CHECK(STEP(DOWN) == 0 && m.sel == MENU_FPS_FIXES);
    CHECK(STEP(0) == 0);
    CHECK(STEP(DOWN) == 0 && m.sel == MENU_FPS_COUNTER);
    CHECK(STEP(0) == 0);
    CHECK(STEP(CIRCLE) == MFX_SHOW_FPS && m.show_fps == 0);
    CHECK(STEP(0) == 0);
    for (int k = MENU_RESOLUTION; k <= MENU_GRAPHICS_BACK; k++) {
        if (menu_is_hidden(&m, k)) continue;               /* shown only by a host (D3D11 SCALE) */
        CHECK(STEP(DOWN) == 0 && m.sel == k);
        CHECK(STEP(0) == 0);
    }
    CHECK(STEP(CIRCLE) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_GRAPHICS);
    CHECK(STEP(0) == 0);
    for (int k = MENU_HUD; k <= MENU_QUIT; k++) {
        if (menu_page_of(k) != MENU_PAGE_MAIN || menu_is_hidden(&m, k)) continue;   /* other pages; PLUGINS */
        CHECK(STEP(DOWN) == 0 && m.sel == k);
        CHECK(STEP(0) == 0);
    }
    CHECK(STEP(DOWN) == 0 && m.sel == MENU_CLOSE);
    CHECK(STEP(0) == 0);
    CHECK(STEP(CROSS) == MFX_CLOSED && !m.open);
    CHECK(menu_filter_game(&m, CROSS) == 0);
    CHECK(STEP(CROSS) == 0 && !m.open);
    CHECK(menu_filter_game(&m, 0) == 0);
    CHECK(menu_filter_game(&m, CROSS) == CROSS);
    CHECK(STEP(0) == 0);

    toggle = MI_TOGGLE;
    CHECK(STEP(0) == MFX_OPENED);
    toggle = 0;
    STEP(0);
    STEP(UP); STEP(0);
    CHECK(m.sel == MENU_CLOSE);
    CHECK(STEP(CIRCLE) == MFX_CLOSED);
    CHECK(menu_filter_game(&m, CIRCLE) == 0);
    CHECK(STEP(CIRCLE) == 0 && !m.open);
#undef STEP
}

static void test_rs_speed(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    CHECK(menu_rs_speed(&m) == 1.0f);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    for (int i = 0; i < 5; i++) { menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0); }
    CHECK(m.sel == MENU_CONTROLS && m.page == MENU_PAGE_MAIN);
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RS_SPEED && m.page == MENU_PAGE_CONTROLS);
    CHECK(menu_update(&m, MI_LEFT, 0) == 0 && menu_rs_speed(&m) == 1.0f);
    menu_update(&m, 0, 0);
    float want = 1.0f;
    for (int i = 0; i < 4; i++) {
        CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RS_SPEED);
        menu_update(&m, 0, 0);
        want += 0.25f;
        CHECK(menu_rs_speed(&m) == want);
    }
    CHECK(menu_rs_speed(&m) == 2.0f);
    CHECK(menu_update(&m, MI_RIGHT, 0) == 0 && menu_rs_speed(&m) == 2.0f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RS_SPEED && menu_rs_speed(&m) == 1.0f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, menu_inputs_from_psp(0x2000, 128, 128), 0) == MFX_RS_SPEED && menu_rs_speed(&m) == 1.25f);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, menu_inputs_from_psp(0x4000, 128, 128), 0) == 0 && m.page == MENU_PAGE_MAIN);
    CHECK(menu_rs_speed(&m) == 1.25f);
    menu_set_rs_speed(&m, 1.8f);  CHECK(menu_rs_speed(&m) == 1.75f);
    menu_set_rs_speed(&m, 9.0f);  CHECK(menu_rs_speed(&m) == 2.0f);
    menu_set_rs_speed(&m, 0.2f);  CHECK(menu_rs_speed(&m) == 1.0f);
}

static void test_camera_axis(void) {
    CHECK(camera_axis(128, 1.0f) == 0.0f);
    CHECK(camera_axis(120, 1.0f) == 0.0f);
    CHECK(camera_axis(135, 1.0f) == 0.0f);
    CHECK(camera_axis(136, 1.0f) == 8.0f / 128.0f);
    CHECK(camera_axis(119, 1.0f) == -9.0f / 128.0f);
    CHECK(camera_axis(255, 1.0f) == 127.0f / 128.0f);
    CHECK(camera_axis(0, 1.0f) == -1.0f);
    CHECK(camera_axis(255, 2.0f) == 2.0f * 127.0f / 128.0f);
    CHECK(camera_axis(0, 1.5f) == -1.5f);
}

static void test_meter(void) {
    fps_meter fm;
    fps_meter_init(&fm);
    CHECK(fps_meter_value(&fm) < 0);

    uint64_t t = 1000, flips = 0;
    const uint64_t VB = 16683;
    for (int i = 0; i < 20; i++) { fps_meter_sample(&fm, t, flips); t += VB; if (i & 1) flips++; }
    CHECK(fps_meter_value(&fm) < 0);
    for (int i = 20; i < 180; i++) { fps_meter_sample(&fm, t, flips); t += VB; if (i & 1) flips++; }
    double v = fps_meter_value(&fm);
    CHECK(v > 29.0 && v < 31.0);

    double seen_mid = 0;
    for (int i = 0; i < 120; i++) {
        flips++;
        fps_meter_sample(&fm, t, flips); t += VB;
        const double x = fps_meter_value(&fm);
        if (x > 31.0 && x < 59.0) seen_mid = x;
        CHECK(x < 61.0);
    }
    v = fps_meter_value(&fm);
    CHECK(v > 59.0 && v < 61.0);
    CHECK(seen_mid > 0);

    int changes = 0;
    double last = fps_meter_value(&fm);
    for (int i = 0; i < 120; i++) {
        flips += (uint64_t)(i & 1);
        fps_meter_sample(&fm, t, flips); t += VB;
        if (fps_meter_value(&fm) != last) { changes++; last = fps_meter_value(&fm); }
    }
    CHECK(changes <= 4);

    for (int i = 0; i < 120; i++) { fps_meter_sample(&fm, t, flips); t += VB; }
    CHECK(fps_meter_value(&fm) < 0.5);
}

static uint32_t g_img[480 * 272];

static int changed_outside(int x0, int y0, int x1, int y1) {
    for (int y = 0; y < 272; y++)
        for (int x = 0; x < 480; x++)
            if ((x < x0 || x >= x1 || y < y0 || y >= y1) && g_img[y * 480 + x] != 0xFF808080u) return 1;
    return 0;
}
static int changed_inside(int x0, int y0, int x1, int y1) {
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++)
            if (g_img[y * 480 + x] != 0xFF808080u) return 1;
    return 0;
}

static void test_draw(void) {
    menu_image img = { g_img, 480, 272 };
    menu_state m;
    fps_meter fm;
    menu_init(&m, 30, 1);
    fps_meter_init(&fm);

    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    menu_draw(&m, &img, 30, "F1");
    CHECK(!changed_inside(0, 0, 480, 272));

    m.open = 1;
    menu_draw(&m, &img, 30, "F1");
    CHECK(changed_inside(0, 0, 480, 272));                     /* the whole picture: dimmed behind the windows */
    {   /* as a layer: nothing solid between the windows, and the same page at any size */
        static uint32_t px[1200 * 680];
        menu_image layer = { px, 1200, 680, 1 };
        menu_draw(&m, &layer, 30, "F1");
        CHECK((px[0] >> 24) > 0x40 && (px[0] >> 24) < 0xC0);
        CHECK((px[300 * 1200 + 700] >> 24) > 0xC0);            /* inside the page's window */
    }

    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    fps_draw(&fm, &img);
    CHECK(changed_inside(0, 0, 120, 16));
    CHECK(!changed_outside(0, 0, 120, 16));

    CHECK(menu_text_width("ACTUAL 60.0 FPS") == 15 * 6);
    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    menu_text(&img, 470, 268, "WW", 0xFFFFFF);
    CHECK(!changed_outside(470, 268, 480, 272));
}

#define FN_SET  0x08B81890u
#define FN_FRAME 0x08B85AB0u
static uint32_t g_orig_saw;
static int      g_set_calls, g_frame_calls;
static uint32_t g_frame_saw_a0, g_frame_saw_sp;

static void orig_set(void) {
    g_orig_saw = psp_cpu.r[4];
    g_set_calls++;
    psp_write32(0x08EDA558u, psp_cpu.r[4]);
    psp_cpu.r[4] = 0xDEAD;
    psp_cpu.r[2] = 0xBEEF;
}
static void entry_set(void) {
    psp_hook_fn h = psp_hook_find(FN_SET);
    if (h) h(orig_set); else orig_set();
}
static void orig_frame(void) { g_frame_calls++; g_frame_saw_a0 = psp_cpu.r[4]; g_frame_saw_sp = psp_cpu.r[29]; }
static void entry_frame(void) {
    psp_hook_fn h = psp_hook_find(FN_FRAME);
    if (h) h(orig_frame); else orig_frame();
}
static void game_asks(uint32_t fps) { psp_cpu.r[4] = fps; entry_set(); }
static void game_frame(void) { psp_cpu.r[4] = 0x1234; psp_cpu.r[29] = 0x09F00000u; psp_cpu.r[2] = 7; entry_frame(); }

static uint32_t g_rep_fps, g_rep_delay, g_rep_next;
static void orig_repeat(void) {
    const uint32_t o = psp_read32(0x08EE2138u);
    g_rep_fps = psp_read32(o + 4); g_rep_delay = psp_read32(0x08EE1FC4u); g_rep_next = psp_read32(0x08EE1FC8u);
}
static void entry_repeat(void) { psp_hook_fn h = psp_hook_find(0x08D5B844u); if (h) h(orig_repeat); else orig_repeat(); }

#define PAL_OBJ 0x08F10000u
static void orig_palette(void) { const uint32_t c = psp_read32(PAL_OBJ + 364); if (c) psp_write32(PAL_OBJ + 364, c - 1); }
static void entry_palette(void) { psp_cpu.r[4] = PAL_OBJ; psp_hook_fn h = psp_hook_find(0x089E1F50u); if (h) h(orig_palette); else orig_palette(); }

static void test_framerate(void) {
    if (psp_mem_init() != 0) { CHECK(!"psp_mem_init"); return; }
    psp_register(FN_SET, entry_set);
    psp_register(FN_FRAME, entry_frame);

    framerate_init(30);
    CHECK(framerate_target() == 30 && framerate_game_fps() == 0);
    game_frame();
    CHECK(g_set_calls == 0 && g_frame_calls == 1);

    game_asks(30); CHECK(g_orig_saw == 30);
    game_asks(20); CHECK(g_orig_saw == 20);
    game_asks(30); CHECK(g_orig_saw == 30 && framerate_game_fps() == 30);

    const int before = g_set_calls;
    framerate_set(60);
    CHECK(framerate_target() == 60 && g_set_calls == before);
    game_frame();
    CHECK(g_set_calls == before + 1 && g_orig_saw == 60 && framerate_game_fps() == 60);
    CHECK(g_frame_saw_a0 == 0x1234 && g_frame_saw_sp == 0x09F00000u);
    CHECK(psp_cpu.r[2] == 7);
    game_frame();
    CHECK(g_set_calls == before + 1);

    game_asks(20); CHECK(g_orig_saw == 60);
    game_asks(15); CHECK(g_orig_saw == 15);
    game_asks(30); CHECK(g_orig_saw == 60);
    framerate_set_tests(1, 0);
    {
        int seq[4];
        for (int i = 0; i < 4; i++) { game_frame(); seq[i] = (int)psp_read32(0x08EDA560u); }
        CHECK(seq[0] + seq[1] == 2 && seq[2] + seq[3] == 2 && (seq[0] == 0 || seq[0] == 2));
    }

    game_asks(20); CHECK(g_orig_saw == 60);
    framerate_set(30);
    game_frame();
    CHECK(g_orig_saw == 20 && framerate_game_fps() == 20);

    CHECK(psp_sched_vblank_rate() == 1);
    framerate_set(120);
    CHECK(framerate_target() == 120 && psp_sched_vblank_rate() == 1);
    game_frame();
    CHECK(psp_sched_vblank_rate() == 2 && g_orig_saw == 120 && framerate_game_fps() == 120);
    game_asks(60); CHECK(g_orig_saw == 120);
    game_asks(15); CHECK(g_orig_saw == 30);
    game_asks(30); CHECK(g_orig_saw == 120);
    {
        int seq[8];
        for (int i = 0; i < 8; i++) { game_frame(); seq[i] = (int)psp_read32(0x08EDA560u); }
        int ok = 1;
        for (int i = 0; i < 8; i++) ok &= seq[i] == 0 || seq[i] == 2;
        for (int i = 0; i + 4 <= 8; i++) ok &= seq[i] + seq[i + 1] + seq[i + 2] + seq[i + 3] == 2;
        CHECK(ok);
    }
    framerate_set_tests(0, 0);
    {
        int seq[4];
        for (int i = 0; i < 4; i++) { game_frame(); seq[i] = (int)psp_read32(0x08EDA560u); }
        CHECK(seq[0] + seq[1] + seq[2] + seq[3] == 2);
    }
    {
        psp_write32(PAL_OBJ + 364, 8);
        for (int i = 0; i < 16; i++) { game_frame(); entry_palette(); }
        CHECK(psp_read32(PAL_OBJ + 364) == 4);
    }
    framerate_set(30); game_frame();
    CHECK(psp_sched_vblank_rate() == 1 && g_orig_saw == 30);
    CHECK(framerate_normalize(120) == 120 && framerate_normalize(60) == 60 && framerate_normalize(90) == 30);

    psp_write32(0x08EE2138u, 0x08F00000u);
    psp_write32(0x08F00004u, 120); psp_write32(0x08EE1FC4u, 20); psp_write32(0x08EE1FC8u, 24);
    entry_repeat();
    CHECK(g_rep_fps == 60 && g_rep_delay == 40 && g_rep_next == 48);
    CHECK(psp_read32(0x08F00004u) == 120 && psp_read32(0x08EE1FC4u) == 20 && psp_read32(0x08EE1FC8u) == 24);
    psp_write32(0x08F00004u, 60);
    entry_repeat();
    CHECK(g_rep_fps == 60 && g_rep_delay == 20 && g_rep_next == 24);

    const int n = g_set_calls;
    framerate_set(30); game_frame();
    CHECK(g_set_calls == n);

    psp_mem_free();
}

#define CAM_YAW   0x08900000u
#define CAM_PITCH 0x08900004u
static float g_game_yaw, g_game_pitch;
static uint32_t g_game_active;
static void orig_cam_input(void) { psp_write_f32(psp_cpu.r[5], g_game_yaw); psp_write_f32(psp_cpu.r[6], g_game_pitch); }
static void entry_cam_input(void) { psp_hook_fn h = psp_hook_find(0x08A16794u); if (h) h(orig_cam_input); else orig_cam_input(); }
static void orig_cam_active(void) { psp_cpu.r[31] = 0xDEAD; psp_cpu.r[2] = g_game_active; }
static void entry_cam_active(void) { psp_hook_fn h = psp_hook_find(0x08AFA530u); if (h) h(orig_cam_active); else orig_cam_active(); }
static void cam_frame(void) { psp_cpu.r[5] = CAM_YAW; psp_cpu.r[6] = CAM_PITCH; entry_cam_input(); }
static uint32_t cam_active(uint32_t ra) { psp_cpu.r[31] = ra; entry_cam_active(); return psp_cpu.r[2]; }

static void test_camera_hooks(void) {
    if (psp_mem_init() != 0) { CHECK(!"psp_mem_init"); return; }
    camera_init(1.0f);
    camera_set_stick(128, 128);
    g_game_yaw = g_game_pitch = 0.0f;
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == 0.0f && psp_read_f32(CAM_PITCH) == 0.0f);

    camera_set_stick(255, 0);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == -(127.0f / 128.0f));
    CHECK(psp_read_f32(CAM_PITCH) == -1.0f);

    g_game_yaw = 0.3f; g_game_pitch = -0.2f;
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == 0.3f && psp_read_f32(CAM_PITCH) == -0.2f);
    g_game_yaw = g_game_pitch = 0.0f;

    camera_set_speed(2.0f);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == -2.0f * 127.0f / 128.0f && psp_read_f32(CAM_PITCH) == -1.0f);
    g_game_yaw = g_game_pitch = 0.0f;
    camera_set_speed(1.0f); camera_set_speed_y(2.0f);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == -(127.0f / 128.0f) && psp_read_f32(CAM_PITCH) == -2.0f);
    camera_set_speed(2.0f);
    camera_set_speed(5.0f);  CHECK(camera_speed() == 2.0f);
    camera_set_speed(0.5f);  CHECK(camera_speed() == 1.0f);
    camera_set_speed_y(5.0f);  CHECK(camera_speed_y() == 2.0f);
    camera_set_speed_y(0.5f);  CHECK(camera_speed_y() == 1.0f);

    camera_set_stick(131, 125);
    cam_frame();
    CHECK(psp_read_f32(CAM_YAW) == 0.0f && psp_read_f32(CAM_PITCH) == 0.0f);

    g_game_active = 0;
    camera_set_stick(128, 128);
    CHECK(cam_active(0x08AF8C50u) == 0);
    camera_set_stick(200, 128);
    CHECK(cam_active(0x08AF8C50u) == 1);
    CHECK(cam_active(0x08AF9000u) == 0);
    g_game_active = 1;
    camera_set_stick(128, 128);
    CHECK(cam_active(0x08AF8C50u) == 1 && cam_active(0x08AF9000u) == 1);
    psp_mem_free();
}

/* Where to tap an item: its name (0), its value's left or first part (1), right or second part (2). */
static int tap_at(const menu_state *m, int item, int part, int *px, int *py) {
    float x, y, w, h, at;
    if (!menu_item_rect(m, item, &x, &y, &w, &h)) return 0;
    if (part) x = menu_slider(m, item, &at) ? MENU_VALUE_X + (part == 1 ? 0.0f : MENU_SLIDER_W) : part == 1 ? MENU_VALUE_X + 4.0f : MENU_COL2_X + 20.0f;
    else x += 10.0f;
    if (px) { *px = (int)x; *py = (int)(y + h / 2); }
    return 1;
}
static int tap(menu_state *m, int item, int part) {
    int x, y;
    return tap_at(m, item, part, &x, &y) ? menu_touch(m, 480, 272, x, y) : -1;
}

static void test_touch_host(void) {
    menu_state m;
    menu_init(&m, 30, 1);
    CHECK(menu_is_hidden(&m, MENU_TOUCH_COLOR) && menu_is_hidden(&m, MENU_TOUCH_ALPHA));
    menu_hide_none(&m);
    menu_hide(&m, MENU_GRAPHICS); menu_hide(&m, MENU_HUD); menu_hide(&m, MENU_NETWORK); menu_hide(&m, MENU_RA); menu_hide(&m, MENU_MUSIC_VOL);  /* MUSIC is on the AUDIO page */
    menu_hide(&m, MENU_VOICE_VOL); menu_hide(&m, MENU_MOVIE_VOL); menu_hide(&m, MENU_FONT); menu_hide(&m, MENU_EN_VOICES);
    CHECK(menu_update(&m, MI_TOGGLE, 0) == MFX_OPENED && m.sel == MENU_AUDIO);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CLOSE);

    CHECK(tap(&m, MENU_AUDIO, 0) == 0 && m.page == MENU_PAGE_AUDIO && m.sel == MENU_MASTER_VOL);
    CHECK(tap(&m, MENU_SFX_VOL, 1) == MFX_AUDIO && m.sel == MENU_SFX_VOL && m.vol[VOL_SFX] == VOL_STEPS - 1);   /* left of a slider's knob */
    CHECK(tap(&m, MENU_SFX_VOL, 2) == MFX_AUDIO && m.vol[VOL_SFX] == VOL_STEPS);
    CHECK(tap(&m, MENU_SFX_VOL, 0) == 0 && m.vol[VOL_SFX] == VOL_STEPS);                                        /* its name: only picked */
    CHECK(tap(&m, MENU_AUDIO_BACK, 0) == 0 && m.page == MENU_PAGE_MAIN && m.sel == MENU_AUDIO);
    CHECK(tap(&m, MENU_CONTROLS, 0) == 0 && m.page == MENU_PAGE_CONTROLS);

    menu_hide_none(&m);
    CHECK(tap(&m, MENU_RS_ON, 1) == MFX_RS_ON && !m.rs_on);
    m.sel = MENU_CONTROLS_BACK; menu_update(&m, 0, 0);                                                          /* scrolled down */
    CHECK(!tap_at(&m, MENU_RS_ON, 0, NULL, NULL));
    CHECK(tap(&m, MENU_TOUCH_ALPHA, 2) == MFX_TOUCH && m.touch_alpha == TOUCH_ALPHA_DEFAULT + 1);
    CHECK(tap(&m, MENU_TOUCH_ALPHA, 1) == MFX_TOUCH && m.touch_alpha == TOUCH_ALPHA_DEFAULT);
    CHECK(tap(&m, MENU_TOUCH_COLOR, 2) == MFX_TOUCH && m.touch_color == TOUCH_WHITE);
    CHECK(tap(&m, MENU_TOUCH_COLOR, 1) == MFX_TOUCH && m.touch_color == TOUCH_DEFAULT);
    CHECK(menu_touch_color_parse("yellow") == TOUCH_YELLOW && menu_touch_color_parse("nope") < 0);
    m.sel = MENU_RS_ON; menu_update(&m, 0, 0);
    CHECK(tap(&m, MENU_MOUSE_CAM, 1) == MFX_MOUSE_CAM && m.mouse_cam);
    CHECK(tap(&m, MENU_KEYS, 0) == 0 && m.page == MENU_PAGE_KEYS);
    CHECK(tap(&m, MENU_KEY_FIRST + KB_CROSS, 1) == MFX_KEY_WAIT && m.key_wait == MENU_KEY_FIRST + KB_CROSS);
    CHECK(tap(&m, MENU_KEY_FIRST, 1) == 0 && !m.key_wait);
    m.sel = MENU_KEYS_RESET; menu_update(&m, 0, 0);
    CHECK(tap(&m, MENU_KEYS_RESET, 0) == MFX_KEYS);
    CHECK(menu_touch(&m, 480, 272, 2, 2) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_KEYS);
    CHECK(tap(&m, MENU_PAD, 0) == 0 && m.page == MENU_PAGE_PAD);
    CHECK(tap(&m, MENU_PAD_FIRST + PADR_L, 2) == 0 && m.pad_wait == MENU_PAD_FIRST + PADR_L && m.pad_col == 1);
    CHECK(tap(&m, MENU_PAD_FIRST, 1) == 0 && !m.pad_wait);                                                      /* a tap ends the wait */
    CHECK(tap(&m, MENU_PAD_FIRST, 1) == 0 && m.pad_wait == MENU_PAD_FIRST + PADR_UP && m.pad_col == 0);
    menu_pad_cancel(&m);
    m.sel = MENU_PAD_RESET; menu_update(&m, 0, 0);
    CHECK(tap(&m, MENU_PAD_RESET, 0) == MFX_PAD);
    CHECK(menu_touch(&m, 480, 272, 2, 2) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_PAD);

    /* another category straight from a page; the page beside the categories; pointing */
    CHECK(tap(&m, MENU_HUD, 0) == 0 && m.page == MENU_PAGE_HUD);
    CHECK(menu_touch(&m, 480, 272, 2, 2) == 0 && m.open && m.page == MENU_PAGE_MAIN && m.sel == MENU_HUD);
    {
        menu_state page;
        int x, y;
        CHECK(menu_right(&m, &page) == 1 && page.page == MENU_PAGE_HUD && tap_at(&page, MENU_TIMER, 1, &x, &y));
        menu_hover(&m, 480, 272, x, y);
        CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_HUD);                                                   /* only looked at */
        CHECK(menu_touch(&m, 480, 272, x, y) == MFX_RENDER_SCALE && m.page == MENU_PAGE_HUD && m.sel == MENU_TIMER && !m.timer);
        CHECK(tap_at(&m, MENU_BUBBLES, 1, &x, &y));
        menu_hover(&m, 480, 272, x, y);
        CHECK(m.sel == MENU_BUBBLES && m.bubbles == 100);
        menu_touch(&m, 480, 272, 2, 2);
        CHECK(tap_at(&m, MENU_FONT, 0, &x, &y));
        menu_hover(&m, 480, 272, x, y);
        CHECK(m.sel == MENU_FONT && m.page == MENU_PAGE_MAIN);
    }
    CHECK(tap(&m, MENU_QUIT, 0) == 0 && m.open && tap(&m, MENU_CLOSE, 0) == MFX_CLOSED && !m.open);              /* asked, and not said again */
    m.open = 1; m.confirm = 0;
    CHECK(tap(&m, MENU_QUIT, 0) == 0 && tap(&m, MENU_QUIT, 0) == (MFX_CLOSED | MFX_QUIT));
    m.open = 1;
    CHECK(menu_touch(&m, 480, 272, 2, 2) == MFX_CLOSED && !m.open);
}

/* Every page, every row picked: in sight, on a place of its own, inside the window; and drawn. */
static void test_layout(void) {
    static uint32_t px[480 * 272];
    menu_image img = { px, 480, 272, 0 };
    menu_state m;
    menu_init(&m, 60, 0);
    menu_hide_none(&m);
    m.open = 1;
    m.plugin_n = 30; m.plugin_label = t_plugin_label; m.plugin_enabled = t_plugin_enabled;
    for (int page = MENU_PAGE_MAIN; page <= MENU_PAGE_UPDATE; page++) {
        for (int i = 0; i < MENU_ITEMS; i++) {
            float x, y, w, h;
            if (menu_page_of(i) != page || i == MENU_RA_LIST_BACK || (i > MENU_RA_FIRST && i < MENU_RA_LIST_BACK)) continue;
            m.page = page; m.sel = i;
            menu_update(&m, 0, 0);
            CHECK(menu_item_rect(&m, i, &x, &y, &w, &h));
            CHECK(y >= MENU_BODY_Y && y + h <= MENU_BODY_Y + MENU_BODY_H);
            CHECK(x >= MENU_LEFT_X && x + w <= MENU_RIGHT_X + MENU_RIGHT_W);
            float before = 0;
            for (int k = 0; k < MENU_ITEMS; k++) {            /* top to bottom, none over another */
                if (menu_page_of(k) != page || !menu_item_rect(&m, k, &x, &y, &w, &h)) continue;
                CHECK(y >= before);
                before = y + h - 0.01f;
            }
            menu_draw(&m, &img, 60, "F1");
        }
    }
}

/* AUDIO > ENGLISH VOICES (ours): hidden until the host says english_voices/ is there; then it
 * toggles, and without the folder it changes nothing. */
static void test_english_voices(void) {
    menu_state m;
    menu_init(&m, 60, 0);
    CHECK(menu_is_hidden(&m, MENU_EN_VOICES));
    CHECK(menu_page_of(MENU_EN_VOICES) == MENU_PAGE_AUDIO);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    m.sel = MENU_AUDIO;
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.page == MENU_PAGE_AUDIO);
    menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_AUDIO_BACK);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_ATTENUATION);                     /* hidden: skipped */
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    m.hidden[MENU_EN_VOICES] = 0;                         /* the host found english_voices/ */
    m.en_voices_have = 1;
    m.en_voices = 1;
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_EN_VOICES);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_VOICES && !m.en_voices);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_VOICES && m.en_voices);
    menu_update(&m, 0, 0);
    m.en_voices_have = 0;                                 /* no folder: nothing to switch */
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && m.en_voices);
}

static void test_d3d_scale(void) {
    menu_state m;
    menu_init(&m, 60, 0);
    CHECK(menu_is_hidden(&m, MENU_D3D_SCALE));            /* the Windows host shows it while Direct3D 11 runs */
    CHECK(menu_page_of(MENU_D3D_SCALE) == MENU_PAGE_GRAPHICS);
    CHECK(m.d3d_scale == 1 && m.d3d_scale_now == 1);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    m.sel = MENU_GRAPHICS;
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    CHECK(m.page == MENU_PAGE_GRAPHICS);
    m.sel = MENU_RENDER_SCALE;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_RENDERER);                        /* hidden: skipped */
    m.hidden[MENU_D3D_SCALE] = 0;
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_D3D_SCALE);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.d3d_scale == 2);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.d3d_scale == 1);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && m.d3d_scale == D3D_SCALE_MAX);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && m.d3d_scale == 1);
    menu_update(&m, 0, 0);
    CHECK(m.render_scale == RS_NATIVE);                   /* OpenGL's RENDER SCALE is left as it was */
}

static void test_fxaa(void) {
    menu_state m;
    menu_init(&m, 60, 0);
    CHECK(menu_is_hidden(&m, MENU_FXAA) && !m.fxaa);     /* the Windows host shows it */
    CHECK(menu_page_of(MENU_FXAA) == MENU_PAGE_GRAPHICS);
    m.hidden[MENU_FXAA] = 0;
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    m.sel = MENU_GRAPHICS;
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    m.sel = MENU_RENDER_SCALE;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_FXAA);                            /* D3D11 SCALE hidden: skipped */
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && m.fxaa);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_LEFT, 0) == MFX_RENDER_SCALE && !m.fxaa);
    menu_update(&m, 0, 0);
}

static void test_crop_hdr(void) {
    menu_state m;
    menu_init(&m, 60, 0);
    CHECK(menu_is_hidden(&m, MENU_CROP) && menu_is_hidden(&m, MENU_AUTO_HDR));   /* the Windows host shows them */
    CHECK(m.crop && !m.auto_hdr && !m.auto_hdr_now);
    m.hidden[MENU_CROP] = 0;
    m.hidden[MENU_AUTO_HDR] = 0;
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    m.sel = MENU_GRAPHICS;
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    m.sel = MENU_RESOLUTION;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_CROP);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_RENDER_SCALE && !m.crop);
    menu_update(&m, 0, 0);
    m.sel = MENU_RENDER_SCALE;
    menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    CHECK(m.sel == MENU_AUTO_HDR);                        /* D3D11 SCALE and FXAA hidden: skipped */
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_RENDER_SCALE && m.auto_hdr);
    menu_update(&m, 0, 0);
}

/* SETTINGS > NETWORK: the server, the saved servers, Multi Mode's host port and join address. */
static void press(menu_state *m, uint32_t b, int *fx) { const int r = menu_update(m, b, 0); if (fx) *fx = r; menu_update(m, 0, 0); }

static void test_network(void) {
    menu_state m;
    menu_init(&m, 30, 0);
    snprintf(m.net_server, sizeof m.net_server, "127.0.0.1:29001");
    snprintf(m.net_saved[0], sizeof m.net_saved[0], "127.0.0.1:29001");
    snprintf(m.net_saved[1], sizeof m.net_saved[1], "play.example.net:29001");
    snprintf(m.net_port, sizeof m.net_port, "27321");
    int fx = 0;
    press(&m, MI_TOGGLE, NULL);
    while (m.sel != MENU_NETWORK) press(&m, MI_DOWN, NULL);
    CHECK(m.page == MENU_PAGE_MAIN && menu_page_of(MENU_NETWORK) == MENU_PAGE_MAIN);
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == 0 && m.page == MENU_PAGE_NETWORK && m.sel == MENU_NET_SERVER);

    /* the server: edit with the pad. At the end, up adds '0'; up again makes it '1'; triangle deletes */
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == 0 && menu_editing(&m) && m.net_edit == MENU_NET_SERVER && m.net_caret == 15);
    press(&m, MI_UP, NULL); press(&m, MI_UP, NULL);
    CHECK(!strcmp(m.net_buf, "127.0.0.1:290011"));
    press(&m, MI_ALT, NULL);
    CHECK(!strcmp(m.net_buf, "127.0.0.1:29001"));
    press(&m, MI_LEFT, NULL); press(&m, MI_DOWN, NULL);            /* the last '1' -> '0' */
    CHECK(!strcmp(m.net_buf, "127.0.0.1:29000") && m.net_caret == 14);
    press(&m, MI_BACK, &fx);                                       /* cancel: nothing kept */
    CHECK(fx == 0 && !menu_editing(&m) && !strcmp(m.net_server, "127.0.0.1:29001") && m.page == MENU_PAGE_NETWORK);

    /* the keyboard: type over it */
    press(&m, MI_CONFIRM, NULL);
    for (int k = 0; k < 15; k++) menu_char(&m, MENU_CH_BACKSPACE);
    CHECK(m.net_buf[0] == 0);
    CHECK(menu_char(&m, MENU_CH_ENTER) == 0 && !strcmp(m.net_server, "127.0.0.1:29001"));  /* empty: not kept */
    press(&m, MI_CONFIRM, NULL);
    menu_char(&m, MENU_CH_HOME);
    for (int k = 0; k < 15; k++) menu_char(&m, MENU_CH_DELETE);
    for (const char *c = "my.server.net:29100"; *c; c++) menu_char(&m, *c);
    CHECK(menu_char(&m, MENU_CH_ENTER) == MFX_NETWORK && m.net_changed == MENU_NET_SERVER);
    CHECK(!strcmp(m.net_server, "my.server.net:29100") && !menu_editing(&m));

    /* ACCOUNT and PASSWORD (accounts): the account of the Internet server shown */
    press(&m, MI_DOWN, NULL);
    CHECK(m.sel == MENU_NET_ACCOUNT);
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == 0 && menu_editing(&m) && m.net_edit == MENU_NET_ACCOUNT);
    for (const char *c = "Bob 9!_x-y.z"; *c; c++) menu_char(&m, *c);
    CHECK(!strcmp(m.net_buf, "Bob9_x-yz"));                          /* only letters, digits, - and _ */
    for (const char *c = "0123456789"; *c; c++) menu_char(&m, *c);
    CHECK(strlen(m.net_buf) == NET_ACCOUNT - 1);                     /* 16 at most */
    menu_char(&m, MENU_CH_ESCAPE);
    CHECK(!menu_editing(&m) && m.net_account[0] == 0);               /* cancelled: not kept */
    press(&m, MI_CONFIRM, NULL);
    for (const char *c = "Bob_9"; *c; c++) menu_char(&m, *c);
    CHECK(menu_char(&m, MENU_CH_ENTER) == MFX_NETWORK && m.net_changed == MENU_NET_ACCOUNT && !strcmp(m.net_account, "Bob_9"));
    press(&m, MI_DOWN, NULL);
    CHECK(m.sel == MENU_NET_PASSWORD);
    press(&m, MI_CONFIRM, NULL);
    CHECK(menu_editing(&m) && m.net_edit == MENU_NET_PASSWORD && !m.net_show_pw);
    for (const char *c = "s3cret pw|!"; *c; c++) menu_char(&m, *c);
    CHECK(!strcmp(m.net_buf, "s3cret pw|!"));                        /* any printable character */
    menu_char(&m, MENU_CH_TAB);
    CHECK(m.net_show_pw);                                            /* Tab shows it while typing */
    press(&m, MI_SQUARE, NULL);
    CHECK(!m.net_show_pw && menu_editing(&m));                       /* square hides it again */
    CHECK(menu_char(&m, MENU_CH_ENTER) == MFX_NETWORK && m.net_changed == MENU_NET_PASSWORD && !strcmp(m.net_password, "s3cret pw|!"));
    CHECK(!m.net_show_pw || !menu_editing(&m));
    {   /* the page draws (masked) without trouble */
        static uint32_t px[480 * 272];
        menu_image im = { px, 480, 272, 0 };
        menu_draw(&m, &im, 60, "F1");
    }
    /* the ini line keeps them per saved server (oc_saved.c), older lines still read */
    {
        oc_saved_entry e, back;
        memset(&e, 0, sizeof e);
        snprintf(e.addr, sizeof e.addr, "play.example.net:29001");
        snprintf(e.name, sizeof e.name, "MY SERVER");
        snprintf(e.account, sizeof e.account, "Bob_9");
        snprintf(e.password, sizeof e.password, "s3cret pw|!");
        char line[600];
        oc_saved_format(&e, line, sizeof line);
        CHECK(!strstr(line, "s3cret"));                              /* hex: any character fits the line */
        oc_saved_parse(line, &back);
        CHECK(!strcmp(back.addr, e.addr) && !strcmp(back.name, e.name) && !strcmp(back.account, "Bob_9") &&
              !strcmp(back.password, "s3cret pw|!"));
        oc_saved_parse("old.server:29001|OLD NAME", &back);
        CHECK(!strcmp(back.addr, "old.server:29001") && !strcmp(back.name, "OLD NAME") && !back.account[0] && !back.password[0]);
        oc_saved_parse("bare:1", &back);
        CHECK(!strcmp(back.addr, "bare:1") && !back.name[0]);
        memset(&e.account, 0, sizeof e.account);
        memset(&e.password, 0, sizeof e.password);
        oc_saved_format(&e, line, sizeof line);
        CHECK(!strcmp(line, "play.example.net:29001|MY SERVER"));    /* no account: the old line */
    }

    /* a saved server: left/right pick, accept uses it */
    press(&m, MI_DOWN, NULL);
    CHECK(m.sel == MENU_NET_SAVED);
    press(&m, MI_RIGHT, &fx);
    CHECK(fx == 0 && m.net_saved_sel == 1);
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == MFX_NETWORK && m.net_changed == MENU_NET_SERVER && !strcmp(m.net_server, "play.example.net:29001"));
    /* after the saved ones: AUTO (FIND ON LAN), the LAN party setting; nothing to name, join or delete */
    press(&m, MI_RIGHT, NULL);
    CHECK(m.net_saved_sel == 2);
    press(&m, MI_SQUARE, &fx);
    CHECK(fx == 0 && !menu_editing(&m));
    press(&m, MI_ALT, &fx);
    CHECK(fx == 0 && m.net_join[0] == 0);
    press(&m, MI_SELECT, &fx);
    CHECK(fx == 0 && !m.net_confirm);
    {
        static uint32_t px[480 * 272];
        menu_image im = { px, 480, 272, 0 };
        menu_draw(&m, &im, 60, "F1");
    }
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == MFX_NETWORK && m.net_changed == MENU_NET_SERVER && !strcmp(m.net_server, "auto"));
    press(&m, MI_RIGHT, NULL);
    CHECK(m.net_saved_sel == 0);
    snprintf(m.net_saved[2], sizeof m.net_saved[2], "auto");        /* saved once used: no second AUTO choice */
    press(&m, MI_LEFT, NULL);
    CHECK(m.net_saved_sel == 2);
    press(&m, MI_ALT, &fx);
    CHECK(fx == 0 && m.net_join[0] == 0);                            /* "auto" is not an address to join */
    press(&m, MI_RIGHT, NULL);
    CHECK(m.net_saved_sel == 0);
    m.net_saved[2][0] = 0;
    snprintf(m.net_server, sizeof m.net_server, "play.example.net:29001");
    /* the setting's text (oc_saved.c): "auto" or "auto:<discovery port>", saved back the same */
    {
        int dp = 0;
        CHECK(oc_server_is_auto("auto", &dp) && dp == 29000);
        CHECK(oc_server_is_auto("AUTO", &dp) && dp == 29000);
        CHECK(oc_server_is_auto("auto:30000", &dp) && dp == 30000);
        CHECK(!oc_server_is_auto("auto:", &dp) && !oc_server_is_auto("auto:0", &dp) && !oc_server_is_auto("auto:70000", &dp));
        CHECK(!oc_server_is_auto("autos.example.net:29001", &dp) && !oc_server_is_auto("auto.lan", &dp) && !oc_server_is_auto("", &dp));
        char t[32];
        oc_server_auto_text(29000, t, sizeof t);
        CHECK(!strcmp(t, "auto"));
        oc_server_auto_text(30000, t, sizeof t);
        CHECK(!strcmp(t, "auto:30000"));
    }

    /* square names it (spaces allowed, trailing ones dropped), on screen instead of the address */
    press(&m, MI_SQUARE, &fx);
    CHECK(fx == 0 && menu_editing(&m) && m.net_edit == MENU_NET_SAVED && m.net_buf[0] == 0);
    for (const char *c = "MY PC|  "; *c; c++) menu_char(&m, *c);
    CHECK(!strcmp(m.net_buf, "MY PC  "));                           /* '|' never typed */
    CHECK(menu_char(&m, MENU_CH_ENTER) == MFX_NETWORK && m.net_changed == MENU_NET_SAVED && m.net_action == NET_ACT_NAME);
    CHECK(!strcmp(m.net_saved_name[0], "MY PC") && !strcmp(m.net_target, "127.0.0.1:29001"));
    press(&m, MI_SQUARE, NULL);
    press(&m, MI_BACK, &fx);                                          /* cancel: the name stays */
    CHECK(fx == 0 && !strcmp(m.net_saved_name[0], "MY PC"));

    /* triangle copies the host part to JOIN ADDRESS */
    press(&m, MI_RIGHT, NULL);
    press(&m, MI_ALT, &fx);
    CHECK(fx == MFX_NETWORK && m.net_changed == MENU_NET_JOIN && !strcmp(m.net_join, "play.example.net"));
    press(&m, MI_ALT, &fx);
    CHECK(fx == 0);                                                   /* already there */
    snprintf(m.net_saved[1], sizeof m.net_saved[1], "[::1]:29001");
    press(&m, MI_ALT, NULL);
    CHECK(!strcmp(m.net_join, "::1"));
    m.net_join[0] = 0;

    /* select deletes, after a second select; anything else between cancels (and does nothing else) */
    press(&m, MI_SELECT, &fx);
    CHECK(fx == 0 && m.net_confirm);
    press(&m, MI_DOWN, &fx);
    CHECK(fx == 0 && !m.net_confirm && m.sel == MENU_NET_SAVED);
    press(&m, MI_SELECT, NULL);
    press(&m, MI_SELECT, &fx);
    CHECK(fx == MFX_NETWORK && m.net_changed == MENU_NET_SAVED && m.net_action == NET_ACT_DELETE);
    CHECK(!strcmp(m.net_target, "[::1]:29001") && !m.net_confirm);
    snprintf(m.net_saved[1], sizeof m.net_saved[1], "play.example.net:29001");   /* (the caller refreshes the list) */
    press(&m, MI_LEFT, NULL);

    /* the host's port: digits only, 1-65535 */
    press(&m, MI_DOWN, NULL);
    CHECK(m.sel == MENU_NET_HOST_PORT);
    press(&m, MI_CONFIRM, NULL);
    menu_char(&m, 'x');
    CHECK(!strcmp(m.net_buf, "27321"));                             /* not a digit: ignored */
    menu_char(&m, '9');
    CHECK(!strcmp(m.net_buf, "27321"));                             /* five digits at most */
    menu_char(&m, MENU_CH_BACKSPACE); menu_char(&m, '2');
    CHECK(menu_char(&m, MENU_CH_ENTER) == MFX_NETWORK && m.net_changed == MENU_NET_HOST_PORT && !strcmp(m.net_port, "27322"));
    press(&m, MI_CONFIRM, NULL);
    for (int k = 0; k < 5; k++) menu_char(&m, MENU_CH_BACKSPACE);
    for (const char *c = "70000"; *c; c++) menu_char(&m, *c);
    CHECK(menu_char(&m, MENU_CH_ENTER) == 0 && !strcmp(m.net_port, "27322"));   /* out of range */
    press(&m, MI_CONFIRM, NULL);
    for (int k = 0; k < 5; k++) menu_char(&m, MENU_CH_BACKSPACE);
    press(&m, MI_UP, NULL);                                          /* the pad adds '0' */
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == 0 && !strcmp(m.net_port, "27322"));                  /* port 0: not kept */

    /* the address to join; the menu's toggle while editing closes the menu, dropping the edit */
    press(&m, MI_DOWN, NULL);
    CHECK(m.sel == MENU_NET_JOIN);
    press(&m, MI_CONFIRM, NULL);
    for (const char *c = "192.168.1.20"; *c; c++) menu_char(&m, *c);
    press(&m, MI_CONFIRM, &fx);
    CHECK(fx == MFX_NETWORK && m.net_changed == MENU_NET_JOIN && !strcmp(m.net_join, "192.168.1.20"));
    press(&m, MI_CONFIRM, NULL);
    menu_char(&m, '5');
    press(&m, MI_TOGGLE, &fx);
    CHECK((fx & MFX_CLOSED) && !m.open && !menu_editing(&m) && !strcmp(m.net_join, "192.168.1.20"));

    /* drawn without trouble, a long address and the editor included */
    uint32_t px[480 * 272];
    menu_image img = { px, 480, 272, 0 };
    press(&m, MI_TOGGLE, NULL);
    while (m.sel != MENU_NETWORK) press(&m, MI_DOWN, NULL);
    press(&m, MI_CONFIRM, NULL);
    memset(m.net_server, 'a', sizeof m.net_server - 1);
    m.net_server[sizeof m.net_server - 1] = 0;
    memset(px, 0, sizeof px);
    menu_draw(&m, &img, 30, "F1");
    press(&m, MI_CONFIRM, NULL);
    CHECK(menu_editing(&m) && m.net_caret == NET_TEXT - 1);
    menu_draw(&m, &img, 30, "F1");
    press(&m, MI_UP, NULL);                                          /* full: nothing added */
    CHECK((int)strlen(m.net_buf) == NET_TEXT - 1);
    press(&m, MI_DOWN, NULL); press(&m, MI_DOWN, NULL); press(&m, MI_DOWN, NULL); press(&m, MI_DOWN, NULL);
    press(&m, MI_BACK, NULL);
    while (m.sel != MENU_NETWORK_BACK) press(&m, MI_DOWN, NULL);
    press(&m, MI_CONFIRM, NULL);
    CHECK(m.page == MENU_PAGE_MAIN && m.sel == MENU_NETWORK);
}


static int pad_is(const pad_binds *b, int row, int one, int two) { return b->in[row][0] == one && b->in[row][1] == two; }

static void read_ini(pad_binds *b, const char *const *lines) {
    pad_binds_ini_begin(b);
    for (; *lines; lines++) CHECK(pad_binds_ini_line(b, *lines));
    pad_binds_ini_end(b);
}
#define READ_INI(b, ...) read_ini(b, (const char *const[]){ __VA_ARGS__, NULL })

static int same_binds(const pad_binds *a, const pad_binds *b) { return !memcmp(a->in, b->in, sizeof a->in); }

/* The controller's bindings in Plus1.ini (pad_bind.c): the names, the defaults, lines from before this
 * (one value), an input named twice, SETTINGS MENU never empty. */
static void test_pad_ini(void) {
    pad_binds d, b;
    pad_binds_default(&d);
    CHECK(pad_is(&d, PADR_L, PADI_L1, PADI_L2) && pad_is(&d, PADR_R, PADI_R1, PADI_R2));
    CHECK(pad_is(&d, PADR_FIRST_PERSON, PADI_R3, 0) && pad_is(&d, PADR_MENU, PADI_L3, 0));
    CHECK(pad_is(&d, PADR_CROSS, PADI_CROSS, 0) && pad_is(&d, PADR_SELECT, PADI_SELECT, 0));

    pad_binds_ini_begin(&b); pad_binds_ini_end(&b);
    CHECK(same_binds(&b, &d));                                   /* no lines: the defaults */
    CHECK(!pad_binds_ini_line(&b, "input=pad1\n") && !pad_binds_ini_line(&b, "pad_x=l1,l2\n") && !pad_binds_ini_line(&b, "pad_left_x=l1\n"));

    for (int i = 0; i < PADI_N; i++) {                           /* every input: written, read back, named on screen */
        char l[64];
        snprintf(l, sizeof l, "pad_first_person=%s,none\r\n", pad_input_key(i));
        pad_binds_ini_begin(&b);
        CHECK(pad_binds_ini_line(&b, l) && pad_is(&b, PADR_FIRST_PERSON, i, 0));
        CHECK(strlen(pad_input_name(i, 0)) <= 11 && strlen(pad_input_name(i, 1)) <= 11 && pad_input_name(i, 1)[0] != '?');
    }
    CHECK(!strcmp(pad_input_name(PADI_CROSS, 1), "CROSS") && !strcmp(pad_input_name(PADI_CROSS, 0), "A"));
    CHECK(!strcmp(pad_input_name(PADI_L1, 0), "LB") && !strcmp(pad_input_name(PADI_L2, 0), "LT") && !strcmp(pad_input_name(PADI_L2, 1), "L2"));

    READ_INI(&b, "pad_l=r2,l1\n", "pad_r=L2 , R1\r\n", "pad_up=none,none\n");
    CHECK(pad_is(&b, PADR_L, PADI_R2, PADI_L1) && pad_is(&b, PADR_R, PADI_L2, PADI_R1) && pad_is(&b, PADR_UP, 0, 0));
    READ_INI(&b, "pad_l=l9,l2\n", "pad_r=r1,\n", "pad_menu=l3,r3x\n", "pad_start=\n", "pad_select=select,none,l1\n");
    CHECK(same_binds(&b, &d));                                   /* an unknown name: that line's default */

    /* the lines of builds before this */
    READ_INI(&b, "pad_first_person=r3\n", "pad_menu=l3\n");
    CHECK(same_binds(&b, &d));
    READ_INI(&b, "pad_first_person=l3\n", "pad_menu=touchpad\n");
    CHECK(pad_is(&b, PADR_FIRST_PERSON, PADI_L3, 0) && pad_is(&b, PADR_MENU, PADI_TOUCHPAD, 0));
    READ_INI(&b, "pad_first_person=none\n", "pad_menu=none\n");
    CHECK(pad_is(&b, PADR_FIRST_PERSON, 0, 0) && pad_is(&b, PADR_MENU, PADI_L3, 0));   /* never without one */

    /* Guide / PS, bound by those builds: none, on every row; no input is called that any more */
    for (int i = 0; i < PADI_N; i++) CHECK(strcmp(pad_input_key(i), "guide"));
    READ_INI(&b, "pad_first_person=r3,none\r\n", "pad_menu=l3,guide\r\n");   /* their default */
    CHECK(same_binds(&b, &d));
    READ_INI(&b, "pad_l=l1,Guide\n", "pad_select=guide , select\n", "pad_first_person=guide\n", "pad_menu=touchpad,guide\n");
    CHECK(pad_is(&b, PADR_L, PADI_L1, 0) && pad_is(&b, PADR_SELECT, 0, PADI_SELECT));
    CHECK(pad_is(&b, PADR_FIRST_PERSON, 0, 0) && pad_is(&b, PADR_MENU, PADI_TOUCHPAD, 0));
    READ_INI(&b, "pad_menu=guide\n");                            /* the menu's only one: L3 */
    CHECK(same_binds(&b, &d));
    READ_INI(&b, "pad_first_person=l3,r3\n", "pad_menu=guide,none\n");   /* also when another row had L3 */
    CHECK(pad_is(&b, PADR_FIRST_PERSON, 0, PADI_R3) && pad_is(&b, PADR_MENU, PADI_L3, 0));

    /* the lines of this build: two values */
    READ_INI(&b, "pad_menu=l3,none\n");
    CHECK(pad_is(&b, PADR_MENU, PADI_L3, 0));
    READ_INI(&b, "pad_menu=none,none\n");
    CHECK(pad_is(&b, PADR_MENU, PADI_L3, 0));
    READ_INI(&b, "pad_menu=none,share\n");
    CHECK(pad_is(&b, PADR_MENU, 0, PADI_SHARE));
    READ_INI(&b, "pad_up=l1,l1\n", "pad_first_person=l3,r1\n");  /* twice: the first row's, SETTINGS MENU keeps its own */
    CHECK(pad_is(&b, PADR_UP, PADI_L1, 0) && pad_is(&b, PADR_L, 0, PADI_L2) && pad_is(&b, PADR_R, PADI_R1, PADI_R2));
    CHECK(pad_is(&b, PADR_FIRST_PERSON, 0, 0) && pad_is(&b, PADR_MENU, PADI_L3, 0));
}

/* What the held inputs press: the defaults as before this, a remapped controller, our own menus by the
 * controller's own layout, SETTINGS MENU on a button that also works the menu. */
static void test_pad_inputs(void) {
    static const struct { int in; uint32_t psp; } WAS[] = {
        { PADI_CROSS, 0x4000 }, { PADI_CIRCLE, 0x2000 }, { PADI_SQUARE, 0x8000 }, { PADI_TRIANGLE, 0x1000 },
        { PADI_SELECT, 0x0001 }, { PADI_START, 0x0008 }, { PADI_L1, 0x0100 }, { PADI_R1, 0x0200 }, { PADI_L2, 0x0100 },
        { PADI_R2, 0x0200 }, { PADI_UP, 0x0010 }, { PADI_DOWN, 0x0040 }, { PADI_LEFT, 0x0080 }, { PADI_RIGHT, 0x0020 },
        { PADI_L3, 0 }, { PADI_R3, 0 }, { PADI_SHARE, 0 }, { PADI_TOUCHPAD, 0 }, { PADI_PADDLE1, 0 } };
    pad_binds b;
    pad_binds_default(&b);
    for (size_t i = 0; i < sizeof WAS / sizeof WAS[0]; i++) {
        CHECK(pad_binds_psp(&b, PADI_BIT(WAS[i].in)) == WAS[i].psp && pad_own_psp(PADI_BIT(WAS[i].in)) == WAS[i].psp);
        CHECK(pad_row_held(&b, PADR_FIRST_PERSON, PADI_BIT(WAS[i].in)) == (WAS[i].in == PADI_R3));
        CHECK(pad_row_held(&b, PADR_MENU, PADI_BIT(WAS[i].in)) == (WAS[i].in == PADI_L3));
    }
    CHECK(pad_binds_psp(&b, 0) == 0 && pad_binds_psp(&b, PADI_BIT(PADI_L1) | PADI_BIT(PADI_UP)) == 0x0110);

    CHECK(pad_bind_set(&b, PADR_CROSS, 1, PADI_PADDLE1));                    /* either input works the row */
    CHECK(pad_binds_psp(&b, PADI_BIT(PADI_PADDLE1)) == 0x4000 && pad_binds_psp(&b, PADI_BIT(PADI_CROSS)) == 0x4000);
    CHECK(pad_bind_set(&b, PADR_L, 0, PADI_L2) && pad_is(&b, PADR_L, PADI_L2, PADI_L1));   /* its own other one: they change places */
    CHECK(pad_bind_set(&b, PADR_UP, 0, PADI_CIRCLE) && pad_is(&b, PADR_CIRCLE, 0, 0));     /* taken from CIRCLE */
    CHECK(pad_binds_psp(&b, PADI_BIT(PADI_CIRCLE)) == 0x0010 && pad_own_psp(PADI_BIT(PADI_CIRCLE)) == 0x2000);

    uint32_t block = 0;
    const uint32_t CI = PADI_BIT(PADI_CIRCLE), L3 = PADI_BIT(PADI_L3);
    CHECK(pad_menu_held(&b, L3, 0, &block) && pad_menu_held(&b, L3, 1, &block));     /* L3 opens and closes */
    CHECK(!pad_menu_held(&b, L3, 2, &block) && !pad_menu_held(&b, L3, 0, &block));   /* held as a prompt closes: no menu */
    CHECK(!pad_menu_held(&b, 0, 0, &block) && pad_menu_held(&b, L3, 0, &block));
    pad_menu_held(&b, 0, 0, &block);
    /* SETTINGS MENU on Circle only: it opens the menu, then confirms in it; it never closes or reopens it by being held */
    CHECK(pad_bind_set(&b, PADR_MENU, 0, PADI_CIRCLE) && pad_is(&b, PADR_MENU, PADI_CIRCLE, 0));
    menu_state m;
    menu_init(&m, 60, 0);
#define FRAME(h) menu_update(&m, menu_inputs_from_psp(pad_own_psp(h), 128, 128) | (pad_menu_held(&b, (h), m.open, &block) ? MI_TOGGLE : 0), 0)
    CHECK(FRAME(CI) == MFX_OPENED && FRAME(CI) == 0 && m.open && m.page == MENU_PAGE_MAIN);
    CHECK(FRAME(0) == 0 && FRAME(CI) == 0 && m.page == MENU_PAGE_GRAPHICS);          /* confirms */
    FRAME(0); FRAME(PADI_BIT(PADI_CROSS)); FRAME(0);
    m.sel = MENU_CLOSE;
    CHECK(FRAME(CI) == MFX_CLOSED && FRAME(CI) == 0 && !m.open);                     /* held: not opened again */
    CHECK(FRAME(0) == 0 && FRAME(CI) == MFX_OPENED);
#undef FRAME
}

/* CONTROLS > CONTROLLER: the rows, binding by a press (the confirm press not taken), the second input,
 * clearing, taking from another row, SETTINGS MENU's last input refused, the time-out, Esc, the defaults. */
static void test_pad_page(void) {
    menu_state m;
    uint32_t taken;
    menu_init(&m, 60, 0);
    CHECK(menu_page_of(MENU_PAD) == MENU_PAGE_CONTROLS && MENU_PAD == MENU_KEYS + 1 && MENU_SWAP_OC == MENU_PAD + 1);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    m.page = MENU_PAGE_CONTROLS; m.sel = MENU_PAD;
#define PRESS(k) (fx = menu_update(&m, (k), 0), menu_update(&m, 0, 0), fx)
#define HELD(r) menu_pad_step(&m, (r), &taken)
#define ROW(r) (m.sel = MENU_PAD_FIRST + (r))
    int fx;
    CHECK(PRESS(MI_CONFIRM) == 0 && m.page == MENU_PAGE_PAD && m.sel == MENU_PAD_FIRST + PADR_UP);
    for (int r = PADR_UP; r < PADR_N; r++) { CHECK(m.sel == MENU_PAD_FIRST + r); PRESS(MI_DOWN); }
    CHECK(m.sel == MENU_PAD_RESET); PRESS(MI_DOWN);
    CHECK(m.sel == MENU_PAD_BACK); PRESS(MI_DOWN);
    CHECK(m.sel == MENU_PAD_FIRST);

    /* L, first input: confirm waits; the confirm press itself is not taken; then the paddle is */
    const uint32_t CI = PADI_BIT(PADI_CIRCLE), P1 = PADI_BIT(PADI_PADDLE1), L3 = PADI_BIT(PADI_L3), T = PADI_BIT(PADI_TOUCHPAD);
    ROW(PADR_L);
    CHECK(m.pad_col == 0 && menu_update(&m, MI_CONFIRM, 0) == 0 && m.pad_wait == MENU_PAD_FIRST + PADR_L);
    CHECK(HELD(CI) == 0 && HELD(CI) == 0 && m.pad_wait && !taken);
    CHECK(menu_update(&m, 0, 0) == 0 && HELD(0) == 0 && m.pad_wait);
    CHECK(menu_update(&m, MI_TOGGLE | MI_BACK | MI_DOWN, 0) == 0 && m.open && m.pad_wait);   /* nothing else works the menu */
    CHECK(HELD(P1) == MFX_PAD && taken == P1 && !m.pad_wait && pad_is(&m.pad, PADR_L, PADI_PADDLE1, PADI_L2));
    menu_update(&m, 0, 0);
    /* the second input, taken from another row (Circle can be bound: its press must not confirm again) */
    CHECK(PRESS(MI_RIGHT) == 0 && m.pad_col == 1 && PRESS(MI_RIGHT) == 0 && m.pad_col == 1);
    PRESS(MI_CONFIRM); HELD(0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && HELD(CI) == MFX_PAD && taken == CI);
    CHECK(pad_is(&m.pad, PADR_L, PADI_PADDLE1, PADI_CIRCLE) && pad_is(&m.pad, PADR_CIRCLE, 0, 0));
    CHECK(menu_update(&m, MI_CONFIRM, 0) == 0 && !m.pad_wait);
    menu_update(&m, 0, 0);
    /* Triangle clears the picked one; an empty one stays */
    CHECK(PRESS(MI_ALT) == MFX_PAD && pad_is(&m.pad, PADR_L, PADI_PADDLE1, 0) && PRESS(MI_ALT) == 0);
    CHECK(PRESS(MI_LEFT) == 0 && m.pad_col == 0 && PRESS(MI_ALT) == MFX_PAD && pad_is(&m.pad, PADR_L, 0, 0));

    /* SETTINGS MENU: one of two may go, the last may not, by Triangle or to another row */
    CHECK(pad_bind_set(&m.pad, PADR_MENU, 1, PADI_TOUCHPAD));
    ROW(PADR_MENU);
    CHECK(PRESS(MI_ALT) == MFX_PAD && pad_is(&m.pad, PADR_MENU, 0, PADI_TOUCHPAD));
    PRESS(MI_RIGHT);
    CHECK(PRESS(MI_ALT) == 0 && m.pad_msg > 0 && pad_is(&m.pad, PADR_MENU, 0, PADI_TOUCHPAD));
    ROW(PADR_FIRST_PERSON);
    PRESS(MI_CONFIRM); HELD(0);
    CHECK(!m.pad_msg && HELD(T) == 0 && taken == T && !m.pad_wait && m.pad_msg > 0);
    CHECK(pad_is(&m.pad, PADR_MENU, 0, PADI_TOUCHPAD) && pad_is(&m.pad, PADR_FIRST_PERSON, PADI_R3, 0));
    PRESS(MI_CONFIRM); HELD(0);
    CHECK(HELD(L3) == MFX_PAD && pad_is(&m.pad, PADR_FIRST_PERSON, PADI_R3, PADI_L3));   /* free now */

    /* the time-out: about 5 seconds, also when a button never lets go; Esc; closing the menu elsewhere */
    PRESS(MI_CONFIRM);
    int n = 0;
    while (m.pad_wait && n < 1000) { CHECK(HELD(0) == 0); n++; }
    CHECK(n >= 290 && n <= 310 && pad_is(&m.pad, PADR_FIRST_PERSON, PADI_R3, PADI_L3));
    PRESS(MI_CONFIRM);
    for (n = 0; m.pad_wait && n < 1000; n++) CHECK(HELD(P1) == 0);
    CHECK(n >= 290 && n <= 310 && pad_is(&m.pad, PADR_FIRST_PERSON, PADI_R3, PADI_L3));
    PRESS(MI_CONFIRM); HELD(0); menu_pad_cancel(&m);
    CHECK(!m.pad_wait && HELD(P1) == 0 && !taken && m.open && m.page == MENU_PAGE_PAD);

    /* the page draws at its widest, waiting and with the message */
    menu_image img = { g_img, 480, 272 };
    for (int k = 0; k < 6; k++) {
        menu_state d = m;
        d.kind = k; d.pad_kind = k; d.pad_col = 1; d.swap_oc = 1;
        d.sel = MENU_PAD_FIRST + (k < 2 ? PADR_RIGHT : PADR_MENU);
        d.pad.in[PADR_RIGHT][0] = d.pad.in[PADR_RIGHT][1] = PADI_RIGHT;
        d.pad.in[PADR_MENU][0] = PADI_TOUCHPAD;
        d.keys.vk[KB_CIRCLE][0] = 2; d.keys.vk[KB_CROSS][0] = 1;     /* MOUSE RIGHT, MOUSE LEFT */
        if (k == 2 || k == 3) d.pad_wait = d.sel;
        if (k == 4) d.pad_msg = 1;
        for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
        menu_draw(&d, &img, 60, "F1");
        CHECK(changed_inside(0, 0, 480, 272));
    }

    m.sel = MENU_PAD_RESET;
    CHECK(PRESS(MI_RIGHT) == 0 && PRESS(MI_CONFIRM) == MFX_PAD);
    pad_binds def;
    pad_binds_default(&def);
    CHECK(same_binds(&m.pad, &def));
    CHECK(PRESS(MI_BACK) == 0 && m.page == MENU_PAGE_CONTROLS && m.sel == MENU_PAD);
#undef PRESS
#undef HELD
#undef ROW
}

/* The first-person button as the game sees it (fpview.h): the game's own test "lock-on held + D-pad just
 * pressed" answers yes for the one game frame after the press, to every ask in that frame, only where
 * the character reads the pad, and a press the game does not ask about in time is dropped. */
static void test_fpview_req(void) {
    fpview_req r;
    memset(&r, 0, sizeof r);
    CHECK(fpview_req_ask(&r, 100, 50, 1) == 0);                 /* nothing pressed: the game's own answer */
    fpview_req_press(&r, 100);
    CHECK(r.pending);
    CHECK(fpview_req_ask(&r, 101, 50, 0) == 0 && r.pending);    /* this controller does not read the pad: wait */
    CHECK(fpview_req_ask(&r, 102, 51, 1) == 1 && !r.pending);   /* the first ask that may: yes */
    CHECK(fpview_req_ask(&r, 102, 51, 1) == 1);                 /* every ask of that frame */
    CHECK(fpview_req_ask(&r, 102, 51, 0) == 0);                 /* but not for a controller that does not read the pad */
    CHECK(fpview_req_ask(&r, 103, 52, 1) == 0 && r.frame == 0); /* the next frame: the game's own answer again */
    CHECK(fpview_req_ask(&r, 104, 53, 1) == 0);
    fpview_req_press(&r, 200);                                  /* pressed where the game never asks (a menu) */
    CHECK(fpview_req_ask(&r, 200 + FPVIEW_WAIT_VB + 1, 90, 1) == 0 && !r.pending);   /* too late: dropped */
    CHECK(fpview_req_ask(&r, 300, 91, 1) == 0);
    fpview_req_press(&r, 400);
    CHECK(fpview_req_ask(&r, 400 + FPVIEW_WAIT_VB, 95, 1) == 1); /* just in time */
    fpview_req_press(&r, 500);                                  /* pressed twice before the game asks: one yes */
    fpview_req_press(&r, 501);
    CHECK(fpview_req_ask(&r, 502, 99, 1) == 1);
    CHECK(fpview_req_ask(&r, 503, 100, 1) == 0);
}

/* The right stick's value for a model view, as the game makes the left stick's from its byte. */
static void test_fpview_axis(void) {
    CHECK(fpview_axis(0) == 0.0f && fpview_axis(64) == 0.0f && fpview_axis(-64) == 0.0f);
    CHECK(fpview_axis(127) == 1.0f && fpview_axis(-128) == -1.0f);
    CHECK(fpview_axis(65) > 0.0f && fpview_axis(65) < 0.02f);
    CHECK(fpview_axis(-65) < 0.0f && fpview_axis(-65) > -0.02f);
    CHECK(fpview_axis(96) > 0.49f && fpview_axis(96) < 0.52f);
}

/* ENHANCED LOCK ON's per-frame step (lockon.h): phys = the game's own "button held", locked = the
 * game holds a target. Times in seconds. */
static void test_lockon_step(void) {
    lockon_state s;
    /* a tap with nothing in range: held while pressed, nothing kept */
    memset(&s, 0, sizeof s);
    CHECK(lockon_step(&s, 1, 0, 0.00) == 1);
    CHECK(lockon_step(&s, 0, 0, 0.10) == 0 && !s.kept);
    /* a tap that locks on: the lock stays after the release, until the enemy is gone */
    memset(&s, 0, sizeof s);
    CHECK(lockon_step(&s, 1, 0, 0.00) == 1);
    CHECK(lockon_step(&s, 1, 1, 0.02) == 1);
    CHECK(lockon_step(&s, 0, 1, 0.10) == 1 && s.kept);
    CHECK(lockon_step(&s, 0, 1, 5.00) == 1);
    CHECK(lockon_step(&s, 0, 0, 5.02) == 0 && !s.kept);   /* died or left range: full speed again */
    CHECK(lockon_step(&s, 0, 0, 5.04) == 0);
    /* a hold through a kill: still held, the next lock is the game's; the release keeps it */
    memset(&s, 0, sizeof s);
    CHECK(lockon_step(&s, 1, 0, 0.0) == 1);
    CHECK(lockon_step(&s, 1, 1, 0.5) == 1);
    CHECK(lockon_step(&s, 1, 0, 2.0) == 1);
    CHECK(lockon_step(&s, 1, 1, 2.1) == 1);
    CHECK(lockon_step(&s, 0, 1, 3.0) == 1 && s.kept);
    /* a tap while a lock is kept: ends it (a short press, as a TOGGLE press would) */
    CHECK(lockon_step(&s, 1, 1, 4.00) == 1);
    CHECK(lockon_step(&s, 0, 1, 4.10) == 0 && !s.kept);
    /* a hold while a lock is kept: the lock stays after the release */
    memset(&s, 0, sizeof s);
    lockon_step(&s, 1, 1, 0.0); lockon_step(&s, 0, 1, 0.1);
    CHECK(s.kept && lockon_step(&s, 1, 1, 1.0) == 1);
    CHECK(lockon_step(&s, 0, 1, 1.0 + LOCKON_TAP_S + 0.05) == 1 && s.kept);
    /* a hold with nothing ever locked: strafes while held, nothing after */
    memset(&s, 0, sizeof s);
    CHECK(lockon_step(&s, 1, 0, 0.0) == 1 && lockon_step(&s, 1, 0, 2.0) == 1);
    CHECK(lockon_step(&s, 0, 0, 2.5) == 0);
}

/* The keys of a row, by name ("" = none). */
static int key_is(const key_binds *b, int row, const char *one, const char *two) {
    char a[24], c[24];
    key_name(b->vk[row][0], a, sizeof a);
    key_name(b->vk[row][1], c, sizeof c);
    return !strcmp(a, one) && !strcmp(c, two);
}
static int keys_same(const key_binds *a, const key_binds *b) { return !memcmp(a, b, sizeof *a); }
static int keys_once(const key_binds *b) {                  /* no key twice */
    const unsigned *k = &b->vk[0][0];
    for (int i = 0; i < 2 * KB_N; i++) for (int j = i + 1; j < 2 * KB_N; j++) if (k[i] && k[i] == k[j]) return 0;
    return 1;
}

/* CONTROLS > KEYBOARD/MOUSE: two keys a row, picked with left/right,
 * taken from wherever they were, cleared with Triangle; the pictures. */
static void test_keys_page(void) {
    menu_state m;
    key_binds def;
    int fx;
#define PRESS(k) (fx = menu_update(&m, (k), 0), menu_update(&m, 0, 0), fx)
#define ROW(r) (m.sel = MENU_KEY_FIRST + (r))
#define BIND(vk) do { CHECK(PRESS(MI_CONFIRM) == MFX_KEY_WAIT && m.key_wait == m.sel);   /* as main.c's key_capture */ \
                      CHECK(menu_key_take(&m, (vk)) == MFX_KEYS && !m.key_wait && !m.key_msg); } while (0)
    key_binds_default(&def);
    menu_init(&m, 60, 0);
    CHECK(keys_same(&m.keys, &def));
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    m.page = MENU_PAGE_CONTROLS; m.sel = MENU_KEYS;
    CHECK(PRESS(MI_CONFIRM) == 0 && m.page == MENU_PAGE_KEYS && m.key_col == 0);

    ROW(KB_L);                                              /* the first key; the second stays none */
    BIND('Z'); CHECK(key_is(&m.keys, KB_L, "Z", ""));
    CHECK(PRESS(MI_RIGHT) == 0 && m.key_col == 1 && PRESS(MI_RIGHT) == 0 && m.key_col == 1 && !m.key_wait);
    BIND('X'); CHECK(key_is(&m.keys, KB_L, "Z", "X"));
    BIND('W'); CHECK(key_is(&m.keys, KB_L, "Z", "W") && key_is(&m.keys, KB_STICK_UP, "", ""));      /* another row's first */
    BIND('I'); CHECK(key_is(&m.keys, KB_L, "Z", "I") && key_is(&m.keys, KB_UP, "UP", ""));           /* another row's second */
    CHECK(PRESS(MI_LEFT) == 0 && m.key_col == 0);
    BIND('H'); CHECK(key_is(&m.keys, KB_L, "H", "I") && key_is(&m.keys, KB_SQUARE, "MOUSE LEFT", ""));   /* a second to a first */
    BIND('I'); CHECK(key_is(&m.keys, KB_L, "I", "H"));      /* the row's own other key: they change places */
    BIND('I'); CHECK(key_is(&m.keys, KB_L, "I", "H"));      /* the same key again */
    CHECK(keys_once(&m.keys));

    CHECK(PRESS(MI_ALT) == MFX_KEYS && key_is(&m.keys, KB_L, "", "H") && PRESS(MI_ALT) == 0);   /* clear, once */
    PRESS(MI_RIGHT);
    CHECK(PRESS(MI_ALT) == MFX_KEYS && key_is(&m.keys, KB_L, "", ""));
    CHECK(PRESS(MI_CONFIRM) == MFX_KEY_WAIT && PRESS(MI_ALT) == 0 && PRESS(MI_BACK) == 0 && !m.key_wait);   /* waiting: nothing cleared */
    m.sel = MENU_KEYS_RESET;
    CHECK(PRESS(MI_ALT) == 0 && PRESS(MI_LEFT) == 0 && !keys_same(&m.keys, &def));
    CHECK(PRESS(MI_CONFIRM) == MFX_KEYS && keys_same(&m.keys, &def));                         /* both columns */

    /* UP, DOWN and CIRCLE keep a key: the last one is not cleared and not taken by another row; the page says so */
    static const int KEEP[3] = { KB_UP, KB_DOWN, KB_CIRCLE };
    for (int k = 0; k < 6; k++) {
        const int r = KEEP[k / 2], c = k & 1;               /* the last key in either column */
        key_binds_default(&m.keys);
        m.keys.vk[r][!c] = 0;
        m.keys.vk[r][c] = 'Z';
        const key_binds was = m.keys;
        ROW(r); m.key_col = c;
        CHECK(PRESS(MI_ALT) == 0 && m.key_msg > 0 && keys_same(&m.keys, &was));
        for (int other = 0; other < KB_N; other++) {
            if (other == r) continue;
            ROW(other);
            CHECK(PRESS(MI_CONFIRM) == MFX_KEY_WAIT && !m.key_msg);
            CHECK(menu_key_take(&m, 'Z') == 0 && !m.key_wait && m.key_msg > 0 && keys_same(&m.keys, &was));
        }
        ROW(r);
        m.key_col = !c; BIND('Z'); CHECK(m.keys.vk[r][!c] == 'Z' && !m.keys.vk[r][c]);        /* moved within its row */
        BIND('X'); CHECK(m.keys.vk[r][!c] == 'X');                                            /* or changed for another */
        m.key_col = c; BIND('Z');                                                             /* with two, either one may go */
        CHECK(PRESS(MI_ALT) == MFX_KEYS && !m.keys.vk[r][c] && m.keys.vk[r][!c] == 'X');
        CHECK(PRESS(MI_ALT) == 0 && !m.key_msg);                                              /* an empty place: nothing to say */
    }
    m.key_msg = 2; PRESS(0); CHECK(!m.key_msg);                                               /* the message goes by itself */
    key_binds_default(&m.keys); m.key_col = 0;

    /* a tap picks the column under it */
    m.sel = MENU_KEY_FIRST; menu_update(&m, 0, 0);
    CHECK(tap(&m, MENU_KEY_FIRST, 2) == MFX_KEY_WAIT && m.key_col == 1 && m.key_wait == MENU_KEY_FIRST);
    menu_key_done(&m);
    CHECK(tap(&m, MENU_KEY_FIRST, 1) == MFX_KEY_WAIT && m.key_col == 0);
    menu_key_done(&m);

    /* the page draws with the longest names, either one picked, and waiting */
    menu_image img = { g_img, 480, 272 };
    for (int k = 0; k < 5; k++) {
        menu_state d = m;
        d.sel = MENU_KEY_FIRST + KB_FIRST_PERSON; d.key_col = k & 1;
        d.keys.vk[KB_FIRST_PERSON][0] = d.keys.vk[KB_FIRST_PERSON][1] = 4;                    /* MOUSE MIDDLE */
        d.pad.in[PADR_MENU][0] = PADI_TOUCHPAD; d.kind = d.pad_kind = 3 + k;
        if (k == 4) d.key_msg = 1;
        else if (k > 1) d.key_wait = d.sel;
        for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
        menu_draw(&d, &img, 60, "F1");
        CHECK(changed_inside(0, 0, 480, 272));
    }
#undef PRESS
#undef ROW
#undef BIND
}

/* Plus1.ini's key_*= and key2_*= lines, as main.c reads and writes them. */
static key_binds keys_read(const char *const *lines) {
    key_binds b;
    key_ini s;
    key_binds_ini_begin(&b, &s);
    for (; *lines; lines++) CHECK(key_binds_ini_line(&b, &s, *lines));
    key_binds_ini_end(&b, &s);
    return b;
}
#define INI(...) keys_read((const char *const[]){ __VA_ARGS__, NULL })
static void test_keys_ini(void) {
    key_binds def, b;
    key_ini s;
    key_binds_default(&def);
    /* an ini from before key2_: the first column as the player has it, the new keys beside it */
    b = INI("key_up=UP\n", "key_l=Z\r\n", "key_first_person=F\n");
    CHECK(key_is(&b, KB_L, "Z", "") && key_is(&b, KB_UP, "UP", "I") && key_is(&b, KB_LEFT, "LEFT", "J") &&
          key_is(&b, KB_DOWN, "DOWN", "K") && key_is(&b, KB_RIGHT, "RIGHT", "L") && key_is(&b, KB_SQUARE, "MOUSE LEFT", "H") &&
          key_is(&b, KB_TRIANGLE, "MOUSE RIGHT", "U"));
    /* one that uses new letters already: they stay where they are, only those second keys are none */
    b = INI("key_stick_up=I\n", "key_stick_left=J\n", "key_first_person=H\n");
    CHECK(key_is(&b, KB_STICK_UP, "I", "") && key_is(&b, KB_UP, "UP", "") && key_is(&b, KB_LEFT, "LEFT", "") &&
          key_is(&b, KB_FIRST_PERSON, "H", "") && key_is(&b, KB_SQUARE, "MOUSE LEFT", "") && key_is(&b, KB_DOWN, "DOWN", "K") && keys_once(&b));
    /* a default for a missing line gives way to a second key that is there, wherever its line comes */
    b = INI("key2_l=K\n", "key_first_person=F\n");
    CHECK(key_is(&b, KB_L, "SHIFT", "K") && key_is(&b, KB_DOWN, "DOWN", ""));
    /* first person without its line: F, unless F is a key already, in either column */
    b = INI("key_up=T\n");           CHECK(key_is(&b, KB_FIRST_PERSON, "F", ""));
    b = INI("key_stick_left=F\n");   CHECK(key_is(&b, KB_FIRST_PERSON, "", ""));
    b = INI("key2_up=F\n");          CHECK(key_is(&b, KB_FIRST_PERSON, "", "") && key_is(&b, KB_UP, "UP", "F"));
    /* cleared stays cleared; the comma is a key like the others; an unknown name is none, as in the first column */
    b = INI("key2_up=none\n", "key2_down=,\n", "key2_left==\r\n", "key2_right=BANANA\n", "key_l=,\n", "key2_r=mouse 4\n");
    CHECK(key_is(&b, KB_UP, "UP", "") && key_is(&b, KB_LEFT, "LEFT", "=") && key_is(&b, KB_RIGHT, "RIGHT", "") && key_is(&b, KB_R, "Q", "MOUSE 4"));
    CHECK(key_is(&b, KB_L, ",", "") && key_is(&b, KB_DOWN, "DOWN", ""));                  /* the comma named twice: the first column's */
    b = INI("key2_down=,\n");        CHECK(key_is(&b, KB_DOWN, "DOWN", ","));
    CHECK(!key_binds_ini_line(&b, &s, "keyboard_typing=on\n") && !key_binds_ini_line(&b, &s, "pad_up=up,none\n"));
    /* every key's name reads back as that key; what is written reads back the same, with keys cleared, moved and a comma */
    for (unsigned vk = 1; vk < 256; vk++) { char n[24]; key_name(vk, n, sizeof n); CHECK(key_parse(n) == vk); }
    CHECK(key_parse("none") == 0);
    for (int k = 0; k < 2; k++) {
        char t[2 * KB_N][48];
        const char *lines[2 * KB_N + 1] = { NULL };
        b = def;
        if (k) {
            CHECK(key_bind_clear(&b, KB_UP, 1) && key_bind_clear(&b, KB_FIRST_PERSON, 0) && !key_bind_clear(&b, KB_UP, 0));
            key_bind_set(&b, KB_L, 1, 0xBC); key_bind_set(&b, KB_START, 1, 'H');
        }
        for (int i = 0; i < 2 * KB_N; i++) { key_binds_ini_text(&b, i % KB_N, i / KB_N, t[i], sizeof t[i]); lines[i] = t[i]; }
        CHECK(!strcmp(t[0], "key_up=UP") && !strcmp(t[KB_N], k ? "key2_up=none" : "key2_up=I") && (!k || !strcmp(t[KB_N + KB_L], "key2_l=,")));
        const key_binds again = keys_read(lines);
        CHECK(keys_same(&again, &b));
    }
}

/* Keys held: either key of a row works it, and it lets go with the last of the two. */
static void test_keys_held(void) {
    key_binds b;
    key_held h = { { 0 } };
    key_binds_default(&b);
    key_held_set(&h, &b, 0x26, 1); CHECK(key_held_psp(&h) == 0x0010);       /* Up */
    key_held_set(&h, &b, 'I', 1);  CHECK(key_held_psp(&h) == 0x0010);
    key_held_set(&h, &b, 'I', 1);                                             /* its auto-repeat */
    key_held_set(&h, &b, 0x26, 0); CHECK(key_held_psp(&h) == 0x0010);
    key_held_set(&h, &b, 'H', 1);  CHECK(key_held_psp(&h) == 0x8010);
    key_held_set(&h, &b, 'I', 0);  CHECK(key_held_psp(&h) == 0x8000);
    key_held_set(&h, &b, 'H', 0);
    key_held_set(&h, &b, 'U', 1);  CHECK(key_held_psp(&h) == 0x1000 && !key_held_stick(&h));
    key_held_set(&h, &b, 'U', 0);
    key_held_set(&h, &b, 0, 1);    CHECK(key_held_psp(&h) == 0);              /* no key works the empty places */
    b.vk[KB_STICK_UP][1] = 'T';
    key_held_set(&h, &b, 'W', 1); key_held_set(&h, &b, 'D', 1); key_held_set(&h, &b, 'T', 1);
    CHECK(key_held_stick(&h) == 9);
    key_held_set(&h, &b, 'W', 0);  CHECK(key_held_stick(&h) == 9 && !key_held_psp(&h));
    key_held_set(&h, &b, 'T', 0);  CHECK(key_held_stick(&h) == 8);
}

/* The shipped default keys (the second ones too): what the KEYBOARD/MOUSE
   page and DEFAULT KEYS give a fresh install. */
static void test_key_defaults(void) {
    static const char *const want[KB_N][2] = {
        { "UP", "I" }, { "DOWN", "K" }, { "LEFT", "J" }, { "RIGHT", "L" }, { "MOUSE RIGHT", "U" }, { "SPACE", "" }, { "E", "" },
        { "MOUSE LEFT", "H" }, { "SHIFT", "" }, { "Q", "" }, { "TAB", "" }, { "ENTER", "" }, { "W", "" }, { "S", "" }, { "A", "" },
        { "D", "" }, { "F", "" } };
    key_binds def;
    key_binds_default(&def);
    for (int i = 0; i < KB_N; i++) CHECK(key_is(&def, i, want[i][0], want[i][1]));
    CHECK(keys_once(&def));
    CHECK(KB_FIRST_PERSON == KB_N - 1 && menu_page_of(MENU_KEY_FIRST + KB_FIRST_PERSON) == MENU_PAGE_KEYS &&
          MENU_KEYS_RESET == MENU_KEY_FIRST + KB_N);
    /* the menu's key line fits the box with the longest names (mouse buttons on Circle and Cross) */
    menu_image img = { g_img, 480, 272 };
    menu_state m;
    menu_init(&m, 30, 1);
    m.open = 1;
    m.keys.vk[KB_CIRCLE][0] = 2; m.keys.vk[KB_CROSS][0] = 1;         /* MOUSE RIGHT, MOUSE LEFT */
    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    menu_draw(&m, &img, 30, "F1");
    CHECK(changed_inside(0, 0, 480, 272));
    /* CIRCLE/CROSS's help (the controller only) fits too */
    m.page = MENU_PAGE_CONTROLS; m.sel = MENU_SWAP_OC; m.swap_oc = 1;
    for (int i = 0; i < 480 * 272; i++) g_img[i] = 0xFF808080u;
    menu_draw(&m, &img, 30, "F1");
    CHECK(changed_inside(0, 0, 480, 272));
}

/* The Sticky Keys shortcut (stickykeys.h): only SKF_HOTKEYACTIVE changes, only when the user has it on,
   and the restore puts back only that bit. */
static void test_sticky(void) {
    int ch = 0;
    const uint32_t on = 0x1Au | STICKY_HOTKEY;                 /* other flags set too */
    uint32_t f = sticky_focus(on, &ch);
    CHECK(ch && f == (on & ~STICKY_HOTKEY));
    CHECK(sticky_focus(f, &ch) == f && ch);                  /* focus twice: nothing more */
    CHECK(sticky_restore(f | 0x40u, &ch) == (on | 0x40u) && !ch);   /* a flag changed meanwhile is kept */
    CHECK(sticky_restore(on, &ch) == on && !ch);             /* restore twice: nothing */
    ch = 0;
    CHECK(sticky_focus(0x1Au, &ch) == 0x1Au && !ch);         /* the user has the shortcut off: untouched */
    CHECK(sticky_restore(0x1Au, &ch) == 0x1Au);
}

/* PC typing's keys in the game's text keyboard (typing_keys.h): Windows key codes -> PSP buttons. */
static void test_typing_keys(void) {
    /* chat hold: not held yet always waits (the bug: counted from 0); then 3 s at most */
    CHECK(chat_hold_more(0, 600000000ull) == 1);
    CHECK(chat_hold_more(600000000ull, 600000000ull) == 1);
    CHECK(chat_hold_more(600000000ull, 602999999ull) == 1);
    CHECK(chat_hold_more(600000000ull, 603000000ull) == 0);
    CHECK(typing_pad_bit(0x22) == 0x0200 && typing_pad_bit(0x21) == 0x0100);   /* Page Down R, Page Up L: tabs */
    CHECK(typing_pad_bit(0x25) == 0x0080 && typing_pad_bit(0x27) == 0x0020);   /* Left, Right: D-pad */
    CHECK(typing_pad_bit(0x26) == 0x0010 && typing_pad_bit(0x28) == 0x0040);   /* Up, Down: D-pad */
    CHECK(typing_pad_bit(0x2D) == 0x2000);                                     /* Insert: Circle */
    CHECK(typing_pad_bit(0x24) == 0x1000);                                     /* Home: Triangle */
    CHECK(typing_pad_bit(0x23) == 0x8000);                                     /* End: Square */
    CHECK(typing_pad_bit(0x2E) == 0x4000);                                     /* Delete: Cross (out of submenus) */
    for (unsigned vk = 'A'; vk <= 'Z'; vk++) CHECK(typing_pad_bit(vk) == 0);   /* letters still type */
    for (unsigned vk = '0'; vk <= '9'; vk++) CHECK(typing_pad_bit(vk) == 0);
    CHECK(typing_pad_bit(0x20) == 0 && typing_pad_bit(0x0D) == 0 && typing_pad_bit(0x08) == 0 && typing_pad_bit(0x1B) == 0);
    /* chat_max_chars: the game's 20 up to 70, 70 by default */
    CHECK(CHAT_MAX_DEFAULT == 70 && chat_max_clamp(CHAT_MAX_DEFAULT) == CHAT_MAX_DEFAULT);
    CHECK(chat_max_clamp(0) == 20 && chat_max_clamp(20) == 20 && chat_max_clamp(33) == 33 && chat_max_clamp(40) == 40 && chat_max_clamp(70) == 70 && chat_max_clamp(99) == 70);
}

/* Which window gets a key while the game's text keyboard may be there (typing_route), and when it closes. */
static void test_typing_route(void) {
    enum { F1 = 0x70, UP = 0x26, DOWN = 0x28, HOME = 0x24, ENTER = 0x0D };
    typing_state t = { 0, 0 };
    /* no keyboard: everything is the game's or our menu's, menu open or not */
    for (int ours = 0; ours < 2; ours++) {
        CHECK(typing_route(&t, ours, 0, 0, TYPING_DOWN, DOWN, 0, F1) == TYPING_PASS && !t.pad);
        CHECK(typing_route(&t, ours, 0, 0, TYPING_DOWN, 'F', 0, F1) == TYPING_PASS && !t.pad);
        CHECK(typing_route(&t, ours, 0, 0, TYPING_CHAR, 'f', 0, F1) == TYPING_PASS);
        CHECK(typing_route(&t, ours, 0, 0, TYPING_UP, 'F', 0, F1) == TYPING_PASS && !t.mute);
    }
    /* the keyboard open: letters type, the arrows press its buttons, F1 is still our menu's */
    CHECK(typing_route(&t, 0, 1, 1, TYPING_DOWN, 'F', 0, F1) == TYPING_TAKEN && !t.pad);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_CHAR, 'f', 0, F1) == TYPING_TYPE);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_DOWN, DOWN, 0, F1) == TYPING_TAKEN && t.pad == 0x0040);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_UP, DOWN, 0, F1) == TYPING_PASS && !t.pad);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_DOWN, F1, 0, F1) == TYPING_PASS);
    /* a submenu of its own: the typing keys' buttons only, letters are not typed */
    CHECK(typing_route(&t, 0, 0, 1, TYPING_DOWN, HOME, 0, F1) == TYPING_TAKEN && t.pad == 0x1000);
    CHECK(typing_route(&t, 0, 0, 1, TYPING_DOWN, 'F', 0, F1) == TYPING_PASS);
    CHECK(typing_route(&t, 0, 0, 1, TYPING_CHAR, 'f', 0, F1) == TYPING_PASS);
    /* our window over it (open, or its submenu): the keys are the window's, nothing typed or held behind it */
    for (int open = 0; open < 2; open++) {
        t.pad = 0x1000;                                                        /* Home still down when the window opens */
        CHECK(typing_route(&t, 1, open, 1, TYPING_DOWN, UP, 0, F1) == TYPING_PASS && !t.pad);
        CHECK(typing_route(&t, 1, open, 1, TYPING_CHAR, 's', 0, F1) == TYPING_PASS && !t.pad);
        CHECK(typing_route(&t, 1, open, 1, TYPING_UP, UP, 0, F1) == TYPING_PASS && !t.pad);
    }
    /* the key that closed our window, still down: its repeats neither type nor press */
    CHECK(typing_route(&t, 1, 1, 1, TYPING_DOWN, ENTER, 0, F1) == TYPING_PASS);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_CHAR, '\r', 0, F1) == TYPING_TAKEN);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_DOWN, ENTER, 1, F1) == TYPING_TAKEN);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_CHAR, '\r', 1, F1) == TYPING_TAKEN);
    CHECK(typing_route(&t, 1, 1, 1, TYPING_DOWN, DOWN, 0, F1) == TYPING_PASS);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_DOWN, DOWN, 1, F1) == TYPING_TAKEN && !t.pad);
    /* let go, or another key: typing again */
    CHECK(typing_route(&t, 0, 1, 1, TYPING_UP, DOWN, 0, F1) == TYPING_PASS);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_CHAR, 'a', 0, F1) == TYPING_TYPE);
    CHECK(typing_route(&t, 1, 1, 1, TYPING_DOWN, 'E', 0, F1) == TYPING_PASS);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_DOWN, 'B', 0, F1) == TYPING_TAKEN);
    CHECK(typing_route(&t, 0, 1, 1, TYPING_CHAR, 'b', 0, F1) == TYPING_TYPE);
    /* the game's OK and cancel: chat (mode 1) stays after a sent line, a name (mode 4) closes, a pending text only commits */
    CHECK(kb_finish_closes(0, 0, 1) && kb_finish_closes(0, 3, 1) && kb_finish_closes(0, 0, 4));
    CHECK(!kb_finish_closes(1, 0, 1) && !kb_finish_closes(1, 3, 1) && !kb_finish_closes(1, 3, 4) && kb_finish_closes(1, 0, 4));
}

/* The mouse cursor and the controller (cursor_hide.h). */
static void test_cursor(void) {
    CHECK(!cursor_pad_input(0, 128, 128, 128, 128));                    /* nothing */
    CHECK(cursor_pad_input(0x2000, 128, 128, 128, 128));                /* a button */
    CHECK(!cursor_pad_input(0, 140, 118, 150, 106));                    /* drift inside the small dead zone */
    CHECK(cursor_pad_input(0, 200, 128, 128, 128) && cursor_pad_input(0, 128, 128, 128, 20));   /* either stick moved */
    CHECK(cursor_next(0, 1, 0) == 1 && cursor_next(1, 0, 0) == 1);      /* the controller hides; it stays hidden */
    CHECK(cursor_next(1, 0, 1) == 0 && cursor_next(1, 1, 1) == 0);      /* the mouse shows it, even with the pad */
    CHECK(cursor_next(0, 0, 0) == 0);                                   /* keyboard alone: no change */
    CHECK(cursor_hide_now(1, 0) && !cursor_hide_now(1, 1) && !cursor_hide_now(0, 0));   /* our windows show it */
}

/* ini_rename.h: the old settings names (psp2i_display.ini, psp2i_online.ini) become Plus1.ini and
 * Plus1_online.ini with every setting; an old one next to a new one is left alone. */
static int file_has(const char *p, const char *text) {
    char b[200] = "";
    FILE *f = fopen(p, "rb");
    if (!f) return 0;
    const size_t n = fread(b, 1, sizeof b - 1, f);
    fclose(f);
    b[n] = 0;
    return strstr(b, text) != NULL;
}
static void test_ini_rename(void) {
    static const char *const NAMES[][2] = { { "psp2i_display.ini", "Plus1.ini" }, { "psp2i_online.ini", "Plus1_online.ini" } };
    char msg[400], from[64], to[64];
    for (int i = 0; i < 2; i++) {
        snprintf(from, sizeof from, "./%s", NAMES[i][0]);
        snprintf(to, sizeof to, "./%s", NAMES[i][1]);
        remove(from); remove(to);
        ini_rename_old(".", NAMES[i][0], NAMES[i][1], msg, sizeof msg);
        CHECK(!msg[0]);                                               /* neither: nothing to do */
        FILE *f = fopen(from, "wb");
        if (f) { fputs("frame_rate=30\n", f); fclose(f); }
        ini_rename_old(".", NAMES[i][0], NAMES[i][1], msg, sizeof msg);
        CHECK(strstr(msg, "renamed") != NULL);
        CHECK(!ini_exists(from) && file_has(to, "frame_rate=30"));    /* the setting moved with it */
        f = fopen(from, "wb");
        if (f) { fputs("frame_rate=60\n", f); fclose(f); }
        ini_rename_old(".", NAMES[i][0], NAMES[i][1], msg, sizeof msg);
        CHECK(strstr(msg, "left as it is") != NULL);                  /* both: the old one is left alone */
        CHECK(ini_exists(from) && file_has(to, "frame_rate=30"));
        remove(from); remove(to);
    }
}

/* alt_enter.h: one switch a press, and that Enter for nobody else, whatever goes up first. */
static void test_alt_enter(void) {
    alt_enter a = { 0 };
    CHECK(alt_enter_down(&a, 0, 0, 1000) == AE_PASS && alt_enter_down(&a, 0, 1, 1500) == AE_PASS && alt_enter_up(&a) == AE_PASS);   /* a plain Enter */
    CHECK(alt_enter_down(&a, 1, 0, 5000) == AE_SWITCH);
    CHECK(alt_enter_down(&a, 1, 1, 5500) == AE_OURS && alt_enter_down(&a, 1, 0, 5530) == AE_OURS);   /* held: no second switch */
    CHECK(alt_enter_down(&a, 0, 1, 5560) == AE_OURS);                /* Alt let go first: its repeats too */
    CHECK(alt_enter_up(&a) == AE_OURS);
    CHECK(alt_enter_down(&a, 0, 0, 5600) == AE_PASS && alt_enter_up(&a) == AE_PASS);   /* the next plain Enter is the game's */
    CHECK(alt_enter_down(&a, 1, 0, 5700) == AE_SWITCH && alt_enter_up(&a) == AE_OURS);
    CHECK(alt_enter_down(&a, 1, 0, 5800) == AE_SWITCH && alt_enter_up(&a) == AE_OURS);   /* Alt kept down, Enter twice */
    CHECK(alt_enter_down(&a, 0, 0, 6000) == AE_PASS && alt_enter_down(&a, 1, 1, 6500) == AE_OURS && alt_enter_up(&a) == AE_PASS);   /* Enter first: the game gets its up */
    /* the focus goes and comes back with the switch, Enter still down */
    CHECK(alt_enter_down(&a, 1, 0, 20000) == AE_SWITCH && alt_enter_up(&a) == AE_OURS);
    alt_enter_focus(&a, 0, 20050);
    alt_enter_focus(&a, 1, 20300);
    CHECK(alt_enter_down(&a, 1, 0, 20500) == AE_OURS && alt_enter_down(&a, 1, 1, 20530) == AE_OURS && alt_enter_up(&a) == AE_OURS);
    CHECK(alt_enter_down(&a, 1, 0, 20700) == AE_SWITCH && alt_enter_up(&a) == AE_OURS);
    alt_enter_focus(&a, 0, 20750);
    alt_enter_focus(&a, 1, 20900);
    CHECK(alt_enter_down(&a, 1, 0, 21700) == AE_SWITCH && alt_enter_up(&a) == AE_OURS);   /* let go meanwhile: a new press later */
    alt_enter_focus(&a, 0, 30000);                                    /* a focus lost later is nothing of ours */
    alt_enter_focus(&a, 1, 30100);
    CHECK(alt_enter_down(&a, 0, 0, 30200) == AE_PASS && alt_enter_up(&a) == AE_PASS);
}

/* private_file.h: a file with a password is its owner's only on Linux, new or old; written from empty. */
static void test_private_file(void) {
    const char *const p = "./test_private.ini";
    remove(p);
    CHECK(private_tighten(p) == 0 && !ini_exists(p));      /* no file: none made */
#ifndef _WIN32
    struct stat st;
    const mode_t was = umask(0);                           /* nothing taken away by the shell's umask */
#endif
    FILE *f = private_fopen_write(p);
    CHECK(f != NULL);
#ifndef _WIN32
    CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600);   /* already, with nothing written */
#endif
    if (f) { fputs("a long first text\n", f); fclose(f); }
    CHECK(file_has(p, "a long first text") && private_tighten(p) == 0);
#ifndef _WIN32
    CHECK(chmod(p, 0644) == 0 && private_tighten(p) == 1);     /* an old file, at loading */
    CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600 && file_has(p, "a long first text"));
    CHECK(chmod(p, 0644) == 0);
#endif
    f = private_fopen_write(p);                                /* and at saving */
    CHECK(f != NULL);
#ifndef _WIN32
    CHECK(stat(p, &st) == 0 && (st.st_mode & 0777) == 0600);
    umask(was);
#endif
    if (f) { fputs("short\n", f); fclose(f); }
    CHECK(file_has(p, "short") && !file_has(p, "text"));       /* nothing of the old text left */
    remove(p);
}

/* oc_ini.c: a local player's first Plus1_online.ini comes from the game folder's: player 1 is the
 * same player on servers, the others are new ones; the game folder's file is only read. */
static size_t slurp(const char *p, char *b, size_t cap) {
    FILE *f = fopen(p, "rb");
    const size_t n = f ? fread(b, 1, cap - 1, f) : 0;
    if (f) fclose(f);
    b[n] = 0;
    return n;
}
static void test_online_seed(void) {
    static const char *const D[] = { "./seed_game", "./seed_p1", "./seed_p2" };
    static const char *const F[] = { "./seed_game/" OC_INI, "./seed_p1/" OC_INI, "./seed_p2/" OC_INI };
    static const char *const OLD = "./seed_game/" OC_INI_OLD;
    uint8_t id1[16], id2[16];
    static oc_ini g, a, b;
    static char was[4096], now[4096];
    memset(id1, 0xA1, 16); memset(id2, 0xB2, 16);
    for (int i = 0; i < 3; i++) { mkdir_here(D[i]); remove(F[i]); }
    remove(OLD);
    CHECK(oc_ini_seed(D[1], D[0], 1, id1) == 0 && !ini_exists(F[1]));   /* nothing to start from: none made */
    memset(&g, 0, sizeof g);
    strcpy(g.server, "play.example:29001"); strcpy(g.name, "Owner");
    oc_saved_parse("play.example:29001|HOME|Player1|313131313131", &g.saved[0]);
    oc_saved_parse("other:29002|B|Two|323232323232", &g.saved[1]);
    for (int i = 0; i < 16; i++) g.install[i] = (uint8_t)(i * 17);
    CHECK(oc_ini_write(F[0], &g) == 0);
    const size_t n = slurp(F[0], was, sizeof was);
    CHECK(oc_ini_seed(D[1], D[0], 1, id1) == 1 && oc_ini_seed(D[2], D[0], 0, id2) == 1);
    CHECK(slurp(F[0], now, sizeof now) == n && !strcmp(was, now));      /* only read */
    CHECK(slurp(F[1], now, sizeof now) == n && !strcmp(was, now));      /* player 1: all of it */
    CHECK(oc_ini_read(F[1], &a) == 0 && a.have_install && !memcmp(a.install, g.install, 16) && !strcmp(a.saved[1].password, "222222"));
    CHECK(oc_ini_read(F[2], &b) == 0 && b.have_install && !memcmp(b.install, id2, 16));
    CHECK(!strcmp(b.server, g.server) && !strcmp(b.saved[0].addr, g.saved[0].addr) && !strcmp(b.saved[0].name, "HOME") && !strcmp(b.saved[1].addr, "other:29002"));
    CHECK(!b.saved[0].account[0] && !b.saved[0].password[0] && !b.saved[1].account[0] && !b.saved[1].password[0] && strcmp(b.name, "Owner"));
    slurp(F[2], now, sizeof now);
    CHECK(!strstr(now, "Player1") && !strstr(now, "3131") && !strstr(now, "3232"));
    CHECK(oc_ini_seed(D[2], D[0], 0, id1) == 0 && oc_ini_read(F[2], &b) == 0 && !memcmp(b.install, id2, 16));   /* the next start: kept */
    remove(F[1]);
    CHECK(rename(F[0], OLD) == 0 && oc_ini_seed(D[1], D[0], 1, id1) == 1);   /* the game folder's under its old name */
    CHECK(oc_ini_read(F[1], &a) == 0 && !memcmp(a.install, g.install, 16) && ini_exists(OLD) && !ini_exists(F[0]));
    remove(OLD); remove(F[1]);
    FILE *f = fopen(F[0], "wb");                                             /* one without an install id */
    if (f) { fputs("server=auto\n", f); fclose(f); }
    CHECK(oc_ini_seed(D[1], D[0], 1, id1) == 1 && oc_ini_read(F[1], &a) == 0 && !strcmp(a.server, "auto") && !memcmp(a.install, id1, 16));
    for (int i = 0; i < 3; i++) { remove(F[i]); rmdir_here(D[i]); }
}

/* The menu tidy-up: AD HOC PSN MISSIONS on NETWORK, no MODS page,
 * the plugins rows only with plugins_menu=on, the snapshot key only with snapshot_key=on, the heights. */
static void test_moves(void) {
    menu_state m;
    menu_init(&m, 60, 0);
    CHECK(menu_page_of(MENU_PSN_MISSIONS) == MENU_PAGE_NETWORK && menu_page_of(MENU_NETWORK_BACK) == MENU_PAGE_NETWORK);
    CHECK(menu_page_of(MENU_EXTRACT_MODELS) == MENU_PAGE_GRAPHICS && menu_page_of(MENU_LOAD_MODELS) == MENU_PAGE_GRAPHICS);
    menu_update(&m, MI_TOGGLE, 0); menu_update(&m, 0, 0);
    int n = 0;
    do {                                                   /* the main page: no plugins rows by default */
        CHECK(m.sel != MENU_PLUGINS && m.sel != MENU_PLUGIN_SETTINGS);
        menu_update(&m, MI_DOWN, 0); menu_update(&m, 0, 0);
    } while (m.sel != MENU_GRAPHICS && ++n < 40);
    CHECK(n == 10);                                        /* GRAPHICS HUD AUDIO NETWORK RETROACHIEVEMENTS FONT CONTROLS TESTS RESTART QUIT CLOSE */
    m.sel = MENU_HUD;                                      /* orange is for a row that waits for a key: none does here */
    static uint32_t px[480 * 272];
    menu_image img = { px, 480, 272, 0 };
    menu_draw(&m, &img, 30, "F1");
    int orange = 0;
    for (int k = 0; k < 480 * 272; k++) orange += (px[k] & 0xFFFFFFu) == 0xFF9040u;
    CHECK(orange == 0);
    m.sel = MENU_NETWORK;
    menu_update(&m, MI_CONFIRM, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    menu_update(&m, MI_UP, 0); menu_update(&m, 0, 0);
    CHECK(m.page == MENU_PAGE_NETWORK && m.sel == MENU_PSN_MISSIONS && !m.psn_missions);
    CHECK(menu_update(&m, MI_RIGHT, 0) == MFX_PSN_MISSIONS && m.psn_missions);
    menu_update(&m, 0, 0);
    CHECK(menu_update(&m, MI_CONFIRM, 0) == MFX_PSN_MISSIONS && !m.psn_missions);
    menu_update(&m, 0, 0);

    int v = 0;                                             /* the two Plus1.ini switches */
    CHECK(menu_ini_switch("plugins_menu=on\n", "plugins_menu=", &v) && v == 1);
    CHECK(menu_ini_switch("plugins_menu=off\r\n", "plugins_menu=", &v) && v == 0);
    CHECK(menu_ini_switch("snapshot_key=on\r\n", "snapshot_key=", &v) && v == 1);
    CHECK(!menu_ini_switch("plugins_off=a.wasm\n", "plugins_menu=", &v) && v == 1);
    const unsigned F11 = 0x7A, F1 = 0x70;
    unsigned binds[3] = { 'W', 0, 'E' };
    CHECK(!snapshot_is_key(0, F11, F1, binds, 3));         /* off: F11 is an ordinary key */
    CHECK(snapshot_is_key(1, F11, F1, binds, 3) && !snapshot_is_key(1, 'W', F1, binds, 3) && !snapshot_is_key(1, F11, F11, binds, 3));
    binds[1] = F11;
    CHECK(!snapshot_is_key(1, F11, F1, binds, 3));         /* the player's own F11 stays theirs */
    const unsigned F4 = 0x73;                              /* HIDE HUD's key: the same rule, always on */
    CHECK(key_is_free(F4, F4, F1, binds, 3) && !key_is_free(F4, F1, F1, binds, 3) && !key_is_free(F4, F4, F4, binds, 3));
    binds[2] = F4;
    CHECK(!key_is_free(F4, F4, F1, binds, 3));
}

/* UPDATES: what a press asks the caller for, and that an install asks first. */
static void test_updates(void) {
    static uint32_t px[480 * 272];
    menu_image img = { px, 480, 272, 0 };
    menu_state m;
    int fx;
#define PRESS(k) (fx = menu_update(&m, (k), 0), menu_update(&m, 0, 0), fx)
    menu_init(&m, 60, 0);
    CHECK(menu_is_hidden(&m, MENU_UPDATE));
    m.hidden[MENU_UPDATE] = 0;
    PRESS(MI_TOGGLE);
    m.sel = MENU_UPDATE;
    CHECK(PRESS(MI_CONFIRM) == 0 && m.page == MENU_PAGE_UPDATE && m.sel == MENU_UPD_GO);
    snprintf(m.upd_now, sizeof m.upd_now, "Plus2-RA2"); snprintf(m.upd_next, sizeof m.upd_next, "Plus2-RA3");
    snprintf(m.upd_why, sizeof m.upd_why, "GitHub could not be reached. Check the internet connection.");
    m.upd_notes = "One thing\nAnother thing that is long enough to need a second line on the page, because it says so much about so little";
    for (m.upd_state = UP_OFF; m.upd_state <= UP_FAILED; m.upd_state++) {
        const int busy = m.upd_state == UP_OFF || m.upd_state == UP_CHECKING || m.upd_state == UP_LOADING;
        menu_draw(&m, &img, 60, "F1");
        if (m.upd_state == UP_READY) {
            CHECK(PRESS(MI_CONFIRM) == 0 && m.confirm == MENU_UPD_GO && m.open);
            menu_draw(&m, &img, 60, "F1");
            CHECK(PRESS(MI_BACK) == 0 && !m.confirm && m.page == MENU_PAGE_UPDATE);
            CHECK(tap(&m, MENU_UPD_GO, 0) == 0 && m.confirm && tap(&m, MENU_UPD_GO, 0) == MFX_NETWORK && !m.confirm);
            PRESS(MI_CONFIRM); PRESS(MI_DOWN);
            CHECK(!m.confirm && m.sel == MENU_UPD_AUTO);
            m.sel = MENU_UPD_GO;
            PRESS(MI_CONFIRM);
        }
        m.net_changed = 0;
        CHECK(PRESS(MI_CONFIRM) == (busy ? 0 : MFX_NETWORK) && (busy || m.net_changed == MENU_UPD_GO));
        CHECK(PRESS(MI_LEFT) == 0);
    }
    m.sel = MENU_UPD_AUTO;
    CHECK(PRESS(MI_CONFIRM) == MFX_NETWORK && m.net_changed == MENU_UPD_AUTO && m.upd_auto);
    CHECK(PRESS(MI_BACK) == 0 && m.sel == MENU_UPDATE);
#undef PRESS
}

/* HUD > HUD SIZE: 100 to 50 in steps of 5; hud_size= in Plus1.ini. */
static void test_hud_size(void) {
    int p = 100;
    for (int pct = 95; pct >= HUD_PCT_MIN; pct -= 5) CHECK((p = menu_hud_step(p, -1)) == pct);
    CHECK(p == 50 && menu_hud_step(p, -1) == 50 && menu_hud_step(p, 0) == 100);
    for (int pct = 55; pct <= 100; pct += 5) CHECK((p = menu_hud_step(p, 1)) == pct);
    CHECK(menu_hud_step(100, 1) == 100 && menu_hud_step(100, 0) == 95);
    CHECK(menu_hud_parse("80\r\n") == 80 && menu_hud_parse("78") == 80 && menu_hud_parse("85") == 85 && menu_hud_parse("77") == 75 && menu_hud_parse("20") == 50 && menu_hud_parse("100\n") == 100);
    int on = 1;
    CHECK(menu_ini_switch("multiplier_text=off\r\n", "multiplier_text=", &on) && !on);
    CHECK(menu_ini_switch("multiplier_text=on\n", "multiplier_text=", &on) && on);
    CHECK(menu_ini_switch("mission_timer=off\n", "mission_timer=", &on) && !on);
    CHECK(menu_ini_switch("mission_timer=on\r\n", "mission_timer=", &on) && on);
    CHECK(menu_hud_parse("") == 100 && menu_hud_parse("small") == 100 && menu_hud_parse("0") == 100 && menu_hud_parse("101") == 100);
}

/* HUD > SPEECH BUBBLES: 100 to 20; speech_bubbles= in Plus1.ini. */
static void test_bubbles(void) {
    static const int ALL[] = { 100, 90, 80, 70, 60, 50, 40, 30, 25, 20 };
    int p = 100;
    for (int i = 1; i < 10; i++) CHECK((p = menu_bubbles_step(p, -1)) == ALL[i]);
    CHECK(p == BUBBLE_PCT_MIN && menu_bubbles_step(p, -1) == p && menu_bubbles_step(p, 0) == 100);
    for (int i = 8; i >= 0; i--) CHECK((p = menu_bubbles_step(p, 1)) == ALL[i]);
    CHECK(menu_bubbles_step(100, 1) == 100 && menu_bubbles_step(100, 0) == 90);
    CHECK(menu_bubbles_parse("100\n") == 100 && menu_bubbles_parse("70\r\n") == 70 && menu_bubbles_parse("72") == 70);
    CHECK(menu_bubbles_parse("25") == 25 && menu_bubbles_parse("20") == 20 && menu_bubbles_parse("1") == 20);
    CHECK(menu_bubbles_parse("") == 100 && menu_bubbles_parse("small") == 100 && menu_bubbles_parse("0") == 100);
    CHECK(menu_bubbles_parse("-50") == 100 && menu_bubbles_parse("900") == 100);
}

int main(void) {
    test_bubbles();
    test_hud_size();
    test_ini_rename();
    test_private_file();
    test_alt_enter();
    test_online_seed();
    test_moves();
    test_network();
    test_english_voices();
    test_d3d_scale();
    test_fxaa();
    test_crop_hdr();
    test_open_close();
    test_values();
    test_repeat();
    test_stick();
    test_filter();
    test_buttons();
    test_rs_speed();
    test_camera_axis();
    test_meter();
    test_draw();
    test_framerate();
    test_camera_hooks();
    test_touch_host();
    test_layout();
    test_updates();
    test_lockon_step();
    test_pad_ini();
    test_pad_inputs();
    test_pad_page();
    test_keys_page();
    test_keys_ini();
    test_keys_held();
    test_fpview_req();
    test_fpview_axis();
    test_key_defaults();
    test_sticky();
    test_typing_keys();
    test_typing_route();
    test_cursor();
    printf("test_menu: %d checks, %d failed\n", g_run, g_fail);
    return g_fail ? 1 : 0;
}
