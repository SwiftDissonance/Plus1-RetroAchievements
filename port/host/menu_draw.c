/* The settings menu's picture (menu.c has what it does, menu.h the layout): the categories at the left,
 * the page at the right, what the picked item does under them, and the buttons. Drawn with ui.c, in
 * the style of the game's own windows.
 *
 * MIT License (see LICENSE at the repository root). */
#include "menu.h"
#include "icons.h"
#include "ui.h"
#include "update.h"
#include "winkeys.h"

#include <stdio.h>
#include <string.h>

#define PG_R (MENU_RIGHT_X + MENU_RIGHT_W)
#define BODY 8.6f      /* the letters' size */
#define SMALL 7.6f

static const char *const NAMES[MENU_ITEMS] = {
    [MENU_GRAPHICS] = "Graphics", [MENU_HUD] = "HUD", [MENU_AUDIO] = "Audio", [MENU_NETWORK] = "Network", [MENU_RA] = "RetroAchievements",
    [MENU_FONT] = "Font", [MENU_CONTROLS] = "Controls", [MENU_TESTS] = "Tests", [MENU_PLUGINS] = "Plugins",
    [MENU_PLUGIN_SETTINGS] = "Plugin settings", [MENU_RESTART] = "Restart game", [MENU_QUIT] = "Quit game", [MENU_CLOSE] = "Close",
    [MENU_UPDATE] = "Updates", [MENU_UPD_GO] = "Look for a new version", [MENU_UPD_AUTO] = "Look at every start",
    [MENU_HUD_SIZE] = "HUD size", [MENU_HIDE_HUD] = "Hide HUD", [MENU_MULTIPLIERS] = "Multiplier text", [MENU_TIMER] = "Timer",
    [MENU_BUBBLES] = "Speech bubbles",
    [MENU_MASTER_VOL] = "Master volume", [MENU_MUSIC_VOL] = "Music volume", [MENU_VOICE_VOL] = "Voices volume",
    [MENU_MOVIE_VOL] = "Movies volume", [MENU_SFX_VOL] = "SFX volume", [MENU_ATTENUATION] = "Attenuation", [MENU_EN_VOICES] = "English voices",
    [MENU_NET_SERVER] = "Internet server", [MENU_NET_ACCOUNT] = "Account", [MENU_NET_PASSWORD] = "Password", [MENU_NET_SAVED] = "Saved servers",
    [MENU_NET_HOST_PORT] = "Host port", [MENU_NET_JOIN] = "Join address", [MENU_PSN_MISSIONS] = "Ad hoc PSN missions",
    [MENU_RA_USER] = "User name", [MENU_RA_PASSWORD] = "Password", [MENU_RA_SIGN] = "Sign in", [MENU_RA_LIST] = "Achievements",
    [MENU_RS_ON] = "Right stick", [MENU_RS_SPEED] = "Sensitivity X", [MENU_RS_SPEED_Y] = "Sensitivity Y", [MENU_DEADZONE] = "Stick deadzone",
    [MENU_MOUSE_CAM] = "Mouse camera", [MENU_KEYS] = "Keyboard/mouse", [MENU_PAD] = "Controller", [MENU_SWAP_OC] = "Circle/Cross", [MENU_PROMPTS] = "Button prompts",
    [MENU_PC_TYPING] = "Keyboard typing", [MENU_LOCKON] = "Enhanced lock on", [MENU_TOUCH_COLOR] = "Touch color", [MENU_TOUCH_ALPHA] = "Touch opacity",
    [MENU_TEST_TICKS] = "Tick pacing", [MENU_TEST_LOGIC] = "30 Hz logic",
    [MENU_FRAME_RATE] = "Frame rate", [MENU_FPS_FIXES] = "FPS fixes", [MENU_FPS_COUNTER] = "FPS counter", [MENU_RESOLUTION] = "Resolution",
    [MENU_CROP] = "Crop to 16:9", [MENU_RENDER_SCALE] = "Render scale", [MENU_D3D_SCALE] = "D3D11 scale", [MENU_FXAA] = "FXAA",
    [MENU_TEX_SCALE] = "Texture scaling", [MENU_AUTO_HDR] = "Auto HDR", [MENU_RENDERER] = "Renderer", [MENU_DRAW_DIST] = "Draw distance",
    [MENU_VERTEX_WORK] = "Vertex work", [MENU_INTERP] = "Interpolation", [MENU_EXTRACT_MODELS] = "Extract models", [MENU_LOAD_MODELS] = "Load models",
    [MENU_KEY_FIRST + KB_UP] = "Up", [MENU_KEY_FIRST + KB_DOWN] = "Down", [MENU_KEY_FIRST + KB_LEFT] = "Left", [MENU_KEY_FIRST + KB_RIGHT] = "Right",
    [MENU_KEY_FIRST + KB_TRIANGLE] = "Triangle", [MENU_KEY_FIRST + KB_CIRCLE] = "Circle", [MENU_KEY_FIRST + KB_CROSS] = "Cross",
    [MENU_KEY_FIRST + KB_SQUARE] = "Square", [MENU_KEY_FIRST + KB_L] = "L", [MENU_KEY_FIRST + KB_R] = "R",
    [MENU_KEY_FIRST + KB_START] = "Start", [MENU_KEY_FIRST + KB_SELECT] = "Select", [MENU_KEY_FIRST + KB_STICK_UP] = "Stick up",
    [MENU_KEY_FIRST + KB_STICK_DOWN] = "Stick down", [MENU_KEY_FIRST + KB_STICK_LEFT] = "Stick left", [MENU_KEY_FIRST + KB_STICK_RIGHT] = "Stick right",
    [MENU_KEY_FIRST + KB_FIRST_PERSON] = "First person", [MENU_KEYS_RESET] = "Default keys",
    [MENU_PAD_FIRST + PADR_UP] = "Up", [MENU_PAD_FIRST + PADR_DOWN] = "Down", [MENU_PAD_FIRST + PADR_LEFT] = "Left", [MENU_PAD_FIRST + PADR_RIGHT] = "Right",
    [MENU_PAD_FIRST + PADR_TRIANGLE] = "Triangle", [MENU_PAD_FIRST + PADR_CIRCLE] = "Circle", [MENU_PAD_FIRST + PADR_CROSS] = "Cross",
    [MENU_PAD_FIRST + PADR_SQUARE] = "Square", [MENU_PAD_FIRST + PADR_L] = "L", [MENU_PAD_FIRST + PADR_R] = "R",
    [MENU_PAD_FIRST + PADR_START] = "Start", [MENU_PAD_FIRST + PADR_SELECT] = "Select", [MENU_PAD_FIRST + PADR_FIRST_PERSON] = "First person",
    [MENU_PAD_FIRST + PADR_MENU] = "Settings menu", [MENU_PAD_RESET] = "Default buttons" };

