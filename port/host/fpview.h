/* First person on a controller button (STATUS 6ab) and model rotation on the right stick (6ac).
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_FPVIEW_H
#define PSP2I_FPVIEW_H

#include <stdint.h>

/* How long a press of the first-person button waits for the game to ask (vblanks): the game asks
 * every frame while the player can enter or leave first person; anywhere else the press is dropped. */
#define FPVIEW_WAIT_VB 12

/* The press, as the game sees it: the game asks "is the lock-on button held and a D-pad direction
 * just pressed" (the combination that enters and leaves first person) several times in a frame;
 * a press answers yes to every ask of one game frame, the first one the game makes after it. */
typedef struct {
    int      pending;     /* pressed, not yet seen by the game */
    uint64_t deadline;    /* the vblank after which a pending press is dropped */
    uint64_t frame;       /* the game frame (flip count + 1) that answers yes; 0 = none */
} fpview_req;

static inline void fpview_req_press(fpview_req *r, uint64_t vb) {
    r->pending = 1;
    r->deadline = vb + FPVIEW_WAIT_VB;
    r->frame = 0;
}

/* The game asks in game frame `flip` at vblank `vb`; `reads_pad` = the game reads the pad for this
 * character (its controller +84 = 1, as the game's own test wants). Returns 1 to answer yes. */
static inline int fpview_req_ask(fpview_req *r, uint64_t vb, uint64_t flip, int reads_pad) {
    if (r->frame && r->frame == flip + 1) return reads_pad;
    r->frame = 0;
    if (!r->pending) return 0;
    if (vb > r->deadline) { r->pending = 0; return 0; }
    if (!reads_pad) return 0;
    r->pending = 0;
    r->frame = flip + 1;
    return 1;
}

/* The game's analog stick value for one axis, as it makes it from the PSP's stick byte (its own
 * conversion: a dead centre of 64 either side of 128, then linear to 1.0 at the end).
 * `d` = byte - 128 for x, 128 - byte for y (up is positive). */
static inline float fpview_axis(int d) {
    if (d > 64) { const float v = (float)(d - 64) / 63.0f; return v > 1.0f ? 1.0f : v; }
    if (d < -64) { const float v = (float)(d + 64) / 63.0f; return v < -1.0f ? -1.0f : v; }
    return 0.0f;
}

typedef void (*fpview_log_fn)(const char *fmt, ...);

void fpview_init(fpview_log_fn log);   /* installs the hooks (once) */
void fpview_press(void);               /* the first-person button was pressed */
/* The right stick this frame (dead zone applied; 128,128 = centred or off), for the model views. */
void fpview_right_stick(uint8_t x, uint8_t y);
/* A model view asked for Square + stick in the last two game frames: the camera keeps still. */
int  fpview_view_active(void);

#endif
