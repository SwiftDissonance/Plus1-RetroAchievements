

#include "input_sdl.h"
#include "icons.h"

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32) || defined(__linux__)   /* SDL3 at run time: sdl_dyn.h */
#include "sdl_dyn.h"
#include "pad_pick.h"

typedef uint32_t SDL_JoystickID;
typedef struct SDL_Gamepad SDL_Gamepad;
typedef struct SDL_Joystick SDL_Joystick;
typedef struct { uint8_t data[16]; } sdl_guid;   /* SDL_GUID */

#define SDL_INIT_JOYSTICK 0x00000200u
#define SDL_INIT_GAMEPAD  0x00002000u

enum { GB_SOUTH, GB_EAST, GB_WEST, GB_NORTH, GB_BACK, GB_GUIDE, GB_START, GB_LSTICK, GB_RSTICK,
       GB_LSHOULDER, GB_RSHOULDER, GB_DPAD_UP, GB_DPAD_DOWN, GB_DPAD_LEFT, GB_DPAD_RIGHT,
       GB_MISC1, GB_RIGHT_PADDLE1, GB_LEFT_PADDLE1, GB_RIGHT_PADDLE2, GB_LEFT_PADDLE2, GB_TOUCHPAD };
enum { GA_LEFTX, GA_LEFTY, GA_RIGHTX, GA_RIGHTY, GA_LTRIGGER, GA_RTRIGGER };
#define SDL_HAT_UP    0x01
#define SDL_HAT_RIGHT 0x02
#define SDL_HAT_DOWN  0x04
#define SDL_HAT_LEFT  0x08

static struct {
    bool            (*Init)(uint32_t);
    void            (*Quit)(void);
    const char     *(*GetError)(void);
    int             (*GetVersion)(void);
    bool            (*SetHint)(const char *, const char *);
    void            (*UpdateGamepads)(void);
    void            (*FlushEvents)(uint32_t, uint32_t);
    SDL_JoystickID *(*GetJoysticks)(int *);
    bool            (*IsGamepad)(SDL_JoystickID);
    void            (*free)(void *);
    SDL_Gamepad    *(*OpenGamepad)(SDL_JoystickID);
    int             (*GetJoystickPlayerIndexForID)(SDL_JoystickID);   /* optional */
    void            (*CloseGamepad)(SDL_Gamepad *);
    bool            (*GamepadConnected)(SDL_Gamepad *);
    const char     *(*GetGamepadName)(SDL_Gamepad *);
    int             (*GetGamepadType)(SDL_Gamepad *);
    uint16_t        (*GetGamepadVendor)(SDL_Gamepad *);
    uint16_t        (*GetGamepadProduct)(SDL_Gamepad *);
    bool            (*GetGamepadButton)(SDL_Gamepad *, int);
    int16_t         (*GetGamepadAxis)(SDL_Gamepad *, int);
    SDL_Joystick   *(*OpenJoystick)(SDL_JoystickID);
    void            (*CloseJoystick)(SDL_Joystick *);
    bool            (*JoystickConnected)(SDL_Joystick *);
    const char     *(*GetJoystickName)(SDL_Joystick *);
    int             (*GetNumJoystickButtons)(SDL_Joystick *);
    int             (*GetNumJoystickAxes)(SDL_Joystick *);
    int             (*GetNumJoystickHats)(SDL_Joystick *);
    bool            (*GetJoystickButton)(SDL_Joystick *, int);
    int16_t         (*GetJoystickAxis)(SDL_Joystick *, int);
    uint8_t         (*GetJoystickHat)(SDL_Joystick *, int);
    /* optional, for the device list in the log (log_devices) */
    const char     *(*GetJoystickNameForID)(SDL_JoystickID);
    const char     *(*GetJoystickPathForID)(SDL_JoystickID);
    uint16_t        (*GetJoystickVendorForID)(SDL_JoystickID);
    uint16_t        (*GetJoystickProductForID)(SDL_JoystickID);
    uint16_t        (*GetJoystickProductVersionForID)(SDL_JoystickID);
    int             (*GetJoystickTypeForID)(SDL_JoystickID);
    sdl_guid        (*GetJoystickGUIDForID)(SDL_JoystickID);
    int             (*GetGamepadPlayerIndexForID)(SDL_JoystickID);
    int             (*GetGamepadTypeForID)(SDL_JoystickID);
    int             (*GetRealGamepadTypeForID)(SDL_JoystickID);
    const char     *(*GetGamepadNameForID)(SDL_JoystickID);
    SDL_Joystick   *(*GetGamepadJoystick)(SDL_Gamepad *);
    const char     *(*GetJoystickSerial)(SDL_Joystick *);
    int             (*GetJoystickConnectionState)(SDL_Joystick *);
} S;

