/* "Add to Steam" for the Linux setup: a non-Steam shortcut in
 * Steam's userdata/<account>/config/shortcuts.vdf, Valve's binary KeyValues file.
 *
 * The format, as documented by the community (PROVENANCE.md, linux-setup): a map "shortcuts"
 * of entries keyed "0", "1", ...; each entry a map of fields. Type bytes: 0x00 a map (key, then
 * its children, then 0x08), 0x01 a string (key, value, both NUL-terminated), 0x02 a 32-bit value
 * (key, 4 bytes, little-endian), 0x08 the end of a map; the file ends with the root's 0x08 0x08.
 * Any other type byte: the file is left alone (we do not know its size).
 *
 * The new entry goes in just before the "shortcuts" map's end, so every byte already there stays
 * as it was. Its fields copy the first existing entry's names, order and types (the player's own
 * Steam wrote those); with no entry yet, the documented list. Nothing is added when an entry
 * already starts the same program.
 *
 * MIT License (see LICENSE at the repository root). */
#ifndef PSP2I_STEAM_SHORTCUTS_H
#define PSP2I_STEAM_SHORTCUTS_H
#include <stddef.h>
#include <stdint.h>

/* The id Steam gives a non-Steam shortcut, as documented: CRC-32 of exe (quoted, as stored) and
 * the name, with the top bit set. */
uint32_t steam_shortcut_appid(const char *exe_quoted, const char *name);

/* In memory: `in` (n bytes; NULL/0 for no file yet) with the shortcut added, into a malloc'd
 * *out (*out_n bytes). 1 added, 0 already there (*out NULL), -1 not understood (why). */
int steam_shortcuts_add_mem(const uint8_t *in, size_t n, const char *name, const char *exe, const char *start_dir,
                            const char *icon, uint8_t **out, size_t *out_n, char *why, size_t why_cap);

/* The file: backed up first (<file>.plus1-backup-<time>), written whole through a temporary file.
 * 1 added, 0 already there, -1 failed (why); the file is never left half-written. */
int steam_shortcuts_add_file(const char *vdf, const char *name, const char *exe, const char *start_dir,
                             const char *icon, char *why, size_t why_cap);

/* Is Steam running (a "steam" process of this user)? */
int steam_running(void);

/* Every Steam account's config folder under home (userdata/<id>/config, the usual Steam folders
 * and Flatpak's), each once: how many, into dirs. */
int steam_config_dirs(const char *home, char (*dirs)[1024], int max);

#endif
