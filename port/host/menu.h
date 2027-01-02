
#ifndef PSP2I_MENU_H
#define PSP2I_MENU_H

#include <stdint.h>

#include "key_bind.h"
#include "pad_bind.h"

enum {
    MI_TOGGLE  = 1 << 0,
    MI_UP      = 1 << 1,
    MI_DOWN    = 1 << 2,
    MI_LEFT    = 1 << 3,
    MI_RIGHT   = 1 << 4,
    MI_CONFIRM = 1 << 5,
    MI_BACK    = 1 << 6,
    MI_ALT     = 1 << 7,    /* triangle */
    MI_SELECT  = 1 << 8,
    MI_SQUARE  = 1 << 9,
    MI_L       = 1 << 10,   /* L, R: the category before, after */
    MI_R       = 1 << 11,
};

#define MENU_PLUGIN_ROWS 12
#define MENU_RA_ROWS 6
enum { RA_ALL, RA_UNLOCKED, RA_LOCKED, RA_TABS };   /* ACHIEVEMENTS' tabs; RA_ALL has the unlocked ones first */
enum { MENU_GRAPHICS, MENU_HUD,
       MENU_HUD_SIZE, MENU_HIDE_HUD, MENU_MULTIPLIERS, MENU_TIMER, MENU_BUBBLES, MENU_HUD_BACK,
       MENU_AUDIO,
       MENU_MASTER_VOL, MENU_MUSIC_VOL, MENU_VOICE_VOL, MENU_MOVIE_VOL, MENU_SFX_VOL, MENU_ATTENUATION, MENU_EN_VOICES, MENU_AUDIO_BACK,
       MENU_NETWORK, MENU_NET_SERVER, MENU_NET_ACCOUNT, MENU_NET_PASSWORD, MENU_NET_SAVED, MENU_NET_HOST_PORT, MENU_NET_JOIN, MENU_PSN_MISSIONS, MENU_NETWORK_BACK,
       MENU_RA, MENU_RA_USER, MENU_RA_PASSWORD, MENU_RA_SIGN, MENU_RA_LIST, MENU_RA_BACK,
       MENU_RA_FIRST, MENU_RA_LIST_BACK = MENU_RA_FIRST + MENU_RA_ROWS,
       MENU_UPD_GO, MENU_UPD_AUTO, MENU_UPD_BACK,
       MENU_FONT, MENU_CONTROLS, MENU_TESTS, MENU_PLUGINS, MENU_PLUGIN_SETTINGS, MENU_UPDATE, MENU_RESTART, MENU_QUIT, MENU_CLOSE,
       MENU_RS_ON, MENU_RS_SPEED, MENU_RS_SPEED_Y, MENU_DEADZONE, MENU_MOUSE_CAM, MENU_KEYS, MENU_PAD, MENU_SWAP_OC, MENU_PROMPTS, MENU_PC_TYPING, MENU_LOCKON, MENU_TOUCH_COLOR, MENU_TOUCH_ALPHA, MENU_CONTROLS_BACK,
       MENU_TEST_TICKS, MENU_TEST_LOGIC, MENU_TESTS_BACK,
       MENU_FRAME_RATE, MENU_FPS_FIXES, MENU_FPS_COUNTER, MENU_RESOLUTION, MENU_CROP, MENU_RENDER_SCALE, MENU_D3D_SCALE, MENU_FXAA, MENU_TEX_SCALE, MENU_AUTO_HDR, MENU_RENDERER, MENU_DRAW_DIST, MENU_VERTEX_WORK, MENU_INTERP,
       MENU_EXTRACT_MODELS, MENU_LOAD_MODELS, MENU_GRAPHICS_BACK,
       MENU_PLUGIN_FIRST, MENU_PLUGINS_BACK = MENU_PLUGIN_FIRST + MENU_PLUGIN_ROWS,
       MENU_KEY_FIRST, MENU_KEYS_RESET = MENU_KEY_FIRST + 17, MENU_KEYS_BACK,
       MENU_PAD_FIRST, MENU_PAD_RESET = MENU_PAD_FIRST + PADR_N, MENU_PAD_BACK,
       MENU_ITEMS };
