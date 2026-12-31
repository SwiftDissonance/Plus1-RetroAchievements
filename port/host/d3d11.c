/* Internal resolution (d3d11_set_render_scale, 1 to 8). At a scale s above 1
 * every target and depth buffer is s times wider and taller; draws keep their PSP
 * pixel coordinates (the vertex shaders map them by the target's PSP size) and
 * only the viewport and scissor grow. Everything that talks to VRAM still works
 * in PSP pixels: a readback first averages each s x s block into the target's
 * PSP-sized twin and reads that; an upload seeds the twin and stretches it up;
 * transfers between targets map PSP pixels with their s x s sub-pixels. The
 * displayed target goes to the window at full size without leaving the GPU
 * (d3d11_hd_frame, present.c): this backend draws on the window's device
 * (present_device). */

#ifdef _WIN32

#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi1_4.h>
#include <psapi.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <psprecomp/hle.h>
#include <psprecomp/mem.h>
#include <psprecomp/render.h>

#include "texture_pack.h"   /* texture packs (texture_pack.c) */
#include "prompts.h"        /* Circle / Cross prompts (prompts.c) */
#include "texscale.h"       /* TEXTURE SCALING (texscale.c) */
#include "snapshot.h"       /* the snapshot key (STATUS 6aa) */

#define VRAM_SIZE 0x200000u
#define MAX_RT    32
#define MAX_DEPTH 8
#define MAX_TEX   512
#define VB_BYTES  (16u << 20)

static ID3D11Device        *g_dev;
static ID3D11DeviceContext *g_ctx;
static int g_shared;                 /* g_dev is the window's (present.c): full-size frames go to it */
int present_device(void **dev, void **ctx);   /* present.c */
static ID3D11VertexShader  *g_vs;
static ID3D11PixelShader   *g_ps;
static ID3D11InputLayout   *g_layout;
static ID3D11Buffer        *g_vb, *g_vcb, *g_pcb;
static ID3D11VertexShader  *g_xvs;
static ID3D11PixelShader   *g_xps;
static ID3D11Buffer        *g_xcb;
static ID3D11RasterizerState *g_rs;
static ID3D11RasterizerState *g_rs_cull_pos, *g_rs_cull_neg;
static ID3D11RasterizerState *g_rs_tie[3][2];   /* the three above for draws that write no depth: nearer, farther (depth_tie) */
static ID3D11VertexShader *g_tlvs;
static ID3D11Buffer *g_tlvb, *g_tlib, *g_tlcb;
static ID3D11ShaderResourceView *g_tlsrv;
static UINT g_tlvb_pos, g_tlib_pos;
static int g_tlvb_dyn;            /* g_tlvb is dynamic: appended with Map NO_OVERWRITE (D3D11.1) */
static int g_tlvb_fresh = 1;      /* not mapped yet: the first map discards */
static uint64_t n_tl_draws;
#define TLVB_BYTES (16u << 20)
#define TLIB_BYTES (8u << 20)
static uint32_t g_vb_pos;

typedef struct {
    int used;
    uint32_t off, stride, w, h;
    int fmt;
    ID3D11Texture2D *tex;
    ID3D11RenderTargetView *rtv;
    ID3D11ShaderResourceView *srv;
    ID3D11Texture2D *staging;
    ID3D11Texture2D *twin;               /* scale > 1: the PSP-sized twin (readback, upload) */
    ID3D11RenderTargetView *twin_rtv;
    ID3D11ShaderResourceView *twin_srv;
    int dirty;
    uint32_t dy0, dy1;
    uint64_t drow[8];
    uint32_t rows;
    uint64_t synced_hash;
    uint64_t check_frame;
    uint64_t last_use;
} rt_entry;

typedef struct {
    int used;
    uint32_t off, w, h;
    ID3D11Texture2D *tex;
    ID3D11DepthStencilView *dsv;
    uint64_t last_use;
} depth_entry;

typedef struct {
    int used;
    uint64_t key, hash, check_frame, last_use;
    uint32_t w, h;                               /* the GE texture's size */
    uint32_t gw, gh;                             /* the D3D11 texture's */
    int mips;                                    /* the texture has mipmaps */
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    int tp_id;              /* texture pack: the pack's image for this texture, -1 none */
    uint32_t sheet;                              /* prompts_fix_texture: its button prompts */
    int sticket;                                 /* a 4x upscale being made: texscale ticket + 1 */
    int changes;                                 /* pixel changes since change_frame (upscaling waits while it changes) */
    uint64_t change_frame;
    uint64_t scaled_bytes;                       /* GPU bytes of an upscaled texture in tex */
    ID3D11Texture2D *xtex;                       /* a glyph sheet upscaled 4x on the GPU (glyph_up): drawn instead of tex */
    ID3D11ShaderResourceView *xsrv;
    ID3D11RenderTargetView *xrtv;
    uint32_t xw, xh;
    int xvalid;                                  /* xtex holds tex's current pixels */
    uint64_t xbytes;
    uint64_t up_flip, up_ms, scaled_flip;        /* when its pixels were last uploaded (game frame, GetTickCount64) and its 4x copy: the snapshot key */
} tex_entry;

static rt_entry    g_rt[MAX_RT];
static depth_entry g_depth[MAX_DEPTH];
static tex_entry   g_tex[MAX_TEX];

/* Every texture decoded again at its next use (the CIRCLE/CROSS swap changed how the
 * prompt sheets decode). */
static void tp_again(int id);
void d3d11_textures_refresh(void) {   /* the game's prompt textures (prompts.h) */
    for (int i = 0; i < MAX_TEX; i++) {
        tex_entry *e = &g_tex[i];
        if (!e->used || !e->sheet) continue;
        e->hash = 0; e->check_frame = (uint64_t)-1;
        e->changes = -1;                                        /* not the game's doing: still worth upscaling */
        tp_again(e->tp_id);
    }
}
static ID3D11Texture2D *g_scratch;
static ID3D11ShaderResourceView *g_scratch_srv;
static uint32_t g_scratch_w, g_scratch_h;
static uint64_t g_use;

static uint64_t n_draws, n_tris, n_uploads, n_readbacks, n_tex_decodes, n_rt_tex, n_approx;

/* Internal resolution: targets are g_s times the PSP's pixels (1 = as the PSP). */
static int g_s = 1;
static ID3D11PixelShader *g_ps_down, *g_ps_up;    /* SCALE_SRC: s x s block average / stretch */
static ID3D11Buffer *g_scb;                        /* their constants: the scale */
static ID3D11PixelShader *g_ps_xbr;                /* XBR_SRC: one 2x pass of xBR (glyph sheets, glyph_up) */
static ID3D11Buffer      *g_gcb;                   /* its constants */
static ID3D11Texture2D   *g_xmid;                  /* the 2x step between the two passes */
static ID3D11ShaderResourceView *g_xmid_srv;
static ID3D11RenderTargetView   *g_xmid_rtv;
static uint32_t g_xmid_w, g_xmid_h;
static ID3D11Texture2D *g_hd_tex;                  /* the displayed target at full size (d3d11_hd_frame) */
static ID3D11ShaderResourceView *g_hd_srv;
static uint32_t g_hd_w, g_hd_h;

void d3d11_set_render_scale(int s) { g_s = s < 1 ? 1 : s > 8 ? 8 : s; }
int d3d11_render_scale(void) { return g_s; }

static uint8_t *vram(void) { return psp_mem.vram; }
static uint64_t frame_no(void) { return psp_display_flips(); }

static uint32_t vram_off(uint32_t addr) { return addr & 0x1FFFFFu; }

static uint64_t hash_bytes(const uint8_t *p, size_t n) {
    uint64_t h = 0xCBF29CE484222325ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x9E3779B97F4A7C15ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

static uint32_t expand16(int fmt, uint16_t p) {
    uint32_t r, g, b, a;
    switch (fmt) {
    case 0: r = p & 0x1F; g = (p >> 5) & 0x3F; b = (p >> 11) & 0x1F;
            return 0xFF000000u | (((b << 3) | (b >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((r << 3) | (r >> 2));
    case 1: r = p & 0x1F; g = (p >> 5) & 0x1F; b = (p >> 10) & 0x1F;
            return ((p & 0x8000) ? 0xFF000000u : 0) | (((b << 3) | (b >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((r << 3) | (r >> 2));
    default: r = p & 0xF; g = (p >> 4) & 0xF; b = (p >> 8) & 0xF; a = (p >> 12) & 0xF;
            return ((a * 17) << 24) | ((b * 17) << 16) | ((g * 17) << 8) | (r * 17);
    }
}

static uint16_t pack16(int fmt, uint32_t c) {
    uint32_t r = c & 0xFF, g = (c >> 8) & 0xFF, b = (c >> 16) & 0xFF, a = c >> 24;
    switch (fmt) {
    case 0:  return (uint16_t)((r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11));
    case 1:  return (uint16_t)((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15));
    default: return (uint16_t)((r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | ((a >> 4) << 12));
    }
}

static int bpp_of(int fmt) { return fmt == 3 ? 4 : 2; }
static int overlaps(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1) { return a0 < b1 && b0 < a1; }
static uint32_t rt_end(const rt_entry *t) { return t->off + t->rows * t->stride * (uint32_t)bpp_of(t->fmt); }

#define PG_SHIFT 12
#define NPG (VRAM_SIZE >> PG_SHIFT)
static uint8_t g_pg_dirty[NPG], g_pg_armed[NPG];

static void pages_set(uint8_t *map, uint32_t a0, uint32_t a1) {
    if (a1 > VRAM_SIZE) a1 = VRAM_SIZE;
    if (a0 >= a1) return;
    for (uint32_t p = a0 >> PG_SHIFT; p <= (a1 - 1) >> PG_SHIFT; p++) map[p] = 1;
}

static uint32_t row_addr(const rt_entry *t, uint32_t y) { return t->off + y * t->stride * (uint32_t)bpp_of(t->fmt); }

static int row_dirty(const rt_entry *t, uint32_t y) { return y < 512 && ((t->drow[y >> 6] >> (y & 63)) & 1); }

static void rows_bounds(rt_entry *t) {
    uint32_t lo = 512, hi = 0;
    for (uint32_t y = 0; y < 512; y++) if (row_dirty(t, y)) { if (y < lo) lo = y; hi = y + 1; }
    if (lo >= hi) { t->dirty = 0; t->dy0 = t->dy1 = 0; memset(t->drow, 0, sizeof t->drow); }
    else { t->dirty = 1; t->dy0 = lo; t->dy1 = hi; }
}

static void rows_mark(rt_entry *t, uint32_t y0, uint32_t y1) {
    if (y1 > 512) y1 = 512;
    if (y0 >= y1) return;
    for (uint32_t y = y0; y < y1; y++) t->drow[y >> 6] |= 1ull << (y & 63);
    if (!t->dirty) { t->dy0 = y0; t->dy1 = y1; }
    else { if (y0 < t->dy0) t->dy0 = y0; if (y1 > t->dy1) t->dy1 = y1; }
    t->dirty = 1;
    pages_set(g_pg_dirty, row_addr(t, y0), row_addr(t, y1));
}

static void rows_clear(rt_entry *t, uint32_t y0, uint32_t y1) {
    if (y1 > 512) y1 = 512;
    for (uint32_t y = y0; y < y1; y++) t->drow[y >> 6] &= ~(1ull << (y & 63));
    rows_bounds(t);
}

static const char *SHADER_SRC =
"cbuffer V : register(b0) { float4 vp; };\n"
"struct VI { float4 p : POSITION; float2 uv : TEXCOORD0; float4 c : COLOR0; float f : TEXCOORD1; };\n"
"struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 c : COLOR0; float f : TEXCOORD1; };\n"
"VO vsmain(VI i) {\n"
"  VO o; float w = 1.0 / i.p.w;\n"
"  float nx = i.p.x / vp.x * 2.0 - 1.0;\n"
"  float ny = 1.0 - i.p.y / vp.y * 2.0;\n"
"  float nz = saturate(i.p.z / 65535.0);\n"
"  o.p = float4(nx * w, ny * w, nz * w, w);\n"
"  o.uv = i.uv * vp.zw; o.c = i.c / 255.0; o.f = i.f; return o;\n"
"}\n"
"cbuffer P : register(b1) { float4 env; uint4 tf; uint4 at; uint4 misc; float4 fogc; };\n"
"Texture2D T : register(t0); SamplerState S : register(s0);\n"
"float4 psmain(VO i) : SV_Target {\n"
"  float4 c = i.c;\n"
"  if (misc.x != 0) return c;\n"
"  if (tf.x != 0) {\n"
"    float4 t = T.Sample(S, i.uv);\n"
"    float3 rgb; float a = c.a;\n"
"    uint f = tf.y;\n"
"    if (f == 0) { rgb = c.rgb * t.rgb; if (tf.z) a = c.a * t.a; }\n"
"    else if (f == 1) { rgb = tf.z ? lerp(c.rgb, t.rgb, t.a) : t.rgb; }\n"
"    else if (f == 2) { rgb = lerp(c.rgb, env.rgb, t.rgb); if (tf.z) a = c.a * t.a; }\n"
"    else if (f == 3) { rgb = t.rgb; if (tf.z) a = t.a; }\n"
"    else { rgb = c.rgb + t.rgb; if (tf.z) a = c.a * t.a; }\n"
"    if (tf.w) rgb *= 2.0;\n"
"    c = float4(saturate(rgb), a);\n"
"  }\n"
"  if (misc.y != 0) c.rgb = lerp(fogc.rgb, c.rgb, saturate(i.f));\n"
"  if (at.x != 0) {\n"
"    uint ai = ((uint)round(c.a * 255.0)) & at.w; uint r = at.z & at.w; bool ok;\n"
"    uint fn = at.y;\n"
"    if (fn == 0) ok = false; else if (fn == 1) ok = true;\n"
"    else if (fn == 2) ok = ai == r; else if (fn == 3) ok = ai != r;\n"
"    else if (fn == 4) ok = ai < r; else if (fn == 5) ok = ai <= r;\n"
"    else if (fn == 6) ok = ai > r; else ok = ai >= r;\n"
"    if (!ok) discard;\n"
"  }\n"
"  return c;\n"
"}\n";

static const char *TL_SRC =
"cbuffer V : register(b0) { float4 vp; };\n"
"cbuffer TL : register(b3) { float4 U[82]; int4 LI[4]; };\n"
"Buffer<uint> VB : register(t2);\n"
"struct VO { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 c : COLOR0; float f : TEXCOORD1; };\n"
"uint wd(int a) { return VB.Load(a >> 2); }\n"
"uint b8(int a) { return (wd(a) >> (uint)((a & 3) * 8)) & 0xFFu; }\n"
"uint b16(int a) { return (wd(a) >> (uint)((a & 2) * 8)) & 0xFFFFu; }\n"
"int csz(int f) { return f == 1 ? 1 : f == 2 ? 2 : f == 3 ? 4 : 0; }\n"
"float cmp(int a, int f, bool sg) {\n"
"  float v = 0.0;\n"
"  if (f == 1) { uint b = b8(a); v = (sg ? (float)(asint(b << 24) >> 24) : (float)b) * (1.0 / 128.0); }\n"
"  else if (f == 2) { uint h = b16(a); v = (sg ? (float)(asint(h << 16) >> 16) : (float)h) * (1.0 / 32768.0); }\n"
"  else if (f == 3) v = asfloat(wd(a));\n"
"  return v;\n"
"}\n"
"float3 cmp3(int a, int f, bool sg) { int s = csz(f); return float3(cmp(a, f, sg), cmp(a + s, f, sg), cmp(a + 2 * s, f, sg)); }\n"
"float3 m43(int r, float3 p) { float4 q = float4(p, 1.0); return float3(dot(U[r], q), dot(U[r + 1], q), dot(U[r + 2], q)); }\n"
"float3 m33(int r, float3 p) { return float3(dot(U[r].xyz, p), dot(U[r + 1].xyz, p), dot(U[r + 2].xyz, p)); }\n"
"float pw(float x, float y) { return x > 0.0 ? pow(abs(x), y) : (y == 0.0 ? 1.0 : 0.0); }\n"
"float4 light(float4 color, float3 pos, float3 nrm) {\n"
"  int mu = LI[3].y;\n"
"  float4 amb = (mu & 1) != 0 ? color : U[42];\n"
"  float3 dif = (mu & 2) != 0 ? color.rgb : U[43].rgb;\n"
"  float3 spc = (mu & 4) != 0 ? color.rgb : U[44].rgb;\n"
"  float3 sum = U[41].rgb + U[45].rgb * amb.rgb;\n"
"  float sa = U[45].a * amb.a;\n"
"  float3 spec = float3(0.0, 0.0, 0.0);\n"
"  float sh = U[46].x;\n"
"  [loop] for (int l = 0; l < 4; l++) {\n"
"    int bits = (LI[3].x >> (8 * l)) & 0xFF;\n"
"    if ((bits & 1) == 0) continue;\n"
"    int type = (bits >> 1) & 3, comp = (bits >> 3) & 3, b = 47 + 8 * l;\n"
"    float3 to = type == 0 ? U[b].xyz : U[b].xyz - pos;\n"
"    float dist = sqrt(dot(to, to)), d = 0.0;\n"
"    if (dist > 0.0) { to /= dist; d = dot(to, nrm); }\n"
"    if (d < 0.0) d = 0.0;\n"
"    if (comp == 2) d = pw(d, sh);\n"
"    float scale = 1.0;\n"
"    if (type != 0) {\n"
"      float3 at = U[b + 2].xyz;\n"
"      float a = at.x + at.y * dist + at.z * dist * dist;\n"
"      scale = clamp(a > 0.0 ? 1.0 / a : 1.0, 0.0, 1.0);\n"
"      if (type >= 2) {\n"
"        float len = sqrt(dot(U[b + 1].xyz, U[b + 1].xyz));\n"
"        float ang = len > 0.0 ? dot(U[b + 1].xyz, to) / len : 0.0;\n"
"        scale = ang >= U[b + 6].y ? scale * pw(ang, U[b + 6].x) : 0.0;\n"
"      }\n"
"    }\n"
"    sum += (U[b + 3].rgb * amb.rgb + U[b + 4].rgb * dif * d) * scale;\n"
"    if (comp == 1) {\n"
"      float3 h = float3(to.x, to.y, to.z + 1.0);\n"
"      float hl = sqrt(dot(h, h)), s = hl > 0.0 ? dot(h, nrm) / hl : 0.0;\n"
"      if (s > 0.0) spec += U[b + 5].rgb * spc * (pw(s, sh) * scale);\n"
"    }\n"
"  }\n"
"  sum += spec;\n"
"  return clamp(float4(sum, sa), 0.0, 1.0);\n"
"}\n"
"VO vstl(uint id : SV_VertexID) {\n"
"  int base = LI[0].y + (int)id * LI[0].x, vt = LI[0].z, nw = LI[0].w;\n"
"  int ft = vt & 3, fc = (vt >> 2) & 7, fn = (vt >> 5) & 3, fp = (vt >> 7) & 3, fw = (vt >> 9) & 3;\n"
"  int wo = LI[1].x, too = LI[1].y, co = LI[1].z, no = LI[1].w, po = LI[2].x, flags = LI[2].y;\n"
"  float3 pos, nrm = float3(0.0, 0.0, 0.0); float2 uv = float2(0.0, 0.0); float4 col;\n"
"  if (too >= 0) { uv.x = cmp(base + too, ft, false); uv.y = cmp(base + too + csz(ft), ft, false); }\n"
"  if (co >= 0) {\n"
"    if (fc == 4) { uint h = b16(base + co); uint r = h & 31u, g = (h >> 5) & 63u, bl = (h >> 11) & 31u;\n"
"      col = float4((float)((r << 3) | (r >> 2)), (float)((g << 2) | (g >> 4)), (float)((bl << 3) | (bl >> 2)), 255.0); }\n"
"    else if (fc == 5) { uint h = b16(base + co); uint r = h & 31u, g = (h >> 5) & 31u, bl = (h >> 10) & 31u;\n"
"      col = float4((float)((r << 3) | (r >> 2)), (float)((g << 3) | (g >> 2)), (float)((bl << 3) | (bl >> 2)), (h & 0x8000u) != 0u ? 255.0 : 0.0); }\n"
"    else if (fc == 6) { uint h = b16(base + co);\n"
"      col = float4((float)(h & 15u), (float)((h >> 4) & 15u), (float)((h >> 8) & 15u), (float)((h >> 12) & 15u)) * 17.0; }\n"
"    else { uint w = wd(base + co); col = float4((float)(w & 255u), (float)((w >> 8) & 255u), (float)((w >> 16) & 255u), (float)(w >> 24)); }\n"
"  } else col = U[42] * 255.0;\n"
"  if (no >= 0) nrm = cmp3(base + no, fn, true);\n"
"  pos = cmp3(base + po, fp, true);\n"
"  float3 mp = pos, mn = nrm;\n"
"  if ((flags & 2) != 0) {\n"
"    mp = float3(0.0, 0.0, 0.0); mn = float3(0.0, 0.0, 0.0);\n"
"    [loop] for (int i = 0; i < nw; i++) {\n"
"      float w = cmp(base + wo + i * csz(fw), fw, false);\n"
"      if (w == 0.0) continue;\n"
"      mp += w * m43(13 + 3 * i, pos);\n"
"      mn += w * m33(13 + 3 * i, nrm);\n"
"    }\n"
"  }\n"
"  float3 wp = m43(0, mp), wn = float3(0.0, 0.0, 1.0);\n"
"  bool lit = (flags & 1) != 0;\n"
"  int mapm = LI[2].z;\n"
"  if (lit || mapm == 2) {\n"
"    if ((flags & 4) != 0) mn = -mn;\n"
"    wn = m33(0, mn);\n"
"    float l = sqrt(dot(wn, wn));\n"
"    if (l > 0.0) wn /= l;\n"
"  }\n"
"  if (lit) col = light(col / 255.0, wp, wn) * 255.0;\n"
"  float2 t;\n"
"  if (mapm == 1) {\n"
"    int src = LI[2].w;\n"
"    float3 s3;\n"
"    if (src == 0) s3 = pos;\n"
"    else if (src == 1) s3 = float3(uv, 0.0);\n"
"    else if (src == 2) { float l = sqrt(dot(nrm, nrm)); s3 = l > 0.0 ? nrm / l : float3(0.0, 0.0, 1.0); }\n"
"    else s3 = nrm;\n"
"    float3 q3 = m43(10, s3);\n"
"    float q = q3.z != 0.0 ? q3.z : 1.0;\n"
"    t = q3.xy / q * U[39].xy * U[40].xy;\n"
"  } else if (mapm == 2) {\n"
"    t = float2(1.0 + dot(U[79].xyz, wn), 1.0 + dot(U[80].xyz, wn)) * 0.5 * U[39].xy * U[40].xy;\n"
"  } else t = (uv * U[39].xy + U[39].zw) * U[40].xy;\n"
"  float4 q = float4(m43(3, wp), 1.0);\n"
"  float4 cl = float4(dot(U[6], q), dot(U[7], q), dot(U[8], q), dot(U[9], q));\n"
"  float2 s2 = 2.0 / vp.xy;\n"
"  VO o;\n"
"  o.p = float4(cl.x * U[37].x * s2.x + cl.w * (U[38].x * s2.x - 1.0),\n"
"               -(cl.y * U[37].y * s2.y) + cl.w * (1.0 - U[38].y * s2.y),\n"
"               (cl.z * U[37].z + cl.w * U[38].z) * (1.0 / 65535.0), cl.w);\n"
"  o.uv = t * vp.zw; o.c = col / 255.0;\n"
"  o.f = saturate((U[81].x + q.z) * U[81].y);\n"
"  return o;\n"
"}\n";

static const char *XFER_SRC =
"cbuffer X : register(b2) { uint4 dst; uint4 src; uint4 rng; };\n"
"Texture2D<float4> Y : register(t1);\n"
"float4 vsx(uint id : SV_VertexID) : SV_Position {\n"
"  float2 p = float2((id << 1) & 2, id & 2);\n"
"  return float4(p * float2(2, -2) + float2(-1, 1), 0, 1);\n"
"}\n"
"uint ld(uint i, uint2 q) {\n"                 /* PSP pixel i of the source; q: the sub-pixel at a scale */
"  uint s = max(rng.z, 1u);\n"
"  uint4 b = (uint4)round(saturate(Y.Load(int3((i % src.y) * s + q.x, (i / src.y) * s + q.y, 0))) * 255.0);\n"
"  return b.x | (b.y << 8) | (b.z << 16) | (b.w << 24);\n"
"}\n"
"uint pack16(uint f, uint c) {\n"
"  uint r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = c >> 24;\n"
"  if (f == 0) return (r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11);\n"
"  if (f == 1) return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15);\n"
"  return (r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | ((a >> 4) << 12);\n"
"}\n"
"uint expand16(uint f, uint p) {\n"
"  uint r, g, b, a;\n"
"  if (f == 0) { r = p & 31; g = (p >> 5) & 63; b = (p >> 11) & 31;\n"
"    return 0xFF000000 | (((b << 3) | (b >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((r << 3) | (r >> 2)); }\n"
"  if (f == 1) { r = p & 31; g = (p >> 5) & 31; b = (p >> 10) & 31;\n"
"    return ((p & 0x8000) ? 0xFF000000 : 0) | (((b << 3) | (b >> 2)) << 16) | (((g << 3) | (g >> 2)) << 8) | ((r << 3) | (r >> 2)); }\n"
"  r = p & 15; g = (p >> 4) & 15; b = (p >> 8) & 15; a = (p >> 12) & 15;\n"
"  return ((a * 17) << 24) | ((b * 17) << 16) | ((g * 17) << 8) | (r * 17);\n"
"}\n"
"float4 bytes4(uint w) { return float4(w & 255, (w >> 8) & 255, (w >> 16) & 255, w >> 24) / 255.0; }\n"
"float4 psx(float4 pos : SV_Position) : SV_Target {\n"
"  uint s = max(rng.z, 1u), X = (uint)pos.x, Y2 = (uint)pos.y, x = X / s, y = Y2 / s;\n"
"  uint2 q = uint2(X % s, Y2 % s);\n"
"  uint A = dst.x + (y * dst.y + x) * dst.w;\n"
"  if (A < rng.x || A + dst.w > rng.y) discard;\n"
"  uint rel = A - src.x;\n"
"  if (dst.w == 4) {\n"
"    uint w = src.w == 4 ? ld(rel >> 2, q) : (pack16(src.z, ld(rel >> 1, q)) | (pack16(src.z, ld((rel >> 1) + 1, q)) << 16));\n"
"    return bytes4(w);\n"
"  }\n"
"  uint p;\n"
"  if (src.w == 4) { uint w = ld(rel >> 2, q); p = ((rel >> 1) & 1) ? (w >> 16) : (w & 0xFFFF); }\n"
"  else p = pack16(src.z, ld(rel >> 1, q));\n"
"  return bytes4(expand16(dst.z, p));\n"
"}\n";

/* Between a scaled target and its PSP-sized twin: psdown averages each s x s
 * block into one PSP pixel (readback), psup stretches PSP pixels back up
 * (upload). The full-screen triangle is vsx (XFER_SRC). */
static const char *SCALE_SRC =
"cbuffer C : register(b4) { uint4 sc; };\n"      /* sc.x: the scale */
"Texture2D<float4> Y : register(t1);\n"
"float4 psdown(float4 pos : SV_Position) : SV_Target {\n"
"  uint s = sc.x; int2 b = int2(pos.xy) * (int)s; float4 a = float4(0, 0, 0, 0);\n"
"  for (uint j = 0; j < s; j++) for (uint i = 0; i < s; i++) a += Y.Load(int3(b.x + (int)i, b.y + (int)j, 0));\n"
"  return a / (float)(s * s);\n"
"}\n"
"float4 psup(float4 pos : SV_Position) : SV_Target { return Y.Load(int3(int2(uint2(pos.xy) / sc.x), 0)); }\n";

/* xBR (texscale.c, the same rules and integer arithmetic: checked byte for
 * byte against texscale_xbr4 by our test) as a
 * pixel shader, for glyph sheets (glyph_up): one pass makes 2x; xb.xy is the
 * source size, xb.z 1 when the source is premultiplied already (else it is
 * premultiplied as read), xb.w 1 to unpremultiply the result; xr.x the edge
 * dominance x 100 (texscale_xbr_dominance), xr.y the tip weight (texscale_xbr_tip), xr.z
 * the corner weight of two levels (texscale_xbr_corner; 0 = one level). Run twice for
 * 4x. The full-screen triangle is vsx (XFER_SRC). gl_ge.c XBR_FS the same. */
static const char *XBR_SRC =
"cbuffer XB : register(b4) { int4 xb; int4 xr; };\n"
"Texture2D<float4> Y : register(t1);\n"
"static const int2 OFF[15] = { int2(0, 0), int2(-1, -1), int2(0, -1), int2(1, -1), int2(-1, 0), int2(1, 0), int2(-1, 1),\n"
"                              int2(0, 1), int2(1, 1), int2(2, 0), int2(2, 1), int2(0, 2), int2(1, 2), int2(1, -2), int2(-2, 1) };\n"
"int4 xsrc(int2 p) {\n"
"  p = clamp(p, int2(0, 0), xb.xy - 1);\n"
"  int4 c = (int4)round(saturate(Y.Load(int3(p, 0))) * 255.0);\n"
"  if (xb.z == 0) c.rgb = (int3)(((uint3)(c.rgb * c.a) + 127u) / 255u);\n"
"  return c;\n"
"}\n"
"int4 yuva(int4 c) {\n"
"  int y = (77 * c.r + 150 * c.g + 29 * c.b) >> 8;\n"
"  return int4(y, ((c.b - y) * 144) >> 8, ((c.r - y) * 183) >> 8, c.a);\n"
"}\n"
"int dd(int4 p, int4 q) { int4 d = abs(p - q); return 48 * d.x + 7 * d.y + 6 * d.z + 48 * d.w; }\n"
"int4 mix8(int4 o, int4 c, int w) { return o + (((c - o) * w) >> 8); }\n"
"float4 psxbr(float4 pos : SV_Position) : SV_Target {\n"
"  int2 o = int2(pos.xy), e = o >> 1;\n"
"  int4 c[25], t[25];\n"
"  [unroll] for (int j = 0; j < 25; j++) { c[j] = xsrc(e + int2(j % 5 - 2, j / 5 - 2)); t[j] = yuva(c[j]); }\n"
"  int4 r4[4] = { c[12], c[12], c[12], c[12] };\n"
"  [unroll] for (int r = 0; r < 4; r++) {\n"
"    int n[15];\n"
"    [unroll] for (int k = 0; k < 15; k++) {\n"
"      int2 d = OFF[k];\n"
"      [unroll] for (int q = 0; q < r; q++) d = int2(-d.y, d.x);\n"
"      n[k] = (d.y + 2) * 5 + d.x + 2;\n"
"    }\n"
"    int2 b0 = int2(1, 1), b1 = int2(0, 1), b2 = int2(1, 0);\n"
"    [unroll] for (int q2 = 0; q2 < r; q2++) { b0 = int2(1 - b0.y, b0.x); b1 = int2(1 - b1.y, b1.x); b2 = int2(1 - b2.y, b2.x); }\n"
"    int m = b0.y * 2 + b0.x, l2 = b1.y * 2 + b1.x, u2 = b2.y * 2 + b2.x;\n"
"    int E = n[0], B = n[2], C = n[3], D = n[4], F = n[5], G = n[6], H = n[7], I = n[8], F4 = n[9], I4 = n[10], H5 = n[11], I5 = n[12], C1 = n[13], G0 = n[14];\n"
"    if (!(all(c[E] == c[H]) || all(c[E] == c[F]))) {\n"
"      int de = dd(t[E], t[C]) + dd(t[E], t[G]) + dd(t[I], t[H5]) + dd(t[I], t[F4]) + 4 * dd(t[H], t[F]);\n"
"      int di = dd(t[H], t[D]) + dd(t[H], t[I5]) + dd(t[F], t[I4]) + dd(t[F], t[B]) + 4 * dd(t[E], t[I]);\n"
"      int4 T = dd(t[E], t[F]) <= dd(t[E], t[H]) ? c[F] : c[H];\n"
"      bool eFB = dd(t[F], t[B]) < 155, eHD = dd(t[H], t[D]) < 155, eEI = dd(t[E], t[I]) < 155;\n"
"      bool eFI4 = dd(t[F], t[I4]) < 155, eHI5 = dd(t[H], t[I5]) < 155, eEG = dd(t[E], t[G]) < 155, eEC = dd(t[E], t[C]) < 155;\n"
"      bool corner = (any(c[F] != c[F4]) && any(c[F] != c[I])) || (any(c[H] != c[H5]) && any(c[H] != c[I])) ||\n"
"                    any(c[H] != c[G]) || any(c[F] != c[C]) || (dd(t[B], t[C1]) < 155 && dd(t[D], t[G0]) < 155);\n"
"      bool edge = ((!eFB && !eHD) || (eEI && !eFI4 && !eHI5) || eEG || eEC) && corner;\n"
"      if (edge && de * xr.x < di * 100) {\n"
"        int ke = dd(t[F], t[G]), ki = dd(t[H], t[C]);\n"
"        bool ex2 = !all(c[E] == c[C]) && !all(c[B] == c[C]);\n"
"        bool ex3 = !all(c[E] == c[G]) && !all(c[D] == c[G]);\n"
"        bool left = 2 * ke <= ki && ex3, up = ke >= 2 * ki && ex2;\n"
"        if (left && up) { r4[m] = mix8(r4[m], T, 224); r4[l2] = mix8(r4[l2], T, 64); r4[u2] = r4[l2]; }\n"
"        else if (left)  { r4[m] = mix8(r4[m], T, 192); r4[l2] = mix8(r4[l2], T, 64); }\n"
"        else if (up)    { r4[m] = mix8(r4[m], T, 192); r4[u2] = mix8(r4[u2], T, 64); }\n"
"        else            r4[m] = mix8(r4[m], T, 128);\n"
"      } else if (xr.z != 0 && edge && de < di) {\n"
"        r4[m] = mix8(r4[m], T, xr.z);\n"
"      } else if (xr.z != 0 ? de <= di : de * xr.x <= di * 100) {\n"
"        r4[m] = mix8(r4[m], T, xr.y);\n"
"      }\n"
"    }\n"
"  }\n"
"  int4 R = r4[(o.y & 1) * 2 + (o.x & 1)];\n"
"  if (xb.w != 0) {\n"
"    if (R.a == 0) R = int4(0, 0, 0, 0);\n"
"    else R.rgb = (int3)min(((uint3)(R.rgb * 255) + ((uint)R.a >> 1)) / (uint)R.a, 255u);\n"
"  }\n"
"  return float4(R) / 255.0;\n"
"}\n";

typedef struct { uint32_t dst[4], src[4], rng[4]; } xfer_consts;

typedef struct { float vp[4]; } vs_consts;
typedef struct { float env[4]; uint32_t tf[4], at[4], misc[4]; float fogc[4]; } ps_consts;
typedef struct { float u[PSP_TL_NU * 4]; int32_t i[PSP_TL_NI * 4]; } tl_consts;

/* Per-draw constants: dynamic buffers, written (Map DISCARD) only when they
 * differ from what the buffer holds. UpdateSubresource on a buffer the GPU
 * may still read made the driver find fresh memory for every draw: in the
 * battle shop's doorway (holograms and lights, ~1,400 and more draws a frame)
 * that was most of the frame. */
static vs_consts g_vc_last;
static ps_consts g_pc_last;
static tl_consts g_tc_last;
static int g_vc_ok, g_pc_ok, g_tc_ok;           /* the last copies are what the buffers hold */
static uint64_t n_cb_writes, n_cb_skips;

static void cb_put(ID3D11Buffer *b, void *last, int *ok, const void *data, size_t n) {
    if (*ok && !memcmp(last, data, n)) { n_cb_skips++; return; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)b, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) { *ok = 0; return; }
    memcpy(m.pData, data, n);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)b, 0);
    memcpy(last, data, n);
    *ok = 1;
    n_cb_writes++;
}

static ID3DBlob *compile_src(const char *src, const char *entry, const char *target) {
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = D3DCompile(src, strlen(src), "ge", NULL, NULL, entry, target,
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "d3d11: shader %s failed: %s\n", entry,
                err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "?");
        if (err) ID3D10Blob_Release(err);
        return NULL;
    }
    if (err) ID3D10Blob_Release(err);
    return code;
}
static ID3DBlob *compile(const char *entry, const char *target) { return compile_src(SHADER_SRC, entry, target); }

static void rt_free(rt_entry *t) {
    if (t->srv) ID3D11ShaderResourceView_Release(t->srv);
    if (t->rtv) ID3D11RenderTargetView_Release(t->rtv);
    if (t->tex) ID3D11Texture2D_Release(t->tex);
    if (t->staging) ID3D11Texture2D_Release(t->staging);
    if (t->twin_srv) ID3D11ShaderResourceView_Release(t->twin_srv);
    if (t->twin_rtv) ID3D11RenderTargetView_Release(t->twin_rtv);
    if (t->twin) ID3D11Texture2D_Release(t->twin);
    memset(t, 0, sizeof *t);
}

/* One full-target pass of SCALE_SRC: `src` (slot t1) into `dst` (dw x dh pixels), rows [y0, y1). */
static void scale_pass(ID3D11RenderTargetView *dst, uint32_t dw, uint32_t dh, uint32_t y0, uint32_t y1,
                       ID3D11ShaderResourceView *src, ID3D11PixelShader *ps, ID3D11Buffer *cb) {
    if (y0 >= y1) return;
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &dst, NULL);
    D3D11_VIEWPORT vp = { 0, 0, (float)dw, (float)dh, 0, 1 };
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    D3D11_RECT sc = { 0, (LONG)y0, (LONG)dw, (LONG)y1 };
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_xvs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 4, 1, &cb);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 1, 1, &src);
    ID3D11DeviceContext_Draw(g_ctx, 3, 0);
    ID3D11ShaderResourceView *none = NULL;
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 1, 1, &none);
    ID3D11RenderTargetView *no_rt = NULL;
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &no_rt, NULL);
}

