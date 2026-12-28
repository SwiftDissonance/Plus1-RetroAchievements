/* test_list_page.c: a page in host/list_page.c against the game's own single steps, on made-up
 * lists. Ours, MIT. */
#include "list_page.h"

#include <stdio.h>

static int checks, failures;
static void expect(const char *what, int got, int want) {
    checks++;
    if (got != want) { failures++; printf("FAIL %s: got %d, want %d\n", what, got, want); }
}

/* The game's step: 0x089D0F60 (up) and 0x089D11BC (down), away from the end rows. */
static void game_step(list_page_view *v, int dir) {
    v->row += dir;
    if (!v->scrolls) return;
    if (dir < 0) { if ((float)(v->row - 1) * v->row_h < -(v->move + v->at)) v->move = v->move + v->row_h; }
    else if (v->view_h - (v->at + v->move) < (float)(v->row + 2) * v->row_h) v->move = v->move - v->row_h;
}

static list_page_view list(int row, int rows) {
    list_page_view v = { .row = row, .rows = rows, .scrolls = rows > 8, .row_h = 16.0f, .view_h = 128.0f };
    if (v.scrolls && row > 6) v.at = -16.0f * (float)(row - 6);
    return v;
}

int main(void) {
    for (int rows = 1; rows <= 60; rows++)
        for (int row = 0; row < rows; row++)
            for (int dir = -1; dir <= 1; dir += 2) {
                list_page_view a = list(row, rows), b = a;
                const int room = dir < 0 ? row : rows - 1 - row;
                const int page = room < 8 ? room : 8;
                const int n = list_page_steps(&a, dir);
                expect("rows left to the game's step", n, page > 1 ? page - 1 : 0);
                if (page) game_step(&a, dir);                  /* on an end row the game goes round or stays */
                for (int k = 0; k < page; k++) game_step(&b, dir);
                expect("the row", a.row, row + dir * page);
                expect("the view", a.move == b.move, 1);
            }
    list_page_view v = list(0, 60);
    list_page_steps(&v, 1);
    game_step(&v, 1);
    expect("a page down from the top", v.row, 8);
    v = list(57, 60);
    list_page_steps(&v, 1);
    game_step(&v, 1);
    expect("past the end: the last row", v.row, 59);
    v = list(3, 60);
    list_page_steps(&v, -1);
    game_step(&v, -1);
    expect("past the start: the first row", v.row, 0);
    v = list(0, 0);
    expect("an empty list", list_page_steps(&v, 1) + list_page_steps(&v, -1), 0);
    printf("test_list_page: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
