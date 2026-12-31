/* The pictures of buttons and keys (icons.h). MIT License (see LICENSE at the repository root). */
#include "icons.h"

#include "pad_bind.h"
#include "winkeys.h"
#include "../third_party/kenney/button_icons.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STB_IMAGE_STATIC
#define STBI_ONLY_PNG
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_STDIO
#if defined(__GNUC__)
#  pragma GCC diagnostic push
#  pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include "../third_party/stb/stb_image.h"
#if defined(__GNUC__)
#  pragma GCC diagnostic pop
#endif

#define X "xbox_"
#define P "playstation_"
#define P5 "playstation5_"
#define P4 "playstation4_"
#define P3 "playstation3_"
#define S "switch_"
#define D "steamdeck_"
#define DPAD(f) [PADI_UP] = f "dpad_up", [PADI_DOWN] = f "dpad_down", [PADI_LEFT] = f "dpad_left", [PADI_RIGHT] = f "dpad_right"
#define PS_SAME DPAD(P), [PADI_CIRCLE] = P "button_color_circle_outline", [PADI_CROSS] = P "button_color_cross_outline", \
    [PADI_SQUARE] = P "button_color_square_outline", [PADI_TRIANGLE] = P "button_color_triangle_outline", \
    [PADI_L1] = P "trigger_l1", [PADI_R1] = P "trigger_r1", [PADI_L2] = P "trigger_l2", [PADI_R2] = P "trigger_r2", [PADI_L3] = P "button_l3", [PADI_R3] = P "button_r3"
#define XBOX_SAME DPAD(X), [PADI_CIRCLE] = X "button_color_b", [PADI_CROSS] = X "button_color_a", [PADI_SQUARE] = X "button_color_x", \
    [PADI_TRIANGLE] = X "button_color_y", [PADI_L1] = X "lb", [PADI_R1] = X "rb", [PADI_L2] = X "lt", [PADI_R2] = X "rt", \
    [PADI_L3] = X "stick_l_press", [PADI_R3] = X "stick_r_press"

static const char *const PAD[IC_KEYS][PADI_N] = {
    [IC_PS5] = { PS_SAME, [PADI_SELECT] = P5 "button_create", [PADI_START] = P5 "button_options", [PADI_SHARE] = P5 "button_mute", [PADI_TOUCHPAD] = P5 "touchpad_press" },
    [IC_PS4] = { PS_SAME, [PADI_SELECT] = P4 "button_share", [PADI_START] = P4 "button_options", [PADI_TOUCHPAD] = P4 "touchpad_press" },
    [IC_PS3] = { PS_SAME, [PADI_SELECT] = P3 "button_select", [PADI_START] = P3 "button_start" },
    [IC_XBOX] = { XBOX_SAME, [PADI_SELECT] = X "button_view", [PADI_START] = X "button_menu", [PADI_SHARE] = X "button_share",
                  [PADI_PADDLE1] = X "elite_paddle_top_right", [PADI_PADDLE2] = X "elite_paddle_bottom_right",
                  [PADI_PADDLE3] = X "elite_paddle_top_left", [PADI_PADDLE4] = X "elite_paddle_bottom_left" },
    [IC_XBOX360] = { XBOX_SAME, [PADI_SELECT] = X "button_back", [PADI_START] = X "button_start" },
    [IC_SWITCH] = { DPAD(S), [PADI_CIRCLE] = S "button_a", [PADI_CROSS] = S "button_b", [PADI_SQUARE] = S "button_y", [PADI_TRIANGLE] = S "button_x",
                    [PADI_L1] = S "button_l", [PADI_R1] = S "button_r", [PADI_L2] = S "button_zl", [PADI_R2] = S "button_zr",
                    [PADI_SELECT] = S "button_minus", [PADI_START] = S "button_plus", [PADI_L3] = S "stick_l_press", [PADI_R3] = S "stick_r_press" },
    [IC_DECK] = { DPAD(D), [PADI_CIRCLE] = D "button_b", [PADI_CROSS] = D "button_a", [PADI_SQUARE] = D "button_x", [PADI_TRIANGLE] = D "button_y",
                  [PADI_L1] = D "button_l1", [PADI_R1] = D "button_r1", [PADI_L2] = D "button_l2", [PADI_R2] = D "button_r2",
                  [PADI_SELECT] = D "button_view", [PADI_START] = D "button_options", [PADI_L3] = D "stick_l_press", [PADI_R3] = D "stick_r_press",
                  [PADI_PADDLE1] = D "button_r4", [PADI_PADDLE2] = D "button_r5", [PADI_PADDLE3] = D "button_l4", [PADI_PADDLE4] = D "button_l5" },
};

