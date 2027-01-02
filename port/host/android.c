/* See android.h. The Java half is port/android/java (Native.java). MIT License (see LICENSE at the repository root). */
#ifdef __ANDROID__
#include "android.h"
#undef main

#include "achievements.h"
#include "discs.h"
#include "sdl_dyn.h"
#include "update.h"
#include <psprecomp/hle.h>
#include <rl_retroachievements.h>

#include <dlfcn.h>
#include <jni.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CODE_LO   0x08804040u                       /* as prod.c */
#define CODE_HI   0x08DFC170u
#ifndef PSP2I_STAND_IN
#define CODE_HASH 0xE94D5451B49E4AB4ull
#else
#define CODE_HASH 0xC6EEE9BE43E76AE5ull              /* tools/test_android.py's disc: nothing but zeros */
#endif
#define NATIVE    "io/github/swiftdissonance/plus1/Native"

static char g_dir[600] = ".", g_game[700], g_disc[700];
static JavaVM *g_vm;
static jclass g_native;
static jmethodID g_m_http, g_m_install, g_m_restart;

/* ---- what Java calls ---- */

static jint JNICALL http_data(JNIEnv *env, jclass c, jlong ctx, jbyteArray data, jint n);

/* NULL: this is the game's English disc; else what is wrong with the file. */
static jstring JNICALL check_disc(JNIEnv *env, jclass c, jstring jpath) {
    (void)c;
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    char id[16] = "", why[300] = "", out[400] = "";
    if (!path) return NULL;
    if (disc_id(path, id, sizeof id) != 0) snprintf(out, sizeof out, "This is not a PSP disc image.");
    else if (strcmp(id, DISC_ID_PSP2I)) snprintf(out, sizeof out, "This is another game (%s), not Phantasy Star Portable 2 Infinity.", id);
    else if (disc_check_eboot(path, CODE_LO, CODE_HI, CODE_HASH, why, sizeof why) != 0)
        snprintf(out, sizeof out, "This disc image %s. Use the English one from the game's folder on your PC.", why);
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    return out[0] ? (*env)->NewStringUTF(env, out) : NULL;
}

static jboolean JNICALL take_eboot(JNIEnv *env, jclass c, jstring jdisc, jstring jto) {
    (void)c;
    const char *disc = (*env)->GetStringUTFChars(env, jdisc, NULL), *to = (*env)->GetStringUTFChars(env, jto, NULL);
    FILE *f = disc ? fopen(disc, "rb") : NULL, *o = NULL;
    int64_t off;
    uint32_t left = 0;
    int ok = 0;
    static char b[1 << 16];
    if (f && to && disc_find(f, "PSP_GAME/SYSDIR/EBOOT.BIN", &off, &left) == 0 && fseeko(f, (off_t)off, SEEK_SET) == 0 && (o = fopen(to, "wb")) != NULL) {
        ok = left > 0;
        while (ok && left) {
            const size_t n = left < sizeof b ? left : sizeof b;
            ok = fread(b, 1, n, f) == n && fwrite(b, 1, n, o) == n;
            left -= (uint32_t)n;
        }
    }
    if (o && fclose(o) != 0) ok = 0;
    if (f) fclose(f);
    if (disc) (*env)->ReleaseStringUTFChars(env, jdisc, disc);
    if (to) (*env)->ReleaseStringUTFChars(env, jto, to);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    JNIEnv *env;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = (*env)->FindClass(env, NATIVE);
    if (!c) return JNI_ERR;
    static const JNINativeMethod M[] = {
        { "httpData", "(J[BI)I", (void *)http_data },
        { "checkDisc", "(Ljava/lang/String;)Ljava/lang/String;", (void *)check_disc },
        { "takeEboot", "(Ljava/lang/String;Ljava/lang/String;)Z", (void *)take_eboot },
    };
    if ((*env)->RegisterNatives(env, c, M, sizeof M / sizeof M[0]) != 0) return JNI_ERR;
    g_m_http = (*env)->GetStaticMethodID(env, c, "http", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;J)I");
    g_m_install = (*env)->GetStaticMethodID(env, c, "install", "(Ljava/lang/String;)Z");
    g_m_restart = (*env)->GetStaticMethodID(env, c, "restart", "()V");
    if (!g_m_http || !g_m_install || !g_m_restart) return JNI_ERR;
    g_native = (jclass)(*env)->NewGlobalRef(env, c);
    g_vm = vm;
    return JNI_VERSION_1_6;
}

/* This thread's way into Java; *attached: give it back with leave(). */
static JNIEnv *enter(int *attached) {
    JNIEnv *env = NULL;
    *attached = 0;
    if (!g_vm) return NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **)&env, JNI_VERSION_1_6) == JNI_OK) return env;
    if ((*g_vm)->AttachCurrentThread(g_vm, &env, NULL) != JNI_OK) return NULL;
    *attached = 1;
    return env;
}
static void leave(JNIEnv *env, int attached) {
    if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionDescribe(env); (*env)->ExceptionClear(env); }
    if (attached) (*g_vm)->DetachCurrentThread(g_vm);
}

/* ---- files ---- */

void android_start(int argc, char **argv) {
    snprintf(g_dir, sizeof g_dir, "%s", argc > 1 ? argv[1] : ".");
    snprintf(g_game, sizeof g_game, "%s/game.plus1", argc > 2 ? argv[2] : ".");
    snprintf(g_disc, sizeof g_disc, "%s/disc.iso", argc > 2 ? argv[2] : ".");
    if (argc > 3 && !strcmp(argv[3], "full")) update_setup_name = "InfinityPlus1-Android-Full.apk";     /* it stays the app that builds */
}
const char *android_dir(void) { return g_dir; }

