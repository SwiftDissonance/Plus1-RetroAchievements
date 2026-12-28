/* Making english_voices/ from the US disc (voices.h: voices_make), and the clip table. No
 * runtime state: used by psp2i --english-voices and by the setup program (installer/).
 *
 * Phantasy Star Portable 2's US release (ULUS-10529) dubbed the story movies into English
 * (USRDIR/Movie/Ev01_* .. Ev10_*.pmf). Infinity plays the Japanese release's movies under the
 * same names. These are copied into english_voices/PSP_GAME/USRDIR/Movie/, each checked
 * against its known size and SHA-1; the game then plays them instead of the disc's (voices.c).
 *
 * The US release also has 108 ATRAC3plus clips with English sound where the Japanese release
 * has Japanese (shop clerks, cheers and praise in missions, boss sounds, a song). Every one has
 * an exact Japanese counterpart in PSP2i (in file.fpb or MEDIA.FPB): voices_clips.h. They are
 * copied, checked the same way, into english_voices/clips/<index>.at3; the game plays each in
 * place of its counterpart (voices.c). The US release did not dub the in-engine story scenes
 * (it plays silence there), so those keep their Japanese voices. */
#include "voices.h"
#include "discs.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#define fseek64 _fseeki64
#define ftell64 _ftelli64
#else
#include <unistd.h>
#define make_dir(p) mkdir(p, 0777)
#define fseek64 fseeko
#define ftell64 ftello
#endif

/* The US disc's movies: name, size, SHA-1. */
static const struct { const char *name; uint32_t size; const char *sha1; } US_MOVIES[] = {
    { "Ev01_00_000.pmf", 17963008, "dfe50564ffadad5d850d06ef2d4ec10abc3b8321" },
    { "Ev01_00_020.pmf", 19222528, "66adebcbf81c95f0b98252bfa108f629afdc48c0" },
    { "Ev01_02_000.pmf", 1361920, "bde420cfabc05ab6a5970f03edadd5a98b4591dc" },
    { "Ev01_02_020.pmf", 18647040, "5f38cf192481400c291c7873f3e4ac6fe8592c60" },
    { "Ev01_03_000.pmf", 29132800, "52c132f16e88362c4dc4ca9155aff17d1249a498" },
    { "Ev01_03_010.pmf", 10782720, "33df32bc99420673a9343ba3dff0346b73521445" },
    { "Ev01_03_021.pmf", 3557376, "676e3f5d67f00ec3d847475175a79504aa6d29a2" },
    { "Ev01_03_070.pmf", 3086336, "3ba7c36b42dc8acf4eb95335b94fa645ef996f34" },
    { "Ev01_03_150.pmf", 2818048, "1ffe47c09aa81589a06ad6f62801ac9879cf52e2" },
    { "Ev02_00_010.pmf", 3125248, "1dc4a2ad7f49bb63eebd2eb715c94f1df1cfed83" },
    { "Ev02_01_000.pmf", 2813952, "b722995266ff0c30d0e67e9799deb105e6e708f1" },
    { "Ev02_01_040.pmf", 8462336, "4e3c488ac6896d39985bd6b0bbdc783bc0ad80ae" },
    { "Ev02_02_020.pmf", 10024960, "96b753b630698ecf199fbd5f6e14eaabc39ff484" },
    { "Ev03_03_070.pmf", 8531968, "eaa5b83b33467ad41dfb62561c14f815f3f471ab" },
    { "Ev04_01_000.pmf", 2813952, "4f99b29503eee175111c2a38539846ebc716697d" },
    { "Ev04_01_020.pmf", 4902912, "f30add4c9061e5723c55cb0642149809634b3f92" },
    { "Ev04_02_010.pmf", 8212480, "54bdf0b33a925745321f2b2ea23404ec2211ab10" },
    { "Ev04_02_060.pmf", 1089536, "6e399545b414838ffccdec2797b06146040f27a4" },
    { "Ev05_02_030.pmf", 5591040, "91985611c17e2e4c015807e0ec4138bf0ccd3366" },
    { "Ev07_02_050.pmf", 6447104, "3fea2dbbef63b55bf572f525bb1777a065cb52bd" },
    { "Ev08_01_040.pmf", 2365440, "b6743eeb9e3264eb4991a3e640c1ad848ec8875d" },
    { "Ev08_02_040.pmf", 1284096, "18742147c3dab7ee3951b90bc33f964127610a64" },
    { "Ev09_01_050.pmf", 17252352, "0987870c69eb5e1b82e51bd4fd6e2aff3ffd295d" },
    { "Ev09_02_050a.pmf", 15861760, "fdea643282a20082cae72294e366344c545a1d8a" },
    { "Ev09_02_050b.pmf", 23109632, "b021fbb4ed9ae1725db6ab4d2117edcfb23068a5" },
    { "Ev09_03_030.pmf", 3850240, "b6ebd95266c6952cde87f7eb68a1e76958093b85" },
    { "Ev10_01_020.pmf", 4298752, "32862f6f63fdd384473fd6b61c9d637156b9afb0" },
    { "Ev10_01_030.pmf", 5838848, "59831f7698ff9589eabd79e37270b53d98b70843" },
    { "Ev10_03_000.pmf", 2115584, "095ff39e5a9cf95b80242c648ef327e70e33569f" },
    { "Ev10_03_020.pmf", 1646592, "606382d98d8bed40a7ef6a9890abecf7fadd761a" },
    { "Ev10_03_040.pmf", 33212416, "661cbd922d2ec78390b210c474811c986854da2f" },
    { "Ev10_03_080.pmf", 22429696, "a3f5a2864f39aa5f821203c4a90973a304c15121" },
};
#define N_MOVIES ((int)(sizeof US_MOVIES / sizeof US_MOVIES[0]))