static HMODULE g_dll;
static int     g_active;

#define P_SELECT   0x0001u
#define P_START    0x0008u
#define P_UP       0x0010u
#define P_RIGHT    0x0020u
#define P_DOWN     0x0040u
#define P_LEFT     0x0080u
#define P_L        0x0100u
#define P_R        0x0200u
#define P_TRIANGLE 0x1000u
#define P_CIRCLE   0x2000u
#define P_CROSS    0x4000u
#define P_SQUARE   0x8000u

#define MAX_DEV 8
typedef struct {
    SDL_JoystickID id;
    SDL_Gamepad   *pad;
    SDL_Joystick  *joy;
    void          *claim;   /* Windows: the named mutex that keeps other copies off this controller */
    int            seen;    /* its first input logged */
} device;
static device g_dev[MAX_DEV];
static int    g_ndev;

#define JOY_MAP_MAX 32
static uint32_t g_joymap[JOY_MAP_MAX];
static float    g_deadzone = 0.20f;
static int      g_trace;
static uint64_t g_polls;

static const struct { const char *name; uint32_t bit; } NAMES[] = {
    { "select", P_SELECT }, { "start", P_START }, { "up", P_UP }, { "right", P_RIGHT },
    { "down", P_DOWN }, { "left", P_LEFT }, { "l", P_L }, { "r", P_R },
    { "triangle", P_TRIANGLE }, { "circle", P_CIRCLE }, { "cross", P_CROSS }, { "square", P_SQUARE },
};

static void parse_joymap(const char *spec) {
    char buf[512];
    snprintf(buf, sizeof buf, "%s", spec);
    for (char *tok = strtok(buf, ","); tok; tok = strtok(NULL, ",")) {
        int idx;
        char name[32];
        if (sscanf(tok, " %d : %31[a-z]", &idx, name) != 2 || idx < 0 || idx >= JOY_MAP_MAX) {
            fprintf(stderr, "input: PSP2I_JOYSTICK_MAP entry '%s' ignored (want index:button)\n", tok);
            continue;
        }
        uint32_t bit = 0;
        for (size_t i = 0; i < sizeof NAMES / sizeof NAMES[0]; i++)
            if (!strcmp(name, NAMES[i].name)) bit = NAMES[i].bit;
        if (!bit) { fprintf(stderr, "input: PSP2I_JOYSTICK_MAP button '%s' unknown\n", name); continue; }
        g_joymap[idx] = bit;
    }
}

static int load(void) {
    g_dll = sdl_dyn_open();   /* sdl_dyn.h */
    if (!g_dll) return -1;
#define GET(field, name) do { *(FARPROC *)&S.field = GetProcAddress(g_dll, name); \
        if (!S.field) { fprintf(stderr, "input: SDL3.dll lacks %s\n", name); return -1; } } while (0)
    GET(Init, "SDL_Init");                 GET(Quit, "SDL_Quit");
    GET(GetError, "SDL_GetError");         GET(GetVersion, "SDL_GetVersion");
    GET(SetHint, "SDL_SetHint");           GET(UpdateGamepads, "SDL_UpdateGamepads");
    GET(FlushEvents, "SDL_FlushEvents");   GET(GetJoysticks, "SDL_GetJoysticks");
    GET(IsGamepad, "SDL_IsGamepad");       GET(free, "SDL_free");
    GET(OpenGamepad, "SDL_OpenGamepad");   GET(CloseGamepad, "SDL_CloseGamepad");
    GET(GamepadConnected, "SDL_GamepadConnected");
    GET(GetGamepadName, "SDL_GetGamepadName");
    *(FARPROC *)&S.GetGamepadType = GetProcAddress(g_dll, "SDL_GetGamepadType");
    *(FARPROC *)&S.GetGamepadVendor = GetProcAddress(g_dll, "SDL_GetGamepadVendor");
    *(FARPROC *)&S.GetGamepadProduct = GetProcAddress(g_dll, "SDL_GetGamepadProduct");
    GET(GetGamepadButton, "SDL_GetGamepadButton");
    GET(GetGamepadAxis, "SDL_GetGamepadAxis");
    GET(OpenJoystick, "SDL_OpenJoystick"); GET(CloseJoystick, "SDL_CloseJoystick");
    GET(JoystickConnected, "SDL_JoystickConnected");
    GET(GetJoystickName, "SDL_GetJoystickName");
    GET(GetNumJoystickButtons, "SDL_GetNumJoystickButtons");
    GET(GetNumJoystickAxes, "SDL_GetNumJoystickAxes");
    GET(GetNumJoystickHats, "SDL_GetNumJoystickHats");
    GET(GetJoystickButton, "SDL_GetJoystickButton");
    GET(GetJoystickAxis, "SDL_GetJoystickAxis");
    GET(GetJoystickHat, "SDL_GetJoystickHat");
