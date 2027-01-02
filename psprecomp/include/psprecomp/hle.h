
#ifndef PSPRECOMP_HLE_H
#define PSPRECOMP_HLE_H

#include "cpu.h"
#include "mem.h"

#include <stdint.h>
#include <stdio.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*psp_hle_fn)(void);

void psp_hle_register(uint32_t nid, const char *lib, const char *name, psp_hle_fn fn);
void psp_hle_trace_for(uint32_t ms);

void psp_hle_trace_lib_for(const char *lib_prefix, uint32_t ms);
void psp_hle_register_unnamed(uint32_t nid, const char *lib, psp_hle_fn fn);

psp_hle_fn psp_hle_replace(uint32_t nid, psp_hle_fn fn);
int psp_hle_is_named(int index);

void psp_hle_call(uint32_t nid);
extern uint32_t psp_hle_nid;

const char *psp_hle_name(uint32_t nid);
int         psp_hle_count(void);

typedef struct {
    uint32_t    nid;
    const char *lib;
    const char *name;
} psp_hle_entry;

const psp_hle_entry *psp_hle_entries(int *count);

void psp_hle_dump_recent(FILE *out);

void psp_hle_dump_unimplemented(FILE *out);
void psp_hle_dump_calls(FILE *out, int top);

void psp_hle_init(void);

static inline uint32_t psp_arg(int n) {
    if (n < 4) return psp_cpu.r[PSP_REG_A0 + n];
    if (n < 8) return psp_cpu.r[PSP_REG_T0 + (n - 4)];
    return psp_read32(psp_cpu.r[PSP_REG_SP] + (uint32_t)(n - 8) * 4);
}

static inline void psp_ret(uint32_t v) { psp_cpu.r[PSP_REG_V0] = v; }