#include "voices_clips.h"
#define N_CLIPS ((int)(sizeof VOICES_CLIPS / sizeof VOICES_CLIPS[0]))

const voices_clip *voices_clips(int *n) {
    if (n) *n = N_CLIPS;
    return VOICES_CLIPS;
}

static void say(voices_log log, void *user, int error, const char *fmt, ...) {
    char line[1600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (log) log(user, error, line);
    else fprintf(error ? stderr : stdout, "%s\n", line);
}

static void mkdirs(const char *path) {
    char p[1100];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++) {
        if (*s != '/' && *s != '\\') continue;
        if (s[-1] == ':') continue;                       /* "C:\" */
        const char c = *s;
        *s = '\0';
        make_dir(p);
        *s = c;
    }
    make_dir(p);
}

/* Is `path` already the file (size, then SHA-1)? */
static int have_file(const char *path, uint32_t size, const char *sha1) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    char h[41];
    int ok = fseek64(f, 0, SEEK_END) == 0 && ftell64(f) == (int64_t)size;
    ok = ok && disc_sha1(f, 0, size, h) == 0 && !strcmp(h, sha1);
    fclose(f);
    return ok;
}

int voices_movie_count(void) { return N_MOVIES; }
int voices_clip_count(void) { return N_CLIPS; }

/* `size` bytes of the disc at `off` to `dst`, if they are the known file (`sha1`) and `dst` is
 * not that already: 1 copied, 0 already there, -1 not (said why, under `name`). */
static int copy_known(FILE *f, int64_t off, uint32_t size, const char *sha1, const char *dst, const char *name,
                      uint8_t **buf, voices_log log, void *user) {
    char h[41], tmp[1310];
    if (have_file(dst, size, sha1)) return 0;
    if (disc_sha1(f, off, size, h) != 0 || strcmp(h, sha1) != 0) {
        say(log, user, 1, "  %s: not the known file (a damaged or modified disc image?)", name);
        return -1;
    }
    free(*buf);
    *buf = (uint8_t *)malloc(size);
    if (!*buf || fseek64(f, off, SEEK_SET) != 0 || fread(*buf, 1, size, f) != size) { say(log, user, 1, "  %s: read error", name); return -1; }
    snprintf(tmp, sizeof tmp, "%s.part", dst);
    FILE *o = fopen(tmp, "wb");
    int wrote = o && fwrite(*buf, 1, size, o) == size;
    if (o && fclose(o) != 0) wrote = 0;
    if (wrote) remove(dst);
    if (!wrote || rename(tmp, dst) != 0) { remove(tmp); say(log, user, 1, "  %s: cannot write %s", name, dst); return -1; }
    return 1;
}