#undef GET
    *(FARPROC *)&S.GetJoystickPlayerIndexForID = GetProcAddress(g_dll, "SDL_GetJoystickPlayerIndexForID");
#define OPT(field, name) (*(FARPROC *)&S.field = GetProcAddress(g_dll, name))
    OPT(GetJoystickNameForID, "SDL_GetJoystickNameForID");
    OPT(GetJoystickPathForID, "SDL_GetJoystickPathForID");
    OPT(GetJoystickVendorForID, "SDL_GetJoystickVendorForID");
    OPT(GetJoystickProductForID, "SDL_GetJoystickProductForID");
    OPT(GetJoystickProductVersionForID, "SDL_GetJoystickProductVersionForID");
    OPT(GetJoystickTypeForID, "SDL_GetJoystickTypeForID");
    OPT(GetJoystickGUIDForID, "SDL_GetJoystickGUIDForID");
    OPT(GetGamepadPlayerIndexForID, "SDL_GetGamepadPlayerIndexForID");
    OPT(GetGamepadTypeForID, "SDL_GetGamepadTypeForID");
    OPT(GetRealGamepadTypeForID, "SDL_GetRealGamepadTypeForID");
    OPT(GetGamepadNameForID, "SDL_GetGamepadNameForID");
    OPT(GetGamepadJoystick, "SDL_GetGamepadJoystick");
    OPT(GetJoystickSerial, "SDL_GetJoystickSerial");
    OPT(GetJoystickConnectionState, "SDL_GetJoystickConnectionState");
#undef OPT
    return 0;
}

int input_sdl_init(void) {
    if (g_active) return 0;
    if (load() != 0) {
        fprintf(stderr, "input: SDL3.dll not available; keyboard only\n");
        if (g_dll) { FreeLibrary(g_dll); g_dll = NULL; }
        return -1;
    }

    S.SetHint("SDL_JOYSTICK_ALLOW_BACKGROUND_EVENTS", "1");
    if (!S.Init(SDL_INIT_GAMEPAD | SDL_INIT_JOYSTICK)) {
        fprintf(stderr, "input: SDL_Init failed: %s; keyboard only\n", S.GetError());
        FreeLibrary(g_dll);
        g_dll = NULL;
        return -1;
    }
    const int v = S.GetVersion();
    fprintf(stderr, "input: SDL %d.%d.%d loaded; gamepads and joysticks enabled\n",
            v / 1000000, (v / 1000) % 1000, v % 1000);

    static const uint32_t def[12] = { P_SQUARE, P_CROSS, P_CIRCLE, P_TRIANGLE, P_L, P_R, P_L, P_R,
                                      P_SELECT, P_START, 0, 0 };
    memcpy(g_joymap, def, sizeof def);
    const char *m = getenv("PSP2I_JOYSTICK_MAP");
    if (m) parse_joymap(m);
    const char *dz = getenv("PSP2I_DEADZONE");
    if (dz) { float f = (float)atof(dz) / 100.0f; if (f >= 0.0f && f < 0.95f) g_deadzone = f; }
    g_trace = getenv("PSP2I_INPUT_TRACE") != NULL;
    g_active = 1;
    return 0;
}

static void close_dev(int i, const char *why) {
    device *d = &g_dev[i];
    fprintf(stderr, "input: %s %u %s\n", d->pad ? "gamepad" : "joystick", (unsigned)d->id, why);
    if (d->pad) S.CloseGamepad(d->pad);
    if (d->joy) S.CloseJoystick(d->joy);
#ifdef _WIN32
    if (d->claim) CloseHandle((HANDLE)d->claim);
#endif
    g_dev[i] = g_dev[--g_ndev];
}