enum { MENU_PAGE_MAIN, MENU_PAGE_CONTROLS, MENU_PAGE_TESTS, MENU_PAGE_GRAPHICS, MENU_PAGE_KEYS, MENU_PAGE_PAD, MENU_PAGE_PLUGINS, MENU_PAGE_AUDIO, MENU_PAGE_NETWORK, MENU_PAGE_HUD, MENU_PAGE_RA, MENU_PAGE_RA_LIST, MENU_PAGE_UPDATE };

int menu_page_of(int item);

/* A Plus1.ini switch: when `line` starts with `key` ("plugins_menu="), sets *v (1 for "on", else 0) and returns 1. */
int menu_ini_switch(const char *line, const char *key, int *v);

enum { TOUCH_DEFAULT, TOUCH_WHITE, TOUCH_BLACK, TOUCH_YELLOW, TOUCH_CYAN, TOUCH_PINK, TOUCH_COLORS };
#define TOUCH_ALPHA_MIN     2
#define TOUCH_ALPHA_DEFAULT 3
const char *menu_touch_color_name(int c);
int  menu_touch_color_parse(const char *s);

enum { VOL_MASTER, VOL_MUSIC, VOL_VOICE, VOL_MOVIE, VOL_SFX, VOL_N };   /* in the AUDIO page's order (MENU_MASTER_VOL..) */
#define VOL_STEPS 10
enum { ATT_OFF, ATT_ON, ATT_MODES };
#define ATT_DEFAULT ATT_OFF   /* off unless Plus1.ini says attenuation=on */

enum { RES_960x544, RES_1280x720, RES_1920x1080, RES_2560x1440, RES_3840x2160, RES_FULLSCREEN, RES_MODES };
#define RES_DEFAULT RES_1920x1080
const char *menu_res_name(int mode);
int  menu_res_size(int mode, int *w, int *h);
int  menu_res_parse(const char *s);

enum { REN_D3D11, REN_GL, REN_SOFTWARE, REN_MENU_CHOICES = 2 };

enum { RS_NATIVE, RS_720P, RS_1080P, RS_1440P, RS_4K, RS_CHOICES };
#define D3D_SCALE_MAX 8        /* D3D11 SCALE: the Direct3D 11 renderer at 1x to 8x the PSP's 480x272 */
int         menu_render_scale_rows(int rs);
const char *menu_render_scale_name(int rs);
const char *menu_render_scale_key(int rs);             /* Plus1.ini's render_scale= */
int         menu_render_scale_parse(const char *s);    /* RS_NATIVE for what is none of them */
const char *menu_ren_key(int r);

/* SPEECH BUBBLES (speech_bubbles=, bubble_size.h), in percent: 100, 90 .. 30, 25, 20. */
int         menu_bubbles_parse(const char *s);         /* the nearest choice; 100 for what is no number */
int         menu_bubbles_step(int pct, int dir);       /* dir -1 smaller, 1 larger, 0 the next smaller one, round */
/* HUD SIZE (hud_size=, hud_size.h), in percent: 100, 95 .. 50. The same way. */
int         menu_hud_parse(const char *s);
int         menu_hud_step(int pct, int dir);
int  menu_ren_parse(const char *s);

/* BUTTON PROMPTS (button_prompts=): what is in use, or always the same. */
enum { PROMPTS_AUTO, PROMPTS_XBOX, PROMPTS_PS, PROMPTS_SWITCH, PROMPTS_DECK, PROMPTS_KEYS, PROMPTS_N };
const char *menu_prompts_key(int p);
int         menu_prompts_parse(const char *s);         /* PROMPTS_AUTO for what is none of them */
int         menu_prompts_kind(int p, int in_use);      /* the IC_* to show when in_use (an IC_*) is what the player uses */

#define MENU_RS_STEPS 5
#define MENU_DZ_STEPS 7