/* What an item does, on at most two lines (about 100 letters each). */
static const char *const HELP[MENU_ITEMS] = {
    [MENU_GRAPHICS] = "Frame rate, window size, picture quality and the renderer.",
    [MENU_HUD] = "What the game shows over the action, and how large.",
    [MENU_AUDIO] = "Volumes, and the English voices if you installed them.",
    [MENU_NETWORK] = "The Internet Multi Mode server, your account, and direct play with friends.",
    [MENU_RA] = "Sign in to RetroAchievements and see your achievements.",
    [MENU_FONT] = "The font of the game's own text: the PSP's, the system's, or a file in the fonts folder.",
    [MENU_CONTROLS] = "Controller, keyboard and mouse, the camera and the lock-on.",
    [MENU_TESTS] = "Experiments for 60 and 120 FPS. Off unless you are testing them.",
    [MENU_PLUGINS] = "Switch plugins on and off.",
    [MENU_PLUGIN_SETTINGS] = "The settings your plugins offer.",
    [MENU_UPDATE] = "New versions of this fork: what is new, and installing them.",
    [MENU_UPD_AUTO] = "The game asks GitHub for a newer version when it starts. Nothing is downloaded until you say so.",
    [MENU_RESTART] = "Close the game and start it again, for the settings that need it.",
    [MENU_QUIT] = "Close the game. Save in the game first.",
    [MENU_CLOSE] = "Back to the game. Your settings are saved already.",
    [MENU_HUD_SIZE] = "The size of the HUD during play, numbers and text included. Only on your screen.",
    [MENU_HIDE_HUD] = "No HUD at all, for a clean picture. It is back at every start.",
    [MENU_MULTIPLIERS] = "The experience and drop multipliers at the right edge. Hidden, they still count.",
    [MENU_TIMER] = "A mission's timer. Hidden, the time still counts.",
    [MENU_BUBBLES] = "The size of speech bubbles and their text. Only on your screen.",
    [MENU_MASTER_VOL] = "Everything together.",
    [MENU_MUSIC_VOL] = "The game's music.",
    [MENU_VOICE_VOL] = "Voice clips in missions and shops.",
    [MENU_MOVIE_VOL] = "The sound of the story movies.",
    [MENU_SFX_VOL] = "Sound effects.",
    [MENU_ATTENUATION] = "The game gets quieter while another program plays sound.",
    [MENU_EN_VOICES] = "The US release's English voices in movies, shops and missions. Off: Japanese.",
    [MENU_NET_SERVER] = "The server for the game's Internet Multi Mode. Counts the next time you enter it.",
    [MENU_NET_ACCOUNT] = "Your account on the server above. Empty: a guest, if the server lets guests in.",
    [MENU_NET_PASSWORD] = "Your account's password on the server above.",
    [MENU_NET_HOST_PORT] = "The port you host Multi Mode on. Over the internet, forward this TCP port.",
    [MENU_NET_JOIN] = "The host's address for Multi Mode. Empty: you are asked when you join.",
    [MENU_PSN_MISSIONS] = "Ad hoc play also offers the missions of the PSN mode.",
    [MENU_RA_USER] = "Your user name on retroachievements.org.",
    [MENU_RA_PASSWORD] = "Used once to sign in, and never saved.",
    [MENU_RA_SIGN] = "Signs you in with the user name and password above. You stay signed in the next time.",
    [MENU_RA_LIST] = "The achievements of this game, and which ones you have.",
    [MENU_RS_ON] = "The right stick turns the camera.",
    [MENU_RS_SPEED] = "How fast the right stick turns the camera left and right.",
    [MENU_RS_SPEED_Y] = "How fast the right stick turns the camera up and down.",
    [MENU_DEADZONE] = "How far a stick moves before it counts. Raise it if the camera drifts by itself.",
    [MENU_MOUSE_CAM] = "The mouse turns the camera.",
    [MENU_KEYS] = "Which keys and mouse buttons do what: two for each control.",
    [MENU_PAD] = "Which controller buttons do what: two for each control.",
    [MENU_SWAP_OC] = "Swapped: Cross accepts and Circle goes back, on the controller. Keyboard keys stay as they are.",
    [MENU_PROMPTS] = "The buttons shown here and in the game. Auto: those of the controller or keyboard you used last.",
    [MENU_PC_TYPING] = "Type chat, names and searches on your PC keyboard while the game's own keyboard is open.",
    [MENU_LOCKON] = "Let go of the button while locked on, and the lock stays. Set the game's own lock-on option to HOLD.",
    [MENU_TOUCH_COLOR] = "The color of the buttons on the touch screen.",
    [MENU_TOUCH_ALPHA] = "How solid the buttons on the touch screen are.",
    [MENU_TEST_TICKS] = "At 60 and 120 FPS, the game's tick counters run as at 30.",
    [MENU_TEST_LOGIC] = "At 60 and 120 FPS, what the game counts in frames runs 30 times a second.",
    [MENU_FRAME_RATE] = "How many pictures a second. 60 is recommended. 120 is switched off, because it makes the game crash.",
    [MENU_FPS_FIXES] = "Corrections for speeds and timers above 30 FPS. Leave this on.",
    [MENU_FPS_COUNTER] = "The real frame rate, in the corner.",
    [MENU_RESOLUTION] = "The window's size. Alt+Enter switches fullscreen too.",
    [MENU_CROP] = "Two of the picture's 272 rows fall just outside a 16:9 screen, so that every edge is sharp.",
    [MENU_RENDER_SCALE] = "The height the 3D picture is drawn at. Higher is sharper, and more work for the graphics card.",
    [MENU_D3D_SCALE] = "How many times the PSP's 480x272 the picture is drawn at: 4X is 1920x1088. Higher is sharper.",
    [MENU_FXAA] = "Smoother edges on the game's picture, never on the menus.",
    [MENU_TEX_SCALE] = "Smooths the game's textures to four times their size, where no texture pack replaces them.",
    [MENU_AUTO_HDR] = "Windows' Auto HDR for this game. Needs an HDR screen.",
    [MENU_RENDERER] = "What draws the game. Try the other one if the picture has problems.",
    [MENU_DRAW_DIST] = "Far: the world, characters and objects are drawn from farther away.",
    [MENU_VERTEX_WORK] = "Where 3D models are worked out. The graphics card (GPU) is faster.",
    [MENU_INTERP] = "The game runs at half the frame rate, with blended pictures between. OpenGL only.",
    [MENU_EXTRACT_MODELS] = "Writes the game's models to the Data folder, to look at or change.",
    [MENU_LOAD_MODELS] = "Models in the Data folder replace the game's as they load.",
    [MENU_KEYS_RESET] = "Every key and mouse button back to how it was at first.",
    [MENU_PAD_RESET] = "Every controller button back to how it was at first.",
    [MENU_PAD_FIRST + PADR_FIRST_PERSON] = "The same as the game's lock-on button and the D-pad, where the game allows it.",
    [MENU_PAD_FIRST + PADR_MENU] = "Opens and closes this menu. It always keeps at least one button." };

static const char *page_title(const menu_state *m) {
    switch (m->page) {
    case MENU_PAGE_AUDIO:    return "Audio";
    case MENU_PAGE_HUD:      return "HUD";
    case MENU_PAGE_NETWORK:  return "Network";
    case MENU_PAGE_RA:       return "RetroAchievements";
    case MENU_PAGE_RA_LIST:  return "Achievements";
    case MENU_PAGE_UPDATE:   return "Updates";
    case MENU_PAGE_CONTROLS: return "Controls";
    case MENU_PAGE_KEYS:     return "Controls  >  Keyboard/mouse";
    case MENU_PAGE_PAD:      return "Controls  >  Controller";
    case MENU_PAGE_TESTS:    return "Tests (60 / 120 FPS)";
    case MENU_PAGE_GRAPHICS: return "Graphics";
    case MENU_PAGE_PLUGINS:  return m->plugin_mode ? "Plugin settings" : "Plugins";
    default:                 return m->sel == MENU_FONT ? "Font" : m->sel == MENU_RESTART ? "Restart game" : m->sel == MENU_QUIT ? "Quit game" : "Close";
    }
}

static int is_on(const menu_state *m, int i) {
    switch (i) {
    case MENU_HIDE_HUD:     return m->hide_hud;
    case MENU_MULTIPLIERS:  return m->multipliers;
    case MENU_TIMER:        return m->timer;
    case MENU_ATTENUATION:  return m->att != ATT_OFF;
    case MENU_EN_VOICES:    return m->en_voices;
    case MENU_PSN_MISSIONS: return m->psn_missions;
    case MENU_RS_ON:        return m->rs_on;
    case MENU_MOUSE_CAM:    return m->mouse_cam;
    case MENU_PC_TYPING:    return m->pc_typing;
    case MENU_LOCKON:       return m->lockon;
    case MENU_TEST_TICKS:   return m->test_ticks;
    case MENU_TEST_LOGIC:   return m->test_logic;
    case MENU_FPS_COUNTER:  return m->show_fps;
    case MENU_CROP:         return m->crop;
    case MENU_FXAA:         return m->fxaa;
    case MENU_TEX_SCALE:    return m->tex_scale;
    case MENU_AUTO_HDR:     return m->auto_hdr;
    case MENU_INTERP:       return m->interp;
    case MENU_UPD_AUTO:     return m->upd_auto;
    case MENU_LOAD_MODELS:  return m->load_models;
    default: {
        const int k = i >= MENU_PLUGIN_FIRST && i < MENU_PLUGINS_BACK ? menu_plugin_at(m, m->plugin_first + i - MENU_PLUGIN_FIRST) : -1;
        return k >= 0 && m->plugin_enabled && m->plugin_enabled(k);
    }
    }
}