static int g_slot;                        /* input_sdl_set_player: 1..4, or 0 = every controller */
void input_sdl_set_player(int n) { g_slot = n >= 1 && n <= 4 ? n : 0; }

#define MAX_LIST 16

static const char *gp_type_name(int t) {
    static const char *N[] = { "unknown", "standard", "xbox360", "xboxone", "ps3", "ps4", "ps5",
                               "switch-pro", "joycon-left", "joycon-right", "joycon-pair", "gamecube", "steam" };
    return t >= 0 && t < (int)(sizeof N / sizeof N[0]) ? N[t] : "?";
}

static const char *js_type_name(int t) {
    static const char *N[] = { "unknown", "gamepad", "wheel", "arcade-stick", "flight-stick",
                               "dance-pad", "guitar", "drum-kit", "arcade-pad", "throttle" };
    return t >= 0 && t < (int)(sizeof N / sizeof N[0]) ? N[t] : "?";
}

static const char *open_serial(SDL_JoystickID id) {   /* serial of a device this copy has open, else NULL */
    if (!S.GetJoystickSerial) return NULL;
    for (int i = 0; i < g_ndev; i++) {
        if (g_dev[i].id != id) continue;
        SDL_Joystick *j = g_dev[i].joy;
        if (!j && g_dev[i].pad && S.GetGamepadJoystick) j = S.GetGamepadJoystick(g_dev[i].pad);
        return j ? S.GetJoystickSerial(j) : NULL;
    }
    return NULL;
}

/* The whole device list SDL gives this copy, at start and whenever it changes (ids or player
 * indexes), and which one this player took and why. */
static void log_devices(const pad_pick_dev *pd, int n, int pick, const char *why) {
    static uint32_t last[MAX_LIST * 3 + 2];
    static int logged;
    uint32_t sig[MAX_LIST * 3 + 2];
    memset(sig, 0, sizeof sig);
    sig[0] = (uint32_t)n;
    sig[1] = (uint32_t)pick;
    for (int k = 0; k < n; k++) {
        sig[2 + 3 * k] = pd[k].id;
        sig[3 + 3 * k] = (uint32_t)pd[k].js_index;
        sig[4 + 3 * k] = (uint32_t)pd[k].gp_index;
    }
    if (logged && !memcmp(sig, last, sizeof sig)) return;
    memcpy(last, sig, sizeof sig);
    fprintf(stderr, "input: device list (%s): %d device%s; this copy is %s%d\n",
            logged ? "changed" : "start", n, n == 1 ? "" : "s",
            g_slot ? "player " : "every controller, player ", g_slot);
    logged = 1;
    for (int k = 0; k < n; k++) {
        const SDL_JoystickID id = pd[k].id;
        const char *jn = S.GetJoystickNameForID ? S.GetJoystickNameForID(id) : NULL;
        const char *gn = pd[k].is_gamepad && S.GetGamepadNameForID ? S.GetGamepadNameForID(id) : NULL;
        const char *path = S.GetJoystickPathForID ? S.GetJoystickPathForID(id) : NULL;
        const char *ser = open_serial(id);
        char guid[33] = "";
        if (S.GetJoystickGUIDForID) {
            const sdl_guid g = S.GetJoystickGUIDForID(id);
            for (int b = 0; b < 16; b++) snprintf(guid + 2 * b, 3, "%02x", g.data[b]);
        }
        fprintf(stderr, "input:   [%d] id %u%s joystick \"%s\" gamepad=%s \"%s\" type %s (real %s) "
                        "joystick type %s; player index: joystick %d, gamepad %d; "
                        "vid %04x pid %04x ver %04x; guid %s; path %s; serial %s\n",
                k, (unsigned)id, k == pick ? " PICKED" : "", jn ? jn : "?",
                pd[k].is_gamepad ? "yes" : "no", gn ? gn : "-",
                pd[k].is_gamepad && S.GetGamepadTypeForID ? gp_type_name(S.GetGamepadTypeForID(id)) : "-",
                pd[k].is_gamepad && S.GetRealGamepadTypeForID ? gp_type_name(S.GetRealGamepadTypeForID(id)) : "-",
                S.GetJoystickTypeForID ? js_type_name(S.GetJoystickTypeForID(id)) : "?",
                pd[k].js_index, pd[k].gp_index,
                S.GetJoystickVendorForID ? S.GetJoystickVendorForID(id) : 0,
                S.GetJoystickProductForID ? S.GetJoystickProductForID(id) : 0,
                S.GetJoystickProductVersionForID ? S.GetJoystickProductVersionForID(id) : 0,
                guid, path ? path : "?", ser ? (*ser ? ser : "(empty)") : "(not open here)");
    }
    if (g_slot)
        fprintf(stderr, "input: player %d %s: %s\n", g_slot,
                pick >= 0 ? "takes the device marked PICKED" : "has no controller", why);
}