enum {
    MFX_OPENED      = 1 << 0,
    MFX_FPS_FIXES   = 1 << 5,
    MFX_CLOSED      = 1 << 1,
    MFX_FPS_CHANGED = 1 << 2,
    MFX_SHOW_FPS    = 1 << 3,
    MFX_RS_SPEED    = 1 << 4,
    MFX_RES_CHANGED = 1 << 6,
    MFX_RESTART     = 1 << 7,
    MFX_RENDERER    = 1 << 9,
    MFX_AUDIO       = 1 << 10,
    MFX_FONT        = 1 << 12,
    MFX_SWAP_OC     = 1 << 13,   /* CIRCLE/CROSS or BUTTON PROMPTS */
    MFX_TOUCH       = 1 << 14,
    MFX_RS_ON       = 1 << 15,
    MFX_TESTS       = 1 << 16,
    MFX_DRAW_DIST   = 1 << 17,
    MFX_RENDER_SCALE = 1 << 18, /* a picture setting changed (render_scale, d3d_scale, fxaa, crop, auto_hdr, bubbles, hud_size, multipliers, timer): save them;
                                   the scales and Auto HDR count from the next start, FXAA, the crop, the speech bubbles and the HUD at once
                                   (no MFX bit is free for each) */
    MFX_VERTEX      = 1 << 19,
    MFX_QUIT        = 1 << 20,
    MFX_LOAD_MODELS = 1 << 22,
    MFX_EXTRACT     = 1 << 21,
    MFX_DEADZONE    = 1 << 23,
    MFX_MOUSE_CAM   = 1 << 24,
    MFX_KEY_WAIT    = 1 << 25,

    MFX_PAD         = 1 << 8,   /* the controller's bindings (pad) changed: use and save them */

    MFX_PSN_MISSIONS = 1 << 27,
    MFX_KEYS        = 1 << 26,  /* the keyboard's bindings (keys) changed, cleared or back to the defaults: use and save them */
    MFX_PLUGINS     = 1 << 29,
    MFX_PLUGIN_PAGE = 1 << 11,
    MFX_INTERP      = 1 << 30,
    MFX_VOICES      = 1 << 28,  /* en_voices changed: English voices on or off (the next movie on), save it */
};

/* SETTINGS > NETWORK changed something: net_changed says which item (MENU_NET_SERVER,
   MENU_NET_ACCOUNT, MENU_NET_PASSWORD (the account of the Internet server shown),
   MENU_NET_HOST_PORT, MENU_NET_JOIN, MENU_NET_SAVED with net_action and net_target); the caller saves it.
   SETTINGS > RETROACHIEVEMENTS uses it too: MENU_RA_SIGN (sign in or out), and MENU_RA_USER, MENU_RA_PASSWORD (typed: nothing to do), and SETTINGS > UPDATES: MENU_UPD_GO, MENU_UPD_AUTO. Bit 31: every other bit is taken. */
#define MFX_NETWORK ((int)0x80000000u)

#define NET_TEXT  64   /* an address field, NUL included */
#define NET_SAVED 8    /* saved servers (OC_SAVED_SERVERS) */
#define NET_NAME  24   /* a saved server's name, NUL included (OC_SERVER_NAME) */
#define NET_ACCOUNT 17 /* an account name, NUL included (OC_ACCOUNT) */
enum { NET_ACT_NAME = 1, NET_ACT_DELETE };   /* net_action, with net_changed == MENU_NET_SAVED */

#define FPS_60_EXPERIMENTAL  61
#define FPS_120_EXPERIMENTAL 121

/* One achievement for SETTINGS > RETROACHIEVEMENTS > ACHIEVEMENTS (achievements.c). */
typedef struct { const char *title, *desc, *progress; unsigned points; int unlocked; int id; } menu_ra_row;   /* id: for ra_badge */