static inline uint64_t psp_wall_us(void) {
    struct timespec ts;
#ifdef _WIN32
    timespec_get(&ts, TIME_UTC);
#else
    clock_gettime(CLOCK_REALTIME, &ts);
#endif
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

const char *psp_str(uint32_t addr, char *dst, size_t cap);

#define SCE_KERNEL_ERROR_OK              0
#define SCE_KERNEL_ERROR_ERROR           0x80020001
#define SCE_KERNEL_ERROR_NOTIMPLEMENTED  0x80020002
#define SCE_KERNEL_ERROR_ILLEGAL_ADDR    0x80020005
#define SCE_KERNEL_ERROR_NO_MEMORY       0x80020190
#define SCE_KERNEL_ERROR_ILLEGAL_ATTR    0x80020191
#define SCE_KERNEL_ERROR_UNKNOWN_UID     0x800201A2
#define SCE_KERNEL_ERROR_ILLEGAL_MEMBLOCK 0x800201A9
#define SCE_KERNEL_ERROR_ILLEGAL_THID    0x80020197
#define SCE_KERNEL_ERROR_WAIT_TIMEOUT    0x800201A8

void psp_sysmem_init(void);
void psp_sysmem_register(void);
void psp_sysmem_reset(void);

void psp_display_init(void);
void psp_display_register(void);
void psp_display_reset(void);
int      psp_display_capture(const char *path);
uint64_t psp_display_vblanks(void);
uint32_t psp_display_framebuffer(void);
void     psp_display_get(uint32_t *addr, uint32_t *stride, uint32_t *fmt);

void psp_ge_init(void);
void psp_ge_register(void);
void psp_ge_reset(void);
void psp_ge_dump_stats(FILE *out);
uint64_t psp_ge_command_count(void);
uint64_t psp_ge_vertex_count(void);
uint64_t psp_ge_pixels(void);

int  psp_ge_thread_start(void (*init)(void));
int  psp_ge_threaded(void);
int  psp_ge_on_thread(void);
void psp_ge_wait_idle(void);

void psp_ge_call(void (*fn)(void *), void *arg, int wait);
void psp_ge_poll(void);
void psp_ge_thread_report(FILE *out);
void psp_ge_thread_stats(uint64_t *waits, uint64_t *wait_us, uint64_t *job_us);

void psp_sas_init(void);
void psp_sas_register(void);
void psp_sas_reset(void);
uint64_t psp_sas_frames(void);
uint64_t psp_sas_nonzero(void);
void psp_sas_set_gain(float gain);

enum { PSP_SAS_EFFECT, PSP_SAS_VOICE, PSP_SAS_KINDS };
void psp_sas_set_duck(int kind, float gain);
void psp_sas_set_classifier(int (*kind_of)(uint32_t vag_addr, uint32_t vag_size));

void psp_io_init(void);
void psp_io_register(void);
void psp_io_reset(void);
void psp_io_set_root(const char *root);
void psp_io_host_path(const char *guest, char *out, size_t cap);
void psp_io_set_redirect(int (*fn)(const char *guest, char *host, size_t cap));

int  psp_io_set_disc_image(FILE *f);
int  psp_io_open_disc_image(const char *path);
int  psp_io_has_disc_image(void);
uint8_t *psp_io_disc_file(const char *rel, uint32_t *len);
uint64_t psp_io_bytes_read(void);
/* Replacement disc files: a disc0: file opened or stat'ed by name comes from
 * <dir>/<its path on the disc> when that exists. "" or NULL: off. */
void psp_io_set_disc_overlay(const char *dir);
const char *psp_io_disc_overlay(void);
/* Where in the disc image the byte at guest `addr` came from: its byte offset, as the most
 * recent of the last 64 reads from the image that filled `addr` read it; -1 if none did. */
int64_t psp_io_disc_source(uint32_t addr);
/* `n` bytes of the disc image from byte offset `off`: 0, or -1. */
int psp_io_disc_read(int64_t off, void *out, uint32_t n);

void psp_misc_init(void);
void psp_misc_register(void);
void psp_misc_reset(void);
int  psp_exit_requested(void);
void psp_request_exit(void);

void psp_set_loadexec_hook(void (*fn)(const char *path, uint32_t argsize, uint32_t argp));
void psp_ctrl_set(uint32_t buttons, uint8_t ax, uint8_t ay);
uint32_t psp_ctrl_buttons(void);
int psp_utility_savedata_busy(void);

typedef void (*psp_audio_sink_fn)(int channel, const int16_t *stereo, uint32_t frames);
void psp_audio_set_sink(psp_audio_sink_fn fn);

typedef struct {
    const char *name;

    void *(*open)(int at3plus, int channels, int block_align, int sample_rate);

    int   (*decode)(void *dec, const uint8_t *frame, int size, int16_t *stereo, int max_samples);
    void  (*reset)(void *dec);
    void  (*close)(void *dec);
    /* optional (may be NULL): who opened `dec`, told right after open. source PSP_ATRAC_SRC_ATRAC:
     * sceAtracSetDataAndGetID, caller = the game's return address ($ra); PSP_ATRAC_SRC_MOVIE: a
     * movie's sound (sceMpeg), caller = 0. Lets the host give each kind of sound its own volume. */
    void  (*set_source)(void *dec, int source, uint32_t caller);
} psp_atrac_codec;
enum { PSP_ATRAC_SRC_ATRAC = 0, PSP_ATRAC_SRC_MOVIE = 1 };
void psp_atrac_set_codec(const psp_atrac_codec *codec);
const psp_atrac_codec *psp_atrac_get_codec(void);
/* A replacement for a file the game opens (src/hle/atrac.c, "Substitution"):
 * called at sceAtracSetDataAndGetID with the file's first `n` bytes (`head`,
 * n = min(4096, file_size)), its size by its RIFF header and the buffer's
 * guest address (`addr`: e.g. for psp_io_disc_source). Returns a whole
 * RIFF/WAVE file in host memory (*size bytes), valid for as long as the
 * runtime may decode it (the host never frees it while the game runs), or
 * NULL to play the game's own. */
typedef const uint8_t *(*psp_atrac_substitute_fn)(const uint8_t *head, uint32_t n, uint32_t file_size,
                                                    uint32_t addr, uint32_t *size);
void psp_atrac_set_substitute(psp_atrac_substitute_fn fn);

void psp_atrac_set_log(void (*fn)(const char *line));
uint64_t psp_audio_blocks(void);

typedef struct {
    int width, height;
    const uint8_t *y, *u, *v;
    int ystride, uvstride;
    int64_t pts;
} psp_video_frame;
typedef struct {
    const char *name;
    void *(*open)(void);

    int   (*decode)(void *dec, const uint8_t *au, int size, int64_t pts, psp_video_frame *out);
    void  (*close)(void *dec);
} psp_video_codec;
void psp_mpeg_set_video_codec(const psp_video_codec *codec);

void psp_font_init(void);
void psp_font_register(void);
void psp_font_reset(void);

void psp_utility_init(void);
void psp_utility_register(void);
void psp_utility_reset(void);
void psp_offline_register(void);
void psp_adhoc_register(void);
void psp_adhoc_reset(void);
void psp_io_set_ms_log(void (*fn)(const char *line));
void psp_io_set_ms_root(const char *dir);

typedef struct {
    int (*decrypt)(int mode, const uint8_t *file, uint32_t file_len, const uint8_t *key,
                   const uint8_t *expected_hash, uint8_t **out, uint32_t *out_len);
    int (*encrypt)(int mode, const uint8_t *plain, uint32_t len, const uint8_t *key,
                   uint8_t **out, uint32_t *out_len, uint8_t hash[16]);
    int (*sfo_hash)(uint8_t *sfo, uint32_t sfo_size, uint32_t params_off, int mode);
} psp_savedata_crypto;
void psp_savedata_set_crypto(const psp_savedata_crypto *c);

const psp_savedata_crypto *psp_savedata_chnnlsv(void);

/* Short messages for the player about their saves (one line each, already in the log too):
 * an encrypted save this run cannot read, the backup kept before writing over it, a save
 * refused because no backup could be made. The host shows them on screen. */
void psp_savedata_set_notice(void (*fn)(const char *text));
/* Where backups go: a new folder per backup under ms0:/PSP/SAVEDATA_BACKUP/, named
 * "<save folder>_<YYYYMMDD-HHMMSS>" (with "_2", "_3"... if taken); never an existing one.
 * Copies every file of the host folder `src`. Returns 0 and the new folder in `out`. */
int psp_savedata_backup_dir(const char *src, const char *name, char *out, size_t cap);

void psp_atrac_init(void);
void psp_atrac_register(void);
void psp_atrac_reset(void);

void psp_mpeg_init(void);
void psp_mpeg_register(void);
void psp_mpeg_set_end_hook(void (*fn)(void));
void psp_mpeg_reset(void);

void psp_modules_init(void);
void psp_modules_register(void);
void psp_modules_reset(void);

void psp_system_init(void);
void psp_system_register(void);
void psp_system_reset(void);

void psp_threadman_init(void);
void psp_threadman_register(void);
void psp_threadman_reset(void);

int      psp_sched_run(uint32_t entry, uint32_t arglen, uint32_t argp,
                       uint32_t prio, uint32_t stack_size, uint32_t gp);
int      psp_sched_active(void);

uint32_t psp_sched_current_thread(void);
uint64_t psp_sched_now_us(void);
int psp_thread_delay(uint32_t us);
uint64_t psp_sched_idle_us(void);
uint64_t psp_display_flips(void);

void psp_display_set_vblank_use_hook(void (*fn)(int kind, uint32_t ra));

void psp_display_skip_next_wait(int on);
void psp_display_flip_spacing(uint64_t out[4]);
void psp_display_frame_busy(uint64_t out[6]);
uint64_t psp_ge_host_us(void);
uint64_t psp_gpu_host_us(void);
uint64_t psp_sched_vblank_count(void);

void psp_sched_set_vblank_rate(int mult);

void psp_sched_hold_vblank(int hold, uint32_t gap_us);
int  psp_sched_vblank_rate(void);
void     psp_sched_set_vblank_hook(void (*fn)(void));
/* Calls fn(arg) on the stack psp_sched_run() was called on, from code the scheduler runs. Java checks which stack it
 * is called on, and a game's thread has one of its own (Android); elsewhere this is a plain call. */
void     psp_sched_on_host_stack(void (*fn)(void *arg), void *arg);

void     psp_sched_set_half_vblank_hook(void (*fn)(void));
uint32_t psp_sched_wait_vblank(int allow_callbacks);
uint32_t psp_sched_sleep_until(uint64_t when_us);
int      psp_sched_notify_callback(uint32_t cbid, uint32_t arg);
void     psp_sched_after_hle(void);
void     psp_sched_dump(FILE *out);
uint32_t psp_call_guest(uint32_t func, uint32_t a0, uint32_t a1, uint32_t a2);
uint32_t psp_sched_call_interrupt(uint32_t func, uint32_t a0, uint32_t a1);
uint32_t psp_sched_call_interrupt5(uint32_t func, const uint32_t a[5]);

void     psp_sched_set_hle_vblank(void (*fn)(void));

int  psp_intr_enabled(void);

uint32_t psp_sysmem_free(void);

uint32_t psp_sysmem_alloc(uint32_t size, int from_high);
void     psp_sysmem_set_heap(uint32_t lo, uint32_t hi);
void     psp_sysmem_release(uint32_t addr);

#ifdef __cplusplus
}
#endif

#endif