/* Scale > 1: average the target's rows [y0, y1) into its PSP-sized twin. */
static void rt_to_twin(rt_entry *t, uint32_t y0, uint32_t y1) {
    scale_pass(t->twin_rtv, t->w, t->h, y0, y1, t->srv, g_ps_down, g_scb);
}

/* The texture a readback copies from: the target itself, or its averaged twin. */
static ID3D11Texture2D *rt_cpu_tex(rt_entry *t) { return g_s > 1 ? t->twin : t->tex; }

static uint64_t n_rb_reason[7];
static int g_rb_reason;
static void rt_readback_inner(rt_entry *t);
static int trace_on(void);
static void rt_readback(rt_entry *t) {
    if (t->dirty) n_rb_reason[g_rb_reason]++;
    if (t->dirty && trace_on())
        fprintf(stderr, "readback: 0x%06X/%u fmt %d rows %u-%u reason %d\n", t->off, t->stride, t->fmt, t->dy0, t->dy1, g_rb_reason);
    rt_readback_inner(t);
}

static void rt_readback_inner(rt_entry *t) {
    if (!t->dirty) return;
    uint8_t *v = vram();
    uint32_t y0 = t->dy0, y1 = t->dy1 > t->h ? t->h : t->dy1;
    if (!v || y0 >= y1) { t->dirty = 0; memset(t->drow, 0, sizeof t->drow); return; }
    if (!t->staging) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(rt_cpu_tex(t), &d);
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &t->staging))) return;
    }
    if (g_s > 1) rt_to_twin(t, y0, y1);
    D3D11_BOX box = { 0, y0, 0, t->w, y1, 1 };
    ID3D11DeviceContext_CopySubresourceRegion(g_ctx, (ID3D11Resource *)t->staging, 0, 0, y0, 0,
                                              (ID3D11Resource *)rt_cpu_tex(t), 0, &box);
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)t->staging, 0, D3D11_MAP_READ, 0, &m))) return;
    const int bpp = bpp_of(t->fmt);
    for (uint32_t y = y0; y < y1; y++) {
        if (!row_dirty(t, y)) continue;
        uint32_t o = t->off + y * t->stride * (uint32_t)bpp;
        if (o + t->stride * (uint32_t)bpp > VRAM_SIZE) break;
        const uint32_t *src = (const uint32_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch);
        if (bpp == 4) memcpy(v + o, src, t->stride * 4u);
        else for (uint32_t x = 0; x < t->stride; x++) {
            uint16_t p = pack16(t->fmt, src[x]);
            memcpy(v + o + x * 2, &p, 2);
        }
    }
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)t->staging, 0);
    t->dirty = 0;
    t->dy0 = t->dy1 = 0;
    memset(t->drow, 0, sizeof t->drow);
    uint32_t bytes = t->rows * t->stride * (uint32_t)bpp;
    if (t->off + bytes > VRAM_SIZE) bytes = VRAM_SIZE - t->off;
    t->synced_hash = hash_bytes(v + t->off, bytes);
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && &g_rt[i] != t && overlaps(t->off, t->off + bytes, g_rt[i].off, rt_end(&g_rt[i])))
            g_rt[i].check_frame = (uint64_t)-1;
    n_readbacks++;
}

static void rt_upload(rt_entry *t) {
    uint8_t *v = vram();
    if (!v) return;
    static int trace = -1;
    if (trace < 0) trace = getenv("PSP2I_RT_TRACE") != NULL;
    if (trace) fprintf(stderr, "d3d11: upload VRAM+0x%06X stride %u fmt %d rows %u (flip %llu, %s)\n",
                       t->off, t->stride, t->fmt, t->rows, (unsigned long long)frame_no(),
                       t->dirty ? "DIRTY" : "clean");
    const int bpp = bpp_of(t->fmt);
    uint32_t *px = (uint32_t *)malloc((size_t)t->stride * t->rows * 4);
    if (!px) return;
    for (uint32_t y = 0; y < t->rows; y++) {
        uint32_t o = t->off + y * t->stride * (uint32_t)bpp;
        for (uint32_t x = 0; x < t->stride; x++) {
            uint32_t c = 0;
            if (o + (x + 1) * (uint32_t)bpp <= VRAM_SIZE) {
                if (bpp == 4) memcpy(&c, v + o + x * 4, 4);
                else { uint16_t p; memcpy(&p, v + o + x * 2, 2); c = expand16(t->fmt, p); }
            }
            px[y * t->stride + x] = c;
        }
    }
    D3D11_BOX box = { 0, 0, 0, t->stride, t->rows, 1 };
    if (g_s > 1) {                                      /* into the twin, then stretched up */
        ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)t->twin, 0, &box, px, t->stride * 4, 0);
        scale_pass(t->rtv, t->w * (uint32_t)g_s, t->h * (uint32_t)g_s, 0, t->rows * (uint32_t)g_s, t->twin_srv, g_ps_up, g_scb);
    } else
        ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)t->tex, 0, &box, px, t->stride * 4, 0);
    free(px);
    uint32_t bytes = t->rows * t->stride * (uint32_t)bpp;
    if (t->off + bytes > VRAM_SIZE) bytes = VRAM_SIZE - t->off;
    t->synced_hash = hash_bytes(v + t->off, bytes);
    pages_set(g_pg_armed, t->off, t->off + bytes);
    n_uploads++;
}

static rt_entry *rt_find(uint32_t off, uint32_t stride, int fmt) {
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && g_rt[i].off == off && g_rt[i].stride == stride && g_rt[i].fmt == fmt) return &g_rt[i];
    return NULL;
}

static rt_entry *rt_get(uint32_t off, uint32_t stride, int fmt, uint32_t rows) {
    rt_entry *t = rt_find(off, stride, fmt);
    if (!t) {
        for (int i = 0; i < MAX_RT && !t; i++) if (!g_rt[i].used) t = &g_rt[i];
        if (!t) {
            t = &g_rt[0];
            for (int i = 1; i < MAX_RT; i++) if (g_rt[i].last_use < t->last_use) t = &g_rt[i];
            g_rb_reason = 1; rt_readback(t);
            rt_free(t);
        }
        t->off = off; t->stride = stride; t->fmt = fmt;
        t->w = stride; t->h = 512;
        D3D11_TEXTURE2D_DESC d;
        memset(&d, 0, sizeof d);
        d.Width = t->w * (uint32_t)g_s; d.Height = t->h * (uint32_t)g_s; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &t->tex))) { memset(t, 0, sizeof *t); return NULL; }
        ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)t->tex, NULL, &t->rtv);
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)t->tex, NULL, &t->srv);
        if (g_s > 1) {                                  /* the PSP-sized twin */
            d.Width = t->w; d.Height = t->h;
            if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &t->twin))) { rt_free(t); return NULL; }
            ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)t->twin, NULL, &t->twin_rtv);
            ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)t->twin, NULL, &t->twin_srv);
        }
        t->used = 1;
        t->rows = rows;
        if (getenv("PSP2I_RT_TRACE"))
            fprintf(stderr, "d3d11: render target VRAM+0x%06X stride %u format %d rows %u (flip %llu)\n",
                    off, stride, fmt, rows, (unsigned long long)frame_no());
        rt_upload(t);
        t->check_frame = frame_no();
    }
    if (rows > t->rows) {
        if (t->dirty) { g_rb_reason = 2; rt_readback(t); }
        t->rows = rows;
        rt_upload(t);
    }
    t->last_use = ++g_use;
    return t;
}

static void rt_check(rt_entry *t) {
    uint64_t f = frame_no();
    if (t->check_frame == f || t->dirty) return;
    t->check_frame = f;
    uint8_t *v = vram();
    uint32_t bytes = t->rows * t->stride * (uint32_t)bpp_of(t->fmt);
    if (t->off + bytes > VRAM_SIZE) bytes = VRAM_SIZE - t->off;
    if (v && hash_bytes(v + t->off, bytes) != t->synced_hash) rt_upload(t);
    pages_set(g_pg_armed, t->off, t->off + bytes);
}