/* Local players: one physical controller per copy. A copy holds a named mutex for the controller
 * it opened (named by SDL's device path, which every process sees the same); another copy that
 * would pick the same one leaves it alone and says so. Returns the handle, or NULL; *taken = 1 if
 * another copy has it. Linux: no claim (always free). */
static void *claim_device(const char *path, int *taken) {
    *taken = 0;
#ifdef _WIN32
    if (!path || !path[0]) return NULL;
    uint32_t h = 2166136261u;   /* FNV-1a of the path, case folded */
    for (const char *c = path; *c; c++) {
        h ^= (uint8_t)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
        h *= 16777619u;
    }
    char name[64];
    snprintf(name, sizeof name, "Local\\InfinityPlus1.pad.%08x", (unsigned)h);
    HANDLE m = CreateMutexA(NULL, FALSE, name);
    if (m && GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(m); *taken = 1; return NULL; }
    return m;
#else
    (void)path;
    return NULL;
#endif
}

/* Bring the open set in line with what is connected. */
static void rescan(void) {
    for (int i = g_ndev - 1; i >= 0; i--) {
        const int ok = g_dev[i].pad ? S.GamepadConnected(g_dev[i].pad) : S.JoystickConnected(g_dev[i].joy);
        if (!ok) close_dev(i, "disconnected");
    }
    int n = 0;
    SDL_JoystickID *ids = S.GetJoysticks(&n);
    if (!ids) return;
    if (n > MAX_LIST) n = MAX_LIST;
    pad_pick_dev pd[MAX_LIST];
    for (int k = 0; k < n; k++) {
        pd[k].id = ids[k];
        pd[k].is_gamepad = S.IsGamepad(ids[k]);
        pd[k].js_index = S.GetJoystickPlayerIndexForID ? S.GetJoystickPlayerIndexForID(ids[k]) : -1;
        pd[k].gp_index = S.GetGamepadPlayerIndexForID ? S.GetGamepadPlayerIndexForID(ids[k]) : -1;
        pd[k].path = S.GetJoystickPathForID ? S.GetJoystickPathForID(ids[k]) : NULL;
    }
    SDL_JoystickID want = 0;                 /* g_slot: player g_slot's controller only */
    const char *why = "every controller (not a local player)";
    int pick = -1;
    if (g_slot) {
        pick = pad_pick(pd, n, g_slot, &why);
        if (pick >= 0) want = ids[pick];
    }
    log_devices(pd, n, pick, why);
    if (g_slot)
        for (int i = g_ndev - 1; i >= 0; i--) if (g_dev[i].id != want) close_dev(i, "is not this player's controller");
    for (int k = 0; k < n; k++) {
        if (g_slot && ids[k] != want) continue;
        int have = 0;
        for (int i = 0; i < g_ndev; i++) if (g_dev[i].id == ids[k]) have = 1;
        if (have || g_ndev == MAX_DEV) continue;
        device d;
        memset(&d, 0, sizeof d);
        d.id = ids[k];
        if (g_slot) {
            int taken = 0;
            d.claim = claim_device(pd[k].path, &taken);
            if (taken) {
                static SDL_JoystickID told;
                if (told != ids[k])
                    fprintf(stderr, "input: player %d leaves device %u alone: another copy has this controller open\n",
                            g_slot, (unsigned)ids[k]);
                told = ids[k];
                continue;
            }
        }
        if (S.IsGamepad(ids[k])) d.pad = S.OpenGamepad(ids[k]);
        else d.joy = S.OpenJoystick(ids[k]);
        if (!d.pad && !d.joy) {
            fprintf(stderr, "input: device %u could not be opened: %s\n", (unsigned)ids[k], S.GetError());
#ifdef _WIN32
            if (d.claim) CloseHandle((HANDLE)d.claim);
#endif
            continue;
        }
        g_dev[g_ndev] = d;                   /* for open_serial */
        g_ndev++;
        const char *ser = open_serial(d.id);
        g_ndev--;
        if (d.pad) {
            const char *name = S.GetGamepadName(d.pad);
            fprintf(stderr, "input: gamepad %u connected: %s (positional mapping; serial %s; connection %d)%s\n",
                    (unsigned)d.id, name ? name : "?", ser && *ser ? ser : "-",
                    S.GetJoystickConnectionState && S.GetGamepadJoystick
                        ? S.GetJoystickConnectionState(S.GetGamepadJoystick(d.pad)) : -2,
                    g_slot ? " -- this player's controller" : "");
        } else {
            const char *name = S.GetJoystickName(d.joy);
            fprintf(stderr, "input: joystick %u connected: %s (%d buttons, %d axes, %d hats; "
                            "generic mapping, see PSP2I_JOYSTICK_MAP)\n",
                    (unsigned)d.id, name ? name : "?", S.GetNumJoystickButtons(d.joy),
                    S.GetNumJoystickAxes(d.joy), S.GetNumJoystickHats(d.joy));
        }
        g_dev[g_ndev++] = d;
    }
    S.free(ids);
}

