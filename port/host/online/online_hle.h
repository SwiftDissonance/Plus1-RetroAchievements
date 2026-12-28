/* The game-side online layer's own declarations (not for main.c: see online.h).
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ONLINE_HLE_H
#define PSP2I_ONLINE_HLE_H

#include <stddef.h>
#include <stdint.h>

void online_log(const char *fmt, ...);

/* Call a game function (a callback) from the vblank, with up to 8 arguments (a0-a3, t0-t3).
 * Only between frames, when the game allows interrupts. */
uint32_t online_call(uint32_t func, const uint32_t *args, int n);

/* Run fn(ctx) at the next vblank on the game thread (callbacks the game expects later, not
 * inside its own call). Up to 256 waiting. */
void online_later(void (*fn)(void *ctx), void *ctx);

/* Wait in an HLE call, letting the game's other threads run: 0, or -1 when the caller is not a
 * game thread (then it returns at once). */
int online_wait_us(uint32_t us);

/* The modules. */
void online_http_register(void);
void online_http_reset(void);
void online_np_register(void);
void online_np_vblank(void);
void online_inet_register(void);
void online_inet_vblank(void);
void online_matching_register(void);
void online_matching_vblank(void);

/* The lobby screens' picture for a lobby (a GIM, malloc'd), and the blank one. */
uint8_t *online_screens_picture(uint32_t lobby, uint32_t *len);
uint8_t *online_gim_blank(uint32_t *len);
/* The hooks that put each screen's half of the picture on its screen. */
void online_screens_hooks(void);
/* online_rates.c: the server's rates applied in the game */
void online_rates_hooks(void);
/* online_move.c: movement updates when needed; the stop hold's length, 0 = off */
void online_move_hooks(void);
uint32_t online_move_local(void);
void online_drops_hooks(void);
void online_events_hooks(void);   /* online_events.c: the web event study's logging */
/* The drop roll's hook asks: an admin's item to give instead of the roll (1, writing it at out+4). */
int online_drops_forced(uint32_t out);
uint32_t online_move_stop_hold_ms(void);
void online_move_vblank(void);

/* The room relay (online_inet.c <-> online_matching.c). */
void online_room_set(uint32_t room, uint16_t me);              /* 0: no room */
uint32_t online_member_ip(uint16_t member);                    /* network byte order */
uint32_t online_player_ip(uint32_t session);                   /* network byte order */
uint32_t online_member_session(uint16_t member);                /* 0: not known */
uint16_t online_member_by_session(uint32_t session);            /* 0: not in the room */
void online_room_dgram_in(const uint8_t *msg, size_t len);     /* a ROOM_DGRAM from the server */
void online_room_member_gone(uint16_t member);                /* its streams end */
void online_room_set_owner(uint16_t owner);

#endif