static depth_entry *depth_get(uint32_t off, uint32_t w, uint32_t h) {
    depth_entry *d = NULL;
    for (int i = 0; i < MAX_DEPTH; i++)
        if (g_depth[i].used && g_depth[i].off == off && g_depth[i].w == w && g_depth[i].h == h) d = &g_depth[i];
    if (!d) {
        for (int i = 0; i < MAX_DEPTH && !d; i++) if (!g_depth[i].used) d = &g_depth[i];
        if (!d) {
            d = &g_depth[0];
            for (int i = 1; i < MAX_DEPTH; i++) if (g_depth[i].last_use < d->last_use) d = &g_depth[i];
            if (d->dsv) ID3D11DepthStencilView_Release(d->dsv);
            if (d->tex) ID3D11Texture2D_Release(d->tex);
            memset(d, 0, sizeof *d);
        }
        D3D11_TEXTURE2D_DESC td;
        memset(&td, 0, sizeof td);
        td.Width = w * (uint32_t)g_s; td.Height = h * (uint32_t)g_s; td.MipLevels = 1; td.ArraySize = 1;
        td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &td, NULL, &d->tex))) return NULL;
        ID3D11Device_CreateDepthStencilView(g_dev, (ID3D11Resource *)d->tex, NULL, &d->dsv);
        ID3D11DeviceContext_ClearDepthStencilView(g_ctx, d->dsv, D3D11_CLEAR_DEPTH, 0.0f, 0);
        d->off = off; d->w = w; d->h = h; d->used = 1;
    }
    d->last_use = ++g_use;
    return d;
}

#define TEX_INDEX 2048
static uint16_t g_tex_index[TEX_INDEX];

static uint32_t tex_slot(uint64_t key) { return (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 53) & (TEX_INDEX - 1); }

static void tex_index_add(int i) {
    uint32_t s = tex_slot(g_tex[i].key);
    while (g_tex_index[s]) s = (s + 1) & (TEX_INDEX - 1);
    g_tex_index[s] = (uint16_t)(i + 1);
}

static void tex_index_rebuild(void) {
    memset(g_tex_index, 0, sizeof g_tex_index);
    for (int i = 0; i < MAX_TEX; i++) if (g_tex[i].used) tex_index_add(i);
}

static tex_entry *tex_find(uint64_t key) {
    for (uint32_t s = tex_slot(key); g_tex_index[s]; s = (s + 1) & (TEX_INDEX - 1)) {
        tex_entry *t = &g_tex[g_tex_index[s] - 1];
        if (t->used && t->key == key) return t;
    }
    return NULL;
}

/* Mipmaps for the game's textures (PSP2I_TEX_MIPS=0: none): far surfaces
 * stop shimmering, and anisotropic filtering needs them. Close up (menus,
 * text, anything drawn at or above its size) the full-size level is used, as
 * before. */
static int tex_mips(void) {
    static int m = -1;
    if (m < 0) { const char *e = getenv("PSP2I_TEX_MIPS"); m = !(e && e[0] == '0'); }
    return m;
}

/* TEXTURE SCALING (texscale.c): the game's textures that no pack replaces,
 * smoothed to 4x in the background; the original is drawn until then. Not
 * for a texture whose pixels keep changing (animations, a video): it waits
 * until they have held still for SCALE_SETTLE frames. All upscaled textures
 * together stay under SCALE_BUDGET bytes of GPU memory. */
#define SCALE_SETTLE 120
#define SCALE_BUDGET (1536ull << 20)
static uint64_t g_scaled_bytes, n_tex_scaled, n_tex_glyph;

static void glyph_release(tex_entry *e) {
    if (e->xrtv) ID3D11RenderTargetView_Release(e->xrtv);
    if (e->xsrv) ID3D11ShaderResourceView_Release(e->xsrv);
    if (e->xtex) ID3D11Texture2D_Release(e->xtex);
    e->xrtv = NULL; e->xsrv = NULL; e->xtex = NULL; e->xvalid = 0;
    g_scaled_bytes -= e->xbytes;
    e->xbytes = 0;
}

static void tex_release(tex_entry *e) {
    if (e->srv) ID3D11ShaderResourceView_Release(e->srv);
    if (e->tex) ID3D11Texture2D_Release(e->tex);
    e->srv = NULL; e->tex = NULL;
    g_scaled_bytes -= e->scaled_bytes;
    e->scaled_bytes = 0;
    glyph_release(e);
}

/* One xBR pass (XBR_SRC): src (sw x sh texels used) at 2x into dst. */
static void xbr_pass(ID3D11ShaderResourceView *src, uint32_t sw, uint32_t sh, int pm_in, int unpm_out,
                     ID3D11RenderTargetView *dst) {
    const int32_t cb[8] = { (int32_t)sw, (int32_t)sh, pm_in, unpm_out, texscale_xbr_dominance(1), texscale_xbr_tip(1), texscale_xbr_corner(1), 0 };
    ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)g_gcb, 0, NULL, cb, 0, 0);
    scale_pass(dst, sw * 2, sh * 2, 0, sh * 2, src, g_ps_xbr, g_gcb);
}

/* e (a glyph sheet, its w x h pixels just uploaded to tex) at 4x into xtex
 * with the same xBR as texscale.c, on the GPU (two XBR_SRC passes, ~0.3 ms for
 * the 512x256 font sheet), mipmapped; at once, so letters the game adds never
 * show soft for the ~50 ms the CPU would take. 0 ok. */
static int glyph_up(tex_entry *e, uint32_t w, uint32_t h) {
    const uint32_t W = w * 4, H = h * 4;
    if (!g_xmid || g_xmid_w < w * 2 || g_xmid_h < h * 2) {     /* the 2x step: kept, grown as needed */
        if (g_xmid_rtv) ID3D11RenderTargetView_Release(g_xmid_rtv);
        if (g_xmid_srv) ID3D11ShaderResourceView_Release(g_xmid_srv);
        if (g_xmid) ID3D11Texture2D_Release(g_xmid);
        g_xmid = NULL; g_xmid_srv = NULL; g_xmid_rtv = NULL;
        const uint32_t mw = w * 2 > g_xmid_w ? w * 2 : g_xmid_w, mh = h * 2 > g_xmid_h ? h * 2 : g_xmid_h;
        D3D11_TEXTURE2D_DESC m;
        memset(&m, 0, sizeof m);
        m.Width = mw; m.Height = mh; m.MipLevels = 1; m.ArraySize = 1;
        m.Format = DXGI_FORMAT_R8G8B8A8_UNORM; m.SampleDesc.Count = 1; m.Usage = D3D11_USAGE_DEFAULT;
        m.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &m, NULL, &g_xmid)) ||
            FAILED(ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g_xmid, NULL, &g_xmid_srv)) ||
            FAILED(ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)g_xmid, NULL, &g_xmid_rtv))) {
            if (g_xmid_srv) ID3D11ShaderResourceView_Release(g_xmid_srv);
            if (g_xmid) ID3D11Texture2D_Release(g_xmid);
            g_xmid = NULL; g_xmid_srv = NULL; g_xmid_rtv = NULL; g_xmid_w = g_xmid_h = 0;
            return -1;
        }
        g_xmid_w = mw; g_xmid_h = mh;
    }
    if (e->xtex && (e->xw != W || e->xh != H)) glyph_release(e);
    if (!e->xtex) {
        D3D11_TEXTURE2D_DESC d;
        memset(&d, 0, sizeof d);
        d.Width = W; d.Height = H; d.MipLevels = 0; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &e->xtex))) { e->xtex = NULL; return -1; }
        if (FAILED(ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)e->xtex, NULL, &e->xsrv)) ||
            FAILED(ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)e->xtex, NULL, &e->xrtv))) {
            glyph_release(e); return -1;
        }
        e->xw = W; e->xh = H;
        e->xbytes = (uint64_t)W * H * 4u * 4u / 3u;
        g_scaled_bytes += e->xbytes;
    }
    xbr_pass(e->srv, w, h, 0, 0, g_xmid_rtv);                  /* straight alpha in, premultiplied 2x out */
    xbr_pass(g_xmid_srv, w * 2, h * 2, 1, 1, e->xrtv);          /* premultiplied in, straight 4x out */
    ID3D11DeviceContext_GenerateMips(g_ctx, e->xsrv);
    e->xvalid = 1;
    n_tex_glyph++;
    return 0;
}


/* w x h RGBA pixels into e's texture, made again when its size or mipmaps change. 0 ok. */
static int tex_upload(tex_entry *e, const void *px, uint32_t w, uint32_t h, int mips) {
    if (e->tex && (e->gw != w || e->gh != h || e->mips != mips)) tex_release(e);
    if (!e->tex) {
        D3D11_TEXTURE2D_DESC d;
        memset(&d, 0, sizeof d);
        d.Width = w; d.Height = h; d.MipLevels = mips ? 0 : 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT;
        d.BindFlags = D3D11_BIND_SHADER_RESOURCE | (mips ? D3D11_BIND_RENDER_TARGET : 0);
        d.MiscFlags = mips ? D3D11_RESOURCE_MISC_GENERATE_MIPS : 0;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &e->tex))) { e->tex = NULL; return -1; }
        if (FAILED(ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)e->tex, NULL, &e->srv))) {
            e->srv = NULL; tex_release(e); return -1;
        }
        e->gw = w; e->gh = h; e->mips = mips;
    }
    ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)e->tex, 0, NULL, px, w * 4, 0);
    if (mips) ID3D11DeviceContext_GenerateMips(g_ctx, e->srv);
    g_scaled_bytes -= e->scaled_bytes;                          /* the content changed: no longer an upscale */
    e->scaled_bytes = 0;
    return 0;
}

/* e's 4x upscale, if it is ready */
static void scale_poll(tex_entry *e) {
    int w = 0, h = 0;
    const uint8_t *img = texscale_poll(e->sticket - 1, &w, &h);
    if (!img && w < 0) return;                                  /* still being made */
    if (img && w > 0 && h > 0 && e->sheet) prompts_draw(e->sheet, (uint32_t *)(uintptr_t)img, w, h);   /* the ticket's own copy, released below */
    if (img && w > 0 && h > 0 && tex_upload(e, img, (uint32_t)w, (uint32_t)h, 1) == 0) {
        e->scaled_bytes = (uint64_t)w * (uint64_t)h * 4u * 4u / 3u;
        g_scaled_bytes += e->scaled_bytes;
        e->scaled_flip = frame_no();
        n_tex_scaled++;
    }
    texscale_release(e->sticket - 1);
    e->sticket = 0;
}

static tex_entry *tex_get_game(const psp_gpu_state *st) {
    tex_entry *e = tex_find(st->tex_key);
    if (e && e->sticket) scale_poll(e);
    uint64_t f = frame_no();
    if (e && e->check_frame == f && e->tex) { e->last_use = ++g_use; return e; }
    uint64_t h = psp_gpu_texture_hash();
    if (e && e->hash == h && e->tex) { e->check_frame = f; e->last_use = ++g_use; return e; }
    if (!e) {
        for (int i = 0; i < MAX_TEX && !e; i++) if (!g_tex[i].used) e = &g_tex[i];
        if (!e) {
            e = &g_tex[0];
            for (int i = 1; i < MAX_TEX; i++) if (g_tex[i].last_use < e->last_use) e = &g_tex[i];
        }
        const int evicted = e->used;
        e->key = st->tex_key; e->w = st->tex_w; e->h = st->tex_h; e->used = 1;
        e->changes = 0; e->change_frame = f;
        if (evicted) tex_index_rebuild(); else tex_index_add((int)(e - g_tex));
    } else {                                                    /* its pixels changed */
        if (f - e->change_frame > SCALE_SETTLE) { e->changes = 0; e->change_frame = f; }
        e->changes++;
    }
    if (e->sticket) { texscale_release(e->sticket - 1); e->sticket = 0; }   /* that upscale is of old pixels */
    uint32_t *px = (uint32_t *)malloc((size_t)st->tex_w * st->tex_h * 4);
    if (!px) return NULL;
    psp_gpu_decode_texture(px);
    e->sheet = prompts_fix_texture(st, px);         /* button prompts as the controls are */
    e->tp_id = tpack_find(st);                                  /* a pack image: drawn instead, so not upscaled */
    int mips = tex_mips();
    /* A glyph sheet (the font's) is upscaled on the GPU right away (glyph_up),
     * however often the game adds letters to it; its 1x copy needs no mipmaps
     * then. If the GPU pass fails it goes the CPU way below. */
    const int glyph = e->tp_id < 0 && texscale_enabled() && g_ps_xbr && st->tex_w <= 1024 && st->tex_h <= 1024 &&
                      texscale_glyph_sheet((const uint8_t *)px, (int)st->tex_w, (int)st->tex_h);
    if (glyph) mips = 0;
    e->xvalid = 0;                                              /* new pixels: any sharper copy is of old ones */
    const int ok = tex_upload(e, px, st->tex_w, st->tex_h, mips) == 0;
    int why = 0;                                                /* PSP2I_SCALE_LOG: why a texture was not upscaled */
    if (!ok) why = 1; else if (e->tp_id >= 0) why = 2; else if (!texscale_enabled()) why = 3;
    else if (glyph && glyph_up(e, st->tex_w, st->tex_h) == 0) why = 8;
    else if (e->changes > 3) why = 4; else if (g_scaled_bytes >= SCALE_BUDGET) why = 5; else if (st->tex_w * st->tex_h < 64) why = 6;
    else {
        const int t = texscale_submit((const uint8_t *)px, (int)st->tex_w, (int)st->tex_h);
        if (t >= 0) e->sticket = t + 1; else why = 7;
    }
    if (why != 8 && e->xtex) glyph_release(e);                  /* no longer a glyph sheet (or its pass failed) */
    {
        static int log = -1;
        if (log < 0) log = getenv("PSP2I_SCALE_LOG") != NULL;
        static const char *const WHY[] = { "upscaling", "upload failed", "texture pack image", "off", "changing", "budget full",
                                           "too small", "refused (size or queue)", "glyph sheet: xBR 4x on the GPU" };
        if (log) fprintf(stderr, "scale: tex 0x%08X %ux%u psm %d changes %d frame %llu: %s\n", st->tex_addr, st->tex_w, st->tex_h,
                         st->tex_psm, e->changes, (unsigned long long)f, WHY[why]);
    }
    free(px);
    if (!ok) { glyph_release(e); e->used = 0; tex_index_rebuild(); return NULL; }
    e->hash = h; e->check_frame = f; e->last_use = ++g_use;
    e->up_flip = f; e->up_ms = GetTickCount64();
    n_tex_decodes++;
    return e;
}

/* ---- Texture packs (texture_pack.c). A replacement is created once per image, with
 * its mipmaps, and sampled linearly (the pack's [filtering] can say nearest); the game's
 * texture until it is ready. */
typedef struct { ID3D11Texture2D *tex; ID3D11ShaderResourceView *srv; int done, level, again; uint32_t row; tpack_pixels px; } tp_gpu;
static tp_gpu *g_tp;
static int g_tp_n, g_tex_rep;

static void tp_release(int v) {
    if (g_tp[v].srv) ID3D11ShaderResourceView_Release(g_tp[v].srv);
    if (g_tp[v].tex) ID3D11Texture2D_Release(g_tp[v].tex);
    memset(&g_tp[v], 0, sizeof g_tp[v]);
}

/* Its button prompts changed: tex_get reads it again. */
static void tp_again(int id) { if (g_tp && id >= 0 && id < g_tp_n && g_tp[id].tex) g_tp[id].again = 1; }

static tex_entry *tex_get(const psp_gpu_state *st) {
    tex_entry *e = tex_get_game(st);
    g_tex_rep = 0;
    if (!e || e->tp_id < 0 || !tpack_on()) return e;
    const int id = e->tp_id;
    if (!g_tp) {
        g_tp_n = tpack_images();
        g_tp = (tp_gpu *)calloc((size_t)(g_tp_n ? g_tp_n : 1), sizeof *g_tp);
        if (!g_tp) return e;
    }
    if (id >= g_tp_n) return e;
    const uint64_t f = frame_no();
    tp_gpu *u = &g_tp[id];
    if (u->again) {
        if (u->done) tpack_forget(id); else tpack_uploaded(id, 0);
        tp_release(id);
    }
    if (!u->done) {
        if (!u->tex) {
            const int r = tpack_want(id, f, &u->px);
            if (r < 0) { e->tp_id = -1; return e; }
            if (r == 0) return e;
            for (int l = 0; e->sheet && l < u->px.levels; l++) prompts_draw(e->sheet, (uint32_t *)(uintptr_t)u->px.rgba[l], (int)u->px.w[l], (int)u->px.h[l]);
            D3D11_TEXTURE2D_DESC d;
            memset(&d, 0, sizeof d);
            d.Width = u->px.w[0]; d.Height = u->px.h[0]; d.MipLevels = (UINT)u->px.levels; d.ArraySize = 1;
            d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
            d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &u->tex)) ||
                FAILED(ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)u->tex, NULL, &u->srv))) {
                tpack_uploaded(id, 0);
                tp_release(id);
                e->tp_id = -1;
                return e;
            }
            u->level = u->px.levels - 1;
            u->row = 0;
        }
        /* Rows within this frame's allowance, the small levels first; the game's texture until done. */
        size_t allow = tpack_upload_allowance(f);
        while (allow && u->level >= 0) {
            const int l = u->level;
            const uint32_t w = u->px.w[l], h = u->px.h[l], rb = w * 4;
            uint32_t rows = (uint32_t)(allow / rb);
            if (!rows) rows = 1;
            if (rows > h - u->row) rows = h - u->row;
            const D3D11_BOX box = { 0, u->row, 0, w, u->row + rows, 1 };
            ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)u->tex, (UINT)l, &box,
                                                  u->px.rgba[l] + (size_t)u->row * rb, rb, 0);
            const size_t spent = (size_t)rows * rb;
            tpack_upload_spent(spent);
            allow = allow > spent ? allow - spent : 0;
            u->row += rows;
            if (u->row == h) { u->level--; u->row = 0; }
        }
        if (u->level >= 0) return e;
        u->done = 1;
        tpack_uploaded(id, u->px.bytes);
        memset(&u->px, 0, sizeof u->px);
        for (int v; (v = tpack_evict(f)) >= 0;) if (v < g_tp_n) tp_release(v);
    }
    tpack_drawn(id, f);
    static tex_entry r;
    r = *e;
    r.tex = u->tex;
    r.srv = u->srv;
    r.xvalid = 0;                                               /* the pack's image, not an upscale */
    g_tex_rep = 1 + tpack_filter(id);
    return &r;
}
/* ---- end of texture packs ---- */

typedef struct { uint64_t key; void *obj; } state_slot;
static state_slot g_blend[256], g_dss[64], g_samp[16];

static void *cache_find(state_slot *c, int n, uint64_t key) {
    for (int i = 0; i < n; i++) if (c[i].obj && c[i].key == key) return c[i].obj;
    return NULL;
}
static void cache_put(state_slot *c, int n, uint64_t key, void *obj) {
    for (int i = 0; i < n; i++) if (!c[i].obj) { c[i].key = key; c[i].obj = obj; return; }
    c[n - 1].key = key; c[n - 1].obj = obj;
}

static D3D11_BLEND map_factor(int f, int is_src, uint32_t fix, uint32_t *blend_factor, int *approx) {
    switch (f) {
    case 0:  return is_src ? D3D11_BLEND_DEST_COLOR : D3D11_BLEND_SRC_COLOR;
    case 1:  return is_src ? D3D11_BLEND_INV_DEST_COLOR : D3D11_BLEND_INV_SRC_COLOR;
    case 2:  return D3D11_BLEND_SRC_ALPHA;
    case 3:  return D3D11_BLEND_INV_SRC_ALPHA;
    case 4:  return D3D11_BLEND_DEST_ALPHA;
    case 5:  return D3D11_BLEND_INV_DEST_ALPHA;
    case 6:  *approx = 1; return D3D11_BLEND_SRC_ALPHA;
    case 7:  *approx = 1; return D3D11_BLEND_INV_SRC_ALPHA;
    case 8:  *approx = 1; return D3D11_BLEND_DEST_ALPHA;
    case 9:  *approx = 1; return D3D11_BLEND_INV_DEST_ALPHA;
    default:
        if (fix == 0xFFFFFF) return D3D11_BLEND_ONE;
        if (fix == 0) return D3D11_BLEND_ZERO;
        if (*blend_factor == 0xFFFFFFFFu || *blend_factor == fix) { *blend_factor = fix; return D3D11_BLEND_BLEND_FACTOR; }
        if (*blend_factor == (~fix & 0xFFFFFF)) return D3D11_BLEND_INV_BLEND_FACTOR;
        *approx = 1;
        return D3D11_BLEND_BLEND_FACTOR;
    }
}

static ID3D11BlendState *blend_state(const psp_gpu_state *st, float factor[4], int *approx) {
    D3D11_BLEND_DESC d;
    memset(&d, 0, sizeof d);
    D3D11_RENDER_TARGET_BLEND_DESC *b = &d.RenderTarget[0];
    uint8_t wm = 0;
    if (st->clear) {
        if (st->clear_which & 1) wm |= D3D11_COLOR_WRITE_ENABLE_RED | D3D11_COLOR_WRITE_ENABLE_GREEN | D3D11_COLOR_WRITE_ENABLE_BLUE;
        if (st->clear_which & 2) wm |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
    } else {
        for (int ch = 0; ch < 3; ch++) {
            uint32_t m = (st->mask_rgb >> (ch * 8)) & 0xFF;
            if (m != 0xFF) wm |= (uint8_t)(1u << ch);
            if (m != 0 && m != 0xFF) *approx = 1;
        }
        if (st->mask_a != 0xFF) wm |= D3D11_COLOR_WRITE_ENABLE_ALPHA;
        if (st->mask_a != 0 && st->mask_a != 0xFF) *approx = 1;
    }
    if (st->fb_fmt == 0) wm &= (uint8_t)~D3D11_COLOR_WRITE_ENABLE_ALPHA;
    b->RenderTargetWriteMask = wm;
    uint32_t bf = 0xFFFFFFFFu;
    if (st->blend && !st->clear) {
        b->BlendEnable = TRUE;
        b->SrcBlend = map_factor(st->bsrc, 1, st->fixa, &bf, approx);
        b->DestBlend = map_factor(st->bdst, 0, st->fixb, &bf, approx);
        static const D3D11_BLEND_OP OPS[6] = {
            D3D11_BLEND_OP_ADD, D3D11_BLEND_OP_SUBTRACT, D3D11_BLEND_OP_REV_SUBTRACT,
            D3D11_BLEND_OP_MIN, D3D11_BLEND_OP_MAX, D3D11_BLEND_OP_MAX };
        if (st->beq >= 5) *approx = 1;
        b->BlendOp = OPS[st->beq < 6 ? st->beq : 0];
        b->SrcBlendAlpha = D3D11_BLEND_ONE;
        b->DestBlendAlpha = D3D11_BLEND_ZERO;
        b->BlendOpAlpha = D3D11_BLEND_OP_ADD;
    }
    if (bf == 0xFFFFFFFFu) bf = 0;
    factor[0] = (float)(bf & 0xFF) / 255.0f;
    factor[1] = (float)((bf >> 8) & 0xFF) / 255.0f;
    factor[2] = (float)((bf >> 16) & 0xFF) / 255.0f;
    factor[3] = 1.0f;
    uint64_t key = (uint64_t)wm | (uint64_t)b->BlendEnable << 8 | (uint64_t)b->SrcBlend << 9 |
                   (uint64_t)b->DestBlend << 14 | (uint64_t)b->BlendOp << 19;
    ID3D11BlendState *s = (ID3D11BlendState *)cache_find(g_blend, 256, key);
    if (!s && SUCCEEDED(ID3D11Device_CreateBlendState(g_dev, &d, &s))) cache_put(g_blend, 256, key, s);
    return s;
}

