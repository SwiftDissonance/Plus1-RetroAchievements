#ifndef PSP2I_LIST_PAGE_H
#define PSP2I_LIST_PAGE_H

#include <stdint.h>

/* Square + D-pad up/down moves a page in the item lists, as in shared storage (list_page.c). */
void list_page_init(void (*log)(const char *fmt, ...));

#define LIST_PAGE_ROWS 8   /* shared storage's page */

/* A list as the game keeps it: the cursor's row, how many there are, and where the view is. */
typedef struct {
    int   row, rows;
    int   scrolls;    /* more rows than the window shows */
    float at, move;   /* the view's place (0 at the top, negative further down) and what it still has to move */
    float row_h, view_h;
} list_page_view;

/* The rows of a page but the last one, which the game's own step does (its sound, its cursor).
 * dir: -1 up, 1 down. How many rows it moved; 0: the plain step is all there is to do. */
int list_page_steps(list_page_view *v, int dir);

#endif