/* Chosen, but only used from the next start. */
static int needs_restart(const menu_state *m, int i) {
    return i == MENU_RENDERER ? m->renderer != m->renderer_now : i == MENU_RENDER_SCALE ? m->render_scale != m->render_scale_now
         : i == MENU_D3D_SCALE ? m->d3d_scale != m->d3d_scale_now : i == MENU_AUTO_HDR ? m->auto_hdr != m->auto_hdr_now
         : i == MENU_TEX_SCALE && m->tex_scale != m->tex_scale_now;
}

#define AUTO_SERVER "Auto (find on LAN)"

/* A choice's or a text's value. */
static void value(const menu_state *m, int i, char *out, size_t cap) {
    static const char *const FIXES[] = { "Off", "On", "On", "Timing only", "No arrival", "No sites", "No period" };
    const char *s = "";
    out[0] = '\0';
    switch (i) {
    case MENU_FRAME_RATE:   snprintf(out, cap, "%d FPS", m->fps); return;
    case MENU_FPS_FIXES:    s = m->fps_fixes >= 0 && m->fps_fixes <= 6 ? FIXES[m->fps_fixes] : "On"; break;
    case MENU_RESOLUTION: { int w, h; if (menu_res_size(m->res, &w, &h)) { snprintf(out, cap, "%d x %d", w, h); return; } s = "Fullscreen"; break; }
    case MENU_RENDER_SCALE: s = m->render_scale == RS_NATIVE ? "Native" : menu_render_scale_name(m->render_scale); break;
    case MENU_D3D_SCALE:    snprintf(out, cap, "%dX", m->d3d_scale); return;
    case MENU_RENDERER:     s = m->renderer == REN_GL ? "OpenGL" : "Direct3D 11"; break;
    case MENU_DRAW_DIST:    s = m->draw_dist ? "Far" : "Normal"; break;
    case MENU_VERTEX_WORK:  s = m->gpu_vertex ? "GPU" : "CPU"; break;
    case MENU_SWAP_OC:      s = m->swap_oc ? "Swapped" : "Normal"; break;
    case MENU_PROMPTS: {
        static const char *const P[PROMPTS_N] = { "Auto", "Xbox", "PlayStation", "Nintendo", "Steam Deck", "Keyboard" };
        s = P[m->prompts < 0 || m->prompts >= PROMPTS_N ? 0 : m->prompts];
        break;
    }
    case MENU_TOUCH_COLOR:  s = menu_touch_color_name(m->touch_color); break;
    case MENU_FONT:         s = m->font_name[0] ? m->font_name : "None"; break;
    case MENU_EXTRACT_MODELS: s = m->model_note; break;
    case MENU_EN_VOICES:    s = "Not installed"; break;
    case MENU_HUD_SIZE:     snprintf(out, cap, "%d%%", m->hud_size); return;
    case MENU_BUBBLES:      snprintf(out, cap, "%d%%", m->bubbles); return;
    case MENU_RS_SPEED:     snprintf(out, cap, "%.2fX", (double)menu_rs_speed(m)); return;
    case MENU_RS_SPEED_Y:   snprintf(out, cap, "%.2fX", (double)menu_rs_speed_y(m)); return;
    case MENU_DEADZONE:     if (m->deadzone) { snprintf(out, cap, "%d%%", menu_deadzone_pct(m)); return; } s = "Default"; break;
    case MENU_TOUCH_ALPHA:  snprintf(out, cap, "%d%%", m->touch_alpha * 10); return;
    case MENU_NET_SERVER:   s = !strcmp(m->net_server, "auto") ? AUTO_SERVER : m->net_server[0] ? m->net_server : "None"; break;
    case MENU_NET_JOIN:     s = m->net_join[0] ? m->net_join : "Asked when you join"; break;
    case MENU_NET_HOST_PORT: s = m->net_port; break;
    case MENU_NET_ACCOUNT:  s = m->net_account[0] ? m->net_account : "None (a guest)"; break;
    case MENU_NET_PASSWORD: case MENU_RA_PASSWORD: {
        const int n = (int)strlen(i == MENU_RA_PASSWORD ? m->ra_password : m->net_password);
        if (n) { snprintf(out, cap, "%.*s", n < 20 ? n : 20, "********************"); return; }
        s = "None";
        break;
    }
    case MENU_NET_SAVED: {
        int extra;
        const char *addr;
        const int k = menu_saved_pick(m, &extra, &addr);
        s = m->net_confirm ? "Select again: delete" : !extra && m->net_saved_name[k][0] ? m->net_saved_name[k] : !strcmp(addr, "auto") ? AUTO_SERVER : addr;
        break;
    }
    case MENU_RA_USER:      s = m->ra_user[0] ? m->ra_user : "None"; break;
    case MENU_RA_SIGN:      s = m->ra_who; break;
    case MENU_RA_LIST:      s = m->ra_state; break;
    default:
        if (i >= MENU_MASTER_VOL && i <= MENU_SFX_VOL) { snprintf(out, cap, "%d%%", m->vol[i - MENU_MASTER_VOL] * 10); return; }
        break;
    }
    snprintf(out, cap, "%s", s);
}

/* ---- the pieces ------------------------------------------------------------ */

static void arrow(const ui *u, float x, float y, float r, int right, uint32_t c) {
    const float d = right ? r : -r;
    ui_tri(u, x - d * 0.6f, y - r, x + d * 0.8f, y, x - d * 0.6f, y + r, c);
}

static void toggle(const ui *u, float x, float y, int on) {
    const float w = 21.0f, h = 9.0f;
    ui_round(u, x, y - h / 2, w, h, h / 2, on ? 0xFF3FB347u : 0xFF0A1B33u, on ? 0xFF79E36Fu : 0xFF1A3454u, on ? 0xFFD6FFD0u : UI_EDGE_LO, 0.6f);
    ui_round(u, on ? x + w - h + 1.0f : x + 1.0f, y - h / 2 + 1.0f, h - 2.0f, h - 2.0f, h, 0xFFFFFFFFu, 0xFFC9D8E6u, 0, 0);
    ui_text(u, UI_BOLD, BODY, x + w + 5.0f, y - 3.1f, on ? "On" : "Off", on ? UI_WHITE : UI_DIM);
}

static void bar(const ui *u, float x, float y, float w, float h, float at, uint32_t lo, uint32_t hi) {
    ui_round(u, x, y, w, h, h / 2, 0xFF061427u, 0xFF12294Au, UI_EDGE_LO, 0.5f);
    if (at > 0.0f) ui_round(u, x + 0.8f, y + 0.8f, (w - 1.6f) * at < h - 1.6f ? h - 1.6f : (w - 1.6f) * at, h - 1.6f, h, hi, lo, 0, 0);
}

static void scroll_bar(const ui *u, float y, float h, int first, int seen, int n) {
    if (n <= seen) return;
    const float x = PG_R - 7.5f;
    ui_round(u, x, y, 3.0f, h, 1.5f, 0xFF061427u, 0xFF061427u, UI_EDGE_LO, 0.4f);
    ui_round(u, x + 0.4f, y + h * (float)first / (float)n, 2.2f, h * (float)seen / (float)n, 1.1f, UI_EDGE, UI_CYAN, 0, 0);
}