static ID3D11DepthStencilState *depth_state(const psp_gpu_state *st) {
    static const D3D11_COMPARISON_FUNC F[8] = {
        D3D11_COMPARISON_NEVER, D3D11_COMPARISON_ALWAYS, D3D11_COMPARISON_EQUAL, D3D11_COMPARISON_NOT_EQUAL,
        D3D11_COMPARISON_LESS, D3D11_COMPARISON_LESS_EQUAL, D3D11_COMPARISON_GREATER, D3D11_COMPARISON_GREATER_EQUAL };
    D3D11_DEPTH_STENCIL_DESC d;
    memset(&d, 0, sizeof d);
    if (st->clear) {
        d.DepthEnable = (st->clear_which & 4) ? TRUE : FALSE;
        d.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
        d.DepthFunc = D3D11_COMPARISON_ALWAYS;
    } else {
        d.DepthEnable = st->ztest ? TRUE : FALSE;
        d.DepthWriteMask = st->zwrite ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        d.DepthFunc = F[st->zfunc & 7];
    }
    uint64_t key = (uint64_t)d.DepthEnable | (uint64_t)d.DepthWriteMask << 1 | (uint64_t)d.DepthFunc << 2;
    ID3D11DepthStencilState *s = (ID3D11DepthStencilState *)cache_find(g_dss, 64, key);
    if (!s && SUCCEEDED(ID3D11Device_CreateDepthStencilState(g_dev, &d, &s))) cache_put(g_dss, 64, key, s);
    return s;
}

/* Smooth (linear) textures are filtered anisotropically, 16x as PPSSPP can
 * (PSP2I_ANISO=0..16 to compare): floors and walls seen at a slant stay sharp
 * instead of blurring or shimmering. Every texture has mipmaps (tex_upload). */
static int aniso(void) {
    static int a = -1;
    if (a < 0) { const char *e = getenv("PSP2I_ANISO"); a = e ? atoi(e) : 16; if (a < 0) a = 0; if (a > 16) a = 16; }
    return a;
}

static ID3D11SamplerState *sampler(int linear, int cu, int cv) {
    uint64_t key = (uint64_t)linear | (uint64_t)cu << 1 | (uint64_t)cv << 2;
    ID3D11SamplerState *s = (ID3D11SamplerState *)cache_find(g_samp, 16, key);
    if (s) return s;
    D3D11_SAMPLER_DESC d;
    memset(&d, 0, sizeof d);
    d.Filter = linear ? (aniso() > 1 ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_LINEAR) : D3D11_FILTER_MIN_MAG_MIP_POINT;
    d.MaxAnisotropy = aniso() > 1 ? (UINT)aniso() : 1;
    d.AddressU = cu ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
    d.AddressV = cv ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
    d.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    d.MaxLOD = D3D11_FLOAT32_MAX;
    if (SUCCEEDED(ID3D11Device_CreateSamplerState(g_dev, &d, &s))) cache_put(g_samp, 16, key, s);
    return s;
}

static int rt_resolve_copy(rt_entry *r);
static int xfer_enabled(void);

static int g_view_rt;    /* texture_view gave a target's view (or the scratch copy): unbound after the draw */

static ID3D11ShaderResourceView *texture_view_inner(const psp_gpu_state *st, rt_entry *target, float scale[2]) {
    g_view_rt = 1;
    g_tex_rep = 0;
    const uint32_t toff = vram_off(st->tex_addr);
    const int in_vram = (st->tex_addr & 0x0F000000u) == 0x04000000u;
    if (in_vram) {
        static const int tbpp[11] = { 16, 16, 16, 32, 4, 8, 16, 32, 4, 8, 8 };
        uint32_t tend = toff + st->tex_bufw * st->tex_h * (uint32_t)tbpp[st->tex_psm > 10 ? 3 : st->tex_psm] / 8;

        if (xfer_enabled() && st->tex_psm <= 3 && !st->tex_swz) {
            rt_entry *r = rt_find(toff, st->tex_bufw, st->tex_psm);
            if (r && tend <= rt_end(r) && rt_resolve_copy(r)) {
                n_rt_tex++;
                scale[0] = 1.0f / (float)r->w;
                scale[1] = 1.0f / (float)r->h;
                if (r != target) return r->srv;
                if (!g_scratch || g_scratch_w != r->w || g_scratch_h != r->h) {
                    if (g_scratch_srv) ID3D11ShaderResourceView_Release(g_scratch_srv);
                    if (g_scratch) ID3D11Texture2D_Release(g_scratch);
                    D3D11_TEXTURE2D_DESC d;
                    ID3D11Texture2D_GetDesc(r->tex, &d);
                    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_scratch);
                    ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g_scratch, NULL, &g_scratch_srv);
                    g_scratch_w = r->w; g_scratch_h = r->h;
                }
                ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)g_scratch, (ID3D11Resource *)r->tex);
                return g_scratch_srv;
            }
        }
        for (int i = 0; i < MAX_RT; i++) {
            rt_entry *t = &g_rt[i];
            if (!t->used || !overlaps(toff, tend, t->off, rt_end(t))) continue;
            const int same_fmt = st->tex_psm <= 3 && st->tex_psm == t->fmt && !st->tex_swz;
            if (t->dirty && t->off == toff && st->tex_bufw == t->stride && same_fmt) {
                n_rt_tex++;
                scale[0] = 1.0f / (float)t->w;
                scale[1] = 1.0f / (float)t->h;
                if (t != target) return t->srv;
                if (!g_scratch || g_scratch_w != t->w || g_scratch_h != t->h) {
                    if (g_scratch_srv) ID3D11ShaderResourceView_Release(g_scratch_srv);
                    if (g_scratch) ID3D11Texture2D_Release(g_scratch);
                    D3D11_TEXTURE2D_DESC d;
                    ID3D11Texture2D_GetDesc(t->tex, &d);
                    d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_scratch);
                    ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g_scratch, NULL, &g_scratch_srv);
                    g_scratch_w = t->w; g_scratch_h = t->h;
                }
                ID3D11DeviceContext_CopyResource(g_ctx, (ID3D11Resource *)g_scratch, (ID3D11Resource *)t->tex);
                return g_scratch_srv;
            }

            if (t->dirty && overlaps(toff, tend, row_addr(t, t->dy0), row_addr(t, t->dy1))) {
                static int log = -1, logged;
                if (log < 0) log = getenv("PSP2I_RB_LOG") != NULL;
                if (log && logged++ < 12)
                    fprintf(stderr, "texture readback: tex 0x%06X..0x%06X bufw %u psm %d %ux%u swz %d; target 0x%06X/%u fmt %d rows %u-%u (flip %llu)%s\n",
                            toff, tend, st->tex_bufw, st->tex_psm, st->tex_w, st->tex_h, st->tex_swz,
                            t->off, t->stride, t->fmt, t->dy0, t->dy1, (unsigned long long)frame_no(), t == target ? " SELF" : "");
                g_rb_reason = 3; rt_readback(t);
            }
        }
    }
    tex_entry *e = tex_get(st);
    scale[0] = 1.0f / (float)st->tex_w;
    scale[1] = 1.0f / (float)st->tex_h;
    g_view_rt = 0;
    return e ? (e->xvalid ? e->xsrv : e->srv) : NULL;
}

/* The snapshot key (STATUS 6aa; the block before D3D11_BACKEND): off, it costs a test of g_snap per textured draw
 * here and one in draw_state. */
enum { SNAP_OFF, SNAP_ARMED, SNAP_REC, SNAP_ENDED };
static volatile LONG g_snap;
static void snap_before(void);
static void snap_record(const psp_gpu_state *st, rt_entry *target, ID3D11ShaderResourceView *srv);
static void snap_present(uint32_t addr, uint32_t stride, int fmt, int w, int h);
static void snap_bound(void);

static ID3D11ShaderResourceView *texture_view(const psp_gpu_state *st, rt_entry *target, float scale[2]) {
    if (!g_snap) return texture_view_inner(st, target, scale);
    snap_before();
    ID3D11ShaderResourceView *v = texture_view_inner(st, target, scale);
    snap_record(st, target, v);
    return v;
}

static uint64_t g_trace_flip = (uint64_t)-1;
static int trace_on(void) {
    static int init;
    if (!init) { const char *e = getenv("PSP2I_DRAW_TRACE"); if (e) g_trace_flip = strtoull(e, NULL, 0); init = 1; }
    return frame_no() == g_trace_flip;
}

static uint64_t n_xfer;

static int xfer_enabled(void) {
    static int on = -1;
    if (on < 0) { const char *e = getenv("PSP2I_XFER"); on = !(e && e[0] == '0'); }
    return on && g_xps;
}

static uint32_t rt_rowbytes(const rt_entry *t) { return t->stride * (uint32_t)bpp_of(t->fmt); }

static int xfer_rows(const rt_entry *o, const rt_entry *t, uint32_t *r0, uint32_t *r1) {
    const uint32_t ro = rt_rowbytes(o), oe = o->off + o->h * ro;
    const uint32_t lo = o->off > t->off ? o->off : t->off, e = rt_end(t), hi = oe < e ? oe : e;
    *r0 = *r1 = 0;
    if (lo >= hi) return 1;
    uint32_t a = (lo - o->off) / ro, b = (hi - o->off + ro - 1) / ro;
    if (b > o->h) b = o->h;
    if ((lo - o->off) % ro && row_dirty(o, a)) return 0;
    if ((hi - o->off) % ro && row_dirty(o, b - 1)) return 0;
    if ((lo - o->off) % ro) a++;
    if ((hi - o->off) % ro) b--;
    if (((row_addr(o, a) - t->off) % (uint32_t)bpp_of(t->fmt))) return 0;
    *r0 = a; *r1 = b > a ? b : a;
    return 1;
}

static uint64_t n_xv_checked, n_xv_bad_px, n_xv_bad_xfers, n_xv_overlap;
static int xverify(void) {
    static int on = -1;
    if (on < 0) on = getenv("PSP2I_XFER_VERIFY") != NULL;
    return on && g_s == 1;                              /* it compares PSP-sized pixels */
}

static int map_rows(rt_entry *t, uint32_t y0, uint32_t y1, D3D11_MAPPED_SUBRESOURCE *m) {
    if (!t->staging) {
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(t->tex, &d);
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &t->staging))) return 0;
    }
    D3D11_BOX box = { 0, y0, 0, t->w, y1, 1 };
    ID3D11DeviceContext_CopySubresourceRegion(g_ctx, (ID3D11Resource *)t->staging, 0, 0, y0, 0, (ID3D11Resource *)t->tex, 0, &box);
    return SUCCEEDED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)t->staging, 0, D3D11_MAP_READ, 0, m));
}

static void xverify_xfer(rt_entry *t, rt_entry *o, uint32_t a, uint32_t b, uint32_t y0, uint32_t y1) {
    const uint32_t i0 = row_addr(o, a), i1 = row_addr(o, b), ob = (uint32_t)bpp_of(o->fmt), tb = (uint32_t)bpp_of(t->fmt);
    uint8_t *bytes = (uint8_t *)malloc(i1 - i0);
    if (!bytes) return;
    D3D11_MAPPED_SUBRESOURCE m;
    if (!map_rows(o, a, b, &m)) { free(bytes); return; }
    for (uint32_t y = a; y < b; y++) {
        const uint32_t *src = (const uint32_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch);
        uint8_t *dst = bytes + (row_addr(o, y) - i0);
        if (ob == 4) memcpy(dst, src, o->stride * 4u);
        else for (uint32_t x = 0; x < o->stride; x++) { uint16_t p = pack16(o->fmt, src[x]); memcpy(dst + x * 2, &p, 2); }
    }
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)o->staging, 0);
    if (!map_rows(t, y0, y1, &m)) { free(bytes); return; }
    uint64_t bad = 0;
    for (uint32_t y = y0; y < y1; y++) {
        const uint32_t *row = (const uint32_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch);
        for (uint32_t x = 0; x < t->stride; x++) {
            const uint32_t A = t->off + (y * t->stride + x) * tb;
            if (A < i0 || A + tb > i1) continue;
            uint32_t want;
            if (tb == 4) memcpy(&want, bytes + (A - i0), 4);
            else { uint16_t p; memcpy(&p, bytes + (A - i0), 2); want = expand16(t->fmt, p); }
            if (row[x] != want) bad++;
        }
    }
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)t->staging, 0);
    free(bytes);
    n_xv_checked++;
    if (bad) {
        n_xv_bad_px += bad;
        if (n_xv_bad_xfers++ < 5)
            fprintf(stderr, "xfer-verify: 0x%06X/%u fmt %d rows %u-%u -> 0x%06X/%u fmt %d: %llu pixels differ\n",
                    o->off, o->stride, o->fmt, a, b, t->off, t->stride, t->fmt, (unsigned long long)bad);
    }
}

static void xverify_owners(void) {
    for (int i = 0; i < MAX_RT; i++) {
        const rt_entry *p = &g_rt[i];
        if (!p->used || !p->dirty) continue;
        for (int j = i + 1; j < MAX_RT; j++) {
            const rt_entry *q = &g_rt[j];
            if (!q->used || !q->dirty || !overlaps(row_addr(p, p->dy0), row_addr(p, p->dy1), row_addr(q, q->dy0), row_addr(q, q->dy1))) continue;
            for (uint32_t y = p->dy0; y < p->dy1; y++) {
                if (!row_dirty(p, y)) continue;
                const uint32_t a0 = row_addr(p, y), a1 = row_addr(p, y + 1);
                const uint32_t rq = rt_rowbytes(q);
                uint32_t z0 = a0 > q->off ? (a0 - q->off) / rq : 0, z1 = a1 > q->off ? (a1 - q->off + rq - 1) / rq : 0;
                for (uint32_t z = z0; z < z1 && z < 512; z++)
                    if (row_dirty(q, z) && overlaps(a0, a1, row_addr(q, z), row_addr(q, z + 1))) {
                        if (n_xv_overlap++ < 5)
                            fprintf(stderr, "xfer-verify: 0x%06X/%u row %u and 0x%06X/%u row %u are both ahead of VRAM\n",
                                    p->off, p->stride, y, q->off, q->stride, z);
                        goto next_pair;
                    }
            }
        next_pair:;
        }
    }
}

static void rt_xfer(rt_entry *t, rt_entry *o, uint32_t a, uint32_t b, int own) {
    const uint32_t i0 = row_addr(o, a), i1 = row_addr(o, b);
    if (i0 >= i1) return;
    const uint32_t rt = rt_rowbytes(t);
    uint32_t y0 = (i0 - t->off) / rt, y1 = (i1 - t->off + rt - 1) / rt;
    if (y1 > t->h) y1 = t->h;
    xfer_consts xc = {
        { t->off, t->stride, (uint32_t)t->fmt, (uint32_t)bpp_of(t->fmt) },
        { o->off, o->stride, (uint32_t)o->fmt, (uint32_t)bpp_of(o->fmt) },
        { i0, i1, (uint32_t)g_s, 0 } };
    ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)g_xcb, 0, NULL, &xc, 0, 0);
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &t->rtv, NULL);
    D3D11_VIEWPORT vp = { 0, 0, (float)(t->w * (uint32_t)g_s), (float)(t->h * (uint32_t)g_s), 0, 1 };
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    D3D11_RECT sc = { 0, (LONG)(y0 * (uint32_t)g_s), (LONG)(t->w * (uint32_t)g_s), (LONG)(y1 * (uint32_t)g_s) };
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, NULL, 0);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_xvs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_xps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 2, 1, &g_xcb);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 1, 1, &o->srv);
    ID3D11DeviceContext_Draw(g_ctx, 3, 0);
    ID3D11ShaderResourceView *none = NULL;
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 1, 1, &none);
    if (xverify()) xverify_xfer(t, o, a, b, y0, y1);
    if (own) rows_mark(t, y0, y1);
    n_xfer++;
}

static int rt_resolve_copy(rt_entry *r) {
    const uint32_t r0 = r->off, r1 = rt_end(r);
    int flushed = 0, newer = r->dirty;
    for (int i = 0; i < MAX_RT; i++) {
        rt_entry *o = &g_rt[i];
        if (!o->used || o == r || !o->dirty || !overlaps(r0, r1, row_addr(o, o->dy0), row_addr(o, o->dy1))) continue;
        uint32_t a, b;
        if (xfer_rows(o, r, &a, &b)) continue;
        g_rb_reason = 3; rt_readback(o); flushed = 1;
    }
    if (flushed && !r->dirty) r->check_frame = (uint64_t)-1;
    rt_check(r);
    for (int i = 0; i < MAX_RT; i++) {
        rt_entry *o = &g_rt[i];
        if (!o->used || o == r || !o->dirty || !overlaps(r0, r1, row_addr(o, o->dy0), row_addr(o, o->dy1))) continue;
        uint32_t a, b;
        if (!xfer_rows(o, r, &a, &b) || a >= b) continue;
        for (uint32_t y = a; y < b; ) {
            if (!row_dirty(o, y)) { y++; continue; }
            uint32_t z = y;
            while (z < b && row_dirty(o, z)) z++;
            rt_xfer(r, o, y, z, 0);
            newer = 1;
            y = z;
        }
    }
    return newer;
}

static rt_entry *draw_target(const psp_gpu_state *st, ID3D11DepthStencilView **dsvp, ID3D11ShaderResourceView **srvp,
                             float uvs[2]) {
    const uint32_t off = vram_off(st->fb_addr);
    uint32_t rows = (uint32_t)st->sy1 + 1;
    if (rows > 512) rows = 512;
    rt_entry *t = rt_get(off, st->fb_stride, st->fb_fmt, rows);
    if (!t) return NULL;

    {

        const uint32_t t0 = t->off, t1 = rt_end(t);
        int flushed = 0;
        for (int i = 0; i < MAX_RT; i++) {
            rt_entry *o = &g_rt[i];
            if (!o->used || o == t || !o->dirty || !overlaps(t0, t1, o->off, rt_end(o))) continue;
            uint32_t a, b;
            if (xfer_enabled() && xfer_rows(o, t, &a, &b)) continue;
            g_rb_reason = 4; rt_readback(o); flushed = 1;
        }
        if (flushed && !t->dirty) t->check_frame = (uint64_t)-1;
        rt_check(t);
        for (int i = 0; i < MAX_RT; i++) {
            rt_entry *o = &g_rt[i];
            if (!o->used || o == t || !overlaps(t0, t1, o->off, rt_end(o))) continue;
            o->check_frame = (uint64_t)-1;
            uint32_t a, b;
            if (!o->dirty || !xfer_rows(o, t, &a, &b) || a >= b) continue;
            for (uint32_t y = a; y < b; ) {
                if (!row_dirty(o, y)) { y++; continue; }
                uint32_t z = y;
                while (z < b && row_dirty(o, z)) z++;
                rt_xfer(t, o, y, z, 1);
                y = z;
            }
            rows_clear(o, a, b);
        }
    }

    ID3D11DepthStencilView *dsv = NULL;
    if (st->zb_stride && (st->ztest || (st->clear && (st->clear_which & 4)))) {
        depth_entry *d = depth_get(vram_off(st->zb_addr), t->w, t->h);
        if (d) dsv = d->dsv;
    }

    ID3D11ShaderResourceView *srv = NULL;
    uvs[0] = uvs[1] = 1.0f;
    if (st->tex) {
        const uint64_t rt0 = n_rt_tex;
        srv = texture_view(st, t, uvs);
        FILE *df = psp_gpu_dump_out();   /* the F12 frame dump: where this draw's texture came from */
        if (df) fprintf(df, "  d3d11: tex 0x%08X from %s, uv scale 1/%.0f 1/%.0f, pack %d\n", st->tex_addr,
                        n_rt_tex != rt0 ? "RENDER TARGET" : "memory (decoded)", uvs[0] ? 1.0f / uvs[0] : 0.0f,
                        uvs[1] ? 1.0f / uvs[1] : 0.0f, g_tex_rep);
        if (!srv) return NULL;
    }

    *dsvp = dsv;
    *srvp = srv;
    return t;
}

/* The PSP keeps depth in whole numbers, so a draw at the depth of what is there passes "nearer or equal".
 * Here the same depth can come out a hair apart: strips are transformed on the GPU, sprites on the CPU. The
 * game writes the text of its windows and speech bubbles that way, at the depth of the window and without
 * writing depth, and now and then all of a bubble's letters were gone. So a draw that writes no depth is
 * moved a quarter of a PSP depth step to the side its test asks for: a tie passes, and what is a whole step
 * behind still fails (tests/test_depth_ties.c). */
#define TIE_BIAS 64   /* of the 24-bit depth buffer: 2^24 / 65535 / 4 */
static ID3D11RasterizerState *depth_tie(const psp_gpu_state *st, ID3D11RasterizerState *rs) {
    if (st->clear || !st->ztest || st->zwrite || (st->zfunc != 5 && st->zfunc != 7)) return rs;
    const int k = rs == g_rs ? 0 : rs == g_rs_cull_pos ? 1 : 2, farther = st->zfunc == 5;
    if (!g_rs_tie[k][farther]) {
        D3D11_RASTERIZER_DESC rd;
        ID3D11RasterizerState_GetDesc(rs, &rd);
        rd.DepthBias = farther ? -TIE_BIAS : TIE_BIAS;
        if (FAILED(ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_rs_tie[k][farther]))) { g_rs_tie[k][farther] = NULL; return rs; }
    }
    return g_rs_tie[k][farther];
}

static void draw_state(const psp_gpu_state *st, rt_entry *t, ID3D11DepthStencilView *dsv, ID3D11ShaderResourceView *srv,
                       const float uvs[2], ID3D11RasterizerState *rs) {
    vs_consts vc = { { (float)t->w, (float)t->h, uvs[0], uvs[1] } };
    cb_put(g_vcb, &g_vc_last, &g_vc_ok, &vc, sizeof vc);
    ps_consts pc;
    memset(&pc, 0, sizeof pc);
    pc.env[0] = (float)(st->env & 0xFF) / 255.0f;
    pc.env[1] = (float)((st->env >> 8) & 0xFF) / 255.0f;
    pc.env[2] = (float)((st->env >> 16) & 0xFF) / 255.0f;
    pc.tf[0] = (uint32_t)(st->tex != 0); pc.tf[1] = (uint32_t)st->tfunc;
    pc.tf[2] = (uint32_t)st->trgba; pc.tf[3] = (uint32_t)st->tdbl;
    pc.at[0] = (uint32_t)(st->atest && !st->clear); pc.at[1] = (uint32_t)st->afunc;
    pc.at[2] = st->aref; pc.at[3] = st->amask;
    pc.misc[0] = (uint32_t)st->clear;
    pc.misc[1] = (uint32_t)(st->fog && !st->clear);
    pc.fogc[0] = (float)(st->fog_color & 0xFF) / 255.0f;
    pc.fogc[1] = (float)((st->fog_color >> 8) & 0xFF) / 255.0f;
    pc.fogc[2] = (float)((st->fog_color >> 16) & 0xFF) / 255.0f;
    cb_put(g_pcb, &g_pc_last, &g_pc_ok, &pc, sizeof pc);

    int approx = 0;
    float bf[4];
    ID3D11BlendState *bs = blend_state(st, bf, &approx);
    if (approx) n_approx++;

    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &t->rtv, dsv);
    D3D11_VIEWPORT vp = { 0, 0, (float)(t->w * (uint32_t)g_s), (float)(t->h * (uint32_t)g_s), 0, 1 };
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &vp);
    D3D11_RECT sc = { st->sx0 * g_s, st->sy0 * g_s, (st->sx1 + 1) * g_s, (st->sy1 + 1) * g_s };
    ID3D11DeviceContext_RSSetScissorRects(g_ctx, 1, &sc);
    ID3D11DeviceContext_RSSetState(g_ctx, depth_tie(st, rs));
    ID3D11DeviceContext_OMSetBlendState(g_ctx, bs, bf, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, depth_state(st), 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, g_ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 1, 1, &g_pcb);
    if (srv) {
        ID3D11SamplerState *ss = sampler(g_tex_rep ? g_tex_rep - 1 != 1 : st->tex_linear || !st->through, st->tex_clamp_u, st->tex_clamp_v);
        ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &srv);
        ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 1, &ss);
        if (g_snap == SNAP_REC) snap_bound();                    /* the snapshot: what this draw really binds */
    }
}