typedef struct {
    int      open;
    int      sel;
    int      page;
    int      fps;
    int      fps120;      /* 120 can be chosen: only as 60 with blended pictures between (set by the caller). The game itself
                             crashes at 120: it draws models whose animation it has freed (seen in the first mission) */
    int      fps_fixes;
    int      interp;
    int      show_fps;
    int      rs_step;
    int      rs_step_y;
    int      rs_on;
    int      deadzone;
    int      mouse_cam;
    int      pc_typing;   /* typing on the PC keyboard goes into the game's own keyboard (on by default) */
    int      lockon;      /* ENHANCED LOCK ON: a lock-on released while locked stays on the enemy (off by default) */
    pad_binds pad;        /* CONTROLS > CONTROLLER: the controller's buttons (pad_bind.h) */
    int      pad_col;     /* the page's picked input of a row: 0 the first, 1 the second */
    int      pad_wait;    /* the row waiting for a press, 0 = none (menu_pad_step) */
    int      pad_wait_free; /* every button was released since: the next press is taken */
    int      pad_wait_n;  /* steps waited */
    int      pad_msg;     /* steps the "needs a button" message still shows */
    int      prompts;     /* BUTTON PROMPTS: PROMPTS_AUTO, or always the same */
    int      kind;        /* the prompts shown (icons.h's IC_*), and the controller's own: the CONTROLLER page. Both set by the caller */
    int      pad_kind;
    int      touch;       /* worked with a finger: no buttons to name (set by the caller) */
    int      psn_missions;
    int      plugin_n;
    int      plugin_first;
    const char *(*plugin_label)(int i);
    int      (*plugin_enabled)(int i);
    int      plugin_changed;
    int      (*plugin_has_settings)(int i);
    int      plugin_settings;
    int      plugin_mode;
    int      key_wait;
    int      key_col;     /* KEYBOARD/MOUSE's picked key of a row: 0 the first, 1 the second */
    int      key_msg;     /* steps the "need a key" message still shows */
    key_binds keys;       /* CONTROLS > KEYBOARD/MOUSE: the keys and mouse buttons (key_bind.h) */
    int      draw_dist;
    int      gpu_vertex;
    int      test_ticks;
    int      test_logic;
    int      res;
    int      renderer;
    int      renderer_now;
    int      render_scale;
    int      render_scale_now;
    int      d3d_scale;        /* D3D11 SCALE, 1..D3D_SCALE_MAX: the saved choice (the Windows host shows the item) */
    int      d3d_scale_now;    /* the scale running now (set by the caller) */
    int      fxaa;             /* FXAA on the game's picture (the Windows host shows the item where it applies) */
    int      crop;             /* CROP TO 16:9: the top and bottom row off a 16:9 screen for a whole-number scale */
    int      tex_scale;        /* TEXTURE SCALING: the game's textures smoothed to 4x (texscale.c), the saved choice */
    int      tex_scale_now;    /* as it was when the game started (set by the caller) */
    int      bubbles;          /* SPEECH BUBBLES: their size in percent, 100 = the game's own */
    int      hud_size;         /* HUD SIZE: the same for the HUD */
    int      multipliers;      /* MULTIPLIER TEXT: the missions' "Drop Multiplier 200%" is written */
    int      timer;            /* TIMER: a mission's timer is drawn */
    int      hide_hud;         /* HIDE HUD: on until switched off or the game ends, never saved (F4 switches it too) */
    int      auto_hdr;         /* AUTO HDR: Windows' Auto HDR for this exe (its graphics settings entry), the choice */
    int      auto_hdr_now;     /* as it was when the game started (set by the caller) */
    int      vol[VOL_N];
    int      att;
    int      en_voices;    /* AUDIO > ENGLISH VOICES: the US release's English movies and clips (english_voices/) */
    int      en_voices_have; /* english_voices/ is there (set by the caller); without it the item is hidden */
    int      font;
    int      font_n;
    char     font_name[40];
    int      load_models;
    char     model_note[32];
    int      swap_oc;
    int      touch_color;
    int      touch_alpha;
    /* SETTINGS > NETWORK (set by the caller; the menu changes them and reports MFX_NETWORK) */
    char     net_server[NET_TEXT];          /* the Internet server, "host:port" */
    char     net_saved[NET_SAVED][NET_TEXT]; /* servers used before, newest first ("" = none) */
    char     net_saved_name[NET_SAVED][NET_NAME]; /* their names ("" = none) */
    int      net_saved_sel;                 /* the one SAVED SERVERS shows */
    char     net_port[8];                   /* Multi Mode: the host's port (digits) */
    char     net_join[NET_TEXT];            /* Multi Mode: the host's address to join */
    char     net_account[NET_ACCOUNT];      /* the Internet server's account ("" none: a guest) */
    char     net_password[NET_TEXT];        /* its password (shown masked) */
    int      net_show_pw;                   /* editing the password: shown as typed (square / Tab) */
    int      net_changed;                   /* with MFX_NETWORK: the item changed */
    int      net_action;                    /* for MENU_NET_SAVED: NET_ACT_NAME or NET_ACT_DELETE */
    char     net_target[NET_TEXT];          /* for MENU_NET_SAVED: the saved server's address */
    int      net_confirm;                   /* SAVED SERVERS: Select pressed once, again deletes */
    int      net_edit;                      /* the text item being edited, 0 = none */
    char     net_buf[NET_TEXT];             /* its text while editing */
    int      net_caret;
    /* SETTINGS > RETROACHIEVEMENTS (set by the caller, achievements.c) */
    char     ra_user[NET_TEXT];             /* typed; the password is wiped once it was used */
    char     ra_password[NET_TEXT];
    int      ra_in;                         /* signed in: no name and password rows, SIGN OUT (menu_ra_signed_in) */
    char     ra_who[26];                    /* SIGN IN/OUT's value: who, or what is going on */
    char     ra_state[26];                  /* ACHIEVEMENTS' value: "3 OF 40" */
    int      ra_n, ra_first;                /* how many there are; the tab's first one shown */
    int      ra_tab;                        /* RA_ALL.. */
    int      (*ra_row)(int i, menu_ra_row *out);   /* 0: no such row */
    const uint32_t *(*ra_badge)(int id);    /* its picture, 64 x 64 (0xAARRGGBB), or NULL; called for what is on the screen */
    /* SETTINGS > UPDATES (set by the caller, update.h; hidden until it shows it) */
    int      upd_state;                     /* UP_* */
    int      upd_percent;
    int      upd_auto;                      /* asks at every start */
    char     upd_now[24], upd_next[24], upd_why[120];
    const char *upd_notes;                  /* lines */
    uint8_t  hidden[MENU_ITEMS];
    int      view;                          /* the page's first line shown (menu_layout) */
    int      confirm;                       /* RESTART GAME, QUIT GAME or an update's install pressed once: again does it */

    uint32_t prev;
    int      hold;        /* steps up or down has been held; left or right on a slider */
    int      hold_x;
    int      rate;        /* menu_updates per 1/60 s (0 = 1): the repeat stays as fast at 120 */
    uint32_t game_mask;
} menu_state;

