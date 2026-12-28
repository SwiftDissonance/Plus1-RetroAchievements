
#include "prod.h"
#include "discs.h"

#include <psprecomp/hle.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define SEP "\\"
#define PROG "InfinityPlus1.exe"
#define SDL_LIB "SDL3.dll"
#define ATRAC_LIB "psp2i_atrac.dll"
#define READ_ME "See README.md."
#else
#include "sdl_dyn.h"
#include <dirent.h>
#include <stdbool.h>
#include <strings.h>
#include <sys/stat.h>
#define SEP "/"
#define PROG "InfinityPlus1"
#define SDL_LIB "libSDL3.so.0"
#define ATRAC_LIB "libpsp2i_atrac.so"
#define READ_ME "Running the setup again (InfinityPlus1-Setup-linux.sh) repairs the install."
#endif

#define CODE_LO   0x08804040u
#define CODE_HI   0x08DFC170u
#define CODE_HASH 0xE94D5451B49E4AB4ull

static int file_exists(const char *p) {
    FILE *f = fopen(p, "rb");
    if (f) fclose(f);
    return f != NULL;
}

#ifdef _WIN32
static int dir_exists(const char *p) {
    const DWORD a = GetFileAttributesA(p);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}
static int glob_exists(const char *dir, const char *pattern) {
    char p[800];
    snprintf(p, sizeof p, "%s\\%s", dir, pattern);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(p, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    FindClose(h);
    return 1;
}
#else
static int dir_exists(const char *p) {
    struct stat st;
    return stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}
static int glob_exists(const char *dir, const char *name) {   /* a plain name here: no wildcards are used */
    char p[800];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    return file_exists(p);
}
#endif

static void add(char *out, size_t cap, const char *fmt, const char *arg) {
    size_t n = strlen(out);
    if (n + 4 >= cap) return;
    snprintf(out + n, cap - n, fmt, arg);
}

static const char *check_eboot_buf(uint8_t *b, long len);

static const char *check_eboot(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return "cannot be read";
    fseek(f, 0, SEEK_END);
    const long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *b = len > 0 ? (uint8_t *)malloc((size_t)len) : NULL;
    const int ok = b && fread(b, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    if (!ok) { free(b); return "cannot be read"; }
    return check_eboot_buf(b, len);
}

static const char *check_eboot_buf(uint8_t *b, long len) {
    const char *why = NULL;
    if (len >= 4 && !memcmp(b, "~PSP", 4)) why = "is encrypted (~PSP): decrypt it first";
    else if (len < 52 || memcmp(b, "\x7F" "ELF", 4) != 0) why = "is not a PSP ELF";
    else {
        why = "is not the NPJH50332 (Phantasy Star Portable 2 Infinity) EBOOT this build was made from";
        const uint32_t phoff = *(const uint32_t *)(b + 0x1C);
        const uint16_t phentsize = *(const uint16_t *)(b + 0x2A), phnum = *(const uint16_t *)(b + 0x2C);
        for (unsigned i = 0; i < phnum && (size_t)phoff + (i + 1u) * phentsize <= (size_t)len; i++) {
            const uint32_t *ph = (const uint32_t *)(b + phoff + i * phentsize);
            const uint32_t type = ph[0], off = ph[1], vaddr = ph[2], filesz = ph[4];
            if (type != 1 || vaddr > CODE_LO || CODE_HI > vaddr + filesz) continue;
            const size_t lo = off + (CODE_LO - vaddr), hi = off + (CODE_HI - vaddr);
            if (hi > (size_t)len) break;
            uint64_t h = 0xCBF29CE484222325ull;
            for (size_t k = lo; k < hi; k++) h = (h ^ b[k]) * 0x100000001B3ull;
            if (h == CODE_HASH) why = NULL;
            break;
        }
    }
    free(b);
    return why;
}

/* The first PSP2i (NPJH-50332) *.iso in `d`, else the first *.iso, into out; 0 if there is
 * none. Other discs in the folder, such as the US PSP2 one for the English voices, are skipped. */
static int find_iso_in(const char *d, char *out, size_t cap) {
#ifdef _WIN32
    char pat[800], path[800];
    snprintf(pat, sizeof pat, "%s\\*.iso", d);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    snprintf(out, cap, "%s\\%s", d, fd.cFileName);
    do {
        snprintf(path, sizeof path, "%s\\%s", d, fd.cFileName);
        if (disc_is_psp2i(path)) { snprintf(out, cap, "%s", path); break; }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    return 1;
#else
    DIR *dd = opendir(d);
    if (!dd) return 0;
    int found = 0;
    struct dirent *e;
    while ((e = readdir(dd)) != NULL) {
        const size_t l = strlen(e->d_name);
        if (l < 5 || strcasecmp(e->d_name + l - 4, ".iso") != 0) continue;
        char path[800];
        snprintf(path, sizeof path, "%s/%s", d, e->d_name);
        if (!found) { snprintf(out, cap, "%s", path); found = 1; }
        if (disc_is_psp2i(path)) { snprintf(out, cap, "%s", path); break; }
    }
    closedir(dd);
    return found;
#endif
}

int prod_check(const char *dir, char *root, size_t root_cap, char *eboot, size_t eboot_cap,
               char *iso, size_t iso_cap) {
    char missing[4096] = "", p[800];
    snprintf(root, root_cap, "%s" SEP "GameData", dir);

    if (!dir_exists(root)) add(missing, sizeof missing, "  - the GameData folder: %s\n", root);
    iso[0] = '\0';
    if (find_iso_in(dir, iso, iso_cap) || find_iso_in(root, iso, iso_cap)) {
        if (psp_io_open_disc_image(iso) != 0) {
            add(missing, sizeof missing, "  - a PSP disc image: %s is not one\n", iso);
        }
    } else {
        snprintf(p, sizeof p, "%s" SEP "disc" SEP "PSP_GAME" SEP "PARAM.SFO", root);
        if (!file_exists(p)) add(missing, sizeof missing, "  - the game: an .iso next to " PROG ", or the extracted disc (%s)\n", p);
    }

    snprintf(eboot, eboot_cap, "%s" SEP "EBOOT.BIN", dir);
    if (!file_exists(eboot)) {
        if (iso[0]) eboot[0] = '\0';
        else snprintf(eboot, eboot_cap, "%s" SEP "disc" SEP "PSP_GAME" SEP "SYSDIR" SEP "EBOOT.BIN", root);
    }
    const char *why = NULL;
    if (eboot[0]) {
        if (!file_exists(eboot)) add(missing, sizeof missing, "  - the game EBOOT: %s (or EBOOT.BIN next to " PROG ")\n", eboot);
        else why = check_eboot(eboot);
    } else if (psp_io_has_disc_image()) {
        uint32_t len = 0;
        uint8_t *b = psp_io_disc_file("PSP_GAME/SYSDIR/EBOOT.BIN", &len);
        why = b ? check_eboot_buf(b, (long)len) : "is missing from the disc image";
    }
    if (why) {
        char line[1000];
        snprintf(line, sizeof line, "  - a usable EBOOT: %s %s\n", eboot[0] ? eboot : "the disc image's EBOOT.BIN", why);
        add(missing, sizeof missing, "%s", line);
    }

    snprintf(p, sizeof p, "%s" SEP SDL_LIB, dir);
    if (!file_exists(p)) add(missing, sizeof missing, "  - %s\n", p);
    if (!glob_exists(dir, ATRAC_LIB)) add(missing, sizeof missing, "  - the music decoder: " ATRAC_LIB " next to " PROG "%s\n", "");

    if (!missing[0]) return 0;
    char msg[5000];
    snprintf(msg, sizeof msg,
             "PSP2i cannot start. These are missing or unusable:\n\n%s\n"
             "Folder layout (next to " PROG "):\n"
             "  <game>.iso                    the game disc image (or GameData" SEP "disc" SEP "PSP_GAME" SEP "...)\n"
             READ_ME, missing);
    fprintf(stderr, "%s\n", msg);
#ifdef _WIN32
    {   /* the title is the project name */
        wchar_t w[5000];
        MultiByteToWideChar(CP_ACP, 0, msg, -1, w, 5000);
        MessageBoxW(NULL, w, L"\x221E+1", MB_OK | MB_ICONERROR);
    }
#else
    {   /* started from the menu or Steam there is no terminal to read: SDL's message box, if SDL3 is there */
        HMODULE sdl = sdl_dyn_open();
        bool (*box)(uint32_t, const char *, const char *, void *) = NULL;
        if (sdl) *(FARPROC *)&box = GetProcAddress(sdl, "SDL_ShowSimpleMessageBox");
        if (box) box(0x10u /* SDL_MESSAGEBOX_ERROR */, "\xE2\x88\x9E+1", msg, NULL);
    }
#endif
    return 1;
}
