/* The game's window on Linux: an SDL3 window with an OpenGL 3.3
 * core context, in place of Windows' own window and WGL (gl_wgl.c). SDL3 is loaded at run time
 * (sdl_dyn.h), as for the controllers and the sound, so the build needs no SDL headers: the few
 * functions and values used are declared here (SDL 3.x keeps them stable).
 *
 * gl_platform_init makes the window hidden, with its context, so the renderer can start before
 * the window is shown; win_sdl_show shows it at the resolution the game asks for.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef _WIN32

#include "win_sdl.h"
#include "touch.h"
#include "menu.h"
#include "gl_ge.h"
#include "gl_load.h"
#include "sdl_dyn.h"
#include "winkeys.h"
#include "alt_enter.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct SDL_Window SDL_Window;
typedef void *SDL_GLContext;
typedef void (*SDL_FunctionPointer)(void);
typedef union { uint32_t type; uint8_t pad[128]; } SDL_Event;   /* SDL_Event is 128 bytes; its type first */

#define SDL_INIT_VIDEO                 0x00000020u
#define SDL_WINDOW_FULLSCREEN          0x0000000000000001ull
#define SDL_WINDOW_OPENGL              0x0000000000000002ull
#define SDL_WINDOW_HIDDEN              0x0000000000000008ull
#define SDL_WINDOW_RESIZABLE           0x0000000000000020ull
#define SDL_WINDOW_MAXIMIZED           0x0000000000000080ull
#define SDL_WINDOWPOS_CENTERED         0x2FFF0000
#define SDL_GL_DOUBLEBUFFER            5
#define SDL_GL_CONTEXT_MAJOR_VERSION   17
#define SDL_GL_CONTEXT_MINOR_VERSION   18
#define SDL_GL_CONTEXT_PROFILE_MASK    20
#define SDL_GL_CONTEXT_PROFILE_CORE    0x0001
#define SDL_EVENT_QUIT                 0x100
#define SDL_EVENT_WINDOW_FOCUS_GAINED  0x20E
#define SDL_EVENT_WINDOW_FOCUS_LOST    0x20F   /* (SDL_events.h: FOCUS_GAINED + 1) */
#define SDL_EVENT_KEY_DOWN             0x300
#define SDL_EVENT_KEY_UP               0x301
#define SDL_EVENT_TEXT_INPUT           0x303   /* SDL_TextInputEvent: its UTF-8 text pointer at offset 24 */
#define SDL_EVENT_WINDOW_SHOWN         0x202
#define SDL_EVENT_WINDOW_HIDDEN        0x203
#define SDL_EVENT_WINDOW_EXPOSED       0x204
#define SDL_EVENT_WINDOW_MINIMIZED     0x209
#define SDL_EVENT_WINDOW_MAXIMIZED     0x20A
#define SDL_EVENT_WINDOW_RESTORED      0x20B
#define SDL_EVENT_WINDOW_OCCLUDED      0x216
#define SDL_EVENT_MOUSE_MOTION         0x400
#define SDL_EVENT_MOUSE_BUTTON_DOWN    0x401
#define SDL_EVENT_MOUSE_BUTTON_UP      0x402
#define SDL_EVENT_MOUSE_WHEEL          0x403
#define SDL_EVENT_FINGER_DOWN          0x700   /* then UP, MOTION, CANCELED. SDL_TouchFingerEvent: the finger (offset 24), x and y (32, 36) as parts of the window */
/* SDL_MouseMotionEvent and SDL_MouseButtonEvent: x (offset 28) and y (32), floats in window units; the
 * button (24: 1 left, 2 middle, 3 right, 4 and 5 the side ones); a motion's way (36, 40). SDL_MouseWheelEvent: y (28), up is positive. */
#define MOUSE_OFF_BUTTON 24
#define MOUSE_OFF_X      28
#define MOUSE_OFF_Y      32
#define MOUSE_OFF_DX     36
#define MOUSE_OFF_DY     40
#define TEXT_OFF_TEXT   24
/* SDL_KeyboardEvent (SDL_events.h): type, reserved, timestamp (8), windowID, which, scancode,
 * key (offset 28), mod (32), raw (34), down (36), repeat (37) */
