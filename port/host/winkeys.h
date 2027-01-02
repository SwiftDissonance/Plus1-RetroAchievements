/* The key and message numbers the game's key handling uses (main.c: the bindings, KEYS in the
 * menu, key_*= in Plus1.ini). Windows has them from <windows.h>; elsewhere (Linux)
 * they are given here with Windows' own values, so a key's name
 * and number are the same on both systems and win_sdl.c turns SDL's keys into them.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_WINKEYS_H
#define PSP2I_WINKEYS_H

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#include <stdint.h>
#include <time.h>

typedef unsigned int       UINT;
typedef uintptr_t          WPARAM;
typedef intptr_t           LPARAM;
typedef unsigned long long ULONGLONG;
typedef long               LONG;

/* Windows' interlocked operations (full barriers), as compiler atomics; each returns the old value */
#define InterlockedExchange(p, v)        __atomic_exchange_n((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedExchangeAdd(p, v)     __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#define InterlockedOr(p, v)              __atomic_fetch_or((p), (v), __ATOMIC_SEQ_CST)
static inline LONG InterlockedCompareExchange(volatile LONG *p, LONG v, LONG cmp) {
    __atomic_compare_exchange_n(p, &cmp, v, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return cmp;
}

static inline ULONGLONG GetTickCount64(void) {   /* milliseconds since some fixed point, as Windows' */
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (ULONGLONG)t.tv_sec * 1000u + (ULONGLONG)(t.tv_nsec / 1000000);
}

/* the messages game_msg() takes; LPARAM bit 30 set: a repeat (the key was down already) */
#define WM_SIZE        0x0005
#define WM_CLOSE       0x0010
#define WM_KEYDOWN     0x0100
#define WM_KEYUP       0x0101
#define WM_CHAR        0x0102
#define WM_SYSKEYDOWN  0x0104

#define VK_LBUTTON   0x01
#define VK_RBUTTON   0x02
#define VK_MBUTTON   0x04
#define VK_XBUTTON1  0x05
#define VK_XBUTTON2  0x06
#define VK_BACK      0x08
#define VK_TAB       0x09
#define VK_RETURN    0x0D
#define VK_SHIFT     0x10
#define VK_CONTROL   0x11
#define VK_CAPITAL   0x14
#define VK_ESCAPE    0x1B
#define VK_SPACE     0x20
#define VK_PRIOR     0x21
#define VK_NEXT      0x22
#define VK_END       0x23
#define VK_HOME      0x24
#define VK_LEFT      0x25
#define VK_UP        0x26
#define VK_RIGHT     0x27
#define VK_DOWN      0x28
#define VK_INSERT    0x2D
#define VK_DELETE    0x2E
#define VK_NUMPAD0   0x60
#define VK_NUMPAD9   0x69
#define VK_MULTIPLY  0x6A
#define VK_ADD       0x6B
#define VK_SUBTRACT  0x6D
#define VK_DECIMAL   0x6E
#define VK_DIVIDE    0x6F
#define VK_F1        0x70
#define VK_F4        0x73
#define VK_F5        0x74
#define VK_F6        0x75
#define VK_F7        0x76
#define VK_F8        0x77
#define VK_F9        0x78
#define VK_F11       0x7A
#define VK_F12       0x7B
#define VK_F24       0x87
#define VK_BROWSER_BACK 0xA6
#define VK_OEM_1     0xBA
#define VK_OEM_PLUS  0xBB
#define VK_OEM_COMMA 0xBC
#define VK_OEM_MINUS 0xBD
#define VK_OEM_PERIOD 0xBE
#define VK_OEM_2     0xBF
#define VK_OEM_3     0xC0
#define VK_OEM_4     0xDB
#define VK_OEM_5     0xDC
#define VK_OEM_6     0xDD
#define VK_OEM_7     0xDE
#endif

#endif
