/* The snapshot key (STATUS 6aa): F11, only with snapshot_key=on in Plus1.ini (main.c). The
 * Direct3D 11 renderer records the next game frame's textures, checks each against PSP
 * memory and writes a folder under logs\ (d3d11.c, "The snapshot key"). */
#ifndef PSP2I_SNAPSHOT_H
#define PSP2I_SNAPSHOT_H

#include "key_bind.h"

/* Called on the render thread when the folder is written: its path, a one-line summary,
 * the textures listed and how many of them differ from memory. */
typedef void (*d3d11_snapshot_done_fn)(const char *dir, const char *summary, int textures, int differ);

/* Whether a key pressed is the snapshot key: F11 (0x7A), switched on, and neither the menu key nor bound to
 * a game control (binds: n virtual keys). Otherwise F11 is an ordinary key. */
static inline int snapshot_is_key(int on, unsigned vk, unsigned menu_vk, const unsigned *binds, int n) {
    return on && key_is_free(0x7A, vk, menu_vk, binds, n);
}

#ifdef _WIN32
/* 0 started, -1 one is being taken, -2 not the Direct3D 11 renderer. `dir` is made. */
int d3d11_snapshot_request(const char *dir, d3d11_snapshot_done_fn done);
#endif

#endif
