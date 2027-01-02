/* SDL3, loaded at run time (input_sdl.c, audio_sdl.c, win_sdl.c): the build needs no SDL headers
 * or import library, and any SDL 3.x works (its ABI is stable within the major version).
 *   Windows: SDL3.dll beside the program, else the one Windows finds.
 *   Linux:   libSDL3.so.0 beside the program, else the system's.
 * Each user keeps its own handle; the system counts them, so SDL is loaded once.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_SDL_DYN_H
#define PSP2I_SDL_DYN_H

#include <string.h>

#ifdef _WIN32
#  define WIN32_LEAN_AND_MEAN
#  include <windows.h>
#  define SDL_DYN_NAME "SDL3.dll"
#else
#  include <dlfcn.h>
#  include <unistd.h>
typedef void *HMODULE;
typedef void (*FARPROC)(void);
#  ifndef MAX_PATH
#    define MAX_PATH 4096
#  endif
#  ifdef __ANDROID__
#    define SDL_DYN_NAME "libSDL3.so"     /* the app's, loaded before us */
#  else
#    define SDL_DYN_NAME "libSDL3.so.0"
#  endif
static inline FARPROC sdl_dyn_sym(HMODULE h, const char *name) {
    FARPROC f;
    void *p = dlsym(h, name);
    memcpy(&f, &p, sizeof f);
    return f;
}
#  define GetProcAddress(h, name) sdl_dyn_sym((h), (name))
#  define FreeLibrary(h) dlclose(h)
#endif

static inline HMODULE sdl_dyn_open(void) {
    HMODULE h = NULL;
    char path[MAX_PATH];
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, path, sizeof path);
    if (n && n < sizeof path) {
        char *slash = strrchr(path, '\\');
        if (slash) { strcpy(slash + 1, "SDL3.dll"); h = LoadLibraryA(path); }
    }
    if (!h) h = LoadLibraryA("SDL3.dll");
#else
    const ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1);
    if (n > 0 && (size_t)n < sizeof path - sizeof SDL_DYN_NAME) {
        path[n] = '\0';
        char *slash = strrchr(path, '/');
        if (slash) { strcpy(slash + 1, SDL_DYN_NAME); h = dlopen(path, RTLD_NOW | RTLD_LOCAL); }
    }
    if (!h) h = dlopen(SDL_DYN_NAME, RTLD_NOW | RTLD_LOCAL);
#endif
    return h;
}

#endif
