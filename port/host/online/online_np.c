/* NP: sign-in, the ticket, the online id. Traced from the game (TPspNp, TPspNpLoader):
 * - sceNpAuthCreateStartRequest(param): the ticket callback at param+28, its argument at +32;
 *   the callback is (request id, ticket size or an error, argument), then the game calls
 *   sceNpAuthGetTicket(request id, buffer, size).
 * - The sign-in update (sceNpService): InitStart(param), GetStatus() = 2 when done (the result at
 *   param+4), ShutdownStart().
 * - The PSN dialog (sceUtilityPsn*): the utility dialogs' states; the result at param+28.
 * Requests are freed at sceNpAuthTerm and sceNpAuthInit: the game never destroys its ticket
 * requests, and a later login hung when they piled up.
 * MIT License (see LICENSE at the repository root). */
#include "online_hle.h"
#include "oc_client.h"

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>

#include <stdio.h>
#include <string.h>

#define NP_ERROR 0x80550001u /* not signed in */

static void ok(void) { psp_ret(0); }

/* ---- Identity ---------------------------------------------------------------------------- */

static void write_online_id(uint32_t at) {
    oc_identity id;
    if (oc_identity_get(&id) != 0) snprintf(id.online_id, sizeof id.online_id, "Player");
    for (int i = 0; i < 20; i++) psp_write8(at + (uint32_t)i, 0);
    for (int i = 0; i < 16 && id.online_id[i]; i++) psp_write8(at + (uint32_t)i, (uint8_t)id.online_id[i]);
}

/* SceNpId: the online id (16 bytes, a terminator, 3 more), 8 option bytes, 8 reserved: 36. */
static void np_get_npid(void) {
    const uint32_t out = psp_arg(0);
    if (!out) { psp_ret(NP_ERROR); return; }
    for (int i = 0; i < 36; i++) psp_write8(out + (uint32_t)i, 0);
    write_online_id(out);
    psp_ret(0);
}

static void np_chat_restriction(void) {
    if (psp_arg(0)) psp_write32(psp_arg(0), 0);
    psp_ret(0);
}

static void np_content_rating(void) {
    if (psp_arg(0)) psp_write32(psp_arg(0), 0);   /* not restricted */
    if (psp_arg(1)) psp_write32(psp_arg(1), 20);  /* age */
    psp_ret(0);
}

/* ---- Tickets ----------------------------------------------------------------------------- */

#define MAX_TICKETS 8
#define TICKET_LEN 64
static struct { int used, delivered; uint32_t cb, arg; } g_tk[MAX_TICKETS];

static void tickets_free(const char *why) {
    int n = 0;
    for (int i = 0; i < MAX_TICKETS; i++) n += g_tk[i].used;
    if (n) online_log("np: %d ticket request(s) freed (%s)", n, why);
    memset(g_tk, 0, sizeof g_tk);
}

static void auth_init(void) { tickets_free("sceNpAuthInit"); psp_ret(0); }
static void auth_term(void) { tickets_free("sceNpAuthTerm"); psp_ret(0); }

static void auth_create_start(void) {
    const uint32_t param = psp_arg(0);
    if (!param) { psp_ret(NP_ERROR); return; }
    for (int i = 0; i < MAX_TICKETS; i++)
        if (!g_tk[i].used) {
            g_tk[i].used = 1;
            g_tk[i].delivered = 0;
            g_tk[i].cb = psp_read32(param + 28);
            g_tk[i].arg = psp_read32(param + 32);
            online_log("np: ticket request %d (callback 0x%08X)", i + 1, g_tk[i].cb);
            psp_ret((uint32_t)i + 1);
            return;
        }
    online_log("np: no free ticket request");
    psp_ret(0x80550302u);
}

static void ticket_bytes(uint8_t t[TICKET_LEN]) {
    oc_identity id;
    memset(t, 0, TICKET_LEN);
    memcpy(t, "PSP2i ticket", 12);
    if (oc_identity_get(&id) == 0) {
        memcpy(t + 16, &id.user, 4);
        memcpy(t + 20, &id.login_key, 4);
        memcpy(t + 24, id.online_id, 16);
    }
}

static void auth_get_ticket(void) {
    const uint32_t id = psp_arg(0), out = psp_arg(1), size = psp_arg(2);
    if (id < 1 || id > MAX_TICKETS || !g_tk[id - 1].used) { psp_ret(0x80550303u); return; }
    uint8_t t[TICKET_LEN];
    ticket_bytes(t);
    const uint32_t n = size < TICKET_LEN ? size : TICKET_LEN;
    if (out) psp_mem_write_block(out, t, n);
    psp_ret(n);
}

static void auth_abort(void) { psp_ret(0); }

static void auth_destroy(void) {
    const uint32_t id = psp_arg(0);
    if (id >= 1 && id <= MAX_TICKETS) memset(&g_tk[id - 1], 0, sizeof g_tk[0]);
    psp_ret(0);
}

/* ---- The sign-in update (sceNpService) and the PSN dialog (sceUtility) ------------------- */

static uint32_t g_su_param;
static int g_su_state;

static void signin_init_start(void) {
    g_su_param = psp_arg(0);
    g_su_state = 1;
    psp_ret(0);
}

static void signin_get_status(void) {
    if (g_su_state == 1) {
        const int st = oc_state(NULL, 0, NULL);
        if (st == OC_READY || st == OC_FAILED) {
            if (g_su_param) psp_write32(g_su_param + 4, st == OC_READY ? 0 : NP_ERROR);
            g_su_state = 2;
        }
    }
    psp_ret(g_su_state == 2 ? 2u : 1u);
}