/* The edited text: masked if it is a password, its end in sight, the caret after `at`. */
static void draw_edit(const ui *u, const menu_state *m, float x, float y, float w) {
    char t[NET_TEXT];
    snprintf(t, sizeof t, "%s", m->net_buf);
    if (menu_is_password(m->net_edit) && !m->net_show_pw) for (char *c = t; *c; c++) *c = '*';
    int n = (int)strlen(t), at = m->net_caret < n ? m->net_caret : n, from = 0;
    char part[NET_TEXT];
    float cx;
    for (;; from++) {
        snprintf(part, sizeof part, "%.*s", at - from, t + from);
        cx = ui_width(UI_REGULAR, BODY, part);
        if (cx <= w - 8.0f || from >= at) break;
    }
    ui_box(u, x - 4, y + 1.2f, w, MENU_ROW_H - 2.4f, 0, 0, 0, 0, 0xFF04101Fu, 0xFF0A1D38u, UI_ORANGE, 0.7f);
    ui_text(u, UI_REGULAR, BODY, x, y + 3.4f, part, UI_WHITE);
    const int shows = from + (int)(w / 3.0f);
    snprintf(part, sizeof part, "%.*s", shows > at ? shows - at : 0, t + at);
    char fit[NET_TEXT];
    int k = (int)strlen(part);
    do snprintf(fit, sizeof fit, "%.*s", k, part); while (k-- > 0 && cx + ui_width(UI_REGULAR, BODY, fit) > w - 6.0f);
    ui_text(u, UI_REGULAR, BODY, x + cx, y + 3.4f, fit, UI_WHITE);
    ui_box(u, x + cx - 0.3f, y + 2.6f, 0.9f, MENU_ROW_H - 5.2f, 0, 0, 0, 0, UI_AMBER, UI_AMBER, 0, 0);
}

/* An input's name beside its picture. */
static const char *pad_name(int kind, int in) {
    switch (in) {
    case PADI_UP: return "Up"; case PADI_DOWN: return "Down"; case PADI_LEFT: return "Left"; case PADI_RIGHT: return "Right";
    }
    return icon_pad_name(kind, in);
}

static void draw_inputs(const ui *u, const menu_state *m, int item, float y, int pick) {
    const int pad = item >= MENU_PAD_FIRST;
    for (int c = 0; c < 2; c++) {
        const float x = c ? MENU_COL2_X : MENU_VALUE_X;
        const int mine = pick && c == (pad ? m->pad_col : m->key_col), wait = mine && item == (pad ? m->pad_wait : m->key_wait);
        char kn[24] = "";
        if (!pad) key_name(m->keys.vk[item - MENU_KEY_FIRST][c], kn, sizeof kn);
        const int in = pad ? m->pad.in[item - MENU_PAD_FIRST][c] : 0, none = pad ? !in : !kn[0];
        ui_box(u, x - 4, y + 1.2f, 78.0f, MENU_ROW_H - 2.4f, 0, 2.5f, 0, 2.5f, mine ? 0xFF0B2A50u : 0x90061427u, mine ? 0xFF061B38u : 0x90061427u,
               wait ? UI_ORANGE : mine ? UI_AMBER : 0x60608DB8u, mine ? 0.8f : 0.5f);
        if (wait) ui_text(u, UI_BOLD, SMALL, x, y + 3.7f, "Press...", UI_ORANGE);
        else if (none) ui_text(u, UI_REGULAR, SMALL, x, y + 3.7f, "-", UI_DIM);
        else {
            const int kind = pad ? m->pad_kind : IC_KEYS, what = pad ? in : (int)m->keys.vk[item - MENU_KEY_FIRST][c];
            const int icon = pad ? icon_of_pad(kind, in) : icon_of_key((unsigned)what, 0);
            const float w = icon ? ui_button(u, x - 1.0f, y + 3.6f, kind, what) + 2.0f : 0.0f;
            ui_text_cut(u, UI_BOLD, SMALL, x + w, y + 3.7f, 70.0f - w, pad ? pad_name(kind, in) : kn, mine ? UI_WHITE : UI_TEXT);
        }
    }
}

/* FRAME RATE: all three to see, 120 greyed out where it cannot be chosen. */
static void draw_fps(const ui *u, const menu_state *m, float y, int pick) {
    static const int F[3] = { 30, 60, 120 };
    for (int k = 0; k < 3; k++) {
        const float x = MENU_VALUE_X - 4.0f + MENU_FPS_W * (float)k, w = MENU_FPS_W - 4.0f;
        const int on = m->fps == F[k], off = k == 2 && !m->fps120;
        char t[12];
        snprintf(t, sizeof t, "%d FPS", F[k]);
        ui_box(u, x, y + 1.4f, w, MENU_ROW_H - 2.8f, 0, 3, 0, 3, on ? 0xFF7FD2FFu : off ? 0x50061427u : 0x90061427u, on ? 0xFF2F86CCu : off ? 0x50061427u : 0x90061427u,
               on ? UI_WHITE : off ? 0x40608DB8u : pick ? UI_EDGE : 0x90608DB8u, on ? 0.7f : 0.5f);
        const uint32_t c = on ? 0xFF05203Cu : off ? 0xFF5C708Au : UI_TEXT;
        ui_text_mid(u, on ? UI_BOLD : UI_REGULAR, 8.0f, x + w / 2, y + 3.7f, t, c);
        if (off) ui_line(u, x + w / 2 - ui_width(UI_REGULAR, 8.0f, t) / 2 - 1.0f, y + MENU_ROW_H / 2 + 0.2f, x + w / 2 + ui_width(UI_REGULAR, 8.0f, t) / 2 + 1.0f, y + MENU_ROW_H / 2 + 0.2f, 0.5f, c);
    }
}

static const char *update_action(const menu_state *m, char *out, size_t cap) {
    switch (m->upd_state) {
    case UP_CHECKING: return "Looking...";
    case UP_FOUND:    snprintf(out, cap, "Download %s", m->upd_next); return out;
    case UP_LOADING:  return "Downloading...";
    case UP_READY:    snprintf(out, cap, "Install %s", m->upd_next); return out;
    case UP_FAILED:   return "Try again";
    default:          return "Look for a new version";
    }
}