static void deadzone(float *x, float *y) {
    const float m = sqrtf(*x * *x + *y * *y);
    if (m <= g_deadzone) { *x = *y = 0.0f; return; }
    float r = (m - g_deadzone) / (1.0f - g_deadzone);
    if (r > 1.0f) r = 1.0f;
    const float ux = *x / m, uy = *y / m;
    const float big = fabsf(ux) > fabsf(uy) ? fabsf(ux) : fabsf(uy);
    const float k = r / big;
    *x = ux * k; *y = uy * k;
    if (*x > 1.0f) *x = 1.0f; else if (*x < -1.0f) *x = -1.0f;
    if (*y > 1.0f) *y = 1.0f; else if (*y < -1.0f) *y = -1.0f;
}

void input_sdl_shutdown(void) {
    if (!g_active) return;
    while (g_ndev) close_dev(g_ndev - 1, "closed");
    S.Quit();
    FreeLibrary(g_dll);
    g_dll = NULL;
    g_active = 0;
}

static pad_binds g_binds;
static int       g_binds_set;
static uint32_t  g_held, g_own, g_held_back;
static SDL_JoystickID g_used;                /* the device last used (input_sdl_kind) */
static int       g_used_now;
static uint8_t  g_rs_x = 128, g_rs_y = 128;

void     input_sdl_set_binds(const pad_binds *b) { g_binds = *b; g_binds_set = 1; }
uint32_t input_sdl_own_buttons(void) { return g_own; }
uint32_t input_sdl_held(void) { return g_held; }
void     input_sdl_hold_back(uint32_t inputs) { g_held_back |= inputs; }

/* The inputs of one gamepad held now (PADI_BIT). */
static uint32_t pad_held(SDL_Gamepad *p) {
    static const struct { int b, in; } MAP[] = {
        { GB_SOUTH, PADI_CROSS }, { GB_EAST, PADI_CIRCLE }, { GB_WEST, PADI_SQUARE }, { GB_NORTH, PADI_TRIANGLE },
        { GB_BACK, PADI_SELECT }, { GB_START, PADI_START }, { GB_LSHOULDER, PADI_L1 }, { GB_RSHOULDER, PADI_R1 },
        { GB_DPAD_UP, PADI_UP }, { GB_DPAD_DOWN, PADI_DOWN }, { GB_DPAD_LEFT, PADI_LEFT }, { GB_DPAD_RIGHT, PADI_RIGHT },
        { GB_RSTICK, PADI_R3 }, { GB_LSTICK, PADI_L3 },   /* (not GB_GUIDE: Steam's overlay opens with it) */
        { GB_MISC1, PADI_SHARE }, { GB_TOUCHPAD, PADI_TOUCHPAD },
        /* the back paddles, numbered as on an Xbox Elite controller (P1..P4) */
        { GB_RIGHT_PADDLE1, PADI_PADDLE1 }, { GB_RIGHT_PADDLE2, PADI_PADDLE2 },
        { GB_LEFT_PADDLE1, PADI_PADDLE3 }, { GB_LEFT_PADDLE2, PADI_PADDLE4 },
    };
    uint32_t h = 0;
    for (size_t k = 0; k < sizeof MAP / sizeof MAP[0]; k++)
        if (S.GetGamepadButton(p, MAP[k].b)) h |= PADI_BIT(MAP[k].in);
    if (S.GetGamepadAxis(p, GA_LTRIGGER) > 16384) h |= PADI_BIT(PADI_L2);
    if (S.GetGamepadAxis(p, GA_RTRIGGER) > 16384) h |= PADI_BIT(PADI_R2);
    return h;
}

