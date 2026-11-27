#pragma once
#include <stdint.h>

/* ---------- Ice Glass palette ---------- */
#define GFX_ICE_HI  0xA8F0FFu
#define GFX_ICE_MID 0x38BDF8u
#define GFX_ICE_LO  0x0C4A6Eu
#define GFX_WHITE   0xFFFFFFu
#define GFX_BLACK   0x000000u

#define GFX_RGB(r, g, b) \
    ((uint32_t)((((uint32_t)(r) & 0xFFu) << 16) | (((uint32_t)(g) & 0xFFu) << 8) | ((uint32_t)(b) & 0xFFu)))

typedef struct {
    uint32_t w, h;
    const uint32_t *pix; /* 0xAARRGGBB straight alpha */
} gfx_sprite;

void gfx_init(uint32_t *buf, uint32_t w, uint32_t h, uint32_t pitch_bytes);
uint32_t gfx_w(void);
uint32_t gfx_h(void);

/* backbuffer -> video memory */
void gfx_present(void);
void gfx_present_rect(int x, int y, int w, int h);

void gfx_put(uint32_t x, uint32_t y, uint32_t rgb);
void gfx_blend(uint32_t x, uint32_t y, uint32_t rgb, uint32_t a); /* a: 0..255 */

void gfx_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb);
void gfx_rect_blend(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb, uint32_t alpha);
void gfx_background_ice(void);

uint32_t gfx_lerp(uint32_t c1, uint32_t c2, uint32_t t); /* t: 0..256 */
uint32_t gfx_ice(uint32_t t);                           /* ice glass ramp */

/* AA shapes; r/thick are floats for sub-pixel edges */
void gfx_circle(int cx, int cy, float r, uint32_t rgb, uint32_t alpha);
void gfx_ring(int cx, int cy, float r, float thick, uint32_t rgb, uint32_t alpha);
/* sub-pixel variants: centre/radius/thickness in 1/16 px (smooth motion) */
void gfx_circle_fx(int cx16, int cy16, int r16, uint32_t rgb, uint32_t alpha);
void gfx_ring_fx(int cx16, int cy16, int r16, int t16, uint32_t rgb, uint32_t alpha);
uint32_t gfx_isqrt(uint32_t n);
void gfx_line(int x0, int y0, int x1, int y1, uint32_t rgb, uint32_t alpha);

/* SDF rounded rect: coverage mask computed once, cached by (w,h,r) */
void gfx_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r,
                    uint32_t rgb, uint32_t alpha);
void gfx_round_rect_stroke(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r,
                           uint32_t thick, uint32_t rgb, uint32_t alpha);
/* soft shadow: padded rounded-rect mask, box-blurred, cached */
void gfx_shadow(int x, int y, uint32_t w, uint32_t h, uint32_t r,
                uint32_t spread, uint32_t alpha);

void gfx_text(uint32_t x, uint32_t y, const char *s, uint32_t rgb, uint32_t scale);
void gfx_text_centered(uint32_t y, const char *s, uint32_t rgb, uint32_t scale);
uint32_t gfx_text_width(const char *s, uint32_t scale);

void gfx_sprite_blit(int x, int y, const gfx_sprite *s, uint32_t alpha);
void gfx_sprite_blit_center(int cx, int cy, const gfx_sprite *s, uint32_t alpha);

/* ---------- compositor support ---------- */
/* clip rectangle: every drawing call is clipped to it (intersected) */
void gfx_clip_set(int x, int y, int w, int h);
void gfx_clip_reset(void);
void gfx_clip_get(int *x, int *y, int *w, int *h);

/* render into an offscreen surface (w*h dwords, stride = w) */
void gfx_target(uint32_t *buf, uint32_t w, uint32_t h);
void gfx_target_end(void);

/* blit a surface, masked by a cached rounded-rect coverage mask */
void gfx_blit_rrect(int dx, int dy, uint32_t w, uint32_t h, uint32_t r,
                    const uint32_t *src);
/* blend rgb over a rounded rect, limited to relative rows [y0,y1) */
void gfx_round_rect_band(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r,
                         int y0, int y1, uint32_t rgb, uint32_t alpha);

/* Frosted glass panel: downsample + box blur of the backdrop `src`
 * (panel-local coords, src_ox/src_oy = panel origin inside src),
 * tinted + top sheen, drawn at (x,y) with the rounded-rect mask. */
void gfx_glass_panel(int x, int y, int w, int h, int r,
                     const uint32_t *src, int src_stride, int src_ox, int src_oy,
                     uint32_t tint, uint32_t tint_a, int blur);

/* blend a full-screen saved frame over the current one (splash fade) */
void gfx_frame_blend(const uint32_t *src, uint32_t alpha);

/* frame save/restore (W*H dwords) for scene baking */
void gfx_save(uint32_t *dst);
void gfx_restore(const uint32_t *src);
void gfx_restore_rect(const uint32_t *src, int x, int y, int w, int h);

/* Q16 fixed-point trig; angle unit = 1/256 turn */
int32_t gfx_sin(uint32_t a256);
int32_t gfx_cos(uint32_t a256);
/* phase in Q16 of the 256-step table index -> interpolated value (Q16) */
int32_t gfx_sin_hp(uint32_t phase_q16);
int32_t gfx_cos_hp(uint32_t phase_q16);
void gfx_arc(int cx, int cy, int r, uint32_t a0, uint32_t a1, int thick,
             uint32_t rgb, uint32_t alpha);
void gfx_glass_ball(int cx, int cy, int r);

float gfx_sqrtf(float x);