static void draw_row(const ui *u, const menu_state *m, int i, float y, int pick) {
    char v[80];
    const char *name = NAMES[i] ? NAMES[i] : "Back";
    int kind = menu_kind(m, i);
    float at;
    const float x = MENU_RIGHT_X + 14.0f, ty = y + 3.4f;
    if (pick) ui_pick(u, MENU_RIGHT_X + 4.0f, y + 0.4f, MENU_RIGHT_W - 14.0f, MENU_ROW_H - 0.8f);
    if (i >= MENU_PLUGIN_FIRST && i < MENU_PLUGINS_BACK) {
        const int k = menu_plugin_at(m, m->plugin_first + i - MENU_PLUGIN_FIRST);
        name = menu_plugin_count(m) <= 0 ? (m->plugin_mode ? "No plugin settings" : "No plugins") : k >= 0 && m->plugin_label ? m->plugin_label(k) : "?";
    }
    if (i == MENU_RA_SIGN && m->ra_in) name = "Sign out";
    char act[48];
    if (i == MENU_UPD_GO) name = update_action(m, act, sizeof act);
    if (!NAMES[i] && kind == MK_ACTION) arrow(u, x + 2.0f, y + MENU_ROW_H / 2, 2.4f, 0, pick ? UI_AMBER : UI_DIM);
    ui_text_cut(u, pick ? UI_BOLD : UI_REGULAR, BODY, !NAMES[i] && kind == MK_ACTION ? x + 9.0f : x, ty, MENU_VALUE_X - x - 10.0f, name, pick ? UI_WHITE : UI_TEXT);

    const uint32_t col = pick ? UI_WHITE : UI_TEXT;
    if (m->net_edit && i == m->net_edit) { draw_edit(u, m, MENU_VALUE_X, y, MENU_VALUE_W); return; }
    if (kind == MK_INPUTS) { draw_inputs(u, m, i, y, pick); return; }
    if (i == MENU_FRAME_RATE) { draw_fps(u, m, y, pick); return; }
    if (kind == MK_SWITCH) toggle(u, MENU_VALUE_X, y + MENU_ROW_H / 2, is_on(m, i));
    value(m, i, v, sizeof v);
    if (kind == MK_SLIDER) {
        menu_slider(m, i, &at);
        bar(u, MENU_VALUE_X, y + MENU_ROW_H / 2 - 2.2f, MENU_SLIDER_W, 4.4f, at, 0xFF1F78C8u, 0xFF7FD2FFu);
        ui_round(u, MENU_VALUE_X + (MENU_SLIDER_W - 5.0f) * at, y + MENU_ROW_H / 2 - 4.0f, 5.0f, 8.0f, 1.5f, 0xFFFFFFFFu, 0xFFB9CFE2u, 0xFF12294Au, 0.4f);
        ui_text(u, UI_BOLD, BODY, MENU_VALUE_X + MENU_SLIDER_W + 8.0f, ty, v, col);
    } else if (kind == MK_CHOICE) {
        const float w = needs_restart(m, i) ? MENU_VALUE_W - 62.0f : MENU_VALUE_W - 4.0f, tw = ui_width(UI_BOLD, BODY, v), room = w - 22.0f;
        arrow(u, MENU_VALUE_X + 2.0f, y + MENU_ROW_H / 2, 2.7f, 0, pick ? UI_AMBER : UI_EDGE_LO);
        arrow(u, MENU_VALUE_X + w - 4.0f, y + MENU_ROW_H / 2, 2.7f, 1, pick ? UI_AMBER : UI_EDGE_LO);
        ui_text_cut(u, UI_BOLD, BODY, MENU_VALUE_X + 9.0f + (tw < room ? (room - tw) / 2 : 0), ty, room, v, i == MENU_NET_SAVED && m->net_confirm ? UI_ORANGE : col);
    } else if (kind == MK_PAGE) {
        if (v[0]) ui_text_cut(u, UI_BOLD, BODY, MENU_VALUE_X, ty, MENU_VALUE_W - 16.0f, v, col);
        arrow(u, PG_R - 20.0f, y + MENU_ROW_H / 2, 2.7f, 1, pick ? UI_AMBER : UI_EDGE_LO);
    } else if (kind == MK_TEXT) {
        const int none = !strncmp(v, "None", 4) || !strncmp(v, "Asked", 5);
        ui_box(u, MENU_VALUE_X - 4, y + 1.2f, MENU_VALUE_W, MENU_ROW_H - 2.4f, 0, 0, 0, 0, 0x90061427u, 0x90061427u, 0x60608DB8u, 0.5f);
        ui_text_cut(u, UI_REGULAR, BODY, MENU_VALUE_X, ty, MENU_VALUE_W - 8.0f, v, none ? UI_DIM : col);
    } else if (kind != MK_SWITCH && v[0]) ui_text_cut(u, UI_REGULAR, BODY, MENU_VALUE_X, ty, MENU_VALUE_W, v, col);
    if (needs_restart(m, i)) {
        const float w = 56.0f, bx = PG_R - 13.0f - w;
        ui_box(u, bx, y + 2.2f, w, MENU_ROW_H - 4.4f, 0, 2.5f, 0, 2.5f, 0xFF6A3A10u, 0xFF4A2608u, UI_ORANGE, 0.5f);
        ui_text_mid(u, UI_BOLD, 6.8f, bx + w / 2, y + 4.1f, "After a restart", 0xFFFFD9B0u);
    }
}

static int points(const menu_state *m, unsigned *have, unsigned *all) {
    menu_ra_row a;
    int got = 0;
    *have = *all = 0;
    for (int k = 0; k < m->ra_n && m->ra_row; k++)
        if (m->ra_row(k, &a)) { *all += a.points; if (a.unlocked) { *have += a.points; got++; } }
    return got;
}

static void draw_ra_summary(const ui *u, const menu_state *m, float y) {
    unsigned have, all;
    char t[64];
    const int got = points(m, &have, &all);
    if (m->ra_in && m->ra_n > 0) {
        ui_box(u, MENU_RIGHT_X + 10.0f, y, MENU_RIGHT_W - 20.0f, 40.0f, 0, 5, 0, 5, 0xA00A2242u, 0xA0061429u, UI_EDGE_LO, 0.5f);
        ui_badge(u, MENU_RIGHT_X + 26.0f, y + 20.0f, 8.5f, 1);
        snprintf(t, sizeof t, "%d of %d unlocked", got, m->ra_n);
        ui_text(u, UI_BOLD, 10.0f, MENU_RIGHT_X + 42.0f, y + 8.0f, t, UI_WHITE);
        snprintf(t, sizeof t, "%u of %u points", have, all);
        ui_text_right(u, UI_REGULAR, BODY, PG_R - 20.0f, y + 8.8f, t, UI_AMBER);
        bar(u, MENU_RIGHT_X + 42.0f, y + 23.0f, MENU_RIGHT_W - 62.0f, 7.0f, (float)got / (float)m->ra_n, 0xFF2F9E3Au, 0xFF9BF08Au);
    }
    ui_text_mid(u, UI_REGULAR, SMALL, MENU_RIGHT_X + MENU_RIGHT_W / 2, MENU_BODY_Y + MENU_BODY_H - 22.0f, "Powered by RetroAchievements (retroachievements.org)", UI_DIM);
    ui_text_mid(u, UI_REGULAR, SMALL, MENU_RIGHT_X + MENU_RIGHT_W / 2, MENU_BODY_Y + MENU_BODY_H - 12.0f, "Casual mode", UI_DIM);
}

static void draw_ra_list(const ui *u, const menu_state *m) {
    static const char *const TAB[RA_TABS] = { "All", "Unlocked", "Locked" };
    char t[96];
    unsigned have, all;
    const int got = points(m, &have, &all), n = menu_ra_count(m, m->ra_tab);
    for (int k = 0; k < RA_TABS; k++) {
        const float x = MENU_RIGHT_X + 6.0f + MENU_TAB_W * (float)k, y = MENU_TABS_Y;
        const int on = k == m->ra_tab;
        ui_box(u, x, y + (on ? 0.0f : 1.5f), MENU_TAB_W - 3.0f, MENU_TAB_H - (on ? 0.0f : 1.5f), 0, 5, 0, 0, on ? 0xFF3A8FD8u : 0xC0102846u, on ? 0xFF1A559Cu : 0xC00A1B33u,
               on ? 0xFFBFE6FFu : UI_EDGE_LO, 0.6f);
        snprintf(t, sizeof t, "%s  %d", TAB[k], k == RA_ALL ? m->ra_n : k == RA_UNLOCKED ? got : m->ra_n - got);
        ui_text_mid(u, on ? UI_BOLD : UI_REGULAR, 8.2f, x + MENU_TAB_W / 2 - 3.0f, y + 4.4f, t, on ? UI_WHITE : UI_DIM);
    }
    snprintf(t, sizeof t, "%u / %u points", have, all);
    if (m->ra_n > 0) ui_text_right(u, UI_REGULAR, SMALL, PG_R - 10.0f, MENU_TABS_Y + 4.6f, t, UI_AMBER);
    if (n <= 0) {
        ui_text_mid(u, UI_REGULAR, BODY, MENU_RIGHT_X + MENU_RIGHT_W / 2, MENU_CARDS_Y + 56.0f,
                    !m->ra_in ? "Sign in to see the achievements." : m->ra_n <= 0 ? "No achievements to show." : m->ra_tab == RA_UNLOCKED ? "None unlocked yet. Good luck!"
                                                                   : "You have them all. Congratulations!", UI_DIM);
        return;
    }
    for (int k = 0; k < MENU_RA_ROWS && m->ra_first + k < n; k++) {
        menu_ra_row a;
        float x, y, w, h;
        if (!menu_ra_at(m, m->ra_first + k, &a) || !menu_item_rect(m, MENU_RA_FIRST + k, &x, &y, &w, &h)) continue;
        const int pick = m->sel == MENU_RA_FIRST + k;
        if (pick) ui_pick(u, x, y + 0.5f, w, h - 1.5f);
        else ui_box(u, x, y + 0.5f, w, h - 1.5f, 0, 3.5f, 0, 3.5f, a.unlocked ? 0xA0143C4Cu : 0x800C2342u, a.unlocked ? 0xA00B2433u : 0x80081A33u, 0x50608DB8u, 0.4f);
        ui_badge_picture(u, x + 14.0f, y + h / 2 - 0.3f, 9.8f, a.unlocked, m->ra_badge ? m->ra_badge(a.id) : NULL, 64);
        const int part = a.progress && a.progress[0];
        ui_text_cut(u, UI_BOLD, BODY, x + 29.0f, y + 4.0f, w - 80.0f, a.title, a.unlocked || pick ? UI_WHITE : 0xFFC6D6E8u);
        ui_text_cut(u, UI_REGULAR, SMALL, x + 29.0f, y + 14.0f, w - (part ? 84.0f + ui_width(UI_REGULAR, SMALL, a.progress) : 42.0f), a.desc, pick ? 0xFFDCEEFFu : UI_DIM);
        snprintf(t, sizeof t, "%u pts", a.points);
        ui_text_right(u, UI_BOLD, SMALL, x + w - 7.0f, y + 4.6f, t, a.unlocked ? UI_AMBER : pick ? UI_WHITE : UI_DIM);
        if (part) {
            unsigned p = 0, q = 0;
            const int bars = sscanf(a.progress, "%u/%u", &p, &q) == 2 && q > 0;
            ui_text_right(u, UI_REGULAR, SMALL, x + w - 7.0f, y + 14.0f, a.progress, UI_TEXT);
            if (bars && !a.unlocked) bar(u, x + w - 13.0f - ui_width(UI_REGULAR, SMALL, a.progress) - 34.0f, y + 14.8f, 34.0f, 4.0f, p >= q ? 1.0f : (float)p / (float)q, 0xFF1F78C8u, 0xFF7FD2FFu);
        }
    }
    scroll_bar(u, MENU_CARDS_Y + 1.0f, MENU_CARD_H * MENU_RA_ROWS - 3.0f, m->ra_first, MENU_RA_ROWS, n);
}

