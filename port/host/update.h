/* The updater: asks GitHub for this fork's newest release, downloads its setup when the player says so, and
 * starts it on the install folder (setup.c /update). Nothing is downloaded or installed without a press for it.
 * What is downloaded has to have the size and the SHA-256 the release names, or it is thrown away.
 *
 * All calls are for the game thread; the requests run on a thread of their own.
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_UPDATE_H
#define PSP2I_UPDATE_H

#include <stddef.h>
#include <stdint.h>

/* Gets url and hands the body on in parts: sink returns 0 to stop. The HTTP status, or -1. Runs on the thread. */
typedef int (*update_sink)(void *ud, const void *p, size_t n);
typedef int (*update_fetch)(const char *url, const char *user_agent, update_sink sink, void *ud);

enum { UP_OFF, UP_IDLE, UP_CHECKING, UP_LATEST, UP_FOUND, UP_LOADING, UP_READY, UP_FAILED };
#define UPDATE_NOTES 1200
typedef struct {
    int  state;
    int  percent;                 /* UP_LOADING */
    int  retry;                   /* UP_FAILED: what the next press does: UP_CHECKING or UP_LOADING */
    char now[24], next[24];       /* "Plus2-RA2"; next: the newest release's, "" unknown */
    char notes[UPDATE_NOTES];     /* what is new in it, plain text, one point a line */
    char why[120];                /* UP_FAILED */
} update_info;

/* dir: the install folder. version: this build's (VERSION). fetch NULL: this system's own (Windows' WinHTTP; Linux: libcurl, where it is installed; Android:
 * through Java).
 * A build whose version names no release of this fork ("-RA<number>") stays UP_OFF. */
void update_init(const char *dir, const char *version, update_fetch fetch, void (*log)(const char *fmt, ...));
/* To try an update without a newer release: this very version, once it is published, counts as a newer one. An older
 * one never does: its setup may not know /update. */
void update_as_old(void);
void update_check(int wait_ms);   /* wait_ms: first, so that it does not slow the start */
void update_download(void);
/* Once a frame. 1 when a check has just found a newer release. */
int  update_step(update_info *out);
/* The downloaded setup once more against its SHA-256: its path, or NULL (then UP_FAILED). */
const char *update_ready(void);
void update_shutdown(void);

/* For the tests. */
update_fetch update_system_fetch(void);          /* this system's own, or NULL */
extern const char *const update_setup_name;       /* the release's file for this system */
int  update_number(const char *version);          /* "Plus2-RA12" -> 12; 0: none */
typedef struct { char tag[24], url[300], notes[UPDATE_NOTES]; uint8_t sha[32]; uint64_t size; } update_release;
int  update_parse(const char *json, update_release *out);   /* GitHub's answer; 0: not one to use */

#endif