static void draw_done(const psp_gpu_state *st, rt_entry *t, ID3D11ShaderResourceView *srv, float ymin, float ymax) {
    if (srv && g_view_rt) {                             /* unbind a target's view, so it can be drawn to */
        ID3D11ShaderResourceView *none = NULL;
        ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &none);
    }
    int y0 = (int)ymin - 1, y1 = (int)ymax + 2;
    if (y0 < st->sy0) y0 = st->sy0;
    if (y1 > st->sy1 + 1) y1 = st->sy1 + 1;
    if (y0 < y1) rows_mark(t, (uint32_t)y0, (uint32_t)y1);
    if (xverify()) xverify_owners();
}

static int d3d_draw(const psp_gpu_state *st, const psp_gpu_vertex *v, int nverts) {
    if ((st->fb_addr & 0x0F000000u) != 0x04000000u || !st->fb_stride || nverts <= 0) return 1;
    if (trace_on()) {
        float x0 = 1e9f, x1 = -1e9f, y0 = 1e9f, y1 = -1e9f;
        for (int i = 0; i < nverts; i++) {
            if (v[i].x < x0) x0 = v[i].x; if (v[i].x > x1) x1 = v[i].x;
            if (v[i].y < y0) y0 = v[i].y; if (v[i].y > y1) y1 = v[i].y;
        }
        fprintf(stderr, "draw: fb 0x%06X/%u fmt %d  %s  verts %d  box %.0f,%.0f-%.0f,%.0f  scissor %d,%d-%d,%d",
                vram_off(st->fb_addr), st->fb_stride, st->fb_fmt, st->clear ? "CLEAR" : "     ", nverts,
                x0, y0, x1, y1, st->sx0, st->sy0, st->sx1, st->sy1);
        if (st->clear) fprintf(stderr, "  which %u", st->clear_which);
        if (st->tex) fprintf(stderr, "  tex 0x%08X/%u psm %d %ux%u", st->tex_addr, st->tex_bufw, st->tex_psm, st->tex_w, st->tex_h);
        if (st->blend) fprintf(stderr, "  blend %d/%d eq %d", st->bsrc, st->bdst, st->beq);
        fprintf(stderr, "  mask %06X/%02X\n", st->mask_rgb, st->mask_a);
    }
    ID3D11DepthStencilView *dsv;
    ID3D11ShaderResourceView *srv;
    float uvs[2];
    rt_entry *t = draw_target(st, &dsv, &srv, uvs);
    if (!t) return 1;

    UINT bytes = (UINT)nverts * (UINT)sizeof(psp_gpu_vertex);
    if (bytes > VB_BYTES) return 1;
    D3D11_MAP mode = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (g_vb_pos + bytes > VB_BYTES) { g_vb_pos = 0; mode = D3D11_MAP_WRITE_DISCARD; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_vb, 0, mode, 0, &m))) return 1;
    memcpy((uint8_t *)m.pData + g_vb_pos, v, bytes);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_vb, 0);
    UINT stride = sizeof(psp_gpu_vertex), vboff = g_vb_pos;
    g_vb_pos += bytes;

    draw_state(st, t, dsv, srv, uvs, g_rs);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, g_layout);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetVertexBuffers(g_ctx, 0, 1, &g_vb, &stride, &vboff);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs, NULL, 0);
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 1, &g_vcb);
    ID3D11DeviceContext_Draw(g_ctx, (UINT)nverts, 0);

    float ymin = 1e9f, ymax = -1e9f;
    for (int i = 0; i < nverts; i++) { if (v[i].y < ymin) ymin = v[i].y; if (v[i].y > ymax) ymax = v[i].y; }
    draw_done(st, t, srv, ymin, ymax);
    n_draws++;
    n_tris += (uint64_t)nverts / 3;
    return 0;
}

static int d3d_draw_tl(const psp_gpu_state *st, const psp_gpu_tl *tl) {
    if (!g_tlvs || tl->nidx <= 0) return 1;
    const UINT vb = tl->vbytes, ib = (UINT)tl->nidx * 4u;
    if (vb > TLVB_BYTES || ib > TLIB_BYTES) return 1;
    ID3D11DepthStencilView *dsv;
    ID3D11ShaderResourceView *srv;
    float uvs[2];
    rt_entry *t = draw_target(st, &dsv, &srv, uvs);
    if (!t) return 1;

    if (g_tlvb_dyn) {
        D3D11_MAP vmode = D3D11_MAP_WRITE_NO_OVERWRITE;
        if (g_tlvb_fresh || g_tlvb_pos + vb > TLVB_BYTES) { g_tlvb_pos = 0; vmode = D3D11_MAP_WRITE_DISCARD; g_tlvb_fresh = 0; }
        D3D11_MAPPED_SUBRESOURCE vm;
        if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_tlvb, 0, vmode, 0, &vm))) return 1;
        memcpy((uint8_t *)vm.pData + g_tlvb_pos, tl->vdata, vb);
        ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_tlvb, 0);
    } else {
        if (g_tlvb_pos + vb > TLVB_BYTES) g_tlvb_pos = 0;
        D3D11_BOX box = { g_tlvb_pos, 0, 0, g_tlvb_pos + vb, 1, 1 };
        ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)g_tlvb, 0, &box, tl->vdata, 0, 0);
    }
    const UINT vfirst = g_tlvb_pos;
    g_tlvb_pos += vb;
    D3D11_MAP mode = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (g_tlib_pos + ib > TLIB_BYTES) { g_tlib_pos = 0; mode = D3D11_MAP_WRITE_DISCARD; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_tlib, 0, mode, 0, &m))) return 1;
    memcpy((uint8_t *)m.pData + g_tlib_pos, tl->idx, ib);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_tlib, 0);
    const UINT ifirst = g_tlib_pos;
    g_tlib_pos += ib;

    tl_consts tc;
    memcpy(tc.u, tl->u, sizeof tc.u);
    memcpy(tc.i, tl->i, sizeof tc.i);
    tc.i[4 * PSP_TL_I_LAYOUT0 + 1] += (int32_t)vfirst;
    cb_put(g_tlcb, &g_tc_last, &g_tc_ok, &tc, sizeof tc);

    draw_state(st, t, dsv, srv, uvs, tl->cull == 1 ? g_rs_cull_pos : tl->cull == 2 ? g_rs_cull_neg : g_rs);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_IASetIndexBuffer(g_ctx, g_tlib, DXGI_FORMAT_R32_UINT, 0);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_tlvs, NULL, 0);
    ID3D11Buffer *cbs[4] = { g_vcb, NULL, NULL, g_tlcb };
    ID3D11DeviceContext_VSSetConstantBuffers(g_ctx, 0, 4, cbs);
    ID3D11DeviceContext_VSSetShaderResources(g_ctx, 2, 1, &g_tlsrv);
    ID3D11DeviceContext_DrawIndexed(g_ctx, (UINT)tl->nidx, ifirst / 4u, 0);

    draw_done(st, t, srv, (float)st->sy0, (float)st->sy1);
    n_draws++;
    n_tl_draws++;
    n_tris += (uint64_t)tl->nidx / 3;
    return 0;
}

static void d3d_sync_vram(uint32_t addr, uint32_t bytes) {
    if ((addr & 0x0F000000u) != 0x04000000u) return;
    uint32_t a0 = vram_off(addr), a1 = a0 + bytes;
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && g_rt[i].dirty && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
            {
                static int log = -1, logged;
                if (log < 0) log = getenv("PSP2I_RB_LOG") != NULL;
                if (log && logged++ < 40)
                    fprintf(stderr, "sync readback: range 0x%06X+0x%X; target 0x%06X/%u fmt %d rows %u-%u (flip %llu)\n",
                            a0, bytes, g_rt[i].off, g_rt[i].stride, g_rt[i].fmt, g_rt[i].dy0, g_rt[i].dy1,
                            (unsigned long long)frame_no());
                g_rb_reason = 5; rt_readback(&g_rt[i]);
            }
}

static void d3d_vram_written(uint32_t addr, uint32_t bytes) {
    if ((addr & 0x0F000000u) != 0x04000000u) return;
    uint32_t a0 = vram_off(addr), a1 = a0 + bytes;
    for (int i = 0; i < MAX_RT; i++)
        if (g_rt[i].used && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
            g_rt[i].check_frame = (uint64_t)-1;
}

static void d3d_cpu_access(uint32_t off, uint32_t size) {
    const uint32_t a0 = off, a1 = off + size > VRAM_SIZE ? VRAM_SIZE : off + size;
    if (a0 >= a1) return;
    const uint32_t p0 = a0 >> PG_SHIFT, p1 = (a1 - 1) >> PG_SHIFT;
    int dirty = 0, armed = 0;
    for (uint32_t p = p0; p <= p1; p++) { dirty |= g_pg_dirty[p]; armed |= g_pg_armed[p]; }
    if (!dirty && !armed) return;
    const uint32_t q0 = p0 << PG_SHIFT, q1 = (p1 + 1) << PG_SHIFT;
    if (dirty) {
        for (int i = 0; i < MAX_RT; i++)
            if (g_rt[i].used && g_rt[i].dirty && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
                { g_rb_reason = 6; rt_readback(&g_rt[i]); g_rt[i].check_frame = (uint64_t)-1; }
        memset(g_pg_dirty + p0, 0, p1 - p0 + 1);
        for (int i = 0; i < MAX_RT; i++) {
            const rt_entry *t = &g_rt[i];
            if (!t->used || !t->dirty) continue;
            uint32_t d0 = row_addr(t, t->dy0), d1 = row_addr(t, t->dy1);
            if (d0 < q0) d0 = q0;
            if (d1 > q1) d1 = q1;
            pages_set(g_pg_dirty, d0, d1);
        }
    }
    if (armed) {
        for (int i = 0; i < MAX_RT; i++)
            if (g_rt[i].used && overlaps(a0, a1, g_rt[i].off, rt_end(&g_rt[i])))
                g_rt[i].check_frame = (uint64_t)-1;
        memset(g_pg_armed + p0, 0, p1 - p0 + 1);
        for (int i = 0; i < MAX_RT; i++) {
            const rt_entry *t = &g_rt[i];
            if (!t->used || t->check_frame == (uint64_t)-1) continue;
            uint32_t d0 = t->off, d1 = rt_end(t);
            if (d0 < q0) d0 = q0;
            if (d1 > q1) d1 = q1;
            pages_set(g_pg_armed, d0, d1);
        }
    }
}

/* Scale > 1: a copy of the displayed target's visible part at full size, for
 * the window (the target itself is drawn into again for the next frame). */
static void d3d11_keep_hd(rt_entry *t, uint32_t w, uint32_t h) {
    const uint32_t W = w * (uint32_t)g_s, H = h * (uint32_t)g_s;
    if (g_hd_tex && (g_hd_w != W || g_hd_h != H)) {
        ID3D11ShaderResourceView_Release(g_hd_srv); ID3D11Texture2D_Release(g_hd_tex);
        g_hd_srv = NULL; g_hd_tex = NULL;
    }
    if (!g_hd_tex) {
        D3D11_TEXTURE2D_DESC d;
        memset(&d, 0, sizeof d);
        d.Width = W; d.Height = H; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R8G8B8A8_UNORM; d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_hd_tex))) { g_hd_w = g_hd_h = 0; return; }
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g_hd_tex, NULL, &g_hd_srv);
    }
    D3D11_BOX box = { 0, 0, 0, W, H, 1 };
    ID3D11DeviceContext_CopySubresourceRegion(g_ctx, (ID3D11Resource *)g_hd_tex, 0, 0, 0, 0, (ID3D11Resource *)t->tex, 0, &box);
    g_hd_w = W; g_hd_h = H;
}

int d3d11_hd_frame(void **srv, int *w, int *h) {
    if (g_s < 2 || !g_hd_srv || !g_hd_w || !g_shared) return 0;
    *srv = g_hd_srv; *w = (int)g_hd_w; *h = (int)g_hd_h;
    return 1;
}

#define PRESENT_RING 3
static ID3D11Texture2D *g_present[PRESENT_RING];
static uint32_t g_present_w[PRESENT_RING];
static int g_present_fmt[PRESENT_RING], g_present_pending[PRESENT_RING];
static uint64_t g_present_seq[PRESENT_RING], g_present_next;
static int g_present_head;
static uint64_t n_present_async, n_present_vram, n_present_kept, n_present_hd;

int d3d11_present(uint32_t addr, uint32_t stride, int fmt, uint32_t *out, int w, int h) {
    if (g_snap && g_dev) snap_present(addr, stride, fmt, w, h);
    if (!g_dev || (addr & 0x0F000000u) != 0x04000000u) return 0;
    rt_entry *t = rt_find(vram_off(addr), stride, fmt);
    const int ahead = t && t->dirty && t->stride == stride && t->fmt == fmt && t->w >= (uint32_t)w;
    if (ahead) {
        const int k = g_present_head;
        g_present_head = (g_present_head + 1) % PRESENT_RING;
        if (g_present[k] && g_present_w[k] != t->w) { ID3D11Texture2D_Release(g_present[k]); g_present[k] = NULL; }
        if (g_s > 1 && g_shared) {
            /* Above 1x the window shows this full-size copy (d3d11_hd_frame,
             * present_frame_hd) with the overlay drawn over it (main.c), so
             * the frame is shown now. Waiting for a 480x272 copy to reach the
             * CPU as well kept the last picture whenever the GPU was busy: in
             * the battle shop's doorway on about half the vblanks, while the
             * counter still said 52. */
            d3d11_keep_hd(t, (uint32_t)w, (uint32_t)h);
            if (g_hd_w) {
                g_present_head = k;                     /* the ring slot stays free */
                n_present_hd++;
                return 1;
            }
        }
        if (g_s > 1) rt_to_twin(t, 0, (uint32_t)h);     /* the 480x272 copy for the CPU */
        if (!g_present[k]) {
            D3D11_TEXTURE2D_DESC d;
            ID3D11Texture2D_GetDesc(rt_cpu_tex(t), &d);
            d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &g_present[k]))) return 0;
            g_present_w[k] = t->w;
        }
        D3D11_BOX box = { 0, 0, 0, (UINT)w, (UINT)h, 1 };
        ID3D11DeviceContext_CopySubresourceRegion(g_ctx, (ID3D11Resource *)g_present[k], 0, 0, 0, 0,
                                                  (ID3D11Resource *)rt_cpu_tex(t), 0, &box);
        ID3D11DeviceContext_Flush(g_ctx);
        g_present_fmt[k] = fmt;
        g_present_pending[k] = 1;
        g_present_seq[k] = ++g_present_next;
    } else {
        for (int k = 0; k < PRESENT_RING; k++) g_present_pending[k] = 0;
        g_hd_w = g_hd_h = 0;                            /* the window shows the CPU's frame */
        n_present_vram++;
        return 0;
    }
    int shown = 2;
    for (int pass = 0; pass < PRESENT_RING; pass++) {
        int best = -1;
        for (int k = 0; k < PRESENT_RING; k++)
            if (g_present_pending[k] == 1 && (best < 0 || g_present_seq[k] > g_present_seq[best])) best = k;
        if (best < 0) break;
        D3D11_MAPPED_SUBRESOURCE m;
        static int verify = -1;
        if (verify < 0) verify = getenv("PSP2I_PRESENT_VERIFY") != NULL;
        HRESULT hr = ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_present[best], 0, D3D11_MAP_READ,
                                             verify ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
        if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
            g_present_pending[best] = 2;
            continue;
        }
        if (FAILED(hr)) break;

        const int f = g_present_fmt[best];
        static uint32_t lut[4][3][256];
        static int lut_ready;
        if (!lut_ready) {
            for (int fm = 0; fm < 4; fm++)
                for (uint32_t c = 0; c < 256; c++) {
                    uint32_t r, g, b;
                    switch (fm) {
                    case 0:  r = (c >> 3) * 255 / 31; g = (c >> 2) * 255 / 63; b = (c >> 3) * 255 / 31; break;
                    case 1:  r = g = b = (c >> 3) * 255 / 31; break;
                    case 2:  r = g = b = (c >> 4) * 17; break;
                    default: r = g = b = c; break;
                    }
                    lut[fm][0][c] = 0xFF000000u | (r << 16);
                    lut[fm][1][c] = g << 8;
                    lut[fm][2][c] = b;
                }
            lut_ready = 1;
        }
        const uint32_t (*L)[256] = lut[f & 3];
        for (int y = 0; y < h; y++) {
            const uint32_t *src = (const uint32_t *)((const uint8_t *)m.pData + (size_t)y * m.RowPitch);
            uint32_t *dst = out + (size_t)y * (size_t)w;
            for (int x = 0; x < w; x++) {
                const uint32_t c = src[x];
                dst[x] = L[0][c & 0xFF] | L[1][(c >> 8) & 0xFF] | L[2][(c >> 16) & 0xFF];
            }
        }
        ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_present[best], 0);
        const uint64_t s = g_present_seq[best];
        for (int k = 0; k < PRESENT_RING; k++) if (g_present_pending[k] && g_present_seq[k] <= s) g_present_pending[k] = 0;
        shown = 1;
        n_present_async++;
        break;
    }
    for (int k = 0; k < PRESENT_RING; k++) if (g_present_pending[k] == 2) g_present_pending[k] = 1;
    if (shown == 2) n_present_kept++;
    return shown;
}

/* ---- The snapshot key (STATUS 6aa). main.c calls d3d11_snapshot_request when the
 * player presses F11 because menus or text look corrupted. Nothing
 * happens until then but the test of g_snap in texture_view and d3d11_present. Then:
 * the next whole game frame is recorded. Every texture it draws is listed once per
 * distinct (cache key, memory hash) with its cache entry, and is checked against PSP
 * memory at that very draw: the memory hash, the GPU copy read back against a fresh
 * decode (exactly), a 4x upscale against xBR of the fresh decode, a glyph sheet's
 * GPU 4x against the same passes run on the fresh decode, a pack image's id against
 * a new lookup. Whatever differs is written as PNGs (the GPU's copy and memory's).
 * When the frame is shown, its full-size picture is saved, then the cache counts and
 * memory, and the folder is reported back (main.c: a notice and a log line). */
#define SNAP_BUDGET   (190ull << 20)                 /* PNG bytes in one snapshot */
static uint64_t g_snap_budget = SNAP_BUDGET;       /* (the test lowers it: d3d11_test_snap_budget) */
#define SNAP_MAX_ROWS 4096
#define SNAP_TIMEOUT  600                            /* presents (vblanks) to wait for the frame to end */
typedef struct {
    int kind;                                        /* 0 a cached texture, 1 a render target */
    uint64_t key, hash;                              /* kind 0: the cache key and the memory hash at the draw */
    int rt; uint32_t addr; int psm;                  /* kind 1 */
    int first, draws, differ;
    char *text;                                      /* SNAP_TEXT bytes */
    char *bound;                                     /* what its first draw bound (snap_bound) */
    char *dropped;                                   /* its level pictures dropped for the budget */
    int bound_other, mips_done, mip_differ;          /* later draws that bound something else; levels written; levels that differ */
} snap_row;
#define SNAP_TEXT 16384
/* The draw texture_view just recorded, for snap_bound when draw_state binds it */
typedef struct {
    int pending, row, kind, pack_id, rt;             /* row: index in g_snap_rows, -1 not listed */
    ID3D11ShaderResourceView *expect;                /* what texture_view gave */
    ID3D11ShaderResourceView *srv, *xsrv, *pack;     /* the cache entry's views and its pack image's (kind 0) */
    ID3D11Texture2D *tex, *xtex, *pack_tex;
    int scaled;                                      /* tex holds the CPU's 4x copy */
} snap_cur;
static snap_cur g_snap_cur;
/* Mip level pictures (snap_mips) wait here until the frame ends; when they would pass the budget the
 * smallest are dropped first. */
typedef struct { int row; char name[64]; uint8_t *rgba; uint32_t w, h; uint64_t bytes; } snap_pic;
static snap_pic *g_snap_pics;
static int g_snap_npics, g_snap_cpics, g_snap_pics_dropped, g_snap_n_mipdiff, g_snap_n_bound_other;
static uint64_t g_snap_pics_bytes, g_snap_pics_dropped_bytes, g_snap_pics_written;
static char g_snap_dir[600];
static d3d11_snapshot_done_fn g_snap_done;
static uint64_t g_snap_flip, g_snap_key_flip;       /* the frame recorded; the frame the key came in */
static int g_snap_presents, g_snap_draws, g_snap_tdraws;
static FILE *g_snap_dl;                              /* draws.txt */
static uint64_t g_snap_png, g_snap_t0;
static snap_row *g_snap_rows;
static int g_snap_nrows, g_snap_lost_rows, g_snap_ndiff, g_snap_nskip;
static int g_snap_n_hash, g_snap_n_px, g_snap_n_up, g_snap_n_glyph, g_snap_n_pack;

