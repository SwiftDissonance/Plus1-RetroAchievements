#ifndef PSP2I_PRESENT_H
#define PSP2I_PRESENT_H

#include <stdint.h>

#ifdef _WIN32
#include <windows.h>

int  present_init(HWND wnd);

int  present_frame(const uint32_t *px, int w, int h);
void present_resized(void);
int  present_active(void);
int  present_ui(void);      /* the port's own windows (ui_layer.h) can be shown over the picture */

/* The Direct3D 11 renderer draws on this device (present_device), so its
 * frames reach the window without leaving the GPU; each picture sets all the
 * state it uses. Above 1x internal resolution the renderer's frame is shown at
 * full size: present_frame_hd draws `frame_srv` (an ID3D11ShaderResourceView
 * on this device, fw x fh texels: the frame exactly), then the overlay `layer`
 * (lw x lh, 0xAARRGGBB, alpha 0 where it is empty: main.c draw_overlay_into)
 * over it by its alpha, if there is one. Returns as present_frame. */
int  present_frame_hd(void *frame_srv, int fw, int fh, const uint32_t *layer, int lw, int lh);
/* The game's picture px (w x h, without the overlay) and the overlay layer over it: as
 * present_frame_hd at 1x, so FXAA keeps off the overlay. */
int  present_frame_layer(const uint32_t *px, const uint32_t *layer, int w, int h);
/* FXAA (GRAPHICS > FXAA, fxaa= in Plus1.ini) on the game's picture, never on the overlay;
 * not on a picture bigger than the window (that one is supersampled instead). */
void present_set_fxaa(int on);
int  present_fxaa(void);
/* The device and its context (ID3D11Device *, ID3D11DeviceContext *). 0, or -1 without one. */
int  present_device(void **dev, void **ctx);
/* Pictures handed to the screen, and dropped because the one before was not taken yet. */
void present_stats(uint64_t *shown, uint64_t *dropped);
#endif

void present_fit(int cw, int ch, int fw, int fh, int *x, int *y, int *w, int *h);
/* CROP TO 16:9 (crop_16_9= in Plus1.ini, on by default; as PPSSPP's Crop to 16:9): the
 * PSP's 272 rows don't divide a 16:9 screen (1080 / 272 = 3.97), so every texel edge would land
 * between screen pixels and soften. With the crop the middle 270 rows fill the screen and the top
 * and bottom row fall just outside it: 1080p gets exactly 4x, 4K exactly 8x. */
void present_set_crop(int on);
int  present_crop(void);
/* present_fit for the game's picture (fw x fh: 480 x 272 or a multiple): with the crop on and a
 * window at least as wide as 16:9, the rectangle the middle 270/272 fits, grown to the whole
 * picture (so y < 0); else present_fit. */
void present_fit_picture(int cw, int ch, int fw, int fh, int *x, int *y, int *w, int *h);

#endif
