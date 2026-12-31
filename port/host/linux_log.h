#ifndef PSP2I_LINUX_LOG_H
#define PSP2I_LINUX_LOG_H
/* Linux: what the program prints goes to logs/console_log.txt, and a crash writes logs/crash_log.txt and
 * logs/crash_memory.bin, as on Windows (main.c). MIT License (see LICENSE at the repository root). */
void linux_console_log(const char *dir);
void linux_crash_log(const char *dir);
#endif
