/* The game-side online layer (Internet Multi Mode through a PSP2i server). For main.c.
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ONLINE_H
#define PSP2I_ONLINE_H

#include <stdint.h>

#include <psprecomp/adhoc.h>

/* Once at start: settings (Plus1_online.ini in the profile folder; oc_client.h oc_setup) and the log. */
void online_setup(const char *profile_dir, const char *game_dir, int owner, void (*log)(const char *fmt, ...));

/* After the runtime's HLE registration (psp_hle_init): our answers replace the offline ones. */
void online_register(void);

/* Where the server's lines for the player go (announcements, kicks, refusals): the overlay's
 * notice_post_rgb. Any thread. */
void online_set_notice(void (*fn)(const char *text, unsigned ms, uint32_t rgb));
/* The loaded plugins, reported to the server at login (its plugins = refuse | whitelist setting):
 * fn fills at most max of name[32], version[16], sha256[32] (oc_client.h's oc_plugin). */
struct oc_plugin;
void online_set_plugins(int (*fn)(struct oc_plugin *out, int max));

/* SETTINGS > NETWORK: the server ("host:port"); saved in Plus1_online.ini
 * at once, used from the next connection. online_saved_server: servers used before, newest first
 * (NULL past the last). */
void online_server(char *out, int cap);
void online_set_server(const char *v);
const char *online_saved_server(int i);
const char *online_saved_name(int i);
void online_forget_server(const char *addr);
void online_name_server(const char *addr, const char *name);
/* Accounts (docs/protocol.md 4.1): a saved server's account and password ("" none; NULL past the list). */
const char *online_saved_account(int i);
const char *online_saved_password(int i);
void online_set_account(const char *addr, const char *account, const char *password);
/* A /command from the game's chat to the server (docs/protocol.md 4.10): 0 sent, -1 not connected. */
int online_command(const char *line);
int online_connected(void);   /* 1: on our Internet server now */

/* Movement updates (Plus1.ini movement_*): on = sent when the
 * watchers' guess drifts (off = the game's own, every 0.75 s), at most max_rate a second, drift in
 * game units, turn in degrees, a walk's stop held stop_hold_ms (0 = not held); a watcher moves
 * others' characters correct_pct percent of the way to the true position at each update, and aim them aim x the game's guess ahead (3 = the game's own). */
void online_move_config(int on, int max_rate, float drift, float turn, int stop_hold_ms, int correct_pct, int aim);

/* Every vblank, on the game thread: callbacks and events to the game. */
void online_vblank(void);

int online_rates_changed(void);   /* 1: a rate of the server we are on is not the game's own (x1) */

#endif
