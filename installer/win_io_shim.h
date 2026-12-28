/* The few Windows file calls vcdiff.c uses, on POSIX (the Linux setup),
 * so vcdiff.c stays as it is on Windows. Paths are wchar_t as there; they are turned
 * into UTF-8 (Linux's wchar_t is UTF-32). Windows includes <windows.h> instead of this file.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_WIN_IO_SHIM_H
#define PSP2I_WIN_IO_SHIM_H
#ifndef _WIN32

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wchar.h>

typedef int BOOL;
typedef uint32_t DWORD;
typedef long long LONGLONG;
typedef union { LONGLONG QuadPart; } LARGE_INTEGER;
typedef intptr_t HANDLE;
#define INVALID_HANDLE_VALUE ((HANDLE)-1)
#define TRUE 1
#define FALSE 0
#define GENERIC_READ   0x80000000u
#define GENERIC_WRITE  0x40000000u
#define FILE_SHARE_READ 1u
#define OPEN_EXISTING   3u
#define CREATE_ALWAYS   2u
#define FILE_ATTRIBUTE_NORMAL     0x80u
#define FILE_FLAG_RANDOM_ACCESS   0x10000000u
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000u
#define FILE_BEGIN 0

static DWORD shim_last_error;
static inline DWORD GetLastError(void) { return shim_last_error; }

/* UTF-32 -> UTF-8 */
static inline int shim_utf8(const wchar_t *w, char *out, size_t cap) {
    size_t o = 0;
    for (; *w; w++) {
        const uint32_t c = (uint32_t)*w;
        char b[4];
        int n;
        if (c < 0x80) { b[0] = (char)c; n = 1; }
        else if (c < 0x800) { b[0] = (char)(0xC0 | c >> 6); b[1] = (char)(0x80 | (c & 0x3F)); n = 2; }
        else if (c < 0x10000) { b[0] = (char)(0xE0 | c >> 12); b[1] = (char)(0x80 | (c >> 6 & 0x3F)); b[2] = (char)(0x80 | (c & 0x3F)); n = 3; }
        else { b[0] = (char)(0xF0 | c >> 18); b[1] = (char)(0x80 | (c >> 12 & 0x3F)); b[2] = (char)(0x80 | (c >> 6 & 0x3F)); b[3] = (char)(0x80 | (c & 0x3F)); n = 4; }
        if (o + (size_t)n + 1 > cap) return -1;
        for (int i = 0; i < n; i++) out[o++] = b[i];
    }
    out[o] = 0;
    return 0;
}

static inline HANDLE CreateFileW(const wchar_t *path, DWORD access, DWORD share, void *sec, DWORD disposition, DWORD flags, void *tmpl) {
    (void)share; (void)sec; (void)flags; (void)tmpl;
    char p[4096];
    if (shim_utf8(path, p, sizeof p) != 0) { shim_last_error = ENAMETOOLONG; return INVALID_HANDLE_VALUE; }
    int mode = (access & GENERIC_WRITE) ? O_RDWR : O_RDONLY;
    if (disposition == CREATE_ALWAYS) mode |= O_CREAT | O_TRUNC;
    const int fd = open(p, mode | O_CLOEXEC, 0644);
    if (fd < 0) { shim_last_error = (DWORD)errno; return INVALID_HANDLE_VALUE; }
    return (HANDLE)fd;
}
static inline BOOL ReadFile(HANDLE h, void *buf, DWORD n, DWORD *got, void *ov) {
    (void)ov;
    ssize_t r;
    do r = read((int)h, buf, n); while (r < 0 && errno == EINTR);
    if (r < 0) { shim_last_error = (DWORD)errno; *got = 0; return FALSE; }
    *got = (DWORD)r;
    return TRUE;
}
static inline BOOL WriteFile(HANDLE h, const void *buf, DWORD n, DWORD *put, void *ov) {
    (void)ov;
    DWORD done = 0;
    while (done < n) {
        const ssize_t w = write((int)h, (const char *)buf + done, n - done);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) { shim_last_error = (DWORD)errno; *put = done; return FALSE; }
        done += (DWORD)w;
    }
    *put = done;
    return TRUE;
}
static inline BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *now, DWORD how) {
    (void)how;
    const off_t r = lseek((int)h, (off_t)to.QuadPart, SEEK_SET);
    if (r < 0) { shim_last_error = (DWORD)errno; return FALSE; }
    if (now) now->QuadPart = (LONGLONG)r;
    return TRUE;
}
static inline BOOL GetFileSizeEx(HANDLE h, LARGE_INTEGER *size) {
    struct stat st;
    if (fstat((int)h, &st) != 0) { shim_last_error = (DWORD)errno; return FALSE; }
    size->QuadPart = (LONGLONG)st.st_size;
    return TRUE;
}
static inline BOOL CloseHandle(HANDLE h) { return close((int)h) == 0; }

#endif
#endif