void input_sdl_right_stick(uint8_t *x, uint8_t *y) { *x = g_rs_x; *y = g_rs_y; }

static uint8_t stick_byte(int16_t v) {
    const int i = 128 + (int)((float)v / 32767.0f * 127.5f);
    return (uint8_t)(i < 0 ? 0 : i > 255 ? 255 : i);
}

static int g_swap_oc;
void input_sdl_set_swap_circle_cross(int on) { g_swap_oc = on != 0; }
static uint32_t swap_oc(uint32_t bits) {
    return g_swap_oc && ((bits & P_CIRCLE) != 0) != ((bits & P_CROSS) != 0) ? bits ^ (P_CIRCLE | P_CROSS) : bits;
}

static int rs_far(SDL_Gamepad *p) { return abs((int)S.GetGamepadAxis(p, GA_RIGHTX)) + abs((int)S.GetGamepadAxis(p, GA_RIGHTY)) > 16384; }

int input_sdl_poll(uint32_t *buttons, uint8_t *ax, uint8_t *ay) {
    *buttons = 0; *ax = 128; *ay = 128;
    g_held = g_own = 0;
    g_used_now = 0;
    g_rs_x = g_rs_y = 128;
    if (!g_active) return 0;
    int rs_best = 0;
    S.UpdateGamepads();
    if (g_polls++ % 30 == 0) rescan();
#ifdef _WIN32
    S.FlushEvents(0, 0xFFFF);
#else   /* Linux: SDL also carries the game window's own events (keys, text, minimize: win_sdl.c reads
         * them); only the joystick and controller ones (0x600-0x6FF) are dropped here */
    S.FlushEvents(0x600, 0x6FF);
#endif

    if (!g_binds_set) { pad_binds_default(&g_binds); g_binds_set = 1; }

    uint32_t bits = 0, held = 0;    /* bits: raw joysticks' PSP buttons (PSP2I_JOYSTICK_MAP); held: gamepads' inputs */
    float bx = 0.0f, by = 0.0f;
    int16_t rx = 0, ry = 0;
    for (int i = 0; i < g_ndev; i++) {
        device *d = &g_dev[i];
        uint32_t mine = 0;              /* this device's own buttons */
        float x = 0.0f, y = 0.0f;
        int16_t sx = 0, sy = 0;
        if (d->pad) {
            SDL_Gamepad *p = d->pad;
            mine = pad_held(p);
            held |= mine;
            {
                const int16_t rx = S.GetGamepadAxis(p, GA_RIGHTX), ry = S.GetGamepadAxis(p, GA_RIGHTY);
                const int mag = abs((int)rx) + abs((int)ry);
                if (mag > rs_best) { rs_best = mag; g_rs_x = stick_byte(rx); g_rs_y = stick_byte(ry); }
            }
            sx = S.GetGamepadAxis(p, GA_LEFTX);
            sy = S.GetGamepadAxis(p, GA_LEFTY);
            x = (float)sx / 32767.0f;
            y = (float)sy / 32767.0f;
        } else {
            SDL_Joystick *j = d->joy;
            const int nb = S.GetNumJoystickButtons(j);
            for (int b = 0; b < nb && b < JOY_MAP_MAX; b++)
                if (g_joymap[b] && S.GetJoystickButton(j, b)) mine |= g_joymap[b];
            if (S.GetNumJoystickHats(j) > 0) {
                const uint8_t h = S.GetJoystickHat(j, 0);
                if (h & SDL_HAT_UP) mine |= P_UP;
                if (h & SDL_HAT_DOWN) mine |= P_DOWN;
                if (h & SDL_HAT_LEFT) mine |= P_LEFT;
                if (h & SDL_HAT_RIGHT) mine |= P_RIGHT;
            }
            if (S.GetNumJoystickAxes(j) >= 2) {
                sx = S.GetJoystickAxis(j, 0);
                sy = S.GetJoystickAxis(j, 1);
                x = (float)sx / 32767.0f;
                y = (float)sy / 32767.0f;
                if (x < -0.5f) mine |= P_LEFT;
                if (x > 0.5f) mine |= P_RIGHT;
                if (y < -0.5f) mine |= P_UP;
                if (y > 0.5f) mine |= P_DOWN;
            }
            bits |= mine;
        }
        deadzone(&x, &y);
        if (mine || x != 0.0f || y != 0.0f) g_used = d->id;
        if (mine || x * x + y * y > 0.25f || (d->pad && rs_far(d->pad))) g_used_now = 1;
        if (!d->seen && (mine || x != 0.0f || y != 0.0f)) {   /* which controller this copy hears */
            d->seen = 1;
            fprintf(stderr, "input: first input from %s %u (buttons 0x%04X, stick %.2f,%.2f)\n",
                    d->pad ? "gamepad" : "joystick", (unsigned)d->id, d->pad ? pad_own_psp(mine) : mine, x, y);
        }
        if (x * x + y * y > bx * bx + by * by) { bx = x; by = y; rx = sx; ry = sy; }
    }

    int ix = 128 + (int)(bx * 127.5f), iy = 128 + (int)(by * 127.5f);
    *ax = (uint8_t)(ix < 0 ? 0 : ix > 255 ? 255 : ix);
    *ay = (uint8_t)(iy < 0 ? 0 : iy > 255 ? 255 : iy);
    g_held_back &= held;
    held &= ~g_held_back;
    g_held = held;
    g_own = swap_oc(bits | pad_own_psp(held));
    bits = swap_oc(bits | pad_binds_psp(&g_binds, held));
    *buttons = bits;

    if (g_trace) {
        static uint32_t lb = 0xFFFFFFFFu;
        static uint8_t lx, ly;
        if (bits != lb || abs((int)*ax - lx) > 8 || abs((int)*ay - ly) > 8) {

            const float rm = sqrtf((float)rx * rx + (float)ry * ry) / 32767.0f;
            fprintf(stderr, "input: pad buttons 0x%04X raw %6d,%6d |raw| %.3f psp %3u,%3u\n",
                    bits, rx, ry, rm, *ax, *ay);
            lb = bits; lx = *ax; ly = *ay;
        }
    }
    return 1;
}

