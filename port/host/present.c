
#include "present.h"
#include "ui_layer.h"

static int g_crop = 1;
void present_set_crop(int on) { g_crop = on != 0; }
int  present_crop(void) { return g_crop; }

void present_fit_picture(int cw, int ch, int fw, int fh, int *x, int *y, int *w, int *h) {
    const int fv = fh * 270 / 272;                      /* the rows kept */
    if (g_crop && fv > 0 && cw > 0 && ch > 0 && (long long)cw * fv >= (long long)ch * fw) {
        int vx, vy, vw, vh;
        present_fit(cw, ch, fw, fv, &vx, &vy, &vw, &vh);
        *x = vx; *w = vw;
        *h = (int)((long long)vh * fh / fv);
        *y = vy - (*h - vh) / 2;
        return;
    }
    present_fit(cw, ch, fw, fh, x, y, w, h);
}

void present_fit(int cw, int ch, int fw, int fh, int *x, int *y, int *w, int *h) {
    if (cw <= 0 || ch <= 0 || fw <= 0 || fh <= 0) { *x = *y = *w = *h = 0; return; }
    if ((long long)cw * fh > (long long)ch * fw) {
        *h = ch;
        *w = (int)((long long)ch * fw / fh);
    } else {
        *w = cw;
        *h = (int)((long long)cw * fh / fw);
    }
    *x = (cw - *w) / 2;
    *y = (ch - *h) / 2;
}

#ifdef _WIN32
#define COBJMACROS
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <string.h>

static HWND                      g_wnd;
static ID3D11Device             *g_dev;
static ID3D11DeviceContext      *g_ctx;
static IDXGISwapChain           *g_sc;
static int                       g_flip;              /* a flip-model chain: Present can drop instead of waiting */
static ID3D11RenderTargetView   *g_rtv;
static ID3D11Texture2D          *g_tex;
static ID3D11ShaderResourceView *g_srv;
static ID3D11VertexShader       *g_vs;
static ID3D11PixelShader        *g_ps, *g_psl;       /* a picture; the overlay layer over it */
static ID3D11BlendState         *g_bs_over;          /* the layer: by its alpha */
static ID3D11Buffer             *g_cb;               /* the picture's size, and window pixels per texel */
static ID3D11SamplerState       *g_smp, *g_smp_lin;  /* point (the picture), linear (FXAA's taps) */
static int                       g_fxaa;              /* FXAA on the game's picture (present_set_fxaa) */
static ID3D11RasterizerState    *g_rs;
static ID3D11Texture2D          *g_ui_tex;            /* the port's own windows (ui_layer.h) */
static ID3D11ShaderResourceView *g_ui_srv;
static ID3D11PixelShader        *g_psu;               /* as psl, smooth: another size than the window's is no staircase */
static int g_ui_w, g_ui_h;
static unsigned g_ui_have;
static int g_tex_w, g_tex_h, g_buf_w, g_buf_h, g_resize, g_ok;

/* PS = (the picture's width and height in texels, window pixels per texel, 1: FXAA). psl draws
 * the overlay layer (alpha 0 where it is empty) over the picture by its alpha. */