/* The game's code. Its library names this one as what it needs, so its calls end up here. */
static void (*g_register)(void);
void psp_recomp_register(void) { if (g_register) g_register(); }

const char *android_disc(const char **why) {
    static char text[700];
    *why = NULL;
    void *lib = dlopen(g_game, RTLD_NOW | RTLD_LOCAL);
    if (lib) *(void **)&g_register = dlsym(lib, "psp_recomp_register");
    if (!g_register) {
        const char *e = dlerror();
        fprintf(stderr, "android: %s: %s\n", g_game, e ? e : "no game code in it");
        *why = "The game file cannot be used. Make a new one with the setup on your PC and choose it again.";
    } else if (disc_check_eboot(g_disc, CODE_LO, CODE_HI, CODE_HASH, text, sizeof text - 100) != 0) {
        fprintf(stderr, "android: the disc %s\n", text);
        *why = "The disc image cannot be used. Choose it again.";
    }
    return g_disc;
}

void android_say(const char *text) {
    HMODULE sdl = sdl_dyn_open();
    bool (*box)(uint32_t, const char *, const char *, void *) = NULL;
    if (sdl) *(FARPROC *)&box = GetProcAddress(sdl, "SDL_ShowSimpleMessageBox");
    if (box) box(0x10u /* SDL_MESSAGEBOX_ERROR */, "\xE2\x88\x9E+1", text, NULL);
}

/* ---- the internet ---- */

typedef struct { android_sink sink; void *ud; } body_to;
static jint JNICALL http_data(JNIEnv *env, jclass c, jlong ctx, jbyteArray data, jint n) {
    (void)c;
    const body_to *b = (const body_to *)(intptr_t)ctx;
    jbyte *p = (*env)->GetByteArrayElements(env, data, NULL);
    if (!p) return 0;
    const int go = b->sink(b->ud, p, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, data, p, JNI_ABORT);
    return go;
}

int android_http(const char *url, const char *post, const char *content_type, const char *user_agent, android_sink sink, void *ud) {
    int attached;
    JNIEnv *env = enter(&attached);
    if (!env) return -1;
    const body_to b = { sink, ud };
    int status = -1;
    if ((*env)->PushLocalFrame(env, 16) == 0) {
        jstring u = (*env)->NewStringUTF(env, url), p = post ? (*env)->NewStringUTF(env, post) : NULL,
                t = content_type ? (*env)->NewStringUTF(env, content_type) : NULL, a = (*env)->NewStringUTF(env, user_agent ? user_agent : "");
        status = (*env)->CallStaticIntMethod(env, g_native, g_m_http, u, p, t, a, (jlong)(intptr_t)&b);
        if ((*env)->ExceptionCheck(env)) { (*env)->ExceptionClear(env); status = -1; }
        (*env)->PopLocalFrame(env, NULL);
    }
    leave(env, attached);
    return status;
}

/* The achievements' requests, each on a thread of its own, as their SDK's own are (rl_ra_http.c). */
#define MAX_BODY (8u * 1024u * 1024u)
typedef struct { char *url, *post, *type, *ua; rl_ra_http_done_fn done; void *token; char *p; size_t n; int bad; } request;
static int request_sink(void *ud, const void *p, size_t n) {
    request *r = (request *)ud;
    char *q = n > MAX_BODY - r->n ? NULL : (char *)realloc(r->p, r->n + n + 1);
    if (!q) { r->bad = 1; return 0; }
    memcpy(q + r->n, p, n);
    r->p = q; r->n += n;
    q[r->n] = 0;
    return 1;
}
static void request_free(request *r) { free(r->url); free(r->post); free(r->type); free(r->ua); free(r->p); free(r); }
static void *request_thread(void *p) {
    request *r = (request *)p;
    int status = android_http(r->url, r->post, r->type, r->ua, request_sink, r);
    if (r->bad) status = -1;
    r->done(r->token, status, r->p, status > 0 ? r->n : 0);
    request_free(r);
    return NULL;
}
static void fetch(const char *url, const char *post, const char *type, const char *ua, rl_ra_http_done_fn done, void *token, void *ud) {
    (void)ud;
    request *r = (request *)calloc(1, sizeof *r);
    pthread_t t;
    if (r) {
        r->url = strdup(url); r->post = post ? strdup(post) : NULL; r->type = type ? strdup(type) : NULL; r->ua = ua ? strdup(ua) : NULL;
        r->done = done; r->token = token;
        if (r->url && pthread_create(&t, NULL, request_thread, r) == 0) { pthread_detach(t); return; }
        request_free(r);
    }
    done(token, -1, NULL, 0);
}
void android_requests_init(void) {
    rl_ra_set_http(fetch, NULL);
    ach_fetch_with(fetch);
}

/* ---- the app ---- */

typedef struct { const char *apk; int ok; } install_call;
static void call_install(void *p) {
    install_call *c = (install_call *)p;
    const char *apk = c->apk;
    int attached, ok = 0;
    JNIEnv *env = enter(&attached);
    if (!env) return;
    jstring s = (*env)->NewStringUTF(env, apk);
    if (s) { ok = (*env)->CallStaticBooleanMethod(env, g_native, g_m_install, s); if (!(*env)->ExceptionCheck(env)) (*env)->DeleteLocalRef(env, s); else ok = 0; }
    leave(env, attached);
    c->ok = ok;
}
int android_install(const char *apk) {
    install_call c = { apk, 0 };
    psp_sched_on_host_stack(call_install, &c);     /* from the menu: a stack Java takes */
    return c.ok;
}
void android_restart(void) {
    int attached;
    JNIEnv *env = enter(&attached);
    if (!env) return;
    (*env)->CallStaticVoidMethod(env, g_native, g_m_restart);
    leave(env, attached);
}
#else
typedef int android_is_elsewhere;
#endif