static void signin_shutdown(void) { g_su_state = 0; psp_ret(0); }

enum { D_NONE = 0, D_INIT, D_VISIBLE, D_QUIT, D_FINISHED };
static uint32_t g_psn_param;
static int g_psn_state;

static void psn_init_start(void) {
    if (g_psn_state != D_NONE) { psp_ret(0x80110001u); return; }
    g_psn_param = psp_arg(0);
    g_psn_state = D_INIT;
    online_log("np: the sign-in dialog starts");
    psp_ret(0);
}

static void psn_update(void) {
    if (g_psn_state == D_VISIBLE) {
        char why[256];
        const int st = oc_state(why, sizeof why, NULL);
        if (st == OC_READY || st == OC_FAILED) {
            if (g_psn_param) psp_write32(g_psn_param + 28, st == OC_READY ? 0 : NP_ERROR);
            g_psn_state = D_QUIT;
            online_log("np: signed in%s%s", st == OC_READY ? "" : ": failed, ", st == OC_READY ? "" : why);
        }
    }
    psp_ret(0);
}

static void psn_get_status(void) {
    const int s = g_psn_state;
    if (s == D_INIT) g_psn_state = D_VISIBLE;
    else if (s == D_FINISHED) g_psn_state = D_NONE;
    psp_ret((uint32_t)s);
}

static void psn_shutdown(void) {
    if (g_psn_state == D_QUIT || g_psn_state == D_VISIBLE) g_psn_state = D_FINISHED;
    psp_ret(0);
}

/* ---- The vblank: ticket callbacks -------------------------------------------------------- */

void online_np_vblank(void) {
    for (int i = 0; i < MAX_TICKETS; i++) {
        if (!g_tk[i].used || g_tk[i].delivered || !g_tk[i].cb) continue;
        const int st = oc_state(NULL, 0, NULL);
        if (st != OC_READY && st != OC_FAILED) continue;
        g_tk[i].delivered = 1;
        const uint32_t args[3] = { (uint32_t)i + 1, st == OC_READY ? TICKET_LEN : NP_ERROR, g_tk[i].arg };
        online_log("np: ticket %d %s", i + 1, st == OC_READY ? "received" : "refused (no server)");
        online_call(g_tk[i].cb, args, 3);
    }
}

/* sceRtcGetCurrentNetworkTick is the base's clock, also while connected. (Until 2026-12-17 it
 * failed on purpose while connected: with the clock, a lobby room owner never answered a
 * member's "Chara Info Req". The cause was our room member ids, which started at 1: the owner
 * answers only within 60 s x (its own member id / 16) of a request [traced: 0x08A68454,
 * 0x08A68548]. The server now numbers members from 16 (0x10): server/src/internal.h
 * P2S_FIRST_MEMBER.) */

void online_np_register(void) {
    memset(g_tk, 0, sizeof g_tk);
    g_su_state = 0;
    g_psn_state = D_NONE;
    psp_hle_register(0x857B47D3, "sceNp", "sceNpInit", ok);
    psp_hle_register(0x37E1E274, "sceNp", "sceNpTerm", ok);
    psp_hle_register(0x633B5F71, "sceNp", "sceNpGetNpId", np_get_npid);
    psp_hle_register(0x1D60AE4B, "sceNp", "sceNpGetChatRestrictionFlag", np_chat_restriction);
    psp_hle_register(0xBB069A87, "sceNp", "sceNpGetContentRatingFlag", np_content_rating);
    psp_hle_register(0x0F8F5821, "sceNpService", "sceNpServiceInit", ok);
    psp_hle_register(0x00ACFAC3, "sceNpService", "sceNpServiceTerm", ok);
    psp_hle_register(0x1DA3E950, "sceNpService", "sceNpManagerSigninUpdateInitStart", signin_init_start);
    psp_hle_register(0x168B8DE5, "sceNpService", "sceNpManagerSigninUpdateGetStatus", signin_get_status);
    psp_hle_register(0x78802D5F, "sceNpService", "sceNpManagerSigninUpdateShutdownStart", signin_shutdown);
    psp_hle_register(0x0E9956E3, "sceNpCommerce2", "sceNpCommerce2Init", ok);
    psp_hle_register(0xA5A34EA4, "sceNpCommerce2", "sceNpCommerce2Term", ok);
    psp_hle_register(0xA1DE86F8, "sceNpAuth", "sceNpAuthInit", auth_init);
    psp_hle_register(0x4EC1F667, "sceNpAuth", "sceNpAuthTerm", auth_term);
    psp_hle_register(0xCD86A656, "sceNpAuth", "sceNpAuthCreateStartRequest", auth_create_start);
    psp_hle_register(0x3F1C1F70, "sceNpAuth", "sceNpAuthGetTicket", auth_get_ticket);
    psp_hle_register(0xD99455DD, "sceNpAuth", "sceNpAuthAbortRequest", auth_abort);
    psp_hle_register(0x72BB0467, "sceNpAuth", "sceNpAuthDestroyRequest", auth_destroy);
    psp_hle_register(0xA7BB7C67, "sceUtility", "sceUtilityPsnInitStart", psn_init_start);
    psp_hle_register(0x0940A1B9, "sceUtility", "sceUtilityPsnUpdate", psn_update);
    psp_hle_register(0x094198B8, "sceUtility", "sceUtilityPsnGetStatus", psn_get_status);
    psp_hle_register(0xC130D441, "sceUtility", "sceUtilityPsnShutdownStart", psn_shutdown);
}
