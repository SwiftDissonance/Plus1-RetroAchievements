

#include "audio_sdl.h"
#include "atrac_at3.h"
#include "duck.h"

#include <psprecomp/hle.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_RATE      44100
#define AUDIO_CHANNELS  8
#define AUDIO_MAX_QUEUE (AUDIO_RATE / 5 * 4)

static FILE    *g_wav;
static uint32_t g_wav_bytes;

#define HOLD_MS 500
static float g_master = 1.0f;
static float g_gain = 1.0f;

/* MASTER VOLUME at 100 % is an eighth of the game's own level (-18 dB): at full level it was too
 * loud even at 30 % (user report), at half level still loud (the user, 2026-12-16: 100 % should
 * play as loud as 50 % did then), and at a quarter too (the user, 2026-12-19: 50 % was almost too
 * loud; 100 % now plays as loud as 50 % did then). The whole range is scaled, so music and effects keep their balance.
 * sdl_main.c: the same. */
#define MASTER_MAX 0.125f
void audio_set_master(float v) {
    const float m = (v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v) * MASTER_MAX;
    if (m != g_master && v > 0.0f) fprintf(stderr, "audio: master volume %.0f%% -> output gain %.3f (100%% = %.3f)\n", (double)(v * 100.0f), (double)m, (double)MASTER_MAX);
    g_master = m;
}

static volatile int g_att_on;
static float g_att[3] = { 1.0f, 1.0f, 1.0f };
static int   g_ducked = -1;

static float db_gain(int db) { return db >= 0 ? 1.0f : powf(10.0f, (float)db / 20.0f); }

void audio_set_attenuation(int on, int effects_db, int voice_db, int music_db) {
    g_att[0] = db_gain(effects_db);
    g_att[1] = db_gain(voice_db);
    g_att[2] = db_gain(music_db);
    g_att_on = on;
    g_ducked = -1;
    if (on) duck_start(); else duck_stop();
}

static void duck_update(void) {
    const int d = g_att_on && duck_others_heard_within(HOLD_MS);
    if (d == g_ducked) return;
    g_ducked = d;
    psp_sas_set_duck(PSP_SAS_EFFECT, d ? g_att[0] : 1.0f);
    psp_sas_set_duck(PSP_SAS_VOICE, d ? g_att[1] : 1.0f);
    atrac_at3_set_duck(d ? g_att[2] : 1.0f);
}

static void apply_gain(const int16_t *in, int16_t *out, uint32_t frames) {
    const float target = g_master;
    const float down = 1.0f / (0.15f * AUDIO_RATE), up = 1.0f / (0.5f * AUDIO_RATE);
    float g = g_gain;
    for (uint32_t i = 0; i < frames; i++) {
        if (g > target) { g -= down; if (g < target) g = target; }
        else if (g < target) { g += up; if (g > target) g = target; }
        for (int c = 0; c < 2; c++) {
            const float v = (float)in[i * 2 + c] * g;
            out[i * 2 + c] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : (int)v);
        }
    }
    g_gain = g;
}

#if defined(_WIN32) || defined(__linux__)   /* SDL3 at run time: sdl_dyn.h */
#include "sdl_dyn.h"

typedef struct SDL_AudioStream SDL_AudioStream;
typedef struct { int format; int channels; int freq; } SDL_AudioSpec;
#define SDL_INIT_AUDIO                    0x00000010u
#define SDL_AUDIO_S16LE                   0x8010
#define SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK 0xFFFFFFFFu

static struct {
    bool             (*InitSubSystem)(uint32_t);
    void             (*QuitSubSystem)(uint32_t);
    const char      *(*GetError)(void);
    SDL_AudioStream *(*OpenAudioDeviceStream)(uint32_t, const SDL_AudioSpec *, void *, void *);
    bool             (*ResumeAudioStreamDevice)(SDL_AudioStream *);
    bool             (*PutAudioStreamData)(SDL_AudioStream *, const void *, int);
    int              (*GetAudioStreamQueued)(SDL_AudioStream *);
    bool             (*ClearAudioStream)(SDL_AudioStream *);
    void             (*DestroyAudioStream)(SDL_AudioStream *);
} A;