/* UPDATES, under its rows: the versions, how far a download is, what is new. */
static void draw_update(const ui *u, const menu_state *m, float y) {
    const float x = MENU_RIGHT_X + 10.0f, w = MENU_RIGHT_W - 20.0f, h = MENU_BODY_Y + MENU_BODY_H - 8.0f - y;
    char t[96];
    ui_box(u, x, y, w, h, 0, 5, 0, 5, 0xA00A2242u, 0xA0061429u, UI_EDGE_LO, 0.5f);
    snprintf(t, sizeof t, "This version: %s", m->upd_now);
    ui_text(u, UI_REGULAR, BODY, x + 10.0f, y + 7.0f, t, UI_TEXT);
    const char *s = m->upd_state == UP_LATEST ? "This is the newest version." : m->upd_state == UP_READY ? "Downloaded and checked." : "";
    if (m->upd_state == UP_FOUND || m->upd_state == UP_LOADING || m->upd_state == UP_READY) {
        snprintf(t, sizeof t, "New: %s", m->upd_next);
        ui_text_right(u, UI_BOLD, BODY, x + w - 12.0f, y + 7.0f, t, UI_AMBER);
    } else if (s[0]) ui_text_right(u, UI_BOLD, BODY, x + w - 12.0f, y + 7.0f, s, UI_GREEN);
    float ty = y + 21.0f;
    if (m->upd_state == UP_LOADING) {
        bar(u, x + 10.0f, ty, w - 56.0f, 7.0f, (float)m->upd_percent / 100.0f, 0xFF1F78C8u, 0xFF7FD2FFu);
        snprintf(t, sizeof t, "%d%%", m->upd_percent);
        ui_text_right(u, UI_BOLD, BODY, x + w - 12.0f, ty + 0.6f, t, UI_WHITE);
        ty += 14.0f;
    } else if (m->upd_state == UP_READY) {
        ui_text(u, UI_REGULAR, BODY, x + 10.0f, ty, s, UI_GREEN);
        ty += 14.0f;
    } else if (m->upd_state == UP_FAILED) {
        const char *next = m->upd_why;
        while (*next) {
            const char *line = next;
            snprintf(t, sizeof t, "%.*s", ui_wrap(UI_REGULAR, BODY, w - 20.0f, line, &next), line);
            ui_text(u, UI_REGULAR, BODY, x + 10.0f, ty, t, UI_ORANGE);
            ty += 11.0f;
        }
        return;
    }
    if (!m->upd_notes || !m->upd_notes[0] || (m->upd_state != UP_FOUND && m->upd_state != UP_LOADING && m->upd_state != UP_READY)) return;
    ui_text(u, UI_BOLD, SMALL, x + 10.0f, ty, "What is new", UI_CYAN);
    ty += 12.0f;
    for (const char *p = m->upd_notes; *p && ty < y + h - 8.0f; ) {
        char line[400];
        const int n = (int)strcspn(p, "\n");
        snprintf(line, sizeof line, "%.*s", n, p);
        p += n + (p[n] == '\n');
        ui_round(u, x + 11.0f, ty + 2.0f, 2.4f, 2.4f, 1.2f, UI_AMBER, UI_AMBER, 0, 0);
        for (const char *next = line; *next && ty < y + h - 8.0f; ty += 10.0f) {
            const char *from = next;
            snprintf(t, sizeof t, "%.*s", ui_wrap(UI_REGULAR, SMALL, w - 34.0f, from, &next), from);
            ui_text(u, UI_REGULAR, SMALL, x + 18.0f, ty, t, UI_TEXT);
        }
        ty += 1.5f;
    }
}

/* What a leave-the-game item, FONT or CLOSE shows at the right. */
static void draw_single(const ui *u, const menu_state *m) {
    const float cx = MENU_RIGHT_X + MENU_RIGHT_W / 2, y = MENU_BODY_Y + 70.0f;
    if (m->sel == MENU_FONT) { draw_row(u, m, MENU_FONT, MENU_ROWS_Y, 1); return; }
    if (m->confirm == m->sel) {
        ui_box(u, MENU_RIGHT_X + 40.0f, y - 16.0f, MENU_RIGHT_W - 80.0f, 62.0f, 0, 6, 0, 6, 0xFF5A2C0Cu, 0xFF2E1505u, UI_ORANGE, 0.9f);
        ui_text_mid(u, UI_BOLD, 11.0f, cx, y - 4.0f, m->sel == MENU_QUIT ? "Quit the game?" : "Restart the game?", UI_WHITE);
        ui_text_mid(u, UI_REGULAR, BODY, cx, y + 14.0f, "Anything you have not saved is lost.", 0xFFFFD9B0u);
        ui_text_mid(u, UI_REGULAR, BODY, cx, y + 28.0f, "Accept again to go on, or go back.", 0xFFFFD9B0u);
        return;
    }
    ui_text_mid(u, UI_BOLD, 11.0f, cx, y, m->sel == MENU_QUIT ? "Quit the game" : m->sel == MENU_RESTART ? "Restart the game" : "Back to the game", UI_WHITE);
    ui_text_mid(u, UI_REGULAR, BODY, cx, y + 18.0f, m->sel == MENU_CLOSE ? "Your settings are saved already." : "You are asked once more before anything closes.", UI_DIM);
}

/* ---- the lines at the bottom ----------------------------------------------- */

/* The key that works a row: its first, else its second; no mouse button, those click here. */
static int row_key(const menu_state *m, int row) {
    const unsigned *k = m->keys.vk[row];
    return (int)(k[0] > 6 ? k[0] : k[1] > 6 ? k[1] : 0);   /* 1..6: the mouse's (winkeys.h) */
}

