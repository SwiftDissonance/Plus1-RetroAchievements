/* The Android app's side of the game (port/android/): where its files are, the player's game file (the game's code,
 * built on the PC), requests to the internet and installing an update, which all go through Java.
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_ANDROID_H
#define PSP2I_ANDROID_H

#include <stddef.h>

#ifdef __ANDROID__
#define main SDL_main                     /* SDLActivity calls it */
__attribute__((visibility("default"))) int SDL_main(int argc, char **argv);

/* argv: the folder a PC can see over USB (saves, settings, logs, textures), then the app's own (game file, disc). */
void        android_start(int argc, char **argv);
const char *android_dir(void);
/* The disc; *why: what is wrong with it or the game file, NULL when both can be used. */
const char *android_disc(const char **why);
void        android_say(const char *text);                                /* a message box */

typedef int (*android_sink)(void *ud, const void *p, size_t n);           /* 0: stop */
/* The HTTP status, or -1; waits for it, so on a thread. post NULL: GET. */
int  android_http(const char *url, const char *post, const char *content_type, const char *user_agent, android_sink sink, void *ud);
void android_requests_init(void);         /* the achievements' requests: this way */

int  android_install(const char *apk);    /* hands it to Android, which asks the player. 0: not possible */
void android_restart(void);               /* the app starts the game again once this process has ended */
#endif

#endif