static HMODULE          g_dll;
static int              g_sdl;
static SDL_AudioStream *g_stream[AUDIO_CHANNELS];
static unsigned long    g_clears;   /* queues cleared for running over AUDIO_MAX_QUEUE */
static unsigned long    g_clears_said;
static uint64_t         g_put_frames;   /* frames handed to SDL, all channels: a clock for the line below */

static int sdl_load(void) {
    g_dll = sdl_dyn_open();   /* sdl_dyn.h */
    if (!g_dll) return -1;
#define GET(field, name) do { *(FARPROC *)&A.field = GetProcAddress(g_dll, name); \
        if (!A.field) { fprintf(stderr, "audio: SDL3.dll lacks %s\n", name); return -1; } } while (0)
    GET(InitSubSystem, "SDL_InitSubSystem");
    GET(QuitSubSystem, "SDL_QuitSubSystem");
    GET(GetError, "SDL_GetError");
    GET(OpenAudioDeviceStream, "SDL_OpenAudioDeviceStream");
    GET(ResumeAudioStreamDevice, "SDL_ResumeAudioStreamDevice");
    GET(PutAudioStreamData, "SDL_PutAudioStreamData");
    GET(GetAudioStreamQueued, "SDL_GetAudioStreamQueued");
    GET(ClearAudioStream, "SDL_ClearAudioStream");
    GET(DestroyAudioStream, "SDL_DestroyAudioStream");
#undef GET
    return 0;
}

static void sdl_put(int ch, const int16_t *pcm, uint32_t frames) {
    if (!g_sdl || ch < 0 || ch >= AUDIO_CHANNELS) return;
    if (!g_stream[ch]) {
        const SDL_AudioSpec spec = { SDL_AUDIO_S16LE, 2, AUDIO_RATE };
        g_stream[ch] = A.OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (!g_stream[ch]) {
            fprintf(stderr, "audio: cannot open a stream for channel %d: %s\n", ch, A.GetError());
            g_sdl = 0;
            return;
        }
        A.ResumeAudioStreamDevice(g_stream[ch]);
    }
    g_put_frames += frames;
    if (g_put_frames >= 10ull * AUDIO_RATE) {   /* every 10 s of sound handed over: how many were cleared, if any */
        if (g_clears != g_clears_said) fprintf(stderr, "audio: %lu queue(s) cleared in the last 10 s of sound\n", g_clears - g_clears_said);
        g_clears_said = g_clears;
        g_put_frames = 0;
    }
    const int queued = A.GetAudioStreamQueued(g_stream[ch]);
    if (queued > AUDIO_MAX_QUEUE) {   /* the device took less than it was given: start again from now */
        A.ClearAudioStream(g_stream[ch]);
        if (++g_clears <= 5)
            fprintf(stderr, "audio: channel %d had %d ms queued: cleared (more are counted at exit)\n", ch, queued / 4 * 1000 / AUDIO_RATE);
    }
    if (g_gain == 1.0f && g_master == 1.0f) {
        A.PutAudioStreamData(g_stream[ch], pcm, (int)(frames * 4));
        return;
    }
    int16_t tmp[2048 * 2];
    for (uint32_t done = 0; done < frames; ) {
        const uint32_t n = frames - done < 2048 ? frames - done : 2048;
        apply_gain(pcm + done * 2, tmp, n);
        A.PutAudioStreamData(g_stream[ch], tmp, (int)(n * 4));
        done += n;
    }
}
static SDL_AudioStream *g_pstream;
int audio_plugin_queued(void) { return g_sdl && g_pstream ? A.GetAudioStreamQueued(g_pstream) / 4 : 0; }
void audio_plugin_put(const int16_t *pcm, uint32_t frames) {
    if (!g_sdl || !frames) return;
    if (!g_pstream) {
        const SDL_AudioSpec spec = { SDL_AUDIO_S16LE, 2, AUDIO_RATE };
        g_pstream = A.OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL);
        if (!g_pstream) return;
        A.ResumeAudioStreamDevice(g_pstream);
    }
    if (g_master == 1.0f) { A.PutAudioStreamData(g_pstream, pcm, (int)(frames * 4)); return; }
    int16_t tmp[2048 * 2];
    for (uint32_t done = 0; done < frames; ) {
        const uint32_t n = frames - done < 2048 ? frames - done : 2048;
        for (uint32_t i = 0; i < n * 2; i++) tmp[i] = (int16_t)((float)pcm[done * 2 + i] * g_master);
        A.PutAudioStreamData(g_pstream, tmp, (int)(n * 4));
        done += n;
    }
}
#else
static void sdl_put(int ch, const int16_t *pcm, uint32_t frames) { (void)ch; (void)pcm; (void)frames; }
int audio_plugin_queued(void) { return 0; }
void audio_plugin_put(const int16_t *pcm, uint32_t frames) { (void)pcm; (void)frames; }
#endif