static const char BLIT_SRC[] =
    "Texture2D t : register(t0);\n"
    "SamplerState s : register(s0);\n"
    "SamplerState sl : register(s1);\n"
    "cbuffer P : register(b0) { float4 PS; };\n"
    "struct V { float4 p : SV_Position; float2 uv : TEXCOORD0; };\n"
    "V vsb(uint id : SV_VertexID) {\n"
    "    V o; float2 uv = float2((id << 1) & 2, id & 2);\n"
    "    o.uv = uv; o.p = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); return o;\n"
    "}\n"
    /* A picture bigger than the window (internal resolution above what the window needs, PS.z < 1):
     * each window pixel is the average of the texels under it, weighted by how much of each it
     * covers -- supersampling. One texel picked instead would shimmer. */
    "float3 area(float2 uv) {\n"
    "    float2 c = uv * PS.xy, h = min(0.5 / PS.z, 4.0);\n"
    "    float2 a = c - h, b = c + h;\n"
    "    int2 i0 = int2(floor(a)), i1 = int2(ceil(b)) - 1, last = int2(PS.xy) - 1;\n"
    "    float3 sum = float3(0, 0, 0); float ws = 0;\n"
    "    [loop] for (int y = i0.y; y <= i1.y; y++) [loop] for (int x = i0.x; x <= i1.x; x++) {\n"
    "        float2 lo = max(a, float2(x, y)), hi = min(b, float2(x + 1, y + 1));\n"
    "        float w = max(hi.x - lo.x, 0.0) * max(hi.y - lo.y, 0.0);\n"
    "        sum += t.Load(int3(clamp(int2(x, y), int2(0, 0), last), 0)).rgb * w; ws += w;\n"
    "    }\n"
    "    return sum / max(ws, 1e-6);\n"
    "}\n"
    "static const float3 L = float3(0.299, 0.587, 0.114);\n"
    "float3 tap(float2 uv) { return t.SampleLevel(sl, uv, 0).rgb; }\n"
    /* FXAA of the texel centred at c: FXAA 2's edge blend, with FXAA 3's contrast threshold so
     * low-contrast texels (flat areas, texture detail, 16-bit colour steps) stay as they are. It
     * is worked out once per texel and the texel is then shown as it is (nearest): worked out per
     * window pixel, between texels, it came out as grain. */
    "float3 fxaa_at(float2 c, float2 px) {\n"
    "    float3 m = tap(c), nw = tap(c + float2(-1, -1) * px), ne = tap(c + float2(1, -1) * px);\n"
    "    float3 sw = tap(c + float2(-1, 1) * px), se = tap(c + float2(1, 1) * px);\n"
    "    float lnw = dot(nw, L), lne = dot(ne, L), lsw = dot(sw, L), lse = dot(se, L), lm = dot(m, L);\n"
    "    float lmin = min(lm, min(min(lnw, lne), min(lsw, lse))), lmax = max(lm, max(max(lnw, lne), max(lsw, lse)));\n"
    "    if (lmax - lmin < max(1.0 / 16.0, lmax * 0.125)) return m;\n"
    "    float2 d = float2(-((lnw + lne) - (lsw + lse)), (lnw + lsw) - (lne + lse));\n"
    "    float red = max((lnw + lne + lsw + lse) * 0.03125, 1.0 / 128.0);\n"
    "    d = clamp(d / (min(abs(d.x), abs(d.y)) + red), -8.0, 8.0) * px;\n"
    "    float3 a = 0.5 * (tap(c + d * (1.0 / 3.0 - 0.5)) + tap(c + d * (2.0 / 3.0 - 0.5)));\n"
    "    float3 b = a * 0.5 + 0.25 * (tap(c - d * 0.5) + tap(c + d * 0.5));\n"
    "    float lb = dot(b, L);\n"
    "    return (lb < lmin || lb > lmax) ? a : b;\n"
    "}\n"
    "float4 psb(V i) : SV_Target {\n"
    "    float3 c;\n"
    "    if (PS.z < 0.999) c = area(i.uv);\n"                                /* supersampled: no FXAA */
    "    else if (PS.w > 0.5) { float2 px = 1.0 / PS.xy; c = fxaa_at((floor(i.uv * PS.xy) + 0.5) * px, px); }\n"
    "    else c = t.Sample(s, i.uv).rgb;\n"
    "    return float4(c, 1);\n"
    "}\n"
    "float4 psl(V i) : SV_Target { float4 c = t.Sample(s, i.uv); if (c.a <= 0.0) discard; return c; }\n"
    "float4 psu(V i) : SV_Target { return t.Sample(sl, i.uv); }\n";