void menu_init(menu_state *m, int fps, int show_fps);

void menu_hide(menu_state *m, int item);
void menu_hide_none(menu_state *m);
int  menu_is_hidden(const menu_state *m, int item);

void menu_ra_signed_in(menu_state *m, int in);   /* once a frame; nothing happens while it stays the same */

float menu_rs_speed(const menu_state *m);
float menu_rs_speed_y(const menu_state *m);
int   menu_deadzone_pct(const menu_state *m);
void  menu_set_deadzone_pct(menu_state *m, int pct);
void  menu_set_rs_speed(menu_state *m, float speed);
void  menu_set_rs_speed_y(menu_state *m, float speed);

void  menu_key_done(menu_state *m);
int   menu_key_take(menu_state *m, unsigned vk);   /* the key the waiting row gets: MFX_KEYS, or 0 when it is refused (key_bind.h) */

/* CONTROLS > CONTROLLER, once after each menu_update: raw = the controller inputs held (PADI_BIT). While a
   row waits it takes the first press after every button was released, or gives up after MENU_PAD_WAIT steps
   (60 a second). Returns MFX_*; *taken = the input it took (a mask): the caller keeps that one from the game and
   the menu until it is released. menu_pad_cancel: Esc. */
#define MENU_PAD_WAIT 300
int   menu_pad_step(menu_state *m, uint32_t raw, uint32_t *taken);
void  menu_pad_cancel(menu_state *m);

/* A text item of SETTINGS > NETWORK is being edited: the keyboard types into it (menu_char), the
   pad changes a character (up/down), moves (left/right) and deletes (triangle). */
int   menu_editing(const menu_state *m);
/* A typed character while editing: printable ASCII inserts, MENU_CH_* edit. Returns MFX_*. */
enum { MENU_CH_BACKSPACE = 8, MENU_CH_TAB = 9, MENU_CH_ENTER = 13, MENU_CH_ESCAPE = 27, MENU_CH_DELETE = 127,
       MENU_CH_LEFT = 0x101, MENU_CH_RIGHT, MENU_CH_HOME, MENU_CH_END };
int   menu_char(menu_state *m, int c);

uint32_t menu_inputs_from_psp(uint32_t psp, uint8_t ax, uint8_t ay);
/* The stick for a menu: one direction at a time, the one it is pushed to most; it takes a firm push, and holds until
 * the stick is well on its way back. *dir: kept between calls, 0 at first. ax, ay become all or nothing. */
void menu_stick(int *dir, uint8_t *ax, uint8_t *ay);

int menu_update(menu_state *m, uint32_t held, uint32_t latched);

uint32_t menu_filter_game(menu_state *m, uint32_t psp_buttons);

#define FPS_METER_SAMPLES    256
#define FPS_METER_WINDOW_US  1000000u
#define FPS_METER_REFRESH_US  500000u

typedef struct {
    uint64_t t[FPS_METER_SAMPLES], f[FPS_METER_SAMPLES];
    int      head, n;
    uint64_t refreshed;
    double   value;
} fps_meter;