static void wav_header(FILE *f, uint32_t data_bytes) {
    uint8_t h[44];
    const uint32_t rate = AUDIO_RATE, byte_rate = AUDIO_RATE * 4;
    memcpy(h, "RIFF", 4);
    uint32_t v = 36 + data_bytes; memcpy(h + 4, &v, 4);
    memcpy(h + 8, "WAVEfmt ", 8);
    v = 16; memcpy(h + 16, &v, 4);
    uint16_t s = 1; memcpy(h + 20, &s, 2);
    s = 2; memcpy(h + 22, &s, 2);
    memcpy(h + 24, &rate, 4);
    memcpy(h + 28, &byte_rate, 4);
    s = 4; memcpy(h + 32, &s, 2);
    s = 16; memcpy(h + 34, &s, 2);
    memcpy(h + 36, "data", 4);
    memcpy(h + 40, &data_bytes, 4);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, sizeof h, f);
    fseek(f, 0, SEEK_END);
}

static void (*g_tap)(int ch, const int16_t *pcm, uint32_t frames);
void audio_set_tap(void (*fn)(int ch, const int16_t *pcm, uint32_t frames)) { g_tap = fn; }

static void sink(int ch, const int16_t *pcm, uint32_t frames) {
    duck_update();
    if (g_tap) g_tap(ch, pcm, frames);
    sdl_put(ch, pcm, frames);
    if (g_wav) {

        fwrite(pcm, 4, frames, g_wav);
        g_wav_bytes += frames * 4;
    }
}

int audio_init(int want_device) {
    const char *dump = getenv("PSP2I_AUDIO_DUMP");
    if (dump && dump[0]) {
        g_wav = fopen(dump, "wb");
        if (g_wav) { wav_header(g_wav, 0); fprintf(stderr, "audio: recording output to %s\n", dump); }
    }
#if defined(_WIN32) || defined(__linux__)
    if (want_device) {
        if (sdl_load() != 0) fprintf(stderr, "audio: SDL3.dll not available; no sound\n");
        else if (!A.InitSubSystem(SDL_INIT_AUDIO)) fprintf(stderr, "audio: SDL audio init failed: %s; no sound\n", A.GetError());
        else { g_sdl = 1; fprintf(stderr, "audio: playing through SDL3 (44.1 kHz stereo)\n"); }
    }
#else
    (void)want_device;
#endif
    if (g_wav || want_device) psp_audio_set_sink(sink);
    return 0;
}

void audio_shutdown(void) {
#if defined(_WIN32) || defined(__linux__)
    if (g_clears) fprintf(stderr, "audio: %lu queue(s) cleared for running over %d ms\n", g_clears, AUDIO_MAX_QUEUE / 4 * 1000 / AUDIO_RATE);
    for (int i = 0; i < AUDIO_CHANNELS; i++)
        if (g_stream[i]) { A.DestroyAudioStream(g_stream[i]); g_stream[i] = NULL; }
    if (g_sdl) { A.QuitSubSystem(SDL_INIT_AUDIO); g_sdl = 0; }
#endif
    if (g_wav) {
        wav_header(g_wav, g_wav_bytes);
        fclose(g_wav);
        g_wav = NULL;
        fprintf(stderr, "audio: recorded %.1f s\n", g_wav_bytes / 4.0 / AUDIO_RATE);
    }
}