#define KEY_OFF_KEY     28
#define KEY_OFF_MOD     32
#define KEY_OFF_REPEAT  37
#define SDL_KMOD_CTRL   0x00C0u   /* left or right (SDL_keycode.h) */
#define SDL_KMOD_ALT    0x0300u   /* left or right; AltGr is another one (SDL_KMOD_MODE) */

static struct {
    bool          (*InitSubSystem)(uint32_t);
    const char   *(*GetError)(void);
    bool          (*GL_SetAttribute)(int, int);
    SDL_Window   *(*CreateWindow)(const char *, int, int, uint64_t);
    SDL_GLContext (*GL_CreateContext)(SDL_Window *);
    bool          (*GL_MakeCurrent)(SDL_Window *, SDL_GLContext);
    SDL_FunctionPointer (*GL_GetProcAddress)(const char *);
    bool          (*GL_SetSwapInterval)(int);
    bool          (*GL_SwapWindow)(SDL_Window *);
    bool          (*ShowWindow)(SDL_Window *);
    bool          (*SetWindowSize)(SDL_Window *, int, int);
    bool          (*SetWindowPosition)(SDL_Window *, int, int);
    bool          (*SetWindowFullscreen)(SDL_Window *, bool);
    bool          (*SetWindowTitle)(SDL_Window *, const char *);
    bool          (*GetWindowSizeInPixels)(SDL_Window *, int *, int *);
    bool          (*GetWindowSize)(SDL_Window *, int *, int *);
    bool          (*PollEvent)(SDL_Event *);
    bool          (*StartTextInput)(SDL_Window *);
    bool          (*SetHint)(const char *, const char *);
    bool          (*MinimizeWindow)(SDL_Window *);
    bool          (*RestoreWindow)(SDL_Window *);
    bool          (*SyncWindow)(SDL_Window *);
    uint64_t      (*GetWindowFlags)(SDL_Window *);
    bool          (*PushEvent)(SDL_Event *);
    uint32_t      (*GetWindowID)(SDL_Window *);
    bool          (*SetWindowRelativeMouseMode)(SDL_Window *, bool);
    bool          (*StopTextInput)(SDL_Window *);
    uint32_t      (*GetPrimaryDisplay)(void);
    bool          (*GetDisplayBounds)(uint32_t, int *);     /* an SDL_Rect: x, y, w, h */
} V;

static HMODULE       g_dll;
static SDL_Window   *g_win;
static SDL_GLContext g_ctx;
static int           g_shown;
/* minimized, hidden or fully covered (SDL's window events): frames are not handed to the window
 * system then, as Windows skips drawing a minimized window (present.c), so the game keeps going */
static int           g_unseen;
static char g_title[200];   /* the last title (the game's counters): the minimize test logs it */

static int load(void) {
    if (g_dll) return 0;
    g_dll = sdl_dyn_open();
    if (!g_dll) { fprintf(stderr, "window: no %s (SDL3): no window\n", SDL_DYN_NAME); return -1; }
#define GET(f, name) do { *(FARPROC *)&V.f = GetProcAddress(g_dll, name); \
        if (!V.f) { fprintf(stderr, "window: SDL3 lacks %s\n", name); return -1; } } while (0)
    GET(InitSubSystem, "SDL_InitSubSystem");   GET(GetError, "SDL_GetError");
    GET(GL_SetAttribute, "SDL_GL_SetAttribute"); GET(CreateWindow, "SDL_CreateWindow");
    GET(GL_CreateContext, "SDL_GL_CreateContext"); GET(GL_MakeCurrent, "SDL_GL_MakeCurrent");
    GET(GL_GetProcAddress, "SDL_GL_GetProcAddress"); GET(GL_SetSwapInterval, "SDL_GL_SetSwapInterval");
    GET(GL_SwapWindow, "SDL_GL_SwapWindow");   GET(ShowWindow, "SDL_ShowWindow");
    GET(SetWindowSize, "SDL_SetWindowSize");   GET(SetWindowPosition, "SDL_SetWindowPosition");
    GET(SetWindowFullscreen, "SDL_SetWindowFullscreen"); GET(SetWindowTitle, "SDL_SetWindowTitle");
    GET(GetWindowSizeInPixels, "SDL_GetWindowSizeInPixels"); GET(GetWindowSize, "SDL_GetWindowSize"); GET(PollEvent, "SDL_PollEvent");
    GET(StartTextInput, "SDL_StartTextInput"); GET(SetHint, "SDL_SetHint");
    GET(MinimizeWindow, "SDL_MinimizeWindow"); GET(RestoreWindow, "SDL_RestoreWindow"); GET(SyncWindow, "SDL_SyncWindow");
    GET(GetWindowFlags, "SDL_GetWindowFlags"); GET(PushEvent, "SDL_PushEvent"); GET(GetWindowID, "SDL_GetWindowID");