#else
int  input_sdl_init(void) { return -1; }
void input_sdl_set_player(int n) { (void)n; }
void input_sdl_shutdown(void) {}
int  input_sdl_poll(uint32_t *buttons, uint8_t *ax, uint8_t *ay) { *buttons = 0; *ax = *ay = 128; return 0; }
void input_sdl_set_binds(const pad_binds *b) { (void)b; }
uint32_t input_sdl_own_buttons(void) { return 0; }
uint32_t input_sdl_held(void) { return 0; }
void input_sdl_hold_back(uint32_t inputs) { (void)inputs; }
void input_sdl_right_stick(uint8_t *x, uint8_t *y) { *x = *y = 128; }
#endif

int input_sdl_used_now(void) { return g_used_now; }

int input_sdl_kind(void) {
    device *use = NULL;
    for (int i = 0; i < g_ndev; i++) if (!use || g_dev[i].id == g_used) use = &g_dev[i];
    if (!use) return -1;
    const char *deck = getenv("SteamDeck");                 /* Steam sets it there; its controller says it is an Xbox one */
    if (deck && deck[0] == '1' && g_ndev == 1) return IC_DECK;
    if (!use->pad || !S.GetGamepadType) return IC_XBOX;
    if (S.GetGamepadVendor && S.GetGamepadProduct && S.GetGamepadVendor(use->pad) == 0x28DE) {
        const uint16_t p = S.GetGamepadProduct(use->pad);
        if (p != 0x11FF) return IC_DECK;                    /* Valve's own; 11FF: Steam's stand-in for any controller */
    }
    switch (S.GetGamepadType(use->pad)) {
    case 2:  return IC_XBOX360;
    case 4:  return IC_PS3;
    case 5:  return IC_PS4;
    case 6:  return IC_PS5;
    case 7: case 8: case 9: case 10: return IC_SWITCH;      /* Pro Controller, Joy-Cons */
    default: return IC_XBOX;
    }
}

int input_sdl_controller(char *name, uint32_t cap) {
    if (name && cap) name[0] = 0;
    for (int i = 0; i < g_ndev; i++) {
        device *d = &g_dev[i];
        const char *n = d->pad ? S.GetGamepadName(d->pad) : S.GetJoystickName(d->joy);
        if (name && cap) snprintf(name, cap, "%s", n ? n : "");
        if (!d->pad || !S.GetGamepadType) return 5;
        const int t = S.GetGamepadType(d->pad);
        return t == 2 || t == 3 ? 2 : t >= 4 && t <= 6 ? 3 : t >= 7 && t <= 10 ? 4 : 5;
    }
    return 0;
}
