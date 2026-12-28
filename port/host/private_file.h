/* Files that hold a password (Plus1_online.ini): on Linux only their owner may read and write them
 * (mode 0600). On Windows both are what the game always did: a plain fopen, and nothing.
 *
 * MIT License (see LICENSE at the repository root).
 */
#ifndef PSP2I_PRIVATE_FILE_H
#define PSP2I_PRIVATE_FILE_H

#include <stdio.h>
#ifndef _WIN32
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* Opens a file for writing from empty. A new one is 0600 from the moment it exists; an existing one
 * that others can read is tightened before anything is written into it. */
static inline FILE *private_fopen_write(const char *path) {
#ifdef _WIN32
    return fopen(path, "wb");
#else
    const int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC, S_IRUSR | S_IWUSR);
    if (fd < 0) return NULL;
    (void)!fchmod(fd, S_IRUSR | S_IWUSR);   /* a file system without modes: written all the same */
    FILE *f = ftruncate(fd, 0) == 0 ? fdopen(fd, "wb") : NULL;
    if (!f) close(fd);
    return f;
#endif
}

/* An existing file others can use becomes its owner's only. 1: it was tightened; 0: nothing to do;
 * -1: it could not be. */
static inline int private_tighten(const char *path) {
#ifdef _WIN32
    (void)path;
    return 0;
#else
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || !(st.st_mode & 077)) return 0;
    return chmod(path, S_IRUSR | S_IWUSR) == 0 ? 1 : -1;
#endif
}

#endif