#undef GET
    *(FARPROC *)&V.SetWindowRelativeMouseMode = GetProcAddress(g_dll, "SDL_SetWindowRelativeMouseMode");
    *(FARPROC *)&V.StopTextInput = GetProcAddress(g_dll, "SDL_StopTextInput");
    *(FARPROC *)&V.GetPrimaryDisplay = GetProcAddress(g_dll, "SDL_GetPrimaryDisplay");
    *(FARPROC *)&V.GetDisplayBounds = GetProcAddress(g_dll, "SDL_GetDisplayBounds");
    return 0;
}

static void *get_proc(const char *name) {
    SDL_FunctionPointer f = V.GL_GetProcAddress(name);
    void *p;
    memcpy(&p, &f, sizeof p);
    return p;
}

int gl_platform_init(void) {
    if (load() != 0) return -1;
#ifdef __ANDROID__
    V.SetHint("SDL_TOUCH_MOUSE_EVENTS", "0");         /* fingers are fingers (touch.h) */
    V.SetHint("SDL_ANDROID_TRAP_BACK_BUTTON", "1");   /* a key: the menu */
    V.SetHint("SDL_ORIENTATIONS", "LandscapeLeft LandscapeRight");
#endif
    if (!V.InitSubSystem(SDL_INIT_VIDEO)) { fprintf(stderr, "window: SDL video: %s\n", V.GetError()); return -1; }
#ifdef PSP2I_GLES
    V.GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    V.GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    V.GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, 0x0004 /* ES */);
#else
    V.GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    V.GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    V.GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif
    V.GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
#ifdef __ANDROID__
    g_win = V.CreateWindow(WIN_SDL_TITLE, 960, 544, SDL_WINDOW_OPENGL | SDL_WINDOW_FULLSCREEN);
#else
    g_win = V.CreateWindow(WIN_SDL_TITLE, 960, 544, SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN | SDL_WINDOW_RESIZABLE);
#endif
    if (!g_win) { fprintf(stderr, "window: %s\n", V.GetError()); return -1; }
    g_ctx = V.GL_CreateContext(g_win);
    if (!g_ctx || !V.GL_MakeCurrent(g_win, g_ctx)) { fprintf(stderr, "gl: no OpenGL context: %s\n", V.GetError()); return -1; }
    const int missing = gl_load(get_proc);
    if (missing) { fprintf(stderr, "gl: %d entry points missing\n", missing); return -1; }
    V.GL_SetSwapInterval(0);
    return 0;
}

int gl_platform_attach(void *window) {
    if (!g_ctx || !window || window != (void *)g_win) return -1;
    return V.GL_MakeCurrent(g_win, g_ctx) ? 0 : -1;
}