/* word: the icon with the key's name; sign: another one with a sign ("" the same). */
static const struct { unsigned vk; const char *word, *sign; } KEY[] = {
    { VK_UP, "arrow_up", "" }, { VK_DOWN, "arrow_down", "" }, { VK_LEFT, "arrow_left", "" }, { VK_RIGHT, "arrow_right", "" },
    { VK_SPACE, "space", "space_icon" }, { VK_SHIFT, "shift", "shift_icon" }, { VK_CONTROL, "ctrl", "" }, { 0x12, "alt", "" },
    { VK_TAB, "tab", "tab_icon" }, { VK_RETURN, "enter", "return" }, { VK_ESCAPE, "escape", "" }, { VK_BACK, "backspace", "backspace_icon" },
    { VK_CAPITAL, "capslock", "capslock_icon" }, { VK_PRIOR, "page_up", "" }, { VK_NEXT, "page_down", "" }, { VK_HOME, "home", "" }, { VK_END, "end", "" },
    { VK_INSERT, "insert", "" }, { VK_DELETE, "delete", "" }, { VK_OEM_1, "semicolon", "" }, { VK_OEM_PLUS, "equals", "" }, { VK_OEM_COMMA, "comma", "" },
    { VK_OEM_MINUS, "minus", "" }, { VK_OEM_PERIOD, "period", "" }, { VK_OEM_2, "slash_forward", "" }, { VK_OEM_3, "tilde", "" },
    { VK_OEM_4, "bracket_open", "" }, { VK_OEM_5, "slash_back", "" }, { VK_OEM_6, "bracket_close", "" }, { VK_OEM_7, "apostrophe", "" },
    { VK_MULTIPLY, "asterisk", "" }, { VK_ADD, "plus", "" }, { VK_SUBTRACT, "minus", "" }, { VK_DECIMAL, "period", "" }, { VK_DIVIDE, "slash_forward", "" },
};

static int find(const char *name) {
    for (int i = 0; i < button_icons_n; i++) if (!strcmp(button_icons[i].name, name)) return i + 1;
    return 0;
}

int icon_of_pad(int kind, int padi) {
    static int16_t at[IC_KEYS][PADI_N];      /* 0: not looked for yet, -1: none */
    if (kind < 0 || kind >= IC_KEYS || padi <= PADI_NONE || padi >= PADI_N || !PAD[kind][padi]) return 0;
    if (!at[kind][padi]) { const int i = find(PAD[kind][padi]); at[kind][padi] = (int16_t)(i ? i : -1); }
    return at[kind][padi] > 0 ? at[kind][padi] : 0;
}

int icon_of_key(unsigned vk, int sign) {
    char n[40] = "";
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) vk = '0' + (vk - VK_NUMPAD0);
    if (vk >= 'A' && vk <= 'Z') snprintf(n, sizeof n, "keyboard_%c", (int)vk + 32);
    else if (vk >= '0' && vk <= '9') snprintf(n, sizeof n, "keyboard_%c", (int)vk);
    else if (vk >= VK_F1 && vk <= VK_F12) snprintf(n, sizeof n, "keyboard_f%u", vk - VK_F1 + 1);
    else if (vk == VK_LBUTTON || vk == VK_RBUTTON || vk == VK_MBUTTON || vk == VK_XBUTTON1 || vk == VK_XBUTTON2)
        snprintf(n, sizeof n, "mouse_%s", vk == VK_LBUTTON ? "left" : vk == VK_RBUTTON ? "right" : vk == VK_MBUTTON ? "scroll" : vk == VK_XBUTTON1 ? "side_back" : "side_forward");
    else for (size_t i = 0; i < sizeof KEY / sizeof KEY[0]; i++)
        if (KEY[i].vk == vk) snprintf(n, sizeof n, "keyboard_%s", sign && KEY[i].sign[0] ? KEY[i].sign : KEY[i].word);
    return n[0] ? find(n) : 0;
}

const char *icon_pad_name(int kind, int padi) {
    switch (kind) {
    case IC_SWITCH:
        switch (padi) {
        case PADI_CIRCLE: return "A"; case PADI_CROSS: return "B"; case PADI_SQUARE: return "Y"; case PADI_TRIANGLE: return "X";
        case PADI_L1: return "L"; case PADI_R1: return "R"; case PADI_L2: return "ZL"; case PADI_R2: return "ZR";
        case PADI_SELECT: return "-"; case PADI_START: return "+"; case PADI_SHARE: return "CAPTURE";
        }
        break;
    case IC_DECK:
        switch (padi) {
        case PADI_L1: return "L1"; case PADI_R1: return "R1"; case PADI_L2: return "L2"; case PADI_R2: return "R2"; case PADI_L3: return "L3"; case PADI_R3: return "R3";
        case PADI_SELECT: return "VIEW"; case PADI_START: return "MENU";
        case PADI_PADDLE1: return "R4"; case PADI_PADDLE2: return "R5"; case PADI_PADDLE3: return "L4"; case PADI_PADDLE4: return "L5";
        }
        break;
    case IC_XBOX:
        if (padi == PADI_SELECT) return "VIEW";
        if (padi == PADI_START) return "MENU";
        break;
    case IC_PS5:
        if (padi == PADI_SELECT) return "CREATE";
        if (padi == PADI_START) return "OPTIONS";
        break;
    case IC_PS4:
        if (padi == PADI_SELECT) return "SHARE";
        if (padi == PADI_START) return "OPTIONS";
        break;
    }
    return pad_input_name(padi, IC_IS_PS(kind));
}