/* One prompt: the controller's button, or on the keyboard the key (0: there is none, the prompt is left out). */
static float prompt2(const ui *u, float x, const int pad[2], const int key[2], const char *what) {
    const float y = 252.5f;
    const int kind = ui_buttons_kind(), *in = kind == IC_KEYS ? key : pad;
    if (!in[0]) return x;
    for (int i = 0; i < 2; i++) if (in[i]) x += ui_button(u, x, y, kind, in[i]) + 1.5f;
    return x + 1.0f + ui_text(u, UI_REGULAR, SMALL, x + 1.0f, y + 0.8f, what, UI_TEXT) + 9.0f;
}
static float prompt(const ui *u, float x, int pad, int key, const char *what) {
    return prompt2(u, x, (const int[2]){ pad, 0 }, (const int[2]){ key, 0 }, what);
}

static void draw_prompts(const ui *u, const menu_state *m, const char *hotkey) {
    const int ok = m->swap_oc ? PADI_CROSS : PADI_CIRCLE, no = m->swap_oc ? PADI_CIRCLE : PADI_CROSS;
    const int k_ok = row_key(m, KB_CIRCLE), k_no = row_key(m, KB_CROSS), k_tri = row_key(m, KB_TRIANGLE), k_sq = row_key(m, KB_SQUARE);
    float x = MENU_LEFT_X + 4.0f;
    if (m->touch) {
        ui_text(u, UI_REGULAR, SMALL, x, 253.3f, "Tap to choose. Swipe up or down to scroll. Your phone's Back button goes back.", UI_TEXT);
        return;
    }
    if (m->key_wait || m->pad_wait) {                      /* Escape alone does this, whatever is in use */
        x += ui_button(u, x, 252.5f, IC_KEYS, VK_ESCAPE) + 2.5f;
        ui_text(u, UI_REGULAR, SMALL, x, 253.3f, "Cancel", UI_TEXT);
        return;
    }
    if (m->net_edit) {
        x = prompt(u, x, ok, VK_RETURN, "Keep");
        x = prompt(u, x, no, VK_ESCAPE, "Cancel");
        x = prompt(u, x, PADI_TRIANGLE, VK_BACK, "Delete");
        x = prompt2(u, x, (const int[2]){ PADI_UP, PADI_DOWN }, (const int[2]){ 0, 0 }, "Change");
        x = prompt2(u, x, (const int[2]){ PADI_LEFT, PADI_RIGHT }, (const int[2]){ 0, 0 }, "Move");
        if (menu_is_password(m->net_edit)) prompt(u, x, PADI_SQUARE, VK_TAB, m->net_show_pw ? "Hide" : "Show");
        return;
    }
    const int saved = m->page == MENU_PAGE_NETWORK && m->sel == MENU_NET_SAVED, inputs = menu_kind(m, m->sel) == MK_INPUTS;
    int extra = 1;
    const char *addr;
    if (saved) menu_saved_pick(m, &extra, &addr);
    if (m->page == MENU_PAGE_RA_LIST) x = prompt2(u, x, (const int[2]){ PADI_LEFT, PADI_RIGHT }, (const int[2]){ VK_LEFT, VK_RIGHT }, "Tabs");
    else x = prompt(u, x, ok, k_ok, saved ? "Use" : inputs ? "Change" : m->confirm ? "Yes" : "Accept");
    x = prompt(u, x, no, k_no, m->confirm ? "No" : "Back");
    if (inputs) x = prompt(u, x, PADI_TRIANGLE, k_tri, "Clear");
    if (saved && !extra) {
        x = prompt(u, x, PADI_TRIANGLE, k_tri, "To join");
        x = prompt(u, x, PADI_SQUARE, k_sq, "Name");
        x = prompt(u, x, PADI_SELECT, row_key(m, KB_SELECT), "Delete");
    } else if (m->page != MENU_PAGE_MAIN) prompt2(u, x, (const int[2]){ PADI_L1, PADI_R1 }, (const int[2]){ row_key(m, KB_L), row_key(m, KB_R) }, "Category");
    /* at the right: what closes the menu (SETTINGS MENU's first input that does; the hotkey on the keyboard, or when there is none) */
    int kind = ui_buttons_kind(), close = 0;
    for (int i = 0; i < 2 && !close && kind != IC_KEYS; i++) {
        uint32_t block = 0;
        const int in = m->pad.in[PADR_MENU][i];
        if (in && pad_menu_held(&m->pad, PADI_BIT(in), 1, &block)) close = in;
    }
    if (!close) { kind = IC_KEYS; close = (int)key_parse(hotkey ? hotkey : "F1"); if (!close) close = VK_F1; }
    const float w = ui_button_width(kind, close) + 2.5f + ui_width(UI_REGULAR, SMALL, "Close");
    x = PG_R - 8.0f - w;
    x += ui_button(u, x, 252.5f, kind, close) + 2.5f;
    ui_text(u, UI_REGULAR, SMALL, x, 253.3f, "Close", UI_TEXT);
}

static void draw_help(const ui *u, const menu_state *m) {
    char line[320] = "";
    const char *s = HELP[m->sel];
    uint32_t c = UI_TEXT;
    if (m->key_wait)                                      { s = "Press the key or mouse button for this control."; c = UI_ORANGE; }
    else if (m->pad_wait)                                 { s = "Press the controller button for this control. After 5 seconds nothing changes."; c = UI_ORANGE; }
    else if (m->key_msg && m->page == MENU_PAGE_KEYS)     { s = "Up, Down and Circle need at least one key."; c = UI_ORANGE; }
    else if (m->pad_msg && m->page == MENU_PAGE_PAD)      { s = "Settings menu needs at least one button."; c = UI_ORANGE; }
    else if (m->net_edit)                                 { s = "Type on the keyboard, or change each letter with the D-pad's up and down."; c = UI_ORANGE; }
    else if (m->confirm)                                  { s = m->confirm == MENU_UPD_GO ? "The game closes, updates itself and starts again. Anything you have not saved in the game is lost. Accept again to go on."
                                                                                          : "Anything you have not saved in the game is lost."; c = UI_ORANGE; }
    else if (m->sel == MENU_UPD_GO && m->page == MENU_PAGE_UPDATE)
        s = m->upd_state == UP_FOUND ? "Downloads the new version, about 110 MB. You can go on playing; it is installed when you say so."
          : m->upd_state == UP_LOADING ? "You can close this menu and go on playing."
          : m->upd_state == UP_READY ? "Closes the game, installs the new version and starts it again. It takes a few minutes. Saves and settings stay."
          : "Asks GitHub whether there is a newer version of this fork.";
    else if (m->sel == MENU_FRAME_RATE && (m->fps == 120 || (m->fps == 60 && m->interp))) {
        if (m->interp) snprintf(line, sizeof line, "%d FPS: the game runs at %d, with blended pictures between.", m->fps, m->fps / 2);
        else           snprintf(line, sizeof line, "120 FPS makes the game crash. Choose 60.");
        s = line;
        c = UI_ORANGE;
    } else if (m->sel == MENU_NET_SAVED && m->page == MENU_PAGE_NETWORK) {
        int extra;
        const char *addr;
        const int k = menu_saved_pick(m, &extra, &addr);
        if (m->net_confirm)      { s = "Press the same button again to delete this server, or anything else to keep it."; c = UI_ORANGE; }
        else if (extra)          s = "The game looks for a server on this network by itself (a LAN party server).";
        else if (m->net_saved_name[k][0]) { snprintf(line, sizeof line, "Servers you used before. This one: %s", addr); s = line; }
        else                     s = "Servers you used before. Left and right to pick one.";
    } else if (m->page == MENU_PAGE_RA_LIST) {
        menu_ra_row a;
        s = "";
        if (menu_ra_at(m, m->ra_first + m->sel - MENU_RA_FIRST, &a)) {
            snprintf(line, sizeof line, "%s%.24s%s%.260s", a.unlocked ? "Unlocked.  " : "", a.progress ? a.progress : "", a.progress && a.progress[0] ? "  " : "", a.desc);
            s = line;
        }
    } else if (!s && menu_kind(m, m->sel) == MK_INPUTS) s = m->page == MENU_PAGE_PAD ? "Left and right pick the first or second button. This menu always keeps the controller's own buttons."
                                                                                     : "Left and right pick the first or second key.";
    else if (!s && m->page == MENU_PAGE_PLUGINS && menu_kind(m, m->sel) == MK_SWITCH) {
        const int k = menu_plugin_at(m, m->plugin_first + m->sel - MENU_PLUGIN_FIRST);
        s = k >= 0 && m->plugin_has_settings && m->plugin_has_settings(k) ? "Left or right switches this plugin; accept opens its settings." : "Switches this plugin on or off.";
    } else if (m->sel == MENU_RA_SIGN && m->ra_in) s = "Signs you out and forgets the sign-in on this PC.";
    if (needs_restart(m, m->sel)) { snprintf(line, sizeof line, "%s Used after a restart.", s ? s : ""); s = line; c = UI_AMBER; }
    if (!s) s = "";
    const float x = MENU_LEFT_X + 10.0f, w = PG_R - MENU_LEFT_X - 20.0f, y = 219.0f;
    ui_panel(u, MENU_LEFT_X, y, PG_R - MENU_LEFT_X, 25.0f);
    const char *next;
    char part[320];
    int n = ui_wrap(UI_REGULAR, 8.2f, w, s, &next);
    snprintf(part, sizeof part, "%.*s", n, s);
    ui_text(u, UI_REGULAR, 8.2f, x, *next ? y + 4.6f : y + 9.6f, part, c);
    if (*next) ui_text_cut(u, UI_REGULAR, 8.2f, x, y + 14.8f, w, next, c);
}