static int  g_shots;
static char g_shot_prefix[700];
void gl_platform_shot(const char *prefix, int frames) {
    snprintf(g_shot_prefix, sizeof g_shot_prefix, "%s", prefix);
    g_shots = frames;
}
static void shot_now(void) {   /* as gl_wgl.c: the shown frame, as a PPM */
    int w = 0, h = 0;
    if (!V.GetWindowSizeInPixels(g_win, &w, &h) || w <= 0 || h <= 0) return;
    unsigned char *px = (unsigned char *)malloc((size_t)w * h * 4);
    if (!px) return;
    GLint pbo = 0;
    glGetIntegerv(0x88ED, &pbo);
    if (pbo) glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    if (pbo) glBindBuffer(GL_PIXEL_PACK_BUFFER, (GLuint)pbo);
    char path[760];
    snprintf(path, sizeof path, "%s_%d.ppm", g_shot_prefix, g_shots);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", w, h);
        for (int y = h - 1; y >= 0; y--)
            for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, f);
        fclose(f);
        fprintf(stderr, "dump: shown frame -> %s (%dx%d)\n", path, w, h);
    }
    free(px);
}

void gl_platform_swap(void) {
    if (!g_win || !g_shown) return;
    if (g_shots > 0) { shot_now(); g_shots--; }
    if (__atomic_load_n(&g_unseen, __ATOMIC_RELAXED)) return;
    V.GL_SwapWindow(g_win);
}
void gl_platform_release(void) { if (g_win) V.GL_MakeCurrent(g_win, NULL); }
int  gl_platform_bind(void) { return g_win && V.GL_MakeCurrent(g_win, g_ctx) ? 0 : -1; }

void *win_sdl_window(void) { return g_win; }

/* A maximized window back to a plain one (as Windows' window_apply_res), waited for: it would keep the
 * maximized size, fullscreen too on X11 (seen in WSL). */
static void unmaximize(void) {
    if (!g_shown || !(V.GetWindowFlags(g_win) & SDL_WINDOW_MAXIMIZED)) return;
    V.RestoreWindow(g_win);
    V.SyncWindow(g_win);
}

