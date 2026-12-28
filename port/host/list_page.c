/* Square + D-pad up/down: a page at a time in every item list (2026-12-24). MIT License. Ours.
 *
 * The game does this in shared storage. Its list there is a class of its own (up 0x089D3B3C, down
 * 0x089D3CCC): with action 17 (Square) held a step is 8 rows, else 1. It stops at the first and the
 * last row; only a new press on the end row goes round, a held one stays.
 * The other lists' up and down (0x089D0F60, 0x089D11BC) know one row only, and their objects end where
 * the page size would be, so there is nothing to switch on. Here, with Square held, their cursor and
 * view first move the page's other rows, by the sums those two functions use, and then the game's own
 * step does the last one. On an end row nothing is added: the game's step goes round, or stays.
 *
 * Two classes hold items: the item list (packs, storage, shops), and the plain menu (choosing
 * equipment for a palette slot). Command menus are plain menus too, so those page only with more
 * rows than a page. Lists of other classes (shared storage, the keyboard's) are left alone.
 *
 * Square + the left stick turns the model in some shops: the stick, not the D-pad, so both work. */
#include "list_page.h"

#include <psprecomp/cpu.h>
#include <psprecomp/dispatch.h>
#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stddef.h>

#define FN_LIST_UP      0x089D0F60u   /* a0 = the list, a1 = 1 on key repeat */
#define FN_LIST_DOWN    0x089D11BCu
#define FN_ACTION_HELD  0x08ACF328u   /* a1 = action, a2 = who asks */
#define ACT_SQUARE      17u
#define ASK_MENUS       1024u
#define CLASS_ITEMS     0x08E2E5C8u
#define CLASS_MENU      0x08E2D7E8u
#define VT_ROWS         228u          /* the class's "how many rows" */
#define O_HEIGHT        60u
#define O_FLAGS         156u
#define FLAG_SCROLLS    2u
#define O_AT            208u
#define O_MOVE          212u
#define O_CURSOR        232u          /* 0: nothing to move yet */
#define O_ROW           244u
#define O_ROW_H         256u
#define LIST_BORDER     0x08ED35B0u   /* above and below the rows */

static void (*g_log)(const char *fmt, ...);

int list_page_steps(list_page_view *v, int dir) {
    const int room = dir < 0 ? v->row : v->rows - 1 - v->row;
    const int n = (room < LIST_PAGE_ROWS ? room : LIST_PAGE_ROWS) - 1;
    for (int k = 0; k < n; k++) {
        v->row += dir;
        if (!v->scrolls) continue;
        const float top = -(v->at + v->move);
        if (dir < 0) { if ((float)(v->row - 1) * v->row_h < top) v->move += v->row_h; }
        else if (v->view_h + top < (float)(v->row + 2) * v->row_h) v->move -= v->row_h;
    }
    return n > 0 ? n : 0;
}

static void page(int dir) {
    const uint32_t list = psp_cpu.r[4];
    if (!list || !psp_read32(list + O_CURSOR)) return;
    const uint32_t cls = psp_read32(list);
    if (cls != CLASS_ITEMS && cls != CLASS_MENU) return;
    if (!(psp_call_guest(FN_ACTION_HELD, 0, ACT_SQUARE, ASK_MENUS) & 0xFF)) return;
    list_page_view v = {
        .row = (int)psp_read32(list + O_ROW), .rows = (int)psp_call_guest(psp_read32(cls + VT_ROWS), list, 0, 0),
        .scrolls = (psp_read32(list + O_FLAGS) & FLAG_SCROLLS) != 0,
        .at = psp_read_f32(list + O_AT), .move = psp_read_f32(list + O_MOVE), .row_h = psp_read_f32(list + O_ROW_H),
        .view_h = psp_read_f32(list + O_HEIGHT) - 2.0f * psp_read_f32(LIST_BORDER),
    };
    if (v.row < 0 || v.row >= v.rows || (cls == CLASS_MENU && v.rows <= LIST_PAGE_ROWS)) return;
    const int from = v.row, n = list_page_steps(&v, dir);
    if (!n) return;
    psp_write32(list + O_ROW, (uint32_t)v.row);
    psp_write_f32(list + O_MOVE, v.move);
    if (g_log) g_log("[list] Square: row %d to %d of %d (%s)", from + 1, v.row + dir + 1, v.rows, cls == CLASS_ITEMS ? "items" : "menu");
}

static void hook_up(void (*original)(void))   { page(-1); original(); }
static void hook_down(void (*original)(void)) { page(1);  original(); }

void list_page_init(void (*log)(const char *fmt, ...)) {
    g_log = log;
    psp_hook_set(FN_LIST_UP, hook_up);
    psp_hook_set(FN_LIST_DOWN, hook_down);
}