void menu_draw(const menu_state *m, menu_image *img, int game_fps, const char *hotkey) {
    if (!m->open) return;
    const ui o = ui_on(img), *u = &o;
    menu_state page;
    ui_buttons(m->kind, m->swap_oc);
    char line[64];
    float x, y, w, h;
    ui_dim(u, 0x8C020A18u);

    /* the heading and the game's timing */
    ui_box(u, MENU_LEFT_X, 8.0f, 118.0f, 20.0f, 0, 8, 0, 0, 0xFF2F6CA8u, 0xFF12305Au, UI_EDGE, 0.8f);
    ui_text(u, UI_BOLD, 11.5f, MENU_LEFT_X + 10.0f, 13.6f, "SETTINGS", UI_WHITE);
    if (game_fps > 0) snprintf(line, sizeof line, "Game timing  %d FPS", game_fps);
    else              snprintf(line, sizeof line, "Game timing  not set yet");
    ui_box(u, PG_R - 112.0f, 11.0f, 112.0f, 15.0f, 0, 0, 0, 5, 0xE6123158u, 0xE6081A36u, UI_EDGE, 0.7f);
    ui_text_mid(u, UI_BOLD, 8.0f, PG_R - 54.0f, 15.6f, line, UI_TEXT);

    /* the categories */
    int top = m->page;
    while (menu_page_of(menu_page_item(m, top)) != MENU_PAGE_MAIN && top != MENU_PAGE_MAIN) top = menu_page_of(menu_page_item(m, top));
    const int here = m->page == MENU_PAGE_MAIN ? m->sel : menu_page_item(m, top);
    ui_panel(u, MENU_LEFT_X, MENU_BODY_Y, MENU_LEFT_W, MENU_BODY_H);
    for (int i = 0; i < MENU_ITEMS; i++) {
        if (menu_page_of(i) != MENU_PAGE_MAIN || !menu_item_rect(m, i, &x, &y, &w, &h)) continue;
        const int in = i == here;
        if (in && m->page == MENU_PAGE_MAIN) ui_pick(u, x, y + 0.4f, w, h - 0.8f);
        else if (in) ui_box(u, x, y + 0.4f, w, h - 0.8f, 0, 3.5f, 0, 3.5f, 0xC01C4474u, 0xC0122E54u, UI_EDGE_LO, 0.5f);
        if (in) ui_box(u, x, y + 1.5f, 2.2f, h - 3.0f, 0, 0, 0, 0, UI_AMBER, UI_AMBER, 0, 0);
        ui_text_cut(u, in ? UI_BOLD : UI_REGULAR, 8.8f, x + 9.0f, y + h / 2 - 3.2f, w - 16.0f, NAMES[i],
                    in ? UI_WHITE : m->page == MENU_PAGE_MAIN ? UI_TEXT : UI_DIM);
        if (i == MENU_UPDATE && !in && (m->upd_state == UP_FOUND || m->upd_state == UP_READY))      /* there is one */
            ui_round(u, x + w - 11.0f, y + h / 2 - 2.5f, 5.0f, 5.0f, 2.5f, UI_AMBER, UI_ORANGE, 0, 0);
        if (in && menu_opens_page(i) >= 0) arrow(u, x + w - 7.0f, y + h / 2, 2.4f, 1, m->page == MENU_PAGE_MAIN ? UI_AMBER : UI_EDGE);
    }

    /* the page: this one, or the picked category's to look at */
    const int look = menu_right(m, &page);
    ui_panel(u, MENU_RIGHT_X, MENU_BODY_Y, MENU_RIGHT_W, MENU_BODY_H);
    ui_title(u, MENU_RIGHT_X + 0.8f, MENU_BODY_Y + 0.8f, MENU_RIGHT_W - 1.6f, 14.0f);
    ui_text(u, UI_BOLD, 9.0f, MENU_RIGHT_X + 10.0f, MENU_BODY_Y + 4.4f, page_title(&page), UI_WHITE);
    if (page.page == MENU_PAGE_MAIN) draw_single(u, m);
    else if (page.page == MENU_PAGE_RA_LIST) draw_ra_list(u, &page);
    else {
        menu_line l[MENU_MAX_LINES];
        const int n = menu_layout(&page, l), v = menu_view(&page);
        for (int i = v; i < n && i < v + MENU_LINES; i++) {
            y = MENU_ROWS_Y + (float)(i - v) * MENU_ROW_H;
            if (l[i].item >= 0) { draw_row(u, &page, l[i].item, y, !look && l[i].item == m->sel); continue; }
            const float tw = ui_text(u, UI_BOLD, 7.6f, MENU_RIGHT_X + 10.0f, y + 4.6f, l[i].head, UI_CYAN);
            ui_box(u, MENU_RIGHT_X + 16.0f + tw, y + 7.4f, MENU_RIGHT_W - 32.0f - tw, 0.5f, 0, 0, 0, 0, 0x8058D0FFu, 0x8058D0FFu, 0, 0);
        }
        scroll_bar(u, MENU_ROWS_Y + 1.0f, MENU_ROW_H * MENU_LINES - 2.0f, v, MENU_LINES, n);
        const int pn = menu_plugin_count(&page);
        if (page.page == MENU_PAGE_PLUGINS && pn > MENU_PLUGIN_ROWS) {
            snprintf(line, sizeof line, "%d-%d of %d", page.plugin_first + 1, page.plugin_first + MENU_PLUGIN_ROWS, pn);
            ui_text_right(u, UI_REGULAR, SMALL, PG_R - 14.0f, MENU_BODY_Y + 5.0f, line, UI_TEXT);
        }
        if (page.page == MENU_PAGE_UPDATE) draw_update(u, &page, MENU_ROWS_Y + (float)n * MENU_ROW_H + 6.0f);
        if (page.page == MENU_PAGE_RA) draw_ra_summary(u, &page, MENU_ROWS_Y + (float)n * MENU_ROW_H + 10.0f);
    }
    if (look) ui_box(u, MENU_RIGHT_X + 1.0f, MENU_BODY_Y + 15.0f, MENU_RIGHT_W - 2.0f, MENU_BODY_H - 16.0f, 0, 0, 0, 6, 0x5A081A36u, 0x5A081A36u, 0, 0);
    draw_help(u, m);
    draw_prompts(u, m, hotkey);
}