void win_sdl_show(int w, int h, int fullscreen) {
    if (!g_win) return;
    unmaximize();
    if (fullscreen) V.SetWindowFullscreen(g_win, true);
    else {
        V.SetWindowFullscreen(g_win, false);
        V.SetWindowSize(g_win, w, h);
        V.SetWindowPosition(g_win, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
    V.ShowWindow(g_win);
    g_shown = 1;
    /* typed characters, as Windows' WM_CHAR (names, chat, the Multi Mode address); never an
     * on-screen keyboard popping up for it (Steam Deck: not checked yet) */
#ifndef __ANDROID__
    V.SetHint("SDL_ENABLE_SCREEN_KEYBOARD", "0");
    V.StartTextInput(g_win);
#endif
}

void win_sdl_title(const char *title) { if (g_win) V.SetWindowTitle(g_win, title); snprintf(g_title, sizeof g_title, "%s", title); }

int win_sdl_small_screen(int w, int h) {
    const char *deck = getenv("SteamDeck");
    int r[4] = { 0 };
    if (deck && deck[0] == '1') return 1;
    if (!g_win || !V.GetPrimaryDisplay || !V.GetDisplayBounds || !V.GetDisplayBounds(V.GetPrimaryDisplay(), r)) return 0;
    return r[2] < w || r[3] < h;
}

int win_sdl_size(int *w, int *h) {
    *w = *h = 0;
    return g_win && V.GetWindowSizeInPixels(g_win, w, h) && *w > 0 && *h > 0 ? 0 : -1;
}

/* An SDL keycode (SDL_keycode.h) as Windows' key number (winkeys.h): the names in KEYS and in
 * Plus1.ini's key_*= mean the same keys on both systems. 0: a key the game has no name for. */
static unsigned vk_of(uint32_t k) {
    if (k >= 0x61 && k <= 0x7A) return k - 0x20;                       /* a..z: 'A'..'Z' */
    if (k >= 0x30 && k <= 0x39) return k;                              /* 0..9 */
    if (k >= 0x4000003Au && k <= 0x40000045u) return VK_F1 + (k - 0x4000003Au);        /* F1..F12 */
    if (k >= 0x40000068u && k <= 0x40000073u) return VK_F1 + 12 + (k - 0x40000068u);   /* F13..F24 */
    if (k >= 0x40000059u && k <= 0x40000061u) return VK_NUMPAD0 + 1 + (k - 0x40000059u);  /* keypad 1..9 */
    switch (k) {
    case 0x0D: case 0x40000058u: return VK_RETURN;   /* Enter, keypad Enter */
    case 0x4000011Au: return VK_BROWSER_BACK;        /* Android's Back */
    case 0x1B: return VK_ESCAPE;      case 0x08: return VK_BACK;        case 0x09: return VK_TAB;
    case 0x20: return VK_SPACE;       case 0x7F: return VK_DELETE;
    case 0x4000004Fu: return VK_RIGHT; case 0x40000050u: return VK_LEFT;
    case 0x40000051u: return VK_DOWN;  case 0x40000052u: return VK_UP;
    case 0x400000E1u: case 0x400000E5u: return VK_SHIFT;
    case 0x400000E0u: case 0x400000E4u: return VK_CONTROL;
    case 0x40000039u: return VK_CAPITAL;
    case 0x40000049u: return VK_INSERT; case 0x4000004Au: return VK_HOME; case 0x4000004Du: return VK_END;
    case 0x4000004Bu: return VK_PRIOR;  case 0x4000004Eu: return VK_NEXT;
    case 0x40000062u: return VK_NUMPAD0; case 0x40000063u: return VK_DECIMAL;
    case 0x40000054u: return VK_DIVIDE;  case 0x40000055u: return VK_MULTIPLY;
    case 0x40000056u: return VK_SUBTRACT; case 0x40000057u: return VK_ADD;
    case 0x3B: return VK_OEM_1;  case 0x3D: return VK_OEM_PLUS;  case 0x2C: return VK_OEM_COMMA;
    case 0x2D: return VK_OEM_MINUS; case 0x2E: return VK_OEM_PERIOD; case 0x2F: return VK_OEM_2;
    case 0x60: return VK_OEM_3;  case 0x5B: return VK_OEM_4;  case 0x5C: return VK_OEM_5;
    case 0x5D: return VK_OEM_6;  case 0x27: return VK_OEM_7;
    }
    return 0;
}

static uint8_t g_down[256];   /* keys held, so a lost focus lets them all go (nothing stays pressed) */
static alt_enter g_ae;

/* UTF-8 to code points, each as Windows' WM_CHAR (the game's text takes the BMP) */
static void text_chars(const char *t, void (*key)(unsigned msg, unsigned vk, int repeat)) {
    const unsigned char *p = (const unsigned char *)t;
    while (p && *p) {
        unsigned c = *p++, more = 0;
        if (c >= 0xF0) { c &= 0x07; more = 3; } else if (c >= 0xE0) { c &= 0x0F; more = 2; } else if (c >= 0xC0) { c &= 0x1F; more = 1; }
        for (; more && (*p & 0xC0) == 0x80; more--) c = c << 6 | (*p++ & 0x3F);
        if (!more && c >= 0x20 && c != 0x7F && c <= 0xFFFF) key(WM_CHAR, c, 0);
    }
}

#ifndef PSP2I_PROD
/* PSP2I_TEST_MINIMIZE=<from_ms>:<to_ms>: the window minimized <from_ms> after the first event pump
 * and restored at <to_ms> (tests: a minimized window, without anyone clicking) */
static long g_pumps, g_min_from = -1, g_min_to = -1;
static uint64_t g_pump0, g_next_note;
static void test_window_event(uint32_t type) {   /* SDL_WindowEvent: its window ID at offset 16 */
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    const uint32_t id = V.GetWindowID(g_win);
    memcpy(ev.pad + 16, &id, sizeof id);
    if (!V.PushEvent(&ev)) fprintf(stderr, "window: test: the event was not taken: %s\n", V.GetError());
}
/* PSP2I_TEST_KEYS=<ms>:<text>;<ms>:<text>...: at each time after the first event pump, the text as
 * SDL text events, one character a pump; '~' is the Enter key, '^' Backspace (tests: typing without
 * anyone at the keyboard, through the same events as a real one) */
static char g_tk[512];
static size_t g_tk_at;
static long g_tk_ms = -1;
static char g_tk_char[2];
static void test_key(uint32_t type, uint32_t k) {   /* SDL_KeyboardEvent: key at 28, down at 36 */
    SDL_Event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = type;
    memcpy(ev.pad + KEY_OFF_KEY, &k, sizeof k);
    ev.pad[36] = type == SDL_EVENT_KEY_DOWN;
    V.PushEvent(&ev);
}
static void test_keys_step(uint64_t t) {
    if (g_tk_ms < 0) {   /* the next item */
        const char *s = g_tk + g_tk_at;
        if (!*s) return;
        char *end;
        const long ms = strtol(s, &end, 10);
        if (*end != ':') { g_tk[g_tk_at] = 0; return; }
        g_tk_ms = ms;
        g_tk_at = (size_t)(end + 1 - g_tk);
    }
    if (t < (uint64_t)g_tk_ms) return;
    const char c = g_tk[g_tk_at];
    if (!c || c == ';') { g_tk_ms = -1; if (c) g_tk_at++; return; }
    g_tk_at++;
    if (c == '~' || c == '^') {
        const uint32_t k = c == '~' ? 0x0D : 0x08;
        test_key(SDL_EVENT_KEY_DOWN, k);
        test_key(SDL_EVENT_KEY_UP, k);
    } else {
        SDL_Event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = SDL_EVENT_TEXT_INPUT;
        g_tk_char[0] = c;
        const char *p = g_tk_char;   /* read before the next pump: one character a pump */
        memcpy(ev.pad + TEXT_OFF_TEXT, &p, sizeof p);
        V.PushEvent(&ev);
    }
    fprintf(stderr, "window: test: key %c at %llu ms\n", c, (unsigned long long)t);
}
#endif
static uint64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

static void (*g_finger)(int what, int64_t id, float x, float y);
void win_sdl_on_touch(void (*finger)(int what, int64_t id, float x, float y)) { g_finger = finger; }
void win_sdl_typing(int on) {
#ifdef __ANDROID__
    static int was;
    if (!g_win || on == was) return;
    was = on;
    if (on) V.StartTextInput(g_win); else if (V.StopTextInput) V.StopTextInput(g_win);
#else
    (void)on;                                          /* a real keyboard: always */
#endif
}
static void finger_event(const SDL_Event *e) {
    static const int WHAT[4] = { TOUCH_DOWN, TOUCH_UP, TOUCH_MOVE, TOUCH_UP };
    int64_t id;
    float x, y;
    int w = 0, h = 0;
    memcpy(&id, e->pad + 24, sizeof id);
    memcpy(&x, e->pad + 32, sizeof x);
    memcpy(&y, e->pad + 36, sizeof y);
    if (V.GetWindowSizeInPixels(g_win, &w, &h)) g_finger(WHAT[e->type - SDL_EVENT_FINGER_DOWN], id, x * (float)w, y * (float)h);
}

static int   g_held;                /* the mouse is the camera's */
static float g_moved_x, g_moved_y;
void win_sdl_mouse_hold(int on) {
    if (!g_win || !V.SetWindowRelativeMouseMode || on == g_held) return;
    g_held = V.SetWindowRelativeMouseMode(g_win, on != 0) && on;
    g_moved_x = g_moved_y = 0.0f;
}
int win_sdl_mouse_moved(int *dx, int *dy) {     /* whole steps; the rest stays for the next call */
    *dx = (int)g_moved_x; *dy = (int)g_moved_y;
    g_moved_x -= (float)*dx; g_moved_y -= (float)*dy;
    return g_held;
}

static void (*g_mouse)(int what, int x, int y);
static void (*g_button)(unsigned vk, int down, int x, int y);
void win_sdl_on_mouse(void (*mouse)(int what, int x, int y), void (*button)(unsigned vk, int down, int x, int y)) { g_mouse = mouse; g_button = button; }
static void mouse_event(const SDL_Event *e) {
    static float x, y;
    float v;
    int w = 0, h = 0, pw = 0, ph = 0, what = PTR_MOVE;
    unsigned vk = 0;
    if (e->type == SDL_EVENT_MOUSE_WHEEL) {
        memcpy(&v, e->pad + MOUSE_OFF_X, sizeof v);
        if (v == 0.0f) return;
        what = v > 0.0f ? PTR_WHEEL_UP : PTR_WHEEL_DOWN;
    } else {
        memcpy(&x, e->pad + MOUSE_OFF_X, sizeof x);
        memcpy(&y, e->pad + MOUSE_OFF_Y, sizeof y);
        if (e->type != SDL_EVENT_MOUSE_MOTION) {
            static const uint8_t VK[6] = { 0, VK_LBUTTON, VK_MBUTTON, VK_RBUTTON, VK_XBUTTON1, VK_XBUTTON2 };
            const unsigned b = (unsigned char)e->pad[MOUSE_OFF_BUTTON];
            if (b < 1 || b > 5) return;
            vk = VK[b];
        } else if (g_held) {
            memcpy(&v, e->pad + MOUSE_OFF_DX, sizeof v); g_moved_x += v;
            memcpy(&v, e->pad + MOUSE_OFF_DY, sizeof v); g_moved_y += v;
            return;
        }
    }
    if (!V.GetWindowSize(g_win, &w, &h) || !V.GetWindowSizeInPixels(g_win, &pw, &ph) || w <= 0 || h <= 0) return;
    if (g_finger && (vk == VK_LBUTTON || (!vk && e->type == SDL_EVENT_MOUSE_MOTION))) {
        static int down;
        const int now = vk ? e->type == SDL_EVENT_MOUSE_BUTTON_DOWN : down;
        if (vk || down) g_finger(!vk ? TOUCH_MOVE : now ? TOUCH_DOWN : TOUCH_UP, 1, x * (float)pw / (float)w, y * (float)ph / (float)h);
        down = now;
        return;
    }
    const int px = (int)(x * (float)pw / (float)w), py = (int)(y * (float)ph / (float)h);
    if (vk) {
        g_down[vk] = e->type == SDL_EVENT_MOUSE_BUTTON_DOWN;     /* let go too when the window loses the focus */
        g_button(vk, g_down[vk], px, py);
    } else g_mouse(what, px, py);
}

int win_sdl_pump(void (*key)(unsigned msg, unsigned vk, int repeat)) {
    if (!g_win) return 0;
#ifndef PSP2I_PROD
    if (g_pumps == 0) {
        g_pump0 = now_ms();
        const char *m = getenv("PSP2I_TEST_MINIMIZE");
        if (m && sscanf(m, "%ld:%ld", &g_min_from, &g_min_to) == 2) fprintf(stderr, "window: test: minimized from %ld ms to %ld ms\n", g_min_from, g_min_to);
        const char *k = getenv("PSP2I_TEST_KEYS");
        if (k) snprintf(g_tk, sizeof g_tk, "%s", k);
    }
    g_pumps++;
    const uint64_t t = now_ms() - g_pump0;
    if (g_tk[0]) test_keys_step(t);
    if ((g_min_from >= 0 || g_min_to >= 0 || g_next_note) && t >= g_next_note && getenv("PSP2I_TEST_MINIMIZE")) {
        fprintf(stderr, "window: test: %5.1f s  flags %#llx  %s\n", (double)t / 1000.0, (unsigned long long)V.GetWindowFlags(g_win), g_title);
        g_next_note = t + 5000;
    }
    /* WSLg ignores a program's own minimize request: the test also sends SDL's window event */
    if (g_min_from >= 0 && t >= (uint64_t)g_min_from) { test_window_event(SDL_EVENT_WINDOW_MINIMIZED); V.MinimizeWindow(g_win); fprintf(stderr, "window: test: minimize at %llu ms (pump %ld)\n", (unsigned long long)t, g_pumps); g_min_from = -1; }
    if (g_min_from < 0 && g_min_to >= 0 && t >= (uint64_t)g_min_to) { test_window_event(SDL_EVENT_WINDOW_RESTORED); V.RestoreWindow(g_win); fprintf(stderr, "window: test: restore at %llu ms (pump %ld)\n", (unsigned long long)t, g_pumps); g_min_to = -1; }
#endif
    SDL_Event e;
    int quit = 0;
    while (V.PollEvent(&e)) {
#ifndef PSP2I_PROD
        if (e.type >= 0x200 && e.type < 0x300 && getenv("PSP2I_TEST_MINIMIZE")) fprintf(stderr, "window: test: event %#x\n", (unsigned)e.type);
#endif
        if (e.type == SDL_EVENT_QUIT) quit = 1;   /* the window's close button (its last window) */
        else if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
            uint32_t k;
            memcpy(&k, e.pad + KEY_OFF_KEY, sizeof k);
            const unsigned vk = vk_of(k);
            if (!vk || !key) continue;
            if (vk == VK_RETURN) {   /* Alt+Enter: fullscreen, and no Enter for the game */
                uint16_t mod;
                memcpy(&mod, e.pad + KEY_OFF_MOD, sizeof mod);
                const int r = e.type == SDL_EVENT_KEY_UP ? alt_enter_up(&g_ae)
                            : alt_enter_down(&g_ae, (mod & SDL_KMOD_ALT) && !(mod & SDL_KMOD_CTRL), e.pad[KEY_OFF_REPEAT] || g_down[vk], now_ms());
                if (r == AE_SWITCH) key(WM_SYSKEYDOWN, vk, 0);
                if (r != AE_PASS) continue;
            }
            if (vk == VK_F4 && e.type == SDL_EVENT_KEY_DOWN) {   /* Alt+F4 closes a window: not a key of the game */
                uint16_t mod;
                memcpy(&mod, e.pad + KEY_OFF_MOD, sizeof mod);
                if (mod & SDL_KMOD_ALT) continue;
            }
            if (e.type == SDL_EVENT_KEY_DOWN) {
                key(WM_KEYDOWN, vk, e.pad[KEY_OFF_REPEAT] || g_down[vk]);
                g_down[vk] = 1;
                /* the control characters Windows' TranslateMessage adds as WM_CHAR */
                if (vk == VK_RETURN || vk == VK_BACK || vk == VK_ESCAPE || vk == VK_TAB) key(WM_CHAR, vk, 0);
            }
            else { key(WM_KEYUP, vk, 0); g_down[vk] = 0; }
        } else if (e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN || e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_MOUSE_WHEEL) {
            if (g_mouse) mouse_event(&e);
        } else if (e.type >= SDL_EVENT_FINGER_DOWN && e.type < SDL_EVENT_FINGER_DOWN + 4) {
            if (g_finger) finger_event(&e);
        } else if (e.type == SDL_EVENT_TEXT_INPUT && key) {
            const char *t;
            memcpy(&t, e.pad + TEXT_OFF_TEXT, sizeof t);
            text_chars(t, key);
        } else if (e.type == SDL_EVENT_WINDOW_MINIMIZED || e.type == SDL_EVENT_WINDOW_HIDDEN || e.type == SDL_EVENT_WINDOW_OCCLUDED) {
            if (!__atomic_exchange_n(&g_unseen, 1, __ATOMIC_RELAXED)) fprintf(stderr, "window: not seen (event %#x): frames not shown until it is\n", (unsigned)e.type);
        } else if (e.type == SDL_EVENT_WINDOW_RESTORED || e.type == SDL_EVENT_WINDOW_MAXIMIZED || e.type == SDL_EVENT_WINDOW_SHOWN || e.type == SDL_EVENT_WINDOW_EXPOSED) {
            if (__atomic_exchange_n(&g_unseen, 0, __ATOMIC_RELAXED)) fprintf(stderr, "window: seen again (event %#x)\n", (unsigned)e.type);
        } else if (e.type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
            alt_enter_focus(&g_ae, 1, now_ms());
        } else if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST && key) {
            alt_enter_focus(&g_ae, 0, now_ms());
            for (unsigned vk = 0; vk < 256; vk++) if (g_down[vk]) { key(WM_KEYUP, vk, 0); g_down[vk] = 0; }
        }
    }
    return quit;
}

#endif