static ID3DBlob *compile(const char *entry, const char *target) {
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = D3DCompile(BLIT_SRC, sizeof BLIT_SRC - 1, "present", NULL, NULL, entry, target, 0, 0, &code, &err);
    if (FAILED(hr)) {
        fprintf(stderr, "present: shader %s: %s\n", entry, err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "?");
        if (err) ID3D10Blob_Release(err);
        return NULL;
    }
    if (err) ID3D10Blob_Release(err);
    return code;
}

static void release_rtv(void) {
    if (g_rtv) { ID3D11RenderTargetView_Release(g_rtv); g_rtv = NULL; }
}

static int make_rtv(void) {
    ID3D11Texture2D *back = NULL;
    if (FAILED(IDXGISwapChain_GetBuffer(g_sc, 0, &IID_ID3D11Texture2D, (void **)&back))) return -1;
    HRESULT hr = ID3D11Device_CreateRenderTargetView(g_dev, (ID3D11Resource *)back, NULL, &g_rtv);
    D3D11_TEXTURE2D_DESC d;
    ID3D11Texture2D_GetDesc(back, &d);
    g_buf_w = (int)d.Width; g_buf_h = (int)d.Height;
    ID3D11Texture2D_Release(back);
    return FAILED(hr) ? -1 : 0;
}

static int new_texture(int w, int h, ID3D11Texture2D **tex, ID3D11ShaderResourceView **srv) {
    D3D11_TEXTURE2D_DESC d;
    memset(&d, 0, sizeof d);
    d.Width = (UINT)w; d.Height = (UINT)h; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DYNAMIC;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE; d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(ID3D11Device_CreateTexture2D(g_dev, &d, NULL, tex))) return -1;
    return FAILED(ID3D11Device_CreateShaderResourceView(g_dev, (ID3D11Resource *)*tex, NULL, srv)) ? -1 : 0;
}

static int make_texture(int w, int h) {
    if (g_srv) { ID3D11ShaderResourceView_Release(g_srv); g_srv = NULL; }
    if (g_tex) { ID3D11Texture2D_Release(g_tex); g_tex = NULL; }
    if (new_texture(w, h, &g_tex, &g_srv) != 0) return -1;
    g_tex_w = w; g_tex_h = h;
    return 0;
}