static uint32_t snap_crc_table[256];
static uint32_t snap_crc(uint32_t c, const uint8_t *p, size_t n) {
    if (!snap_crc_table[1])
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t v = i;
            for (int k = 0; k < 8; k++) v = v & 1 ? 0xEDB88320u ^ (v >> 1) : v >> 1;
            snap_crc_table[i] = v;
        }
    c = ~c;
    for (size_t i = 0; i < n; i++) c = snap_crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return ~c;
}
typedef struct { FILE *f; uint32_t crc, a, b; size_t total, block; } snap_pngw;
static void spw_put(snap_pngw *w, const void *p, size_t n) { fwrite(p, 1, n, w->f); w->crc = snap_crc(w->crc, (const uint8_t *)p, n); }
static void spw_be32(FILE *f, uint32_t v) { const uint8_t x[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v }; fwrite(x, 1, 4, f); }
static void spw_raw(snap_pngw *w, const uint8_t *p, size_t n) {   /* zlib "stored" blocks of the scanlines */
    while (n) {
        if (!w->block) {
            const size_t bn = w->total > 65535 ? 65535 : w->total;
            const uint8_t hd[5] = { (uint8_t)(w->total == bn), (uint8_t)bn, (uint8_t)(bn >> 8), (uint8_t)~bn, (uint8_t)(~bn >> 8) };
            spw_put(w, hd, 5);
            w->block = bn;
        }
        const size_t k = n < w->block ? n : w->block;
        for (size_t i = 0; i < k; i++) { w->a = (w->a + p[i]) % 65521; w->b = (w->b + w->a) % 65521; }
        spw_put(w, p, k);
        p += k; n -= k; w->block -= k; w->total -= k;
    }
}
/* An RGBA8 PNG (uncompressed deflate: simple and exact); its size in bytes, 0 on failure. */
static uint64_t snap_png(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h, int opaque) {
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
    fwrite(sig, 1, 8, f);
    snap_pngw pw = { f, 0, 1, 0, 0, 0 };
    const uint8_t ihdr[13] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                               (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 6, 0, 0, 0 };
    spw_be32(f, 13); pw.crc = 0; spw_put(&pw, "IHDR", 4); spw_put(&pw, ihdr, 13); spw_be32(f, pw.crc);
    const size_t raw = (size_t)h * (1 + (size_t)w * 4), blocks = raw / 65535 + 1;
    spw_be32(f, (uint32_t)(2 + raw + blocks * 5 + 4));
    pw.crc = 0; pw.total = raw; pw.block = 0;
    spw_put(&pw, "IDAT", 4);
    const uint8_t zh[2] = { 0x78, 0x01 };
    spw_put(&pw, zh, 2);
    uint8_t *line = (uint8_t *)malloc((size_t)w * 4 + 1);
    if (!line) { fclose(f); remove(path); return 0; }
    for (uint32_t y = 0; y < h; y++) {
        line[0] = 0;
        memcpy(line + 1, rgba + (size_t)y * w * 4, (size_t)w * 4);
        if (opaque) for (uint32_t x = 0; x < w; x++) line[1 + x * 4 + 3] = 0xFF;
        spw_raw(&pw, line, (size_t)w * 4 + 1);
    }
    free(line);
    const uint32_t ad = (pw.b << 16) | pw.a;
    const uint8_t adb[4] = { (uint8_t)(ad >> 24), (uint8_t)(ad >> 16), (uint8_t)(ad >> 8), (uint8_t)ad };
    spw_put(&pw, adb, 4);
    spw_be32(f, pw.crc);
    spw_be32(f, 0); pw.crc = 0; spw_put(&pw, "IEND", 4); spw_be32(f, pw.crc);
    const long size = ftell(f);
    const int bad = ferror(f);
    fclose(f);
    return bad || size <= 0 ? 0 : (uint64_t)size;
}
static uint64_t snap_png_size(uint32_t w, uint32_t h) { const uint64_t raw = (uint64_t)h * (1 + (uint64_t)w * 4); return raw + (raw / 65535 + 1) * 5 + 64; }

/* Mip level `level` of an RGBA8 texture, read back (waits for the GPU); w x h, or NULL. */
static uint8_t *snap_read_level(ID3D11Texture2D *src, UINT level, uint32_t *pw, uint32_t *ph) {
    *pw = *ph = 0;
    if (!src) return NULL;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(src, &d);
    if (d.Format != DXGI_FORMAT_R8G8B8A8_UNORM || d.SampleDesc.Count != 1 || level >= d.MipLevels) return NULL;
    d.Width = d.Width >> level ? d.Width >> level : 1;
    d.Height = d.Height >> level ? d.Height >> level : 1;
    d.MipLevels = 1; d.ArraySize = 1; d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ; d.MiscFlags = 0;
    ID3D11Texture2D *stg = NULL;
    if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, &stg))) return NULL;
    ID3D11DeviceContext_CopySubresourceRegion(g_ctx, (ID3D11Resource *)stg, 0, 0, 0, 0, (ID3D11Resource *)src, level, NULL);
    uint8_t *out = (uint8_t *)malloc((size_t)d.Width * d.Height * 4);
    D3D11_MAPPED_SUBRESOURCE m;
    if (out && SUCCEEDED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)stg, 0, D3D11_MAP_READ, 0, &m))) {
        for (uint32_t y = 0; y < d.Height; y++)
            memcpy(out + (size_t)y * d.Width * 4, (const uint8_t *)m.pData + (size_t)y * m.RowPitch, (size_t)d.Width * 4);
        ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)stg, 0);
        *pw = d.Width; *ph = d.Height;
    } else { free(out); out = NULL; }
    ID3D11Texture2D_Release(stg);
    return out;
}
static uint8_t *snap_read(ID3D11Texture2D *src, uint32_t *pw, uint32_t *ph) { return snap_read_level(src, 0, pw, ph); }

/* s (sw x sh RGBA8) box-filtered to dw x dh: each output pixel is the area-weighted mean of the source
 * pixels it covers (a plain 2x2 mean when a side halves exactly), straight alpha, rounded. */
static uint8_t *snap_box(const uint8_t *s, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh) {
    float *tmp = (float *)malloc((size_t)dw * sh * 4 * sizeof(float));
    uint8_t *out = (uint8_t *)malloc((size_t)dw * dh * 4);
    if (!tmp || !out) { free(tmp); free(out); return NULL; }
    for (uint32_t x = 0; x < dw; x++) {                          /* across */
        const double x0 = (double)x * sw / dw, x1 = (double)(x + 1) * sw / dw;
        for (uint32_t y = 0; y < sh; y++) {
            double acc[4] = { 0, 0, 0, 0 };
            for (uint32_t i = (uint32_t)x0; i < sw && (double)i < x1; i++) {
                const double a = i > x0 ? i : x0, b = i + 1.0 < x1 ? i + 1.0 : x1, wgt = b - a;
                const uint8_t *p = s + ((size_t)y * sw + i) * 4;
                for (int c = 0; c < 4; c++) acc[c] += wgt * p[c];
            }
            for (int c = 0; c < 4; c++) tmp[((size_t)y * dw + x) * 4 + c] = (float)(acc[c] / (x1 - x0));
        }
    }
    for (uint32_t y = 0; y < dh; y++) {                          /* down */
        const double y0 = (double)y * sh / dh, y1 = (double)(y + 1) * sh / dh;
        for (uint32_t x = 0; x < dw; x++) {
            double acc[4] = { 0, 0, 0, 0 };
            for (uint32_t j = (uint32_t)y0; j < sh && (double)j < y1; j++) {
                const double a = j > y0 ? j : y0, b = j + 1.0 < y1 ? j + 1.0 : y1, wgt = b - a;
                for (int c = 0; c < 4; c++) acc[c] += wgt * tmp[((size_t)j * dw + x) * 4 + c];
            }
            for (int c = 0; c < 4; c++) {
                const double v = acc[c] / (y1 - y0) + 0.5;
                out[((size_t)y * dw + x) * 4 + c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
            }
        }
    }
    free(tmp);
    return out;
}

/* A mip level against the CPU's box of the level above it: the largest channel difference, the mean one, and
 * the pixels with a channel off by more than SNAP_MIP_FAR. The GPU's GenerateMips filter is not specified to
 * match a box exactly (odd sizes, rounding), so the level DIFFERS only when more than 1% of its pixels are far off. */
#define SNAP_MIP_FAR 24
static int snap_mip_cmp(const uint8_t *g, const uint8_t *c, uint32_t w, uint32_t h, int *maxd, double *mean, uint64_t *nfar) {
    uint64_t sum = 0, n = (uint64_t)w * h;
    *maxd = 0; *nfar = 0;
    for (uint64_t i = 0; i < n; i++) {
        int m = 0;
        for (int k = 0; k < 4; k++) {
            const int d = abs((int)g[i * 4 + k] - (int)c[i * 4 + k]);
            sum += (uint64_t)d;
            if (d > m) m = d;
        }
        if (m > *maxd) *maxd = m;
        if (m > SNAP_MIP_FAR) (*nfar)++;
    }
    *mean = n ? (double)sum / (double)(n * 4) : 0.0;
    return *nfar * 100 > n;                                       /* over 1% */
}

/* How many pixels differ (and the first one), or -1 when the sizes differ / a side is missing. */
static long snap_cmp(const uint8_t *a, uint32_t aw, uint32_t ah, const uint8_t *b, uint32_t bw, uint32_t bh, uint32_t *fx, uint32_t *fy) {
    if (!a || !b || aw != bw || ah != bh) return -1;
    long n = 0;
    for (uint32_t y = 0; y < ah; y++)
        for (uint32_t x = 0; x < aw; x++) {
            const size_t i = ((size_t)y * aw + x) * 4;
            if (memcmp(a + i, b + i, 4)) { if (!n) { *fx = x; *fy = y; } n++; }
        }
    return n;
}

static void snap_cat(char *out, size_t cap, const char *fmt, ...) {
    const size_t n = strlen(out);
    if (n + 1 >= cap) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(out + n, cap - n, fmt, ap);
    va_end(ap);
}

static uint64_t g_snap_reserve;                     /* PNG bytes kept for the screenshot until it is written */

static int g_snap_pics_early;                       /* dropped while the frame was recorded (more than twice the budget waiting) */
static void snap_pic_drop(int i, int early) {
    g_snap_pics_bytes -= g_snap_pics[i].bytes;
    g_snap_pics_dropped++;
    g_snap_pics_early += early;
    g_snap_pics_dropped_bytes += g_snap_pics[i].bytes;
    if (g_snap_pics[i].row >= 0 && g_snap_pics[i].row < g_snap_nrows) {
        snap_row *r = &g_snap_rows[g_snap_pics[i].row];
        const size_t have = r->dropped ? strlen(r->dropped) : 0, add = strlen(g_snap_pics[i].name) + 2;
        char *d = (char *)realloc(r->dropped, have + add + 1);
        if (d) { snprintf(d + have, add + 1, " %s", g_snap_pics[i].name); r->dropped = d; }
    }
    free(g_snap_pics[i].rgba);
    g_snap_pics[i] = g_snap_pics[--g_snap_npics];
}
/* The waiting level pictures cut to what the budget has left (while recording: to twice that, to bound the
 * memory they hold), the smallest dropped first. */
static void snap_pics_fit(int recording) {
    const uint64_t used = g_snap_png + g_snap_reserve, left = (used < g_snap_budget ? g_snap_budget - used : 0) * (recording ? 2 : 1);
    while (g_snap_npics && g_snap_pics_bytes > left) {
        int s = 0;
        for (int i = 1; i < g_snap_npics; i++)
            if (g_snap_pics[i].bytes < g_snap_pics[s].bytes || (g_snap_pics[i].bytes == g_snap_pics[s].bytes && g_snap_pics[i].row > g_snap_pics[s].row)) s = i;
        snap_pic_drop(s, recording);
    }
}
/* rgba (taken over) waits to be written at the frame's end as <name>. */
static void snap_pic_add(int row, const char *name, uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rgba) return;
    if (g_snap_npics == g_snap_cpics) {
        const int c = g_snap_cpics ? g_snap_cpics * 2 : 256;
        snap_pic *p = (snap_pic *)realloc(g_snap_pics, (size_t)c * sizeof *p);
        if (!p) { free(rgba); return; }
        g_snap_pics = p; g_snap_cpics = c;
    }
    snap_pic *p = &g_snap_pics[g_snap_npics++];
    p->row = row; p->rgba = rgba; p->w = w; p->h = h; p->bytes = snap_png_size(w, h);
    snprintf(p->name, sizeof p->name, "%s", name);
    g_snap_pics_bytes += p->bytes;
    snap_pics_fit(1);
}
/* At the frame's end, after the screenshot: what fits, written. */
static void snap_pics_write(void) {
    snap_pics_fit(0);
    for (int i = 0; i < g_snap_npics; i++) {
        char path[700];
        snprintf(path, sizeof path, "%s\\%s", g_snap_dir, g_snap_pics[i].name);
        const uint64_t n = snap_png(path, g_snap_pics[i].rgba, g_snap_pics[i].w, g_snap_pics[i].h, 0);
        g_snap_png += n;
        g_snap_pics_written += n;
        if (!n && g_snap_pics[i].row >= 0 && g_snap_pics[i].row < g_snap_nrows)
            snap_cat(g_snap_rows[g_snap_pics[i].row].text, SNAP_TEXT, "    %s: the PNG failed to write\n", g_snap_pics[i].name);
        free(g_snap_pics[i].rgba);
    }
    free(g_snap_pics);
    g_snap_pics = NULL;
    g_snap_npics = g_snap_cpics = 0;
    g_snap_pics_bytes = 0;
}

static void snap_save(char *text, size_t cap, int row, const char *what, const uint8_t *rgba, uint32_t w, uint32_t h) {
    if (!rgba || !w || !h) return;
    if (g_snap_png + g_snap_reserve + snap_png_size(w, h) > g_snap_budget) { snap_cat(text, cap, " [%s not saved: the snapshot's %u MB are used]", what, (unsigned)(g_snap_budget >> 20)); return; }
    char name[64], path[700];
    snprintf(name, sizeof name, "%04d_%s.png", row, what);
    snprintf(path, sizeof path, "%s\\%s", g_snap_dir, name);
    const uint64_t n = snap_png(path, rgba, w, h, 0);
    g_snap_png += n;
    snap_cat(text, cap, " %s", n ? name : "(a PNG failed to write)");
}

static const char *snap_psm(int psm) {
    static const char *const N[11] = { "5650", "5551", "4444", "8888", "CLUT4", "CLUT8", "CLUT16", "CLUT32", "DXT1", "DXT3", "DXT5" };
    return psm >= 0 && psm <= 10 ? N[psm] : "?";
}

static void snap_start(void) {
    CreateDirectoryA(g_snap_dir, NULL);
    char path[700];
    snprintf(path, sizeof path, "%s\\draws.txt", g_snap_dir);
    g_snap_dl = fopen(path, "w");
    if (g_snap_dl) fprintf(g_snap_dl, "Every textured draw of game frame %llu in order, with its row in textures.txt.\n",
                           (unsigned long long)frame_no());
    g_snap_rows = (snap_row *)calloc(SNAP_MAX_ROWS, sizeof *g_snap_rows);
    g_snap_nrows = g_snap_lost_rows = g_snap_ndiff = g_snap_nskip = 0;
    g_snap_n_hash = g_snap_n_px = g_snap_n_up = g_snap_n_glyph = g_snap_n_pack = 0;
    g_snap_draws = g_snap_tdraws = 0;
    g_snap_png = 0;
    g_snap_reserve = snap_png_size(480u * (uint32_t)g_s, 272u * (uint32_t)g_s);
    g_snap_npics = 0; g_snap_pics_bytes = 0; g_snap_pics_dropped = 0; g_snap_pics_early = 0; g_snap_pics_dropped_bytes = 0; g_snap_pics_written = 0;
    g_snap_n_mipdiff = g_snap_n_bound_other = 0;
    memset(&g_snap_cur, 0, sizeof g_snap_cur);
    g_snap_presents = 0;
    g_snap_flip = frame_no();
    g_snap = SNAP_REC;
}

static void snap_before(void) {
    if (g_snap == SNAP_ARMED && frame_no() != g_snap_key_flip) snap_start();
    else if (g_snap == SNAP_REC && frame_no() != g_snap_flip) g_snap = SNAP_ENDED;   /* the recorded frame is over */
}

static snap_row *snap_new_row(int kind) {
    if (!g_snap_rows || g_snap_nrows >= SNAP_MAX_ROWS) { g_snap_lost_rows++; return NULL; }
    snap_row *r = &g_snap_rows[g_snap_nrows++];
    memset(r, 0, sizeof *r);
    r->kind = kind;
    r->first = g_snap_tdraws;
    r->draws = 1;
    r->text = (char *)calloc(1, SNAP_TEXT);
    return r;
}

static void snap_record_rt(const psp_gpu_state *st, rt_entry *target, ID3D11ShaderResourceView *srv) {
    int ri = -1;
    const int self = srv && srv == g_scratch_srv;
    if (self && target) ri = (int)(target - g_rt);
    for (int i = 0; i < MAX_RT && ri < 0; i++) if (g_rt[i].used && g_rt[i].srv == srv) ri = i;
    memset(&g_snap_cur, 0, sizeof g_snap_cur);
    g_snap_cur.pending = 1; g_snap_cur.row = -1; g_snap_cur.kind = 1; g_snap_cur.rt = ri; g_snap_cur.pack_id = -1;
    g_snap_cur.expect = srv;
    for (int i = 0; i < g_snap_nrows; i++) {
        snap_row *r = &g_snap_rows[i];
        if (r->kind == 1 && r->rt == ri && r->addr == st->tex_addr && r->psm == st->tex_psm) {
            g_snap_cur.row = i;
            r->draws++;
            if (g_snap_dl) fprintf(g_snap_dl, "draw %d: row %d (render target)\n", g_snap_tdraws, i + 1);
            return;
        }
    }
    snap_row *r = snap_new_row(1);
    if (!r) return;
    g_snap_cur.row = g_snap_nrows - 1;
    r->rt = ri; r->addr = st->tex_addr; r->psm = st->tex_psm;
    char *t = r->text;
    const size_t cap = SNAP_TEXT;
    snap_cat(t, cap, "tex 0x%08X %s swz %d %ux%u bufw %u\n", st->tex_addr, snap_psm(st->tex_psm), st->tex_swz, st->tex_w, st->tex_h, st->tex_bufw);
    if (ri >= 0) {
        const rt_entry *o = &g_rt[ri];
        snap_cat(t, cap, "    drawn from: render target 0x%06X stride %u fmt %d, %ux%u at %dx scale, %u rows, %s rows %u-%u%s\n",
                 o->off, o->stride, o->fmt, o->w, o->h, g_s, o->rows, o->dirty ? "GPU newer than memory:" : "in step with memory;",
                 o->dy0, o->dy1, self ? " (a copy: the target is the one being drawn)" : "");
    } else snap_cat(t, cap, "    drawn from: a render target's view (not found among the targets now)\n");
    snap_cat(t, cap, "    not compared with memory: a target's pixels live on the GPU and reach memory only when read back\n");
    if (g_snap_dl) fprintf(g_snap_dl, "draw %d: row %d (render target)\n", g_snap_tdraws, g_snap_nrows);
}