const uint32_t *icon_picture(int icon) {         /* one thread (the game's); each once */
    static uint32_t **px;
    if (icon <= 0 || icon > button_icons_n) return NULL;
    if (!px && !(px = (uint32_t **)calloc((size_t)button_icons_n, sizeof *px))) return NULL;
    uint32_t **p = &px[icon - 1];
    if (!*p) {
        int w = 0, h = 0, c;
        const button_icon *b = &button_icons[icon - 1];
        uint8_t *rgba = stbi_load_from_memory(button_icon_data + b->at, (int)b->size, &w, &h, &c, 4);
        if (rgba && w == ICON_SIZE && h == ICON_SIZE && (*p = (uint32_t *)malloc(ICON_SIZE * ICON_SIZE * 4)) != NULL)
            for (int i = 0; i < ICON_SIZE * ICON_SIZE; i++)
                (*p)[i] = (uint32_t)rgba[4 * i + 3] << 24 | (uint32_t)rgba[4 * i] << 16 | (uint32_t)rgba[4 * i + 1] << 8 | rgba[4 * i + 2];
        stbi_image_free(rgba);
    }
    return *p;
}

uint32_t icon_sample(const uint32_t *px, float x, float y, float size) {
    enum { TAPS = 3 };
    float sum[4] = { 0 };
    for (int j = 0; j < TAPS; j++)
        for (int i = 0; i < TAPS; i++) {
            const float sx = x - 0.5f + size * (((float)i + 0.5f) / TAPS - 0.5f), sy = y - 0.5f + size * (((float)j + 0.5f) / TAPS - 0.5f);
            const int x0 = (int)floorf(sx), y0 = (int)floorf(sy);
            for (int k = 0; k < 4; k++) {
                const int xx = x0 + (k & 1), yy = y0 + (k >> 1);
                if (xx < 0 || yy < 0 || xx >= ICON_SIZE || yy >= ICON_SIZE) continue;
                const float fx = sx - (float)x0, fy = sy - (float)y0;
                const uint32_t c = px[yy * ICON_SIZE + xx];
                const float w = (k & 1 ? fx : 1.0f - fx) * (k >> 1 ? fy : 1.0f - fy) * (float)(c >> 24);
                sum[3] += w;
                for (int n = 0; n < 3; n++) sum[n] += w * (float)(c >> 8 * n & 255);
            }
        }
    if (sum[3] < 0.5f) return 0;
    uint32_t out = (uint32_t)(sum[3] / (TAPS * TAPS) + 0.5f) << 24;
    for (int n = 0; n < 3; n++) out |= (uint32_t)(sum[n] / sum[3] + 0.5f) << 8 * n;
    return out;
}

int icon_is_key(int icon) { return icon > 0 && icon <= button_icons_n && !strncmp(button_icons[icon - 1].name, "keyboard", 8); }

/* What the edge of the picture reaches without crossing something solid is outside; the holes left are the sign.
 * A mouse has none: it is its own sign, the button that is meant (red) brightest. */
int icon_sign(int icon, uint8_t out[ICON_SIZE * ICON_SIZE]) {
    enum { N = ICON_SIZE };
    const uint32_t *px = icon_picture(icon);
    if (!px) return 0;
    static uint8_t seen[N * N];
    static uint16_t todo[N * N];
    int n = 0, any = 0;
    const int mouse = !strncmp(button_icons[icon - 1].name, "mouse", 5);
    memset(seen, 0, sizeof seen);
    for (int i = 0; i < N; i++) {
        const int edge[4] = { i, (N - 1) * N + i, i * N, i * N + N - 1 };
        for (int k = 0; k < 4; k++) if (!seen[edge[k]] && px[edge[k]] >> 24 < 240) { seen[edge[k]] = 1; todo[n++] = (uint16_t)edge[k]; }
    }
    while (n) {
        const int at = todo[--n], x = at % N, y = at / N;
        const int next[4] = { x ? at - 1 : -1, x < N - 1 ? at + 1 : -1, y ? at - N : -1, y < N - 1 ? at + N : -1 };
        for (int k = 0; k < 4; k++) if (next[k] >= 0 && !seen[next[k]] && px[next[k]] >> 24 < 240) { seen[next[k]] = 1; todo[n++] = (uint16_t)next[k]; }
    }
    for (int i = 0; i < N * N; i++) {
        out[i] = mouse ? (uint8_t)((px[i] >> 24) * ((px[i] >> 8 & 255) < 128 ? 100 : 45) / 100) : seen[i] ? 0 : (uint8_t)(255 - (px[i] >> 24));
        any |= out[i] > 90;
    }
    return any;
}