int present_init(HWND wnd) {
    g_wnd = wnd;
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                   NULL, 0, D3D11_SDK_VERSION, &g_dev, &fl, &g_ctx);
    if (FAILED(hr)) { fprintf(stderr, "present: no D3D11 device (0x%08lX); using GDI\n", (unsigned long)hr); return -1; }
    {   /* At most one frame queued ahead of the GPU (DXGI's default is 3): when the GPU falls behind
         * (a high D3D11 scale, texture scaling), the picture would otherwise reach the screen up to
         * three frames after the game drew it. */
        IDXGIDevice1 *d1 = NULL;
        if (SUCCEEDED(ID3D11Device_QueryInterface(g_dev, &IID_IDXGIDevice1, (void **)&d1))) {
            IDXGIDevice1_SetMaximumFrameLatency(d1, 1);
            IDXGIDevice1_Release(d1);
        }
    }

    IDXGIDevice *xd = NULL; IDXGIAdapter *ad = NULL; IDXGIFactory *fac = NULL;
    if (FAILED(ID3D11Device_QueryInterface(g_dev, &IID_IDXGIDevice, (void **)&xd)) ||
        FAILED(IDXGIDevice_GetAdapter(xd, &ad)) ||
        FAILED(IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory, (void **)&fac))) {
        fprintf(stderr, "present: no DXGI factory; using GDI\n");
        if (xd) IDXGIDevice_Release(xd);
        if (ad) IDXGIAdapter_Release(ad);
        return -1;
    }
    DXGI_SWAP_CHAIN_DESC sd;
    memset(&sd, 0, sizeof sd);
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = 2;
    sd.OutputWindow = wnd;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    hr = IDXGIFactory_CreateSwapChain(fac, (IUnknown *)g_dev, &sd, &g_sc);
    g_flip = SUCCEEDED(hr);
    if (FAILED(hr)) {
        sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD; sd.BufferCount = 1;
        hr = IDXGIFactory_CreateSwapChain(fac, (IUnknown *)g_dev, &sd, &g_sc);
    }
    if (SUCCEEDED(hr)) IDXGIFactory_MakeWindowAssociation(fac, wnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    IDXGIFactory_Release(fac); IDXGIAdapter_Release(ad); IDXGIDevice_Release(xd);
    if (FAILED(hr)) { fprintf(stderr, "present: no swap chain (0x%08lX); using GDI\n", (unsigned long)hr); return -1; }

    ID3DBlob *vsb = compile("vsb", "vs_4_0"), *psb = compile("psb", "ps_4_0"), *psl = compile("psl", "ps_4_0"), *psu = compile("psu", "ps_4_0");
    if (!vsb || !psb) return -1;
    ID3D11Device_CreateVertexShader(g_dev, ID3D10Blob_GetBufferPointer(vsb), ID3D10Blob_GetBufferSize(vsb), NULL, &g_vs);
    ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(psb), ID3D10Blob_GetBufferSize(psb), NULL, &g_ps);
    if (psl) { ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(psl), ID3D10Blob_GetBufferSize(psl), NULL, &g_psl); ID3D10Blob_Release(psl); }
    if (psu) { ID3D11Device_CreatePixelShader(g_dev, ID3D10Blob_GetBufferPointer(psu), ID3D10Blob_GetBufferSize(psu), NULL, &g_psu); ID3D10Blob_Release(psu); }
    ID3D10Blob_Release(vsb); ID3D10Blob_Release(psb);
    {
        D3D11_BLEND_DESC bd;
        memset(&bd, 0, sizeof bd);
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA; bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO; bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        ID3D11Device_CreateBlendState(g_dev, &bd, &g_bs_over);
        D3D11_BUFFER_DESC cd;
        memset(&cd, 0, sizeof cd);
        cd.ByteWidth = 16; cd.Usage = D3D11_USAGE_DYNAMIC; cd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        ID3D11Device_CreateBuffer(g_dev, &cd, NULL, &g_cb);
    }

    D3D11_SAMPLER_DESC smp;
    memset(&smp, 0, sizeof smp);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    smp.AddressU = smp.AddressV = smp.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    smp.MaxLOD = D3D11_FLOAT32_MAX;
    ID3D11Device_CreateSamplerState(g_dev, &smp, &g_smp);
    smp.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    ID3D11Device_CreateSamplerState(g_dev, &smp, &g_smp_lin);
    D3D11_RASTERIZER_DESC rd;
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID; rd.CullMode = D3D11_CULL_NONE; rd.DepthClipEnable = TRUE;
    ID3D11Device_CreateRasterizerState(g_dev, &rd, &g_rs);
    if (!g_vs || !g_ps || !g_smp || !g_smp_lin || !g_rs || !g_cb || make_rtv() != 0) {
        fprintf(stderr, "present: setup failed; using GDI\n");
        return -1;
    }
    g_ok = 1;
    fprintf(stderr, "present: window output on the GPU (swap chain %dx%d)\n", g_buf_w, g_buf_h);
    return 0;
}

void present_resized(void) { g_resize = 1; }
int present_active(void) { return g_ok; }
int present_ui(void) { return g_ok && g_psu && g_bs_over; }

void present_set_fxaa(int on) { g_fxaa = on != 0; }
int  present_fxaa(void) { return g_fxaa; }

int present_device(void **dev, void **ctx) {
    if (!g_ok) return -1;
    *dev = g_dev;
    *ctx = g_ctx;
    return 0;
}

static D3D11_VIEWPORT g_vp;
static uint64_t n_shown, n_dropped;