int voices_make(const char *us_iso, const char *game_dir, voices_log log, void *user) {
    char id[16];
    if (disc_id(us_iso, id, sizeof id) != 0) {
        say(log, user, 1, "English voices: %s is not a PSP disc image", us_iso);
        return 1;
    }
    if (strcmp(id, DISC_ID_PSP2US) != 0) {
        say(log, user, 1, "English voices: %s is %s, not the US Phantasy Star Portable 2 (%s)", us_iso, id, DISC_ID_PSP2US);
        return 1;
    }
    FILE *f = fopen(us_iso, "rb");
    if (!f) { say(log, user, 1, "English voices: cannot read %s", us_iso); return 1; }
    char dir[1100], movies[1200], clips[1200];
    snprintf(dir, sizeof dir, "%s/english_voices", game_dir && game_dir[0] ? game_dir : ".");
    snprintf(movies, sizeof movies, "%s/PSP_GAME/USRDIR/Movie", dir);
    snprintf(clips, sizeof clips, "%s/clips", dir);
    mkdirs(movies);
    mkdirs(clips);
    say(log, user, 0, "English voices: the US movies and clips from %s", us_iso);
    int copied = 0, kept = 0, bad = 0, c_copied = 0, c_kept = 0, c_bad = 0;
    uint8_t *buf = NULL;
    for (int i = 0; i < N_MOVIES; i++) {
        char src[160], dst[1300];
        snprintf(src, sizeof src, "PSP_GAME/USRDIR/Movie/%s", US_MOVIES[i].name);
        snprintf(dst, sizeof dst, "%s/%s", movies, US_MOVIES[i].name);
        if (have_file(dst, US_MOVIES[i].size, US_MOVIES[i].sha1)) { kept++; continue; }
        int64_t off;
        uint32_t size;
        if (disc_find(f, src, &off, &size) != 0) { say(log, user, 1, "  %s: not on the disc", US_MOVIES[i].name); bad++; continue; }
        if (size != US_MOVIES[i].size) { say(log, user, 1, "  %s: not the known file (a damaged or modified disc image?)", US_MOVIES[i].name); bad++; continue; }
        const int r = copy_known(f, off, size, US_MOVIES[i].sha1, dst, US_MOVIES[i].name, &buf, log, user);
        if (r < 0) { bad++; continue; }
        copied++;
        say(log, user, 0, "  %s", US_MOVIES[i].name);
    }
    /* the clips, from the US file.fpb (plain RIFF files in it) */
    int64_t fpb = 0;
    uint32_t fpb_size = 0;
    if (disc_find(f, "PSP_GAME/USRDIR/file.fpb", &fpb, &fpb_size) != 0) {
        say(log, user, 1, "  PSP_GAME/USRDIR/file.fpb: not on the disc (the English clips need it)");
        c_bad = N_CLIPS;
    } else {
        for (int i = 0; i < N_CLIPS; i++) {
            const voices_clip *c = &VOICES_CLIPS[i];
            char name[32], dst[1300], sha[41];
            snprintf(name, sizeof name, "clips/%d.at3", c->us);
            snprintf(dst, sizeof dst, "%s/%d.at3", clips, c->us);
            for (int k = 0; k < 20; k++) snprintf(sha + 2 * k, 3, "%02x", c->us_sha1[k]);
            if ((uint64_t)c->us_off + c->us_size > fpb_size) { say(log, user, 1, "  %s: not in this file.fpb", name); c_bad++; continue; }
            const int r = copy_known(f, fpb + c->us_off, c->us_size, sha, dst, name, &buf, log, user);
            if (r < 0) c_bad++;
            else if (r) c_copied++;
            else c_kept++;
        }
    }
    free(buf);
    fclose(f);
    {
        char note[1200];
        snprintf(note, sizeof note, "%s/README.txt", dir);
        FILE *o = fopen(note, "w");
        if (o) {
            fprintf(o, "English voices for PSP2i Recompiled, made from your Phantasy Star Portable 2\n"
                       "(US, %s) disc image.\n\n"
                       "PSP_GAME/USRDIR/Movie: the US release's %d story movies, dubbed in English.\n"
                       "The game plays them instead of the Japanese ones on the PSP2i disc.\n\n"
                       "clips: the US release's %d sound clips with English voices (shop clerks, cheers\n"
                       "and praise in missions, boss sounds, a song). The game plays each one where\n"
                       "PSP2i plays its Japanese version.\n\n"
                       "The US release left the in-engine story scenes silent (it never dubbed them),\n"
                       "so those keep their Japanese voices.\n\n"
                       "To go back to the Japanese voices: F1 > AUDIO > ENGLISH VOICES in the game\n"
                       "(english_voices=off in Plus1.ini), or delete this folder.\n",
                    DISC_ID_PSP2US, N_MOVIES, N_CLIPS);
            fclose(o);
        }
    }
    say(log, user, 0, "English voices: %d movies copied, %d already there%s", copied, kept, bad ? "" : ", all checked");
    say(log, user, 0, "English voices: %d clips copied, %d already there%s", c_copied, c_kept, c_bad ? "" : ", all checked");
    if (bad) say(log, user, 1, "English voices: %d movies could not be copied (see above)", bad);
    if (c_bad) say(log, user, 1, "English voices: %d clips could not be copied (see above)", c_bad);
    return bad || c_bad ? 1 : 0;
}