static void snap_record_in(const psp_gpu_state *st, rt_entry *target, ID3D11ShaderResourceView *srv);
static void snap_record(const psp_gpu_state *st, rt_entry *target, ID3D11ShaderResourceView *srv) {
    if (g_snap != SNAP_REC) return;
    LARGE_INTEGER a, b, fq;
    QueryPerformanceCounter(&a);
    snap_record_in(st, target, srv);
    QueryPerformanceCounter(&b);
    QueryPerformanceFrequency(&fq);
    g_snap_t0 += (uint64_t)((b.QuadPart - a.QuadPart) * 1000 / fq.QuadPart);   /* ms the checks stalled the frame */
}
static void snap_record_in(const psp_gpu_state *st, rt_entry *target, ID3D11ShaderResourceView *srv) {
    const int rep = g_tex_rep, view_rt = g_view_rt;          /* the draw still needs these */
    g_snap_tdraws++;
    if (view_rt) { snap_record_rt(st, target, srv); return; }
    tex_entry *e = tex_find(st->tex_key);
    const uint64_t hnow = psp_gpu_texture_hash();
    memset(&g_snap_cur, 0, sizeof g_snap_cur);              /* what snap_bound compares the bound view with */
    g_snap_cur.pending = 1; g_snap_cur.row = -1; g_snap_cur.kind = 0; g_snap_cur.rt = -1; g_snap_cur.pack_id = -1;
    g_snap_cur.expect = srv;
    if (e) {
        g_snap_cur.srv = e->srv; g_snap_cur.tex = e->tex; g_snap_cur.scaled = e->scaled_bytes != 0;
        g_snap_cur.xsrv = e->xsrv; g_snap_cur.xtex = e->xtex;
        if (e->tp_id >= 0 && e->tp_id < g_tp_n && g_tp) {
            g_snap_cur.pack_id = e->tp_id; g_snap_cur.pack = g_tp[e->tp_id].srv; g_snap_cur.pack_tex = g_tp[e->tp_id].tex;
        }
    }
    for (int i = 0; i < g_snap_nrows; i++) {
        snap_row *r = &g_snap_rows[i];
        if (r->kind == 0 && r->key == st->tex_key && r->hash == hnow) {
            g_snap_cur.row = i;
            r->draws++;
            if (g_snap_dl) fprintf(g_snap_dl, "draw %d: row %d\n", g_snap_tdraws, i + 1);
            return;
        }
    }
    snap_row *r = snap_new_row(0);
    if (!r) return;
    g_snap_cur.row = g_snap_nrows - 1;
    r->key = st->tex_key; r->hash = hnow;
    const int row = g_snap_nrows;
    if (g_snap_dl) fprintf(g_snap_dl, "draw %d: row %d\n", g_snap_tdraws, row);
    char *t = r->text;
    const size_t cap = SNAP_TEXT;
    const uint32_t w = st->tex_w, h = st->tex_h;
    const int psm = st->tex_psm, has_clut = psm >= 4 && psm <= 7;
    const uint64_t f = frame_no(), now_ms = GetTickCount64();
    snap_cat(t, cap, "tex 0x%08X %s swz %d %ux%u bufw %u\n", st->tex_addr, snap_psm(psm), st->tex_swz, w, h, st->tex_bufw);
    if (has_clut) {
        uint32_t loaded = 0;
        const uint8_t *clut = psp_gpu_clut_view(&loaded);
        if (loaded > 1024) loaded = 1024;
        const uint32_t ca = (psp_gpu_reg(0xB0) & 0xFFFFF0u) | ((psp_gpu_reg(0xB1) & 0x0F0000u) << 8);
        const uint8_t *cm = loaded ? psp_gpu_mem_view(ca, loaded) : NULL;
        const uint64_t hl = clut && loaded ? hash_bytes(clut, loaded) : 0, hm = cm ? hash_bytes(cm, loaded) : 0;
        snap_cat(t, cap, "    CLUT 0x%08X mode 0x%06X: %u bytes loaded, hash %016llX; memory there now %016llX%s\n", ca,
                 psp_gpu_reg(0xC5) & 0xFFFFFFu, loaded, (unsigned long long)hl, (unsigned long long)hm,
                 !cm ? " (not readable)" : hl == hm ? " (same)" : " (DIFFERS: memory changed after the GE loaded it)");
    }
    /* What the draw sampled */
    const char *from = "nothing (no cache entry: its upload failed)";
    char frombuf[200];
    if (e) {
        if (rep && e->tp_id >= 0) {
            const char *p = tpack_image_path(e->tp_id);
            snprintf(frombuf, sizeof frombuf, "texture pack image %d (%s)", e->tp_id, p ? p : "?");
            from = frombuf;
        } else if (e->xvalid) from = "glyph sheet: its 4x xBR copy made on the GPU";
        else if (e->scaled_bytes) from = "TEXTURE SCALING: its 4x xBR copy made on the CPU";
        else from = "the 1x decode";
    }
    snap_cat(t, cap, "    drawn from: %s\n", from);
    if (!e) {
        snap_cat(t, cap, "    memory hash now %016llX\n", (unsigned long long)hnow);
        return;
    }
    snap_cat(t, cap, "    cache: key %016llX, memory hash %016llX, uploaded at game frame %llu (%llu frames, %.1f s before this draw)",
             (unsigned long long)e->key, (unsigned long long)e->hash, (unsigned long long)e->up_flip,
             (unsigned long long)(f - e->up_flip), (double)(now_ms - e->up_ms) / 1000.0);
    if (e->scaled_bytes) snap_cat(t, cap, ", 4x copy at frame %llu", (unsigned long long)e->scaled_flip);
    snap_cat(t, cap, "; last checked at frame %llu%s; %d pixel changes; GPU %ux%u%s%s\n",
             (unsigned long long)e->check_frame, e->check_frame == f ? " (this frame: not checked again until the next)" : "",
             e->changes, e->gw, e->gh, e->mips ? " with mipmaps" : "", e->sticket ? "; a 4x copy is being made" : "");
    snap_cat(t, cap, "    now:   key %016llX, memory hash %016llX\n", (unsigned long long)st->tex_key, (unsigned long long)hnow);

    int differ = 0;
    char checks[1024] = "";
    if (e->hash != hnow) { differ = 1; g_snap_n_hash++; snap_cat(checks, sizeof checks, " memory hash DIFFERS from the cached one;"); }
    else snap_cat(checks, sizeof checks, " memory hash same;");

    uint32_t *fresh = (uint32_t *)malloc((size_t)w * h * 4);
    uint32_t sheet = 0;
    if (fresh) { psp_gpu_decode_texture(fresh); sheet = prompts_fix_texture(st, fresh); }   /* as tex_get_game decodes it */
    uint8_t *gpu1 = NULL, *gpu4 = NULL, *exp4 = NULL, *gx = NULL, *ex = NULL;
    uint32_t g1w = 0, g1h = 0, g4w = 0, g4h = 0, e4w = 0, e4h = 0, gxw = 0, gxh = 0, exw = 0, exh = 0, fx = 0, fy = 0;
    if (!e->scaled_bytes) {                                       /* tex holds the 1x decode */
        gpu1 = snap_read(e->tex, &g1w, &g1h);
        const long n = snap_cmp(gpu1, g1w, g1h, (const uint8_t *)fresh, w, h, &fx, &fy);
        if (n < 0) { snap_cat(checks, sizeof checks, " GPU 1x not compared (%ux%u vs %ux%u);", g1w, g1h, w, h); g_snap_nskip++; }
        else if (n) { differ = 1; g_snap_n_px++; snap_cat(checks, sizeof checks, " GPU 1x DIFFERS from a fresh decode: %ld pixels, first at %u,%u;", n, fx, fy); }
        else snap_cat(checks, sizeof checks, " GPU 1x same as a fresh decode;");
    } else {                                                      /* tex holds the CPU's 4x xBR (texscale.c) */
        gpu4 = snap_read(e->tex, &g4w, &g4h);
        exp4 = fresh ? texscale_xbr4((const uint8_t *)fresh, (int)w, (int)h) : NULL;
        if (exp4) { e4w = w * 4; e4h = h * 4; prompts_draw(sheet, (uint32_t *)exp4, (int)e4w, (int)e4h); }
        const long n = snap_cmp(gpu4, g4w, g4h, exp4, e4w, e4h, &fx, &fy);
        if (n < 0) { snap_cat(checks, sizeof checks, " GPU 4x not compared (%ux%u vs %ux%u);", g4w, g4h, e4w, e4h); g_snap_nskip++; }
        else if (n) { differ = 1; g_snap_n_up++; snap_cat(checks, sizeof checks, " GPU 4x DIFFERS from xBR 4x of a fresh decode: %ld pixels, first at %u,%u;", n, fx, fy); }
        else snap_cat(checks, sizeof checks, " GPU 4x same as xBR 4x of a fresh decode;");
    }
    if (e->xvalid && e->xtex && fresh) {                          /* the glyph sheet's GPU 4x: the same passes on a fresh decode */
        gx = snap_read(e->xtex, &gxw, &gxh);
        tex_entry tmp;
        memset(&tmp, 0, sizeof tmp);
        if (tex_upload(&tmp, fresh, w, h, 0) == 0 && glyph_up(&tmp, w, h) == 0) { ex = snap_read(tmp.xtex, &exw, &exh); n_tex_glyph--; }
        glyph_release(&tmp);
        tex_release(&tmp);
        const long n = snap_cmp(gx, gxw, gxh, ex, exw, exh, &fx, &fy);
        if (n < 0) { snap_cat(checks, sizeof checks, " glyph 4x not compared;"); g_snap_nskip++; }
        else if (n) { differ = 1; g_snap_n_glyph++; snap_cat(checks, sizeof checks, " glyph 4x DIFFERS from the GPU passes on a fresh decode: %ld pixels, first at %u,%u;", n, fx, fy); }
        else snap_cat(checks, sizeof checks, " glyph 4x same as the GPU passes on a fresh decode;");
    }
    int pack_now = -1;
    if (tpack_on()) {
        pack_now = tpack_find_quiet(st);
        if (rep && pack_now != e->tp_id) {
            differ = 1; g_snap_n_pack++;
            snap_cat(checks, sizeof checks, " pack image DIFFERS: drawn %d, a lookup now gives %d;", e->tp_id, pack_now);
        } else if (rep) snap_cat(checks, sizeof checks, " pack image same as a lookup now;");
        else if (pack_now >= 0) snap_cat(checks, sizeof checks, " a lookup now gives pack image %d, not drawn (cache's %d: loading, or it failed);", pack_now, e->tp_id);
    }
    snap_cat(t, cap, "    checks:%s\n", checks);
    if (differ) {
        r->differ = 1;
        g_snap_ndiff++;
        snap_cat(t, cap, "    pictures:");
        snap_save(t, cap, row, "memory_1x", (const uint8_t *)fresh, w, h);
        if (gpu1) snap_save(t, cap, row, "gpu_1x", gpu1, g1w, g1h);
        if (gpu4) { snap_save(t, cap, row, "gpu_4x", gpu4, g4w, g4h); snap_save(t, cap, row, "memory_4x", exp4, e4w, e4h); }
        if (gx) { snap_save(t, cap, row, "gpu_glyph_4x", gx, gxw, gxh); snap_save(t, cap, row, "memory_glyph_4x", ex, exw, exh); }
        if (rep && e->tp_id >= 0 && e->tp_id < g_tp_n && g_tp[e->tp_id].tex) {
            uint32_t pw, ph;
            uint8_t *pk = snap_read(g_tp[e->tp_id].tex, &pw, &ph);
            snap_save(t, cap, row, "gpu_pack", pk, pw, ph);
            free(pk);
        }
        snap_cat(t, cap, "\n");
    }
    free(fresh); free(gpu1); free(gpu4); free(exp4); free(gx); free(ex);
    g_tex_rep = rep; g_view_rt = view_rt;
}

static uint8_t *snap_dup(const uint8_t *p, uint32_t w, uint32_t h) {
    uint8_t *d = p ? (uint8_t *)malloc((size_t)w * h * 4) : NULL;
    if (d) memcpy(d, p, (size_t)w * h * 4);
    return d;
}
/* Every mip level of tex (what row ri's draw sampled) as a picture, each level after 0 checked against the CPU's
 * box downscale of the level above (made from level 0 down, on the CPU only). */
static void snap_mips(int ri, ID3D11Texture2D *tex, const char *what, const char *source) {
    snap_row *r = &g_snap_rows[ri];
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(tex, &d);
    snap_cat(r->text, SNAP_TEXT, "    mip levels of the %s texture %ux%u: %u level%s (%s)\n", what, d.Width, d.Height, d.MipLevels,
             d.MipLevels == 1 ? "" : "s", source);
    uint32_t pw = 0, ph = 0;
    uint8_t *prev = snap_read_level(tex, 0, &pw, &ph);
    char name[64];
    snprintf(name, sizeof name, "%04d_%s_level00.png", ri + 1, what);
    if (!prev) { snap_cat(r->text, SNAP_TEXT, "      level 0: not read back (format %d)\n", (int)d.Format); return; }
    snap_cat(r->text, SNAP_TEXT, "      level 0 %ux%u: the base (checked against memory above) %s\n", pw, ph, name);
    snap_pic_add(ri, name, snap_dup(prev, pw, ph), pw, ph);
    for (UINT l = 1; l < d.MipLevels; l++) {
        uint32_t gw, gh;
        uint8_t *g = snap_read_level(tex, l, &gw, &gh);
        if (!g) { snap_cat(r->text, SNAP_TEXT, "      level %u: not read back\n", l); break; }
        uint8_t *box = snap_box(prev, pw, ph, gw, gh);
        snprintf(name, sizeof name, "%04d_%s_level%02u.png", ri + 1, what, l);
        if (!box) { snap_cat(r->text, SNAP_TEXT, "      level %u %ux%u: not checked (no memory) %s\n", l, gw, gh, name); snap_pic_add(ri, name, g, gw, gh); break; }
        int maxd; double mean; uint64_t nfar;
        const int bad = snap_mip_cmp(g, box, gw, gh, &maxd, &mean, &nfar);
        snap_cat(r->text, SNAP_TEXT, "      level %u %s %ux%u: against the CPU box: max diff %d, mean %.2f, %llu of %llu pixels off by more than %d %s",
                 l, bad ? "DIFFERS" : "same within the box check", gw, gh, maxd, mean, (unsigned long long)nfar,
                 (unsigned long long)gw * gh, SNAP_MIP_FAR, name);
        snap_pic_add(ri, name, g, gw, gh);
        if (bad) {
            r->mip_differ++; g_snap_n_mipdiff++;
            snprintf(name, sizeof name, "%04d_%s_level%02u_cpubox.png", ri + 1, what, l);
            snap_cat(r->text, SNAP_TEXT, " %s", name);
            snap_pic_add(ri, name, snap_dup(box, gw, gh), gw, gh);
        }
        snap_cat(r->text, SNAP_TEXT, "\n");
        free(prev);
        prev = box; pw = gw; ph = gh;
    }
    free(prev);
}

static const char *snap_filter(D3D11_FILTER f) {
    return f == D3D11_FILTER_ANISOTROPIC ? "anisotropic" : f == D3D11_FILTER_MIN_MAG_MIP_LINEAR ? "linear (min, mag, mip)"
         : f == D3D11_FILTER_MIN_MAG_MIP_POINT ? "point (min, mag, mip)" : "other";
}
static const char *snap_addr(D3D11_TEXTURE_ADDRESS_MODE a) {
    return a == D3D11_TEXTURE_ADDRESS_WRAP ? "wrap" : a == D3D11_TEXTURE_ADDRESS_CLAMP ? "clamp" : a == D3D11_TEXTURE_ADDRESS_MIRROR ? "mirror" : "other";
}
static ID3D11Texture2D *snap_tex2d(ID3D11ShaderResourceView *v) {   /* the view's resource, when a 2D texture (a reference: release it) */
    if (!v) return NULL;
    ID3D11Resource *res = NULL;
    ID3D11ShaderResourceView_GetResource(v, &res);
    if (!res) return NULL;
    D3D11_RESOURCE_DIMENSION dim;
    ID3D11Resource_GetType(res, &dim);
    if (dim != D3D11_RESOURCE_DIMENSION_TEXTURE2D) { ID3D11Resource_Release(res); return NULL; }
    return (ID3D11Texture2D *)res;
}

/* draw_state has just bound this draw's texture and sampler: read back what is really bound to the pixel
 * shader (slot 0), name it, and for a row's first draw write its mip levels. */
static void snap_bound_in(void) {
    snap_cur *c = &g_snap_cur;
    if (!c->pending) return;
    c->pending = 0;
    ID3D11ShaderResourceView *b = NULL;
    ID3D11SamplerState *s = NULL;
    ID3D11DeviceContext_PSGetShaderResources(g_ctx, 0, 1, &b);
    ID3D11DeviceContext_PSGetSamplers(g_ctx, 0, 1, &s);
    char which[160], str[900];
    const char *what = "other";
    if (!b) snprintf(which, sizeof which, "nothing");
    else if (c->kind == 0 && b == c->srv) { snprintf(which, sizeof which, "the cache entry's srv (%s)", c->scaled ? "its 4x copy" : "its 1x decode"); what = c->scaled ? "4x" : "1x"; }
    else if (c->kind == 0 && b == c->xsrv) { snprintf(which, sizeof which, "the cache entry's xsrv (glyph 4x)"); what = "glyph4x"; }
    else if (c->kind == 0 && c->pack && b == c->pack) { snprintf(which, sizeof which, "pack image %d's view", c->pack_id); what = "pack"; }
    else if (b == g_scratch_srv) snprintf(which, sizeof which, "the scratch copy (of the target being drawn)");
    else {
        int ri = -1;
        for (int i = 0; i < MAX_RT && ri < 0; i++) if (g_rt[i].used && g_rt[i].srv == b) ri = i;
        if (ri >= 0) snprintf(which, sizeof which, "render target 0x%06X's view", g_rt[ri].off);
        else snprintf(which, sizeof which, "a view that is none of the cache entry's, its pack image's or a target's");
    }
    int n = snprintf(str, sizeof str, "%s %p, %s", which, (void *)b,
                     b == c->expect ? "the same object texture_view gave" : "NOT the view texture_view gave");
    if (b != c->expect && n > 0 && n < (int)sizeof str) n += snprintf(str + n, sizeof str - (size_t)n, " (%p)", (void *)c->expect);
    ID3D11Texture2D *bt = snap_tex2d(b);
    if (b && n > 0 && n < (int)sizeof str) {
        D3D11_SHADER_RESOURCE_VIEW_DESC vd;
        ID3D11ShaderResourceView_GetDesc(b, &vd);
        if (bt) {
            D3D11_TEXTURE2D_DESC td;
            ID3D11Texture2D_GetDesc(bt, &td);
            n += snprintf(str + n, sizeof str - (size_t)n, "; texture %p %ux%u, %u levels", (void *)bt, td.Width, td.Height, td.MipLevels);
        }
        if (vd.ViewDimension == D3D11_SRV_DIMENSION_TEXTURE2D && n > 0 && n < (int)sizeof str) {
            if (vd.Texture2D.MipLevels == (UINT)-1) n += snprintf(str + n, sizeof str - (size_t)n, "; the view: levels %u to the last", vd.Texture2D.MostDetailedMip);
            else n += snprintf(str + n, sizeof str - (size_t)n, "; the view: %u levels from %u", vd.Texture2D.MipLevels, vd.Texture2D.MostDetailedMip);
        }
    }
    if (n > 0 && n < (int)sizeof str) {
        if (s) {
            D3D11_SAMPLER_DESC sd;
            ID3D11SamplerState_GetDesc(s, &sd);
            char maxl[32];
            if (sd.MaxLOD >= D3D11_FLOAT32_MAX) snprintf(maxl, sizeof maxl, "max"); else snprintf(maxl, sizeof maxl, "%.2f", sd.MaxLOD);
            snprintf(str + n, sizeof str - (size_t)n, "; sampler %p: filter %s (0x%X), max anisotropy %u, address U %s V %s, LOD %.2f to %s, bias %.2f",
                     (void *)s, snap_filter(sd.Filter), (unsigned)sd.Filter, sd.MaxAnisotropy, snap_addr(sd.AddressU), snap_addr(sd.AddressV),
                     sd.MinLOD, maxl, sd.MipLODBias);
        } else snprintf(str + n, sizeof str - (size_t)n, "; no sampler bound");
    }
    if (g_snap_dl) fprintf(g_snap_dl, "draw %d bound: %s\n", g_snap_tdraws, str);
    if (c->row >= 0 && c->row < g_snap_nrows) {
        snap_row *r = &g_snap_rows[c->row];
        if (!r->bound) {
            r->bound = _strdup(str);
            snap_cat(r->text, SNAP_TEXT, "    bound at draw %d: %s\n", g_snap_tdraws, str);
        } else if (strcmp(r->bound, str)) {
            r->bound_other++; g_snap_n_bound_other++;
            if (r->bound_other <= 4) snap_cat(r->text, SNAP_TEXT, "    draw %d bound something else: %s\n", g_snap_tdraws, str);
        }
        if (r->kind == 0 && !r->mips_done) {
            r->mips_done = 1;
            static const char *const SRC_GEN = "made by GenerateMips", *const SRC_PACK = "the pack loader's own levels, uploaded row by row";
            if (bt) snap_mips(c->row, bt, what, !strcmp(what, "pack") ? SRC_PACK : SRC_GEN);
            else snap_cat(r->text, SNAP_TEXT, "    mip levels: no 2D texture bound\n");
            ID3D11Texture2D *et = b != c->expect ? snap_tex2d(c->expect) : NULL;   /* also what texture_view gave, if another */
            if (et && et != bt) snap_mips(c->row, et, "expected", "the view texture_view gave");
            if (et) ID3D11Texture2D_Release(et);
        } else if (r->kind == 1 && !r->mips_done) {
            r->mips_done = 1;
            snap_cat(r->text, SNAP_TEXT, "    mip levels: not written for a render target (its pixels are the target's)\n");
        }
    }
    if (bt) ID3D11Texture2D_Release(bt);
    if (b) ID3D11ShaderResourceView_Release(b);
    if (s) ID3D11SamplerState_Release(s);
}
static void snap_bound(void) {
    LARGE_INTEGER a, b, fq;
    QueryPerformanceCounter(&a);
    snap_bound_in();
    QueryPerformanceCounter(&b);
    QueryPerformanceFrequency(&fq);
    g_snap_t0 += (uint64_t)((b.QuadPart - a.QuadPart) * 1000 / fq.QuadPart);
}

static uint64_t snap_tex_bytes(ID3D11Texture2D *x) {
    if (!x) return 0;
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(x, &d);
    uint64_t b = 0;
    for (UINT l = 0, w = d.Width, h = d.Height; l < (d.MipLevels ? d.MipLevels : 1); l++, w = w > 1 ? w / 2 : 1, h = h > 1 ? h / 2 : 1)
        b += (uint64_t)w * h * 4;                                /* RGBA8 (and D24S8): 4 bytes a pixel */
    return b * d.ArraySize;
}

/* DXGI's interface ids (Microsoft's published values), here so no import library must carry them (Zig's mingw). */
static const GUID SNAP_IID_DXGI_DEVICE   = { 0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c } };
static const GUID SNAP_IID_DXGI_ADAPTER3 = { 0x645967a4, 0x1392, 0x4310, { 0xa7, 0x98, 0x80, 0x53, 0xce, 0x3e, 0x93, 0xfd } };
static char g_snap_shot[200];                       /* where the screenshot came from */
static void snap_report(FILE *o, int timed_out) {
    fprintf(o, "Snapshot of game frame %llu (the key came in at frame %llu)%s.\n", (unsigned long long)g_snap_flip,
            (unsigned long long)g_snap_key_flip, timed_out ? "; the frame did not end in time: what it drew so far" : "");
    fprintf(o, "Textured draws %d, listed textures %d (%d not listed: the table was full), of which %d DIFFER from memory\n",
            g_snap_tdraws, g_snap_nrows, g_snap_lost_rows, g_snap_ndiff);
    fprintf(o, "  memory hash %d, GPU 1x pixels %d, GPU 4x upscale %d, glyph 4x %d, pack image %d; comparisons not possible %d\n",
            g_snap_n_hash, g_snap_n_px, g_snap_n_up, g_snap_n_glyph, g_snap_n_pack, g_snap_nskip);
    fprintf(o, "Bound at draw time: %d draws of a listed texture bound something other than its first draw did\n", g_snap_n_bound_other);
    fprintf(o, "Mip levels: %d levels DIFFER from the CPU's box downscale (textures.txt, \"level N DIFFERS\")\n", g_snap_n_mipdiff);
    fprintf(o, "PNG bytes %llu (budget %llu bytes), of which mip level pictures %llu\n", (unsigned long long)g_snap_png,
            (unsigned long long)g_snap_budget, (unsigned long long)g_snap_pics_written);
    if (g_snap_pics_dropped) {
        fprintf(o, "MIP LEVEL PICTURES SKIPPED: %d (%llu bytes) would have passed the budget; the smallest levels were "
                   "dropped first (textures.txt names each under its row, \"not saved\"); their checks are still listed\n",
                g_snap_pics_dropped, (unsigned long long)g_snap_pics_dropped_bytes);
        if (g_snap_pics_early)
            fprintf(o, "  %d of them were dropped while the frame was recorded (over twice the budget waiting, to bound memory): "
                       "smallest of those waiting at that moment\n", g_snap_pics_early);
    } else fprintf(o, "Mip level pictures: all written, none skipped for the budget\n");
    fprintf(o, "Screenshot: %s\n\n", g_snap_shot);

    fprintf(o, "Settings: internal resolution %dx, TEXTURE SCALING %s, texture pack %s, mipmaps %s, render-target transfers %s\n",
            g_s, texscale_enabled() ? "on" : "off", tpack_on() ? "on" : "off", tex_mips() ? "on" : "off", xfer_enabled() ? "on" : "off");
    int used = 0, mips = 0, scaled = 0, glyph = 0, pending = 0, packed = 0;
    uint64_t b1 = 0, bx = 0, oldest = (uint64_t)-1;
    for (int i = 0; i < MAX_TEX; i++) {
        const tex_entry *e = &g_tex[i];
        if (!e->used) continue;
        used++;
        if (e->mips) mips++;
        if (e->scaled_bytes) scaled++;
        if (e->xtex) { glyph++; bx += snap_tex_bytes(e->xtex); }
        if (e->sticket) pending++;
        if (e->tp_id >= 0) packed++;
        b1 += snap_tex_bytes(e->tex);
        if (e->up_flip < oldest) oldest = e->up_flip;
    }
    fprintf(o, "Texture cache: %d of %d entries (%d with mipmaps, %d upscaled 4x, %d glyph sheets with a GPU 4x, %d upscales being made, %d with a pack image); "
               "oldest upload at frame %llu\n", used, MAX_TEX, mips, scaled, glyph, pending, packed, (unsigned long long)(used ? oldest : 0));
    fprintf(o, "  GPU bytes: textures %.1f MB, glyph 4x %.1f MB; upscale budget used %.1f of %.0f MB\n",
            (double)b1 / 1048576.0, (double)bx / 1048576.0, (double)g_scaled_bytes / 1048576.0, (double)SCALE_BUDGET / 1048576.0);
    {
        int n = 0, done = 0;
        uint64_t b = 0;
        for (int v = 0; v < g_tp_n; v++) if (g_tp && g_tp[v].tex) { n++; if (g_tp[v].done) done++; b += snap_tex_bytes(g_tp[v].tex); }
        fprintf(o, "Texture pack on the GPU: %d images (%d fully uploaded) of %d named, %.1f MB\n", n, done, g_tp_n, (double)b / 1048576.0);
    }
    {
        int n = 0, dirty = 0, nd = 0;
        uint64_t b = 0;
        for (int i = 0; i < MAX_RT; i++) if (g_rt[i].used) { n++; if (g_rt[i].dirty) dirty++; b += snap_tex_bytes(g_rt[i].tex) + snap_tex_bytes(g_rt[i].twin); }
        for (int i = 0; i < MAX_DEPTH; i++) if (g_depth[i].used) nd++;
        fprintf(o, "Render targets: %d of %d (%d newer on the GPU than memory), %.1f MB; depth buffers %d of %d\n", n, MAX_RT, dirty,
                (double)b / 1048576.0, nd, MAX_DEPTH);
        for (int i = 0; i < MAX_RT; i++)
            if (g_rt[i].used)
                fprintf(o, "  target %d: 0x%06X stride %u fmt %d %ux%u rows %u, %s rows %u-%u, last checked frame %llu\n", i, g_rt[i].off,
                        g_rt[i].stride, g_rt[i].fmt, g_rt[i].w, g_rt[i].h, g_rt[i].rows, g_rt[i].dirty ? "dirty" : "clean",
                        g_rt[i].dy0, g_rt[i].dy1, (unsigned long long)g_rt[i].check_frame);
    }
    uint64_t sdone = 0, sref = 0;
    texscale_stats(&sdone, &sref);
    fprintf(o, "Counters since start: %llu draws, %llu texture decodes, %llu VRAM uploads, %llu readbacks, %llu render-to-texture samples, "
               "%llu upscales made (%llu refused), %llu glyph sheets on the GPU\n",
            (unsigned long long)n_draws, (unsigned long long)n_tex_decodes, (unsigned long long)n_uploads, (unsigned long long)n_readbacks,
            (unsigned long long)n_rt_tex, (unsigned long long)sdone, (unsigned long long)sref, (unsigned long long)n_tex_glyph);
    {
        IDXGIDevice *dx = NULL;
        IDXGIAdapter *ad = NULL;
        IDXGIAdapter3 *a3 = NULL;
        if (SUCCEEDED(ID3D11Device_QueryInterface(g_dev, &SNAP_IID_DXGI_DEVICE, (void **)&dx)) && SUCCEEDED(IDXGIDevice_GetAdapter(dx, &ad))) {
            DXGI_ADAPTER_DESC ds;
            if (SUCCEEDED(IDXGIAdapter_GetDesc(ad, &ds)))
                fprintf(o, "GPU: %ls, %.0f MB dedicated\n", ds.Description, (double)ds.DedicatedVideoMemory / 1048576.0);
            DXGI_QUERY_VIDEO_MEMORY_INFO mi;
            if (SUCCEEDED(IDXGIAdapter_QueryInterface(ad, &SNAP_IID_DXGI_ADAPTER3, (void **)&a3)) &&
                SUCCEEDED(IDXGIAdapter3_QueryVideoMemoryInfo(a3, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &mi)))
                fprintf(o, "GPU memory (this process): %.0f MB in use, budget %.0f MB\n", (double)mi.CurrentUsage / 1048576.0, (double)mi.Budget / 1048576.0);
        }
        if (a3) IDXGIAdapter3_Release(a3);
        if (ad) IDXGIAdapter_Release(ad);
        if (dx) IDXGIDevice_Release(dx);
        const HRESULT rr = ID3D11Device_GetDeviceRemovedReason(g_dev);
        fprintf(o, "Device removed reason: 0x%08lX%s\n", (unsigned long)rr, rr == S_OK ? " (none: the device is fine)" : "");
        PROCESS_MEMORY_COUNTERS pmc;
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof pmc))
            fprintf(o, "Process memory: %.0f MB private, %.0f MB working set\n", (double)pmc.PagefileUsage / 1048576.0,
                    (double)pmc.WorkingSetSize / 1048576.0);
    }
    fprintf(o, "\nWhat in the code can leave a cached texture different from memory (port/host/d3d11.c, psprecomp gpu.c);\n"
               "the checks above look for each of them:\n"
               "- tex_get_game checks a texture's memory hash at most once per game frame (check_frame): memory that changes\n"
               "  between two draws of one frame is drawn from the first upload until the next frame. A row with\n"
               "  \"checked at frame N (this frame ...)\" and a different memory hash is this case.\n"
               "- The frame number is the game's flip count: while the game does not flip, no texture is checked again.\n"
               "- psp_gpu_texture_hash covers level 0 only (tex_extent bytes from the texture's address) and, for CLUT\n"
               "  formats, the GE's copy of the palette from its last CLUT load (0xC4), not the palette's memory now.\n"
               "  Unreadable texture memory hashes to a constant. The CLUT line shows the loaded copy against memory.\n"
               "- A texture pack image is looked up only when the texture is decoded (tpack_find), over the pack's own\n"
               "  byte range, which can differ from the cache hash's range.\n"
               "- Upscaled copies (TEXTURE SCALING, glyph sheets) are of the pixels at their upload; new pixels drop them.\n"
               "- A render target sampled as a texture comes from the GPU while it is dirty; memory is behind by design.\n"
               "- Entries are reused least recently used first (512); a reused entry is decoded again, not drawn stale.\n");
}

