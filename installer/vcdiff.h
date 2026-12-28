/* Applying an xdelta3 patch (VCDIFF, RFC 3284) to a file: how the setup program turns the
 * untranslated PSP2i disc image into the English one with the fan translation's .xdelta.
 *
 * Supported: the standard VCDIFF of xdelta3 without secondary compression (xdelta3's default,
 * and the English patch's), its application header and its per-window Adler-32 checksums, the
 * default code table, source and target windows. Not supported (refused with a message): a
 * secondary compressor (DJW, FGK, LZMA: made with xdelta3 -S ...) or a custom code table. */
#ifndef PSP2I_VCDIFF_H
#define PSP2I_VCDIFF_H

#include <stddef.h>
#include <stdint.h>
#include <wchar.h>

/* Called now and then: how far through the patch file. Return nonzero to stop. */
typedef int (*vcdiff_progress)(void *user, uint64_t done, uint64_t total);

/* The patch's own facts, without applying it: 0 if it is a VCDIFF this decoder can apply, with
 * its application header (xdelta3: "<target>//<source>/") in `app`; else -1 and why in `err`. */
int vcdiff_info(const wchar_t *patch, char *app, size_t app_cap, char *err, size_t err_cap);

/* Apply `patch` to `source`, writing `out` (created or replaced). Every window's checksum is
 * checked, so a wrong source file is caught at the first window that differs.
 * `max_windows` > 0 stops after that many windows (and `out` may be NULL: nothing is
 * written): a quick check that the patch fits the source. 0 on success, else -1 with why. */
int vcdiff_apply(const wchar_t *source, const wchar_t *patch, const wchar_t *out, int max_windows,
                 vcdiff_progress progress, void *user, char *err, size_t err_cap);

#endif /* PSP2I_VCDIFF_H */