void present_stats(uint64_t *shown, uint64_t *dropped) {
    if (shown) *shown = n_shown;
    if (dropped) *dropped = n_dropped;
}

/* The swap chain at the window's size, cleared, and the viewport for a picture of fw x fh's
 * shape. 0; 1 when minimised (nothing to draw); -1 on failure (GDI from then on). */
static int begin_frame(int fw, int fh) {
    if (!g_ok) return -1;
    RECT rc;
    GetClientRect(g_wnd, &rc);
    const int cw = rc.right - rc.left, ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return 1;
    if (g_resize || cw != g_buf_w || ch != g_buf_h) {
        g_resize = 0;
        ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 0, NULL, NULL);
        release_rtv();
        if (FAILED(IDXGISwapChain_ResizeBuffers(g_sc, 0, (UINT)cw, (UINT)ch, DXGI_FORMAT_UNKNOWN, 0)) || make_rtv() != 0) {
            fprintf(stderr, "present: resize failed; using GDI\n");
            g_ok = 0;
            return -1;
        }
    }
    const float black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext_ClearRenderTargetView(g_ctx, g_rtv, black);
    int x, y, vw, vh;
    present_fit_picture(g_buf_w, g_buf_h, fw, fh, &x, &y, &vw, &vh);
    D3D11_VIEWPORT vp = { (float)x, (float)y, (float)vw, (float)vh, 0.0f, 1.0f };
    g_vp = vp;
    return 0;
}

/* One triangle over the viewport: `ps` reading `srv` (tw x th texels), FXAA if fxaa, blended by
 * `bs` (NULL: none). It sets every state it uses: the renderer draws on this device too. */
static void draw_pass(ID3D11ShaderResourceView *srv, int tw, int th, ID3D11PixelShader *ps, int fxaa, ID3D11BlendState *bs) {
    const float p[4] = { (float)tw, (float)th, g_vp.Width / (float)tw, fxaa ? 1.0f : 0.0f };
    D3D11_MAPPED_SUBRESOURCE m;
    if (SUCCEEDED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        memcpy(m.pData, p, sizeof p);
        ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_cb, 0);
    }
    ID3D11DeviceContext_OMSetRenderTargets(g_ctx, 1, &g_rtv, NULL);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, bs, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_OMSetDepthStencilState(g_ctx, NULL, 0);
    ID3D11DeviceContext_RSSetViewports(g_ctx, 1, &g_vp);
    ID3D11DeviceContext_RSSetState(g_ctx, g_rs);
    ID3D11DeviceContext_IASetInputLayout(g_ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(g_ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetShader(g_ctx, g_vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(g_ctx, ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(g_ctx, 0, 1, &g_cb);
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &srv);
    ID3D11SamplerState *smp[2] = { g_smp, g_smp_lin };
    ID3D11DeviceContext_PSSetSamplers(g_ctx, 0, 2, smp);
    ID3D11DeviceContext_Draw(g_ctx, 3, 0);
    ID3D11ShaderResourceView *none = NULL;
    ID3D11DeviceContext_PSSetShaderResources(g_ctx, 0, 1, &none);
    ID3D11DeviceContext_OMSetBlendState(g_ctx, NULL, NULL, 0xFFFFFFFFu);
}

/* The port's own windows over the finished picture. */
static void draw_ui(void) {
    int w, h;
    unsigned serial;
    if (!present_ui()) return;
    const uint32_t *px = ui_layer_lock(&w, &h, &serial);
    if (!px) return;
    if (!g_ui_srv || w != g_ui_w || h != g_ui_h) {
        if (g_ui_srv) { ID3D11ShaderResourceView_Release(g_ui_srv); g_ui_srv = NULL; }
        if (g_ui_tex) { ID3D11Texture2D_Release(g_ui_tex); g_ui_tex = NULL; }
        if (new_texture(w, h, &g_ui_tex, &g_ui_srv) != 0) { ui_layer_unlock(); return; }
        g_ui_w = w; g_ui_h = h;
        g_ui_have = serial - 1;
    }
    if (serial != g_ui_have) {
        D3D11_MAPPED_SUBRESOURCE m;
        if (SUCCEEDED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_ui_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            for (int y = 0; y < h; y++) memcpy((uint8_t *)m.pData + (size_t)y * m.RowPitch, px + (size_t)y * w, (size_t)w * 4);
            ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_ui_tex, 0);
            g_ui_have = serial;
        }
    }
    ui_layer_unlock();
    draw_pass(g_ui_srv, w, h, g_psu, 0, g_bs_over);
}

static int end_frame(void) {
    draw_ui();
    /* No vsync wait: the scheduler paces frames to the vblank. And no wait at all on a
     * flip-model chain: this runs on the game's thread, so when the picture before has not been
     * taken yet (the GPU behind, or the compositor) this one is dropped and the next one shown.
     * Waiting here stalled the game for seconds above 1x internal resolution, which shows every
     * frame. */
    HRESULT hr = IDXGISwapChain_Present(g_sc, 0, g_flip ? DXGI_PRESENT_DO_NOT_WAIT : 0);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) { n_dropped++; return 0; }
    if (FAILED(hr) && hr != DXGI_STATUS_OCCLUDED) {
        fprintf(stderr, "present: Present failed (0x%08lX); using GDI\n", (unsigned long)hr);
        g_ok = 0;
        return -1;
    }
    n_shown++;
    return 0;
}

