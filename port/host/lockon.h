/* ENHANCED LOCK ON (docs/lockon.md): with the game's lock-on set to
 * HOLD, letting go of the button while locked onto an enemy keeps the lock (and the strafing)
 * until the enemy is gone; with nothing locked, letting go ends the strafing as the game does.
 *
 * MIT License (see LICENSE at the repository root). Ours. */
#ifndef PSP2I_LOCKON_H
#define PSP2I_LOCKON_H

/* A press shorter than this, started while a kept lock is on, ends the kept lock (a tap). */
#define LOCKON_TAP_S 0.25

/* One controller's state, stepped once per game frame. */
typedef struct {
    int    kept;          /* the lock is kept after a release: the game is told the button is held */
    int    prev_phys;     /* the button as the game read it last frame */
    int    press_kept;    /* the current press started while a lock was kept */
    double press_t;       /* when the current press started (seconds) */
} lockon_state;

/* phys: the game's own answer (is the lock-on button held); locked: the game holds a target;
 * now: seconds. Returns what the game should be told: the button held or not. */
static inline int lockon_step(lockon_state *s, int phys, int locked, double now) {
    if (phys && !s->prev_phys) { s->press_t = now; s->press_kept = s->kept; }
    if (!phys && s->prev_phys)
        s->kept = s->press_kept && now - s->press_t < LOCKON_TAP_S ? 0 : locked;
    if (!phys && !locked) s->kept = 0;   /* the enemy died or left range: the lock ends */
    s->prev_phys = phys;
    return phys || s->kept;
}

typedef void (*lockon_log_fn)(const char *fmt, ...);

void lockon_init(int on, lockon_log_fn log);   /* installs the hooks (once) */
void lockon_set(int on);

#endif
