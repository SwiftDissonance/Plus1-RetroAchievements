/* InfinityPlus1_Setup.exe: the setup program (setup.c) with the game's files appended (pack.c).
 *
 *   [setup.exe as built][payload][trailer]
 *
 * payload: a header, a table of files, then each file's data, compressed with the Windows
 * Compression API's LZMS (Windows 8 and later; nothing else needed) or stored. The trailer,
 * at the very end of the exe, says where the payload starts. */
#ifndef PSP2I_PAYLOAD_H
#define PSP2I_PAYLOAD_H

#include <stdint.h>

#define PAYLOAD_MAGIC "P2ISETUP"           /* 8 bytes */
#define TRAILER_MAGIC "P2ISETUP-TRAILER"   /* 16 bytes */
#define PAYLOAD_VERSION 1

#define PF_KEEP 1u      /* keep the installed file if it is there (settings the user edits) */

#define PM_STORED 0u
#define PM_LZMS 1u

#pragma pack(push, 1)
typedef struct {
    char     magic[8];          /* PAYLOAD_MAGIC */
    uint32_t version;           /* PAYLOAD_VERSION */
    uint32_t count;             /* files */
    uint32_t code_lo, code_hi;  /* the EBOOT code region the game was recompiled from */
    uint64_t code_hash;         /* its FNV-1a 64 (discs.c: disc_code_hash) */
    uint64_t total_size;        /* all files, unpacked */
    char     built[64];         /* when the payload was made, as text */
} payload_header;

typedef struct {
    char     path[208];         /* relative to the install folder, '/' separated, UTF-8 */
    uint32_t flags;             /* PF_* */
    uint32_t method;            /* PM_* */
    uint64_t size;              /* unpacked */
    uint64_t packed;            /* as stored */
    uint64_t offset;            /* of its data, from the payload's start */
} payload_entry;

typedef struct {
    char     magic[16];         /* TRAILER_MAGIC */
    uint64_t payload_offset;    /* from the exe's start */
    uint64_t payload_size;
} payload_trailer;
#pragma pack(pop)

#endif /* PSP2I_PAYLOAD_H */