/* The CPU's picture (w x h) into g_tex. 0; 1 if it could not be mapped now; -1 on failure. */
static int upload(const uint32_t *px, int w, int h) {
    if ((w != g_tex_w || h != g_tex_h) && make_texture(w, h) != 0) { g_ok = 0; return -1; }
    D3D11_MAPPED_SUBRESOURCE m;
    if (FAILED(ID3D11DeviceContext_Map(g_ctx, (ID3D11Resource *)g_tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return 1;
    for (int y = 0; y < h; y++) memcpy((uint8_t *)m.pData + (size_t)y * m.RowPitch, px + (size_t)y * w, (size_t)w * 4);
    ID3D11DeviceContext_Unmap(g_ctx, (ID3D11Resource *)g_tex, 0);
    return 0;
}

int present_frame(const uint32_t *px, int w, int h) {
    const int r = begin_frame(w, h);
    if (r) return r < 0 ? -1 : 0;
    const int u = upload(px, w, h);
    if (u) return u < 0 ? -1 : 0;
    draw_pass(g_srv, w, h, g_ps, 0, NULL);
    return end_frame();
}

int present_frame_layer(const uint32_t *px, const uint32_t *layer, int w, int h) {
    const int r = begin_frame(w, h);
    if (r) return r < 0 ? -1 : 0;
    int u = upload(px, w, h);
    if (u) return u < 0 ? -1 : 0;
    draw_pass(g_srv, w, h, g_ps, g_fxaa, NULL);
    if (layer && g_psl && g_bs_over) {                  /* the same texture again: Map DISCARD gives new memory */
        u = upload(layer, w, h);
        if (u < 0) return -1;
        if (u == 0) draw_pass(g_srv, w, h, g_psl, 0, g_bs_over);
    }
    return end_frame();
}

int present_frame_hd(void *frame_srv, int fw, int fh, const uint32_t *layer, int lw, int lh) {
    const int r = begin_frame(lw, lh);                  /* the PSP picture's shape: fw x fh is a multiple */
    if (r) return r < 0 ? -1 : 0;
    draw_pass((ID3D11ShaderResourceView *)frame_srv, fw, fh, g_ps, g_fxaa, NULL);
    if (layer && g_psl && g_bs_over) {
        const int u = upload(layer, lw, lh);
        if (u < 0) return -1;
        if (u == 0) draw_pass(g_srv, lw, lh, g_psl, 0, g_bs_over);
    }
    return end_frame();
}
#endif