static void snap_finish(uint32_t addr, uint32_t stride, int fmt, int w, int h, int timed_out) {
    char path[700], summary[200];
    const ULONGLONG t0 = GetTickCount64();
    /* The shown frame at its full internal size, as the window shows it */
    int shot = 0;
    rt_entry *t = (addr & 0x0F000000u) == 0x04000000u ? rt_find(vram_off(addr), stride, fmt) : NULL;
    if (t) {
        uint32_t sw, sh;
        uint8_t *px = snap_read(t->tex, &sw, &sh);
        const uint32_t cw = (uint32_t)w * (uint32_t)g_s, ch = (uint32_t)h * (uint32_t)g_s;
        if (px && sw >= cw && sh >= ch) {
            for (uint32_t y = 0; y < ch; y++) memmove(px + (size_t)y * cw * 4, px + (size_t)y * sw * 4, (size_t)cw * 4);
            snprintf(path, sizeof path, "%s\\screenshot.png", g_snap_dir);
            const uint64_t n = snap_png(path, px, cw, ch, 1);
            g_snap_png += n;
            shot = n != 0;
            snprintf(g_snap_shot, sizeof g_snap_shot, "screenshot.png, the shown target 0x%06X (%ux%u, %dx) read from the GPU", t->off, cw, ch, g_s);
        }
        free(px);
    }
    if (!shot) {                                                /* not a GPU target: the picture in PSP memory */
        snprintf(path, sizeof path, "%s\\screenshot.ppm", g_snap_dir);
        psp_display_capture(path);
        snprintf(g_snap_shot, sizeof g_snap_shot, "screenshot.ppm, the shown frame in PSP memory (480x272: no GPU target holds it)");
    }
    g_snap_reserve = 0;
    snap_pics_write();                                          /* the mip level pictures that fit the budget */
    snprintf(path, sizeof path, "%s\\textures.txt", g_snap_dir);
    FILE *o = fopen(path, "w");
    if (o) {
        fprintf(o, "Textures drawn in game frame %llu, once per cache key and memory contents, in the order first drawn.\n"
                   "Each was checked at its first draw against PSP memory at that moment. DIFFERS rows have pictures.\n"
                   "\"bound\": what the pixel shader really had in slot 0 when the draw was issued (PSGetShaderResources,\n"
                   "PSGetSamplers), named and compared with the view texture_view gave; draws.txt has it for every draw.\n"
                   "\"mip levels\": every level of the texture the row's first draw had bound, read back from the GPU\n"
                   "(<row>_<1x|4x|glyph4x|pack>_levelNN.png); each level after 0 is checked against a box downscale of the\n"
                   "level above made on the CPU (from the read-back level 0 down, never from GPU levels). \"level N DIFFERS\":\n"
                   "more than 1%% of its pixels have a channel off by more than %d; then the CPU's level is saved too (_cpubox).\n\n",
                (unsigned long long)g_snap_flip, SNAP_MIP_FAR);
        for (int i = 0; i < g_snap_nrows; i++) {
            const snap_row *r = &g_snap_rows[i];
            fprintf(o, "#%d%s  %d draw%s (first: textured draw %d)  %s", i + 1, r->differ ? " DIFFERS" : "", r->draws,
                    r->draws == 1 ? "" : "s", r->first, r->text ? r->text : "");
            if (r->dropped) fprintf(o, "    not saved (the PNG budget; the smallest levels dropped first):%s\n", r->dropped);
            fprintf(o, "\n");
        }
        fclose(o);
    }
    snprintf(path, sizeof path, "%s\\report.txt", g_snap_dir);
    o = fopen(path, "w");
    if (o) { snap_report(o, timed_out); fclose(o); }
    if (g_snap_dl) { fclose(g_snap_dl); g_snap_dl = NULL; }
    snprintf(summary, sizeof summary, "%d textures in %d textured draws, %d differ from memory%s", g_snap_nrows, g_snap_tdraws,
             g_snap_ndiff, timed_out ? " (the frame did not end)" : "");
    const int rows = g_snap_nrows, diff = g_snap_ndiff;
    for (int i = 0; i < g_snap_nrows; i++) { free(g_snap_rows[i].text); free(g_snap_rows[i].bound); free(g_snap_rows[i].dropped); }
    free(g_snap_rows);
    g_snap_rows = NULL;
    g_snap_nrows = 0;
    fprintf(stderr, "snapshot: frame recorded and checked in %llu ms (it stalls: readbacks, fresh decodes), files in %llu ms\n",
            (unsigned long long)g_snap_t0, (unsigned long long)(GetTickCount64() - t0));
    d3d11_snapshot_done_fn done = g_snap_done;
    g_snap = SNAP_OFF;
    if (done) done(g_snap_dir, summary, rows, diff);
}

static void snap_present(uint32_t addr, uint32_t stride, int fmt, int w, int h) {
    g_snap_presents++;
    if (g_snap == SNAP_ARMED) {
        if (frame_no() != g_snap_key_flip || g_snap_presents > SNAP_TIMEOUT) snap_start();
        return;
    }
    if (frame_no() != g_snap_flip) snap_finish(addr, stride, fmt, w, h, 0);
    else if (g_snap_presents > SNAP_TIMEOUT) snap_finish(addr, stride, fmt, w, h, 1);
}

int d3d11_snapshot_request(const char *dir, d3d11_snapshot_done_fn done) {
    if (!g_dev) return -2;
    if (g_snap != SNAP_OFF) return -1;
    snprintf(g_snap_dir, sizeof g_snap_dir, "%s", dir);
    g_snap_done = done;
    g_snap_key_flip = frame_no();
    g_snap_presents = 0;
    g_snap_t0 = 0;
    InterlockedExchange(&g_snap, SNAP_ARMED);
    return 0;
}

#ifdef PSP2I_SNAPSHOT_TEST
/* Tests: spoil the GPU copy of every cached texture (its hash stays), so only the pixel check can see it. */
int d3d11_test_spoil_gpu(void) {
    int n = 0;
    for (int i = 0; i < MAX_TEX; i++) {
        tex_entry *e = &g_tex[i];
        if (!e->used || !e->tex) continue;
        const D3D11_BOX box = { 0, 0, 0, 1, 1, 1 };
        const uint32_t px = 0xFF00FF00u;
        ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)e->tex, 0, &box, &px, 4, 0);
        n++;
    }
    return n;
}
void d3d11_test_snap_budget(unsigned long long bytes) { g_snap_budget = bytes; }
/* The whole of mip level `level` of every cached texture that has it, filled with noise (level 0 untouched). */
int d3d11_test_spoil_mip(int level) {
    int n = 0;
    for (int i = 0; i < MAX_TEX; i++) {
        tex_entry *e = &g_tex[i];
        if (!e->used || !e->tex || level < 1) continue;
        D3D11_TEXTURE2D_DESC d;
        ID3D11Texture2D_GetDesc(e->tex, &d);
        if ((UINT)level >= d.MipLevels) continue;
        const uint32_t w = d.Width >> level ? d.Width >> level : 1, h = d.Height >> level ? d.Height >> level : 1;
        uint32_t *px = (uint32_t *)malloc((size_t)w * h * 4);
        if (!px) continue;
        uint32_t v = 12345;
        for (size_t k = 0; k < (size_t)w * h; k++) { v = v * 1103515245u + 12345u; px[k] = v; }
        ID3D11DeviceContext_UpdateSubresource(g_ctx, (ID3D11Resource *)e->tex, (UINT)level, NULL, px, w * 4, 0);
        free(px);
        n++;
    }
    return n;
}
#endif
/* ---- end of the snapshot key ---- */

static psp_gpu_backend D3D11_BACKEND = { "d3d11", d3d_draw, d3d_sync_vram, d3d_vram_written, 1, NULL };

static void tl_init(void) {
    ID3DBlob *vb = compile_src(TL_SRC, "vstl", "vs_4_0");
    if (!vb) { fprintf(stderr, "d3d11: the vertex work stays on the CPU\n"); return; }
    ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(vb), ID3D10Blob_GetBufferSize(vb), NULL, &g_tlvs);
    ID3D10Blob_Release(vb);
    D3D11_BUFFER_DESC bd;
    memset(&bd, 0, sizeof bd);
    {   /* D3D11.1 (Windows 8+, most drivers): a dynamic buffer with a shader view can be appended to */
        D3D11_FEATURE_DATA_D3D11_OPTIONS o;
        memset(&o, 0, sizeof o);
        g_tlvb_dyn = SUCCEEDED(ID3D11Device_CheckFeatureSupport(g_dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o))
                     && o.MapNoOverwriteOnDynamicBufferSRV && !getenv("PSP2I_TLVB_DEFAULT");
    }
    bd.ByteWidth = TLVB_BYTES; bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bd.Usage = g_tlvb_dyn ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    bd.CPUAccessFlags = g_tlvb_dyn ? D3D11_CPU_ACCESS_WRITE : 0;
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_tlvb);
    if (g_tlvb) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd;
        memset(&sd, 0, sizeof sd);
        sd.Format = DXGI_FORMAT_R32_UINT; sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        sd.Buffer.FirstElement = 0; sd.Buffer.NumElements = TLVB_BYTES / 4;
        ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)g_tlvb, &sd, &g_tlsrv);
    }
    memset(&bd, 0, sizeof bd);
    bd.ByteWidth = TLIB_BYTES; bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_tlib);
    memset(&bd, 0, sizeof bd);
    bd.ByteWidth = sizeof(tl_consts); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_tlcb);
    D3D11_RASTERIZER_DESC rd;
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID; rd.FrontCounterClockwise = FALSE;
    rd.ScissorEnable = TRUE; rd.DepthClipEnable = FALSE;
    rd.CullMode = D3D11_CULL_FRONT;
    ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_rs_cull_pos);
    rd.CullMode = D3D11_CULL_BACK;
    ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_rs_cull_neg);
    if (!g_tlvs || !g_tlvb || !g_tlsrv || !g_tlib || !g_tlcb || !g_rs_cull_pos || !g_rs_cull_neg) {
        fprintf(stderr, "d3d11: vertex work setup failed; it stays on the CPU\n");
        g_tlvs = NULL;
        return;
    }
    D3D11_BACKEND.draw_tl = d3d_draw_tl;
    fprintf(stderr, "d3d11: the vertex work of 3D draws runs on the GPU (vertex bytes %s)\n",
            g_tlvb_dyn ? "mapped into a dynamic ring" : "copied with UpdateSubresource");
}

int d3d11_init(void) {
    D3D_FEATURE_LEVEL fl;
    void *pdev = NULL, *pctx = NULL;
    if (present_device(&pdev, &pctx) == 0) {           /* the window's device: frames go to it on the GPU */
        g_dev = (ID3D11Device *)pdev; g_ctx = (ID3D11DeviceContext *)pctx;
        ID3D11Device_AddRef(g_dev); ID3D11DeviceContext_AddRef(g_ctx);
        fl = ID3D11Device_GetFeatureLevel(g_dev);
        g_shared = 1;
    } else {
        HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                       &g_dev, &fl, &g_ctx);
        if (FAILED(hr)) { fprintf(stderr, "d3d11: no hardware device (0x%08lX)\n", (unsigned long)hr); return -1; }
    }

    ID3DBlob *vsb = compile("vsmain", "vs_4_0"), *psb = compile("psmain", "ps_4_0");
    if (!vsb || !psb) return -1;
    ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), NULL, &g_vs);
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(psb), ID3D10Blob_GetBufferSize(psb), NULL, &g_ps);
    D3D11_INPUT_ELEMENT_DESC il[4] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT,          0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    ID3D11Device_CreateInputLayout(g_dev, il, 4, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), &g_layout);
    ID3D10Blob_Release(vsb);
    ID3D10Blob_Release(psb);
    {
        ID3DBlob *xv = compile_src(XFER_SRC, "vsx", "vs_4_0"), *xp = compile_src(XFER_SRC, "psx", "ps_4_0");
        if (xv) ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(xv), ID3D10Blob_GetBufferSize(xv), NULL, &g_xvs);
        if (xp) ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(xp), ID3D10Blob_GetBufferSize(xp), NULL, &g_xps);
        if (xv) ID3D10Blob_Release(xv);
        if (xp) ID3D10Blob_Release(xp);
        D3D11_BUFFER_DESC xb;
        memset(&xb, 0, sizeof xb);
        xb.ByteWidth = sizeof(xfer_consts); xb.Usage = D3D11_USAGE_DEFAULT; xb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ID3D11Device_CreateBuffer(g_dev, &xb, NULL, &g_xcb);
        if (!g_xvs || !g_xps || !g_xcb) { g_xps = NULL; fprintf(stderr, "d3d11: transfer shader unavailable; overlaps go through VRAM\n"); }
    }
    if (g_s > 1) {                                      /* the passes between a scaled target and its twin */
        ID3DBlob *pd = compile_src(SCALE_SRC, "psdown", "ps_4_0"), *pu = compile_src(SCALE_SRC, "psup", "ps_4_0");
        if (pd) { ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(pd), ID3D10Blob_GetBufferSize(pd), NULL, &g_ps_down); ID3D10Blob_Release(pd); }
        if (pu) { ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(pu), ID3D10Blob_GetBufferSize(pu), NULL, &g_ps_up); ID3D10Blob_Release(pu); }
        D3D11_BUFFER_DESC sb;
        memset(&sb, 0, sizeof sb);
        sb.ByteWidth = 16; sb.Usage = D3D11_USAGE_DEFAULT; sb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        const uint32_t sc[4] = { (uint32_t)g_s, 0, 0, 0 };
        D3D11_SUBRESOURCE_DATA sd = { sc, 0, 0 };
        ID3D11Device_CreateBuffer(g_dev, &sb, &sd, &g_scb);
        if (!g_ps_down || !g_ps_up || !g_scb || !g_xvs) {
            fprintf(stderr, "d3d11: internal resolution unavailable (shaders); drawing at 1x\n");
            g_s = 1;
        }
    }
    if (texscale_enabled() && g_xvs) {                 /* TEXTURE SCALING: glyph sheets at 4x on the GPU (glyph_up) */
        ID3DBlob *gp = compile_src(XBR_SRC, "psxbr", "ps_4_0");
        if (gp) { ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(gp), ID3D10Blob_GetBufferSize(gp), NULL, &g_ps_xbr); ID3D10Blob_Release(gp); }
        D3D11_BUFFER_DESC gb;
        memset(&gb, 0, sizeof gb);
        gb.ByteWidth = 32; gb.Usage = D3D11_USAGE_DEFAULT; gb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        ID3D11Device_CreateBuffer(g_dev, &gb, NULL, &g_gcb);
        if (!g_ps_xbr || !g_gcb) {
            if (g_ps_xbr) ID3D11PixelShader_Release(g_ps_xbr);
            g_ps_xbr = NULL;
            fprintf(stderr, "d3d11: xBR shader unavailable; glyph sheets are upscaled on the CPU\n");
        }
    }

    D3D11_BUFFER_DESC bd;
    memset(&bd, 0, sizeof bd);
    bd.ByteWidth = VB_BYTES; bd.Usage = D3D11_USAGE_DYNAMIC;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER; bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_vb);
    memset(&bd, 0, sizeof bd);
    bd.ByteWidth = sizeof(vs_consts); bd.Usage = D3D11_USAGE_DYNAMIC; bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_vcb);
    bd.ByteWidth = sizeof(ps_consts);
    ID3D11Device_CreateBuffer(g_dev, &bd, NULL, &g_pcb);

    D3D11_RASTERIZER_DESC rd;
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE; rd.DepthClipEnable = FALSE;
    ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_rs);

    if (!g_vs || !g_ps || !g_layout || !g_vb || !g_vcb || !g_pcb || !g_rs) {
        fprintf(stderr, "d3d11: device object creation failed\n");
        return -1;
    }
    tl_init();
    psp_gpu_set_backend(&D3D11_BACKEND);
    psp_gpu_set_line_scale(g_s);                          /* lines as thin quads above 1x */
    psp_mem_set_vram_hook(d3d_cpu_access);
    fprintf(stderr, "d3d11: rendering on the GPU (feature level %x.%x), internal resolution %dx%s\n", (fl >> 12) & 0xF, (fl >> 8) & 0xF,
            g_s, g_s > 1 && !g_shared ? " (no window device: the frame is shown at 1x)" : "");
    return 0;
}

void d3d11_report(FILE *out) {
    if (!g_dev) return;
    fprintf(out, "  d3d11               %llu draws, %llu triangles; %llu VRAM uploads, %llu readbacks; "
                 "%llu texture decodes, %llu render-to-texture samples; %llu draws approximated\n",
            (unsigned long long)n_draws, (unsigned long long)n_tris, (unsigned long long)n_uploads,
            (unsigned long long)n_readbacks, (unsigned long long)n_tex_decodes,
            (unsigned long long)n_rt_tex, (unsigned long long)n_approx);
    fprintf(out, "  d3d11 readbacks by cause: relayout %llu, evict %llu, grow %llu, texture %llu, overlap %llu, sync %llu, cpu access %llu\n",
            (unsigned long long)n_rb_reason[0], (unsigned long long)n_rb_reason[1], (unsigned long long)n_rb_reason[2],
            (unsigned long long)n_rb_reason[3], (unsigned long long)n_rb_reason[4], (unsigned long long)n_rb_reason[5],
            (unsigned long long)n_rb_reason[6]);
    fprintf(out, "  d3d11 transfers     %llu GPU-side target-to-target transfers\n", (unsigned long long)n_xfer);
    fprintf(out, "  d3d11 vertex work   %llu draws transformed and lit on the GPU%s\n", (unsigned long long)n_tl_draws,
            g_tlvs ? (g_tlvb_dyn ? " (vertex bytes mapped)" : " (vertex bytes copied)") : " (unavailable: on the CPU)");
    fprintf(out, "  d3d11 constants     %llu written, %llu unchanged (skipped)\n",
            (unsigned long long)n_cb_writes, (unsigned long long)n_cb_skips);
    if (texscale_enabled()) fprintf(out, "  d3d11 upscaled      %llu textures smoothed to 4x, %llu glyph sheets on the GPU, %.0f MB of them in use at the end\n",
                                    (unsigned long long)n_tex_scaled, (unsigned long long)n_tex_glyph, (double)g_scaled_bytes / 1048576.0);
    if (xverify())
        fprintf(out, "  d3d11 xfer-verify   %llu transfers checked, %llu wrong (%llu pixels); %llu ownership overlaps\n",
                (unsigned long long)n_xv_checked, (unsigned long long)n_xv_bad_xfers,
                (unsigned long long)n_xv_bad_px, (unsigned long long)n_xv_overlap);
    fprintf(out, "  d3d11 present       %llu frames from asynchronous copies, %llu from VRAM, %llu vblanks kept the last picture, "
                 "%llu full-size frames shown at once\n",
            (unsigned long long)n_present_async, (unsigned long long)n_present_vram, (unsigned long long)n_present_kept,
            (unsigned long long)n_present_hd);
}

#endif