void   fps_meter_init(fps_meter *fm);
void   fps_meter_sample(fps_meter *fm, uint64_t now_us, uint64_t flips);
double fps_meter_value(const fps_meter *fm);

typedef struct { uint32_t *px; int w, h, layer; } menu_image;

void menu_draw(const menu_state *m, menu_image *img, int game_fps, const char *hotkey);

/* Where the menu draws in a picture of w x h: all of it. */
void menu_box(const menu_state *m, int w, int h, int *x, int *y, int *bw, int *bh);

/* What a mouse did (main.c menu_mouse). */
enum { PTR_MOVE, PTR_LEFT, PTR_RIGHT, PTR_WHEEL_UP, PTR_WHEEL_DOWN };
/* A tap or a click at x, y of a picture of w x h. Returns MFX_*. */
int menu_touch(menu_state *m, int w, int h, int x, int y);
/* The mouse moved there: the row under it is picked. */
void menu_hover(menu_state *m, int w, int h, int x, int y);

/* ---- the layout, for menu_touch, menu_draw (menu_draw.c) and the tests; in the PSP's 480x272 ---- */
#define MENU_LEFT_X   12.0f     /* the categories */
#define MENU_LEFT_W   118.0f
#define MENU_RIGHT_X  136.0f    /* the page */
#define MENU_RIGHT_W  332.0f
#define MENU_BODY_Y   33.0f
#define MENU_BODY_H   182.0f
#define MENU_ROWS_Y   (MENU_BODY_Y + 19.0f)
#define MENU_ROW_H    13.0f
#define MENU_LINES    12        /* lines of a page shown at once: more scroll */
#define MENU_VALUE_X  (MENU_RIGHT_X + 152.0f)
#define MENU_VALUE_W  166.0f    /* to the scroll bar */
#define MENU_COL2_X   (MENU_VALUE_X + 84.0f)   /* CONTROLLER and KEYBOARD/MOUSE: the second input */
#define MENU_TABS_Y   (MENU_BODY_Y + 17.0f)
#define MENU_TAB_W    84.0f
#define MENU_TAB_H    14.0f
#define MENU_CARDS_Y  (MENU_TABS_Y + 18.0f)
#define MENU_CARD_H   24.0f
#define MENU_SLIDER_W 96.0f
#define MENU_FPS_W    52.0f     /* FRAME RATE: a place for each of 30, 60 and 120 */

typedef struct { int item; const char *head; } menu_line;   /* a row, or (item < 0) a heading */
#define MENU_MAX_LINES 40
int menu_layout(const menu_state *m, menu_line *out);        /* the page's lines: how many */
int menu_view(const menu_state *m);                          /* the first one shown, the picked one in sight */
/* The page at the right: m's own, or on the main page the picked category's. 1 when it is only a preview. */
int menu_right(const menu_state *m, menu_state *out);
/* An item's place, 0 when it is not on the screen. */
int menu_item_rect(const menu_state *m, int item, float *x, float *y, float *w, float *h);

enum { MK_NONE, MK_SWITCH, MK_SLIDER, MK_CHOICE, MK_TEXT, MK_PAGE, MK_ACTION, MK_INPUTS };
int menu_kind(const menu_state *m, int item);
int menu_slider(const menu_state *m, int item, float *at);   /* its value 0..1; 0 when it is no slider */

int         menu_opens_page(int item);                       /* MENU_PAGE_*, or -1 */
int         menu_page_item(const menu_state *m, int page);   /* the item that opens it */
int         menu_is_password(int item);
int         menu_plugin_at(const menu_state *m, int row);    /* PLUGINS' row: the plugin, or -1 */
int         menu_plugin_count(const menu_state *m);
int         menu_ra_count(const menu_state *m, int tab);
int         menu_ra_at(const menu_state *m, int i, menu_ra_row *out);   /* the tab's i-th one */
/* SAVED SERVERS: the choices, the picked one, whether it is the extra "find on LAN" one, its address. */
int         menu_saved_pick(const menu_state *m, int *extra, const char **addr);
void fps_draw(const fps_meter *fm, menu_image *img);

void fps_draw_both(const fps_meter *fm, const fps_meter *shown, menu_image *img);

void menu_text(menu_image *img, int x, int y, const char *s, uint32_t rgb);
int  menu_text_width(const char *s);

#endif
