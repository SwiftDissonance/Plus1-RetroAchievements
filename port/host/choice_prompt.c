#include "choice_prompt.h"
#include "ui.h"

#include <string.h>

void cp_open(choice_prompt *p, const char *title, const char *a, const char *note_a,
             const char *b, const char *note_b) {
    memset(p, 0, sizeof *p);
    p->title = title;
    p->item[0] = a; p->note[0] = note_a;
    p->item[1] = b; p->note[1] = note_b;
    p->prev = ~0u;
    p->open = 1;
}

void cp_set_body(choice_prompt *p, const char *const *lines, int n) {
    if (n > CP_BODY_MAX) n = CP_BODY_MAX;
    for (int i = 0; i < n; i++) p->body[i] = lines[i];
    p->nbody = n < 0 ? 0 : n;
}

static int done(choice_prompt *p, int r) { p->open = 0; return r; }

int cp_update(choice_prompt *p, uint32_t held, uint32_t latched) {
    if (!p->open) return 0;
    if (p->prev == ~0u) p->prev = held;
    const uint32_t press = (held & ~p->prev) | latched;
    p->prev = held;
    if (press & (MI_UP | MI_DOWN)) p->sel ^= 1;
    if (press & MI_BACK) return done(p, -1);
    if (press & MI_CONFIRM) return done(p, p->sel + 1);
    return 0;
}

int cp_key(choice_prompt *p, int ch) {
    if (!p->open) return 0;
    if (ch == 3 || ch == 4) { p->sel ^= 1; return 0; }
    if (ch == '\r') return done(p, p->sel + 1);
    if (ch == 27) return done(p, -1);
    return 0;
}

void cp_draw(const choice_prompt *p, menu_image *img) {
    if (!p->open) return;
    const ui o = ui_on(img), *u = &o;
    const float lh = p->nbody ? (float)p->nbody * 10.0f + 4.0f : 0.0f, w = 320.0f, h = 92.0f + lh, x = (480.0f - w) / 2.0f, y = (272.0f - h) / 2.0f;
    ui_dim(u, 0x70020A18u);
    ui_panel(u, x, y, w, h);
    ui_title(u, x + 0.8f, y + 0.8f, w - 1.6f, 15.0f);
    ui_text_cut(u, UI_BOLD, 9.0f, x + 10.0f, y + 5.0f, w - 24.0f, p->title, UI_WHITE);
    for (int i = 0; i < p->nbody; i++) ui_text_cut(u, UI_REGULAR, 8.0f, x + 16.0f, y + 22.0f + (float)i * 10.0f, w - 32.0f, p->body[i], UI_TEXT);
    for (int i = 0; i < 2; i++) {
        const int sel = p->sel == i;
        const float ry = y + 22.0f + lh + (float)i * 16.0f;
        if (sel) ui_pick(u, x + 8.0f, ry, w - 16.0f, 14.0f);
        ui_text_cut(u, sel ? UI_BOLD : UI_REGULAR, 9.0f, x + 18.0f, ry + 3.8f, w - 36.0f, p->item[i], sel ? UI_WHITE : UI_TEXT);
    }
    if (p->note[p->sel]) ui_text_cut(u, UI_REGULAR, 7.8f, x + 12.0f, y + 58.0f + lh, w - 24.0f, p->note[p->sel], UI_DIM);
    ui_box(u, x + 10.0f, y + 70.0f + lh, w - 20.0f, 0.5f, 0, 0, 0, 0, UI_EDGE_LO, UI_EDGE_LO, 0, 0);
    ui_prompts(u, x + 12.0f, y + 77.0f + lh);
}
