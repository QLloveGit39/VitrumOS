/* ============================================================
 * VitrumOS - M1: graphics engine
 * by The CongaHub Team
 *
 * Software rasterizer with:
 *  - pixel/rect/blend, Ice Glass gradients
 *  - AA circle / ring / bilinear-AA line
 *  - SDF rounded rect with coverage-mask cache
 *  - soft shadow from box-blurred mask (cached)
 *  - bitmap text (8x8 font, scaled)
 *  - sprite blit, Q16 fixed-point trig, arcs, glass ball
 * ============================================================ */
#include "gfx.h"
#include "font8x8.h"

/* ---------- state ---------- */
/* All drawing goes to a cached RAM backbuffer (FB); the real video memory (VF)
 * is only touched by gfx_present*(), sequentially. On real hardware VRAM is
 * uncached MMIO: reading it per blended pixel is ~100x slower than RAM. */
static uint32_t *FB;  /* backbuffer (RAM, W*H, pitch == W) */
static uint32_t *VF;  /* real framebuffer (VRAM) */
static uint32_t W, H, PITCH4, VPITCH4;

/* clip rectangle, x1/y1 exclusive; defaults to the whole screen */
static int CLIP_X0, CLIP_Y0, CLIP_X1, CLIP_Y1;

/* saved target state for gfx_target() */
static uint32_t *TGT_FB;
static uint32_t TGT_W, TGT_H, TGT_PITCH;

#define GFX_MAX_W 1024u
#define GFX_MAX_H 768u
static uint32_t backbuf[GFX_MAX_W * GFX_MAX_H];

float gfx_sqrtf(float x)
{
    float r;
    __asm__("fsqrt" : "=t"(r) : "0"(x)); /* x87 sqrt, no libm needed */
    return r;
}

uint32_t gfx_w(void) { return W; }
uint32_t gfx_h(void) { return H; }

/* ---------- clipping ---------- */
void gfx_clip_reset(void)
{
    CLIP_X0 = 0;
    CLIP_Y0 = 0;
    CLIP_X1 = (int)W;
    CLIP_Y1 = (int)H;
}

void gfx_clip_set(int x, int y, int w, int h)
{
    int x1 = x + w, y1 = y + h;
    if (x < CLIP_X0) x = CLIP_X0;
    if (y < CLIP_Y0) y = CLIP_Y0;
    if (x1 > CLIP_X1) x1 = CLIP_X1;
    if (y1 > CLIP_Y1) y1 = CLIP_Y1;
    if (x1 < x) x1 = x;
    if (y1 < y) y1 = y;
    CLIP_X0 = x;
    CLIP_Y0 = y;
    CLIP_X1 = x1;
    CLIP_Y1 = y1;
}

void gfx_clip_get(int *x, int *y, int *w, int *h)
{
    if (x) *x = CLIP_X0;
    if (y) *y = CLIP_Y0;
    if (w) *w = CLIP_X1 - CLIP_X0;
    if (h) *h = CLIP_Y1 - CLIP_Y0;
}

/* ---------- pixel ops ---------- */
void gfx_put(uint32_t x, uint32_t y, uint32_t rgb)
{
    if (x < (uint32_t)CLIP_X0 || y < (uint32_t)CLIP_Y0 ||
        x >= (uint32_t)CLIP_X1 || y >= (uint32_t)CLIP_Y1)
        return;
    FB[y * PITCH4 + x] = rgb;
}

void gfx_blend(uint32_t x, uint32_t y, uint32_t rgb, uint32_t a)
{
    if (x < (uint32_t)CLIP_X0 || y < (uint32_t)CLIP_Y0 ||
        x >= (uint32_t)CLIP_X1 || y >= (uint32_t)CLIP_Y1 || a == 0)
        return;
    if (a >= 255) {
        FB[y * PITCH4 + x] = rgb;
        return;
    }
    uint32_t *p = &FB[y * PITCH4 + x];
    uint32_t dst = *p;
    uint32_t ia = 255u - a;
    uint32_t r = ((((rgb >> 16) & 0xFFu) * a + ((dst >> 16) & 0xFFu) * ia) >> 8) & 0xFFu;
    uint32_t g = ((((rgb >> 8) & 0xFFu) * a + ((dst >> 8) & 0xFFu) * ia) >> 8) & 0xFFu;
    uint32_t b = (((rgb & 0xFFu) * a + (dst & 0xFFu) * ia) >> 8) & 0xFFu;
    *p = (r << 16) | (g << 8) | b;
}

/* ---------- color math (t: 0..256) ---------- */
static int32_t lerp_chan(int32_t a, int32_t b, int32_t t)
{
    return a + (((b - a) * t) >> 8);
}

uint32_t gfx_lerp(uint32_t c1, uint32_t c2, uint32_t t)
{
    if (t > 256u)
        t = 256u;
    int32_t r = lerp_chan((c1 >> 16) & 0xFF, (c2 >> 16) & 0xFF, (int32_t)t);
    int32_t g = lerp_chan((c1 >> 8) & 0xFF, (c2 >> 8) & 0xFF, (int32_t)t);
    int32_t b = lerp_chan(c1 & 0xFF, c2 & 0xFF, (int32_t)t);
    return GFX_RGB(r, g, b);
}

uint32_t gfx_ice(uint32_t t) /* 0..256: hi -> mid -> deep */
{
    if (t < 128u)
        return gfx_lerp(GFX_ICE_HI, GFX_ICE_MID, t << 1);
    if (t > 256u)
        t = 256u;
    return gfx_lerp(GFX_ICE_MID, GFX_ICE_LO, (t - 128u) << 1);
}

/* ---------- rects & background ---------- */
void gfx_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb)
{
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++)
            gfx_put(x + i, y + j, rgb);
}

void gfx_rect_blend(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                    uint32_t rgb, uint32_t alpha)
{
    for (uint32_t j = 0; j < h; j++)
        for (uint32_t i = 0; i < w; i++)
            gfx_blend(x + i, y + j, rgb, alpha);
}

void gfx_background_ice(void)
{
    for (uint32_t y = 0; y < H; y++) {
        uint32_t c = gfx_ice((y << 8) / H);
        uint32_t *row = FB + y * PITCH4;
        for (uint32_t x = 0; x < W; x++)
            row[x] = c;
    }
}

/* ---------- integer sqrt + AA helpers (no x87 in hot paths) ---------- */
uint32_t gfx_isqrt(uint32_t n)
{
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > n)
        bit >>= 2;
    while (bit) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

/* coverage 0..256 of a half-pixel edge at signed distance sd8 (negative=inside) */
static inline uint32_t cov8(int32_t sd8)
{
    int32_t c = 128 - sd8;
    if (c <= 0)
        return 0;
    if (c >= 256)
        return 256;
    return (uint32_t)c;
}

/* ---------- AA circle / ring ---------- */
/* sub-pixel version: centre and radius in 1/16 px, so motion can be smooth
 * instead of snapping to whole pixels */
void gfx_circle_fx(int cx16, int cy16, int r16, uint32_t rgb, uint32_t alpha)
{
    if (r16 <= 0)
        return;
    int x0 = (cx16 - r16) >> 4, x1 = (cx16 + r16) >> 4;
    int y0 = (cy16 - r16) >> 4, y1 = (cy16 + r16) >> 4;
    for (int y = y0; y <= y1; y++) {
        int dy = ((y << 4) + 8) - cy16;
        uint32_t dy2 = (uint32_t)(dy * dy);
        for (int x = x0; x <= x1; x++) {
            int dx = ((x << 4) + 8) - cx16;
            int32_t d16 = (int32_t)gfx_isqrt(dy2 + (uint32_t)(dx * dx));
            uint32_t cov = cov8((d16 - r16) << 4);
            if (!cov)
                continue;
            gfx_blend((uint32_t)x, (uint32_t)y, rgb, (alpha * cov) >> 8);
        }
    }
}

void gfx_ring_fx(int cx16, int cy16, int r16, int t16, uint32_t rgb, uint32_t alpha)
{
    if (t16 < 16)
        t16 = 16;
    int32_t o16 = r16 + t16 / 2;
    int32_t i16 = r16 - t16 / 2;
    int rad = r16 + t16 / 2;
    int x0 = (cx16 - rad) >> 4, x1 = (cx16 + rad) >> 4;
    int y0 = (cy16 - rad) >> 4, y1 = (cy16 + rad) >> 4;
    for (int y = y0; y <= y1; y++) {
        int dy = ((y << 4) + 8) - cy16;
        uint32_t dy2 = (uint32_t)(dy * dy);
        for (int x = x0; x <= x1; x++) {
            int dx = ((x << 4) + 8) - cx16;
            int32_t d16 = (int32_t)gfx_isqrt(dy2 + (uint32_t)(dx * dx));
            uint32_t cov = cov8((int32_t)(d16 - o16) << 4);
            uint32_t cov_in = cov8((i16 - d16) << 4);
            if (cov_in < cov)
                cov = cov_in;
            if (!cov)
                continue;
            gfx_blend((uint32_t)x, (uint32_t)y, rgb, (alpha * cov) >> 8);
        }
    }
}

void gfx_circle(int cx, int cy, float r, uint32_t rgb, uint32_t alpha)
{
    gfx_circle_fx((cx << 4) + 8, (cy << 4) + 8, (int)(r * 16.0f + 0.5f), rgb, alpha);
}

void gfx_ring(int cx, int cy, float r, float thick, uint32_t rgb, uint32_t alpha)
{
    gfx_ring_fx((cx << 4) + 8, (cy << 4) + 8, (int)(r * 16.0f + 0.5f),
                (int)(thick * 16.0f + 0.5f), rgb, alpha);
}

/* ---------- bilinear-AA line ---------- */
static void line_plot4(float fx, float fy, uint32_t rgb, uint32_t alpha)
{
    int xi = (int)fx, yi = (int)fy;
    float ax = fx - (float)xi, ay = fy - (float)yi;
    uint32_t a00 = (uint32_t)((float)alpha * (1.0f - ax) * (1.0f - ay));
    uint32_t a10 = (uint32_t)((float)alpha * ax * (1.0f - ay));
    uint32_t a01 = (uint32_t)((float)alpha * (1.0f - ax) * ay);
    uint32_t a11 = (uint32_t)((float)alpha * ax * ay);
    gfx_blend((uint32_t)xi, (uint32_t)yi, rgb, a00);
    gfx_blend((uint32_t)(xi + 1), (uint32_t)yi, rgb, a10);
    gfx_blend((uint32_t)xi, (uint32_t)(yi + 1), rgb, a01);
    gfx_blend((uint32_t)(xi + 1), (uint32_t)(yi + 1), rgb, a11);
}

void gfx_line(int x0, int y0, int x1, int y1, uint32_t rgb, uint32_t alpha)
{
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx;
    int ady = dy < 0 ? -dy : dy;
    int steps = adx > ady ? adx : ady;
    if (steps == 0) {
        gfx_blend((uint32_t)x0, (uint32_t)y0, rgb, alpha);
        return;
    }
    float fx = (float)x0, fy = (float)y0;
    float sx = (float)dx / (float)steps, sy = (float)dy / (float)steps;
    for (int i = 0; i <= steps; i++) {
        line_plot4(fx, fy, rgb, alpha);
        fx += sx;
        fy += sy;
    }
}

/* ============================================================
 * SDF rounded-rect mask cache
 * ============================================================ */
#define CACHE_SLOTS   16
#define ARENA_SIZE    (3u * 1024u * 1024u) /* masks + shadow buffers (fixed scene needs ~1.8MB) */

typedef struct {
    uint32_t w, h, r, s; /* s = spread (shadows), 0 for plain masks */
    uint8_t *cov;
    int kind;            /* 0 = rrect mask, 1 = shadow (padded, blurred) */
} cache_ent;

static cache_ent cache[CACHE_SLOTS];
static int cache_next;
static uint8_t arena[ARENA_SIZE];
static uint32_t arena_used;

static uint8_t *arena_alloc(uint32_t n)
{
    n = (n + 15u) & ~15u;
    if (arena_used + n > ARENA_SIZE) {
        arena_used = 0;
        for (int i = 0; i < CACHE_SLOTS; i++) {
            cache[i].cov = 0;
            cache[i].kind = -1;
        }
        cache_next = 0;
    }
    uint8_t *p = arena + arena_used;
    arena_used += n;
    return p;
}

/* coverage of rounded rect (ox,oy,w,h,r) into buffer with given row stride */
static void build_rrect_cov(uint8_t *cov, uint32_t stride, uint32_t ox, uint32_t oy,
                            uint32_t w, uint32_t h, uint32_t r)
{
    float hw = (float)w * 0.5f, hh = (float)h * 0.5f;
    float rad = (float)r;
    if (rad > hw)
        rad = hw;
    if (rad > hh)
        rad = hh;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = cov + (oy + y) * stride + ox;
        for (uint32_t x = 0; x < w; x++) {
            float px = (float)x + 0.5f - hw;
            float py = (float)y + 0.5f - hh;
            float ax = px < 0.0f ? -px : px;
            float ay = py < 0.0f ? -py : py;
            float qx = ax - (hw - rad);
            float qy = ay - (hh - rad);
            float mx = qx > 0.0f ? qx : 0.0f;
            float my = qy > 0.0f ? qy : 0.0f;
            float d = gfx_sqrtf(mx * mx + my * my);
            float mn = qx > qy ? qx : qy;
            if (mn > 0.0f)
                mn = 0.0f;
            d += mn - rad;
            float a = 0.5f - d;
            int c;
            if (a <= 0.0f)
                c = 0;
            else if (a >= 1.0f)
                c = 255;
            else
                c = (int)(a * 255.0f + 0.5f);
            row[x] = (uint8_t)c;
        }
    }
}

static const uint8_t *rrect_mask(uint32_t w, uint32_t h, uint32_t r)
{
    if (w == 0 || h == 0)
        return 0;
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (cache[i].cov && cache[i].kind == 0 &&
            cache[i].w == w && cache[i].h == h && cache[i].r == r)
            return cache[i].cov;

    uint8_t *cov = arena_alloc(w * h);
    build_rrect_cov(cov, w, 0, 0, w, h, r);

    int slot = cache_next % CACHE_SLOTS;
    cache_next++;
    cache[slot].w = w;
    cache[slot].h = h;
    cache[slot].r = r;
    cache[slot].s = 0;
    cache[slot].kind = 0;
    cache[slot].cov = cov;
    return cov;
}

void gfx_round_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r,
                    uint32_t rgb, uint32_t alpha)
{
    const uint8_t *cov = rrect_mask(w, h, r);
    if (!cov || alpha == 0)
        return;
    for (uint32_t j = 0; j < h; j++) {
        uint32_t py = y + j;
        if (py >= H)
            break;
        for (uint32_t i = 0; i < w; i++) {
            uint32_t c = cov[j * w + i];
            if (!c)
                continue;
            uint32_t a = (alpha * c) >> 8;
            if (a)
                gfx_blend(x + i, py, rgb, a);
        }
    }
}

void gfx_round_rect_stroke(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r,
                           uint32_t thick, uint32_t rgb, uint32_t alpha)
{
    if (thick == 0 || w <= 2 * thick || h <= 2 * thick)
        return;
    const uint8_t *outer = rrect_mask(w, h, r);
    uint32_t ir = r > thick ? r - thick : 0;
    const uint8_t *inner = rrect_mask(w - 2 * thick, h - 2 * thick, ir);
    if (!outer || !inner)
        return;
    uint32_t iw = w - 2 * thick, ih = h - 2 * thick;
    for (uint32_t j = 0; j < h; j++) {
        uint32_t py = y + j;
        if (py >= H)
            break;
        for (uint32_t i = 0; i < w; i++) {
            uint32_t co = outer[j * w + i];
            if (!co)
                continue;
            uint32_t ci = 0;
            if (i >= thick && j >= thick && i < thick + iw && j < thick + ih)
                ci = inner[(j - thick) * iw + (i - thick)];
            uint32_t c = co > ci ? co - ci : 0;
            if (!c)
                continue;
            uint32_t a = (alpha * c) >> 8;
            if (a)
                gfx_blend(x + i, py, rgb, a);
        }
    }
}

/* ---------- box blur (separable, u8, running sums) ---------- */
static int clampi(int v, int hi) { return v < 0 ? 0 : (v > hi ? hi : v); }

static void blur_h(const uint8_t *src, uint8_t *dst, int w, int h, int rad)
{
    int div = 2 * rad + 1;
    uint32_t inv = 65536u / (uint32_t)div;
    for (int y = 0; y < h; y++) {
        const uint8_t *row = src + y * w;
        uint8_t *out = dst + y * w;
        int sum = 0;
        for (int i = -rad; i <= rad; i++)
            sum += row[clampi(i, w - 1)];
        for (int x = 0; x < w; x++) {
            out[x] = (uint8_t)(((uint32_t)sum * inv) >> 16);
            sum += (int)row[clampi(x + rad + 1, w - 1)] -
                   (int)row[clampi(x - rad, w - 1)];
        }
    }
}

static void blur_v(const uint8_t *src, uint8_t *dst, int w, int h, int rad)
{
    int div = 2 * rad + 1;
    uint32_t inv = 65536u / (uint32_t)div;
    for (int x = 0; x < w; x++) {
        int sum = 0;
        for (int i = -rad; i <= rad; i++)
            sum += src[clampi(i, h - 1) * w + x];
        for (int y = 0; y < h; y++) {
            dst[y * w + x] = (uint8_t)(((uint32_t)sum * inv) >> 16);
            sum += (int)src[clampi(y + rad + 1, h - 1) * w + x] -
                   (int)src[clampi(y - rad, h - 1) * w + x];
        }
    }
}

void gfx_shadow(int x, int y, uint32_t w, uint32_t h, uint32_t r,
                uint32_t spread, uint32_t alpha)
{
    if (spread == 0)
        spread = 1;
    uint32_t pw = w + 2 * spread, ph = h + 2 * spread;

    const uint8_t *cov = 0;
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (cache[i].cov && cache[i].kind == 1 &&
            cache[i].w == w && cache[i].h == h &&
            cache[i].r == r && cache[i].s == spread) {
            cov = cache[i].cov;
            break;
        }

    if (!cov) {
        uint8_t *m = arena_alloc(pw * ph);
        uint8_t *tmp = arena_alloc(pw * ph);
        for (uint32_t i = 0; i < pw * ph; i++)
            m[i] = 0;
        build_rrect_cov(m, pw, spread, spread, w, h, r);
        /* two box-blur passes -> near-gaussian */
        blur_h(m, tmp, (int)pw, (int)ph, (int)spread);
        blur_v(tmp, m, (int)pw, (int)ph, (int)spread);
        blur_h(m, tmp, (int)pw, (int)ph, (int)(spread / 2 + 1));
        blur_v(tmp, m, (int)pw, (int)ph, (int)(spread / 2 + 1));

        int slot = cache_next % CACHE_SLOTS;
        cache_next++;
        cache[slot].w = w;
        cache[slot].h = h;
        cache[slot].r = r;
        cache[slot].s = spread;
        cache[slot].kind = 1;
        cache[slot].cov = m;
        cov = m;
    }

    int sx = (int)x - (int)spread;
    int sy = (int)y - (int)spread;
    for (uint32_t j = 0; j < ph; j++) {
        int py = sy + (int)j;
        if (py < 0 || (uint32_t)py >= H)
            continue;
        for (uint32_t i = 0; i < pw; i++) {
            uint32_t c = cov[j * pw + i];
            if (!c)
                continue;
            int px = sx + (int)i;
            if (px < 0 || (uint32_t)px >= W)
                continue;
            gfx_blend((uint32_t)px, (uint32_t)py, GFX_BLACK, (alpha * c) >> 8);
        }
    }
}

/* ============================================================
 * Compositor building blocks
 * ============================================================ */

void gfx_target(uint32_t *buf, uint32_t w, uint32_t h)
{
    TGT_FB = FB;
    TGT_W = W;
    TGT_H = H;
    TGT_PITCH = PITCH4;
    FB = buf;
    W = w;
    H = h;
    PITCH4 = w;
    gfx_clip_reset();
}

void gfx_target_end(void)
{
    FB = TGT_FB;
    W = TGT_W;
    H = TGT_H;
    PITCH4 = TGT_PITCH;
    gfx_clip_reset();
}

void gfx_blit_rrect(int dx, int dy, uint32_t w, uint32_t h, uint32_t r,
                    const uint32_t *src)
{
    if (!src)
        return;
    const uint8_t *cov = rrect_mask(w, h, r);
    if (!cov)
        return;
    for (uint32_t j = 0; j < h; j++) {
        for (uint32_t i = 0; i < w; i++) {
            uint32_t c = cov[j * w + i];
            if (!c)
                continue;
            /* window surfaces are opaque RGB, the mask provides the alpha */
            gfx_blend((uint32_t)(dx + (int)i), (uint32_t)(dy + (int)j),
                      src[j * w + i] & 0xFFFFFFu, c);
        }
    }
}

void gfx_round_rect_band(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t r,
                         int y0, int y1, uint32_t rgb, uint32_t alpha)
{
    if (y0 < 0)
        y0 = 0;
    if (y1 > (int)h)
        y1 = (int)h;
    if (y0 >= y1 || alpha == 0)
        return;
    const uint8_t *cov = rrect_mask(w, h, r);
    if (!cov)
        return;
    for (int j = y0; j < y1; j++) {
        for (uint32_t i = 0; i < w; i++) {
            uint32_t c = cov[j * w + i];
            if (!c)
                continue;
            uint32_t a = (alpha * c) >> 8;
            if (a)
                gfx_blend(x + i, y + (uint32_t)j, rgb, a);
        }
    }
}

/* ---------- frosted glass ---------- */
#define GL_MAX_W  512
#define GL_MAX_H  448
#define GL_DOWN   4
#define GL_SW_MAX ((GL_MAX_W / GL_DOWN) + 16)
#define GL_SH_MAX ((GL_MAX_H / GL_DOWN) + 16)
static uint32_t gl_a[GL_SW_MAX * GL_SH_MAX];
static uint32_t gl_b[GL_SW_MAX * GL_SH_MAX];

static inline int iclamp(int v, int hi)
{
    return v < 0 ? 0 : (v > hi ? hi : v);
}

static inline uint32_t avg4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    uint32_t rb = (((a & 0x00FF00FFu) + (b & 0x00FF00FFu) +
                    (c & 0x00FF00FFu) + (d & 0x00FF00FFu)) >> 2) & 0x00FF00FFu;
    uint32_t g = (((a & 0x0000FF00u) + (b & 0x0000FF00u) +
                   (c & 0x0000FF00u) + (d & 0x0000FF00u)) >> 2) & 0x0000FF00u;
    return rb | g;
}

static uint32_t gl_sample(const uint32_t *src, int stride, int ox, int oy,
                          int w, int h, int x, int y)
{
    return src[(oy + iclamp(y, h - 1)) * stride + ox + iclamp(x, w - 1)];
}

/* weighted channel mix, f = 0..255 */
static inline uint32_t mix2(uint32_t a, uint32_t b, uint32_t f)
{
    uint32_t ia = 255u - f;
    uint32_t r = ((((a >> 16) & 0xFFu) * ia + ((b >> 16) & 0xFFu) * f) >> 8) & 0xFFu;
    uint32_t g = ((((a >> 8) & 0xFFu) * ia + ((b >> 8) & 0xFFu) * f) >> 8) & 0xFFu;
    uint32_t bl = (((a & 0xFFu) * ia + (b & 0xFFu) * f) >> 8) & 0xFFu;
    return (r << 16) | (g << 8) | bl;
}

static void box_h(const uint32_t *s, uint32_t *d, int w, int h, int rad)
{
    int div = 2 * rad + 1;
    uint32_t inv = 65536u / (uint32_t)div;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = s + (uint32_t)y * (uint32_t)w;
        uint32_t *o = d + (uint32_t)y * (uint32_t)w;
        int ar = 0, ag = 0, ab = 0;
        for (int x = -rad; x <= rad; x++) {
            uint32_t p = row[iclamp(x, w - 1)];
            ar += (int)((p >> 16) & 0xFFu);
            ag += (int)((p >> 8) & 0xFFu);
            ab += (int)(p & 0xFFu);
        }
        for (int x = 0; x < w; x++) {
            o[x] = ((uint32_t)((ar * (int)inv) >> 16) << 16) |
                   ((uint32_t)((ag * (int)inv) >> 16) << 8) |
                   (uint32_t)((ab * (int)inv) >> 16);
            uint32_t pin = row[iclamp(x + rad + 1, w - 1)];
            uint32_t pout = row[iclamp(x - rad, w - 1)];
            ar += (int)((pin >> 16) & 0xFFu) - (int)((pout >> 16) & 0xFFu);
            ag += (int)((pin >> 8) & 0xFFu) - (int)((pout >> 8) & 0xFFu);
            ab += (int)(pin & 0xFFu) - (int)(pout & 0xFFu);
        }
    }
}

static void box_v(const uint32_t *s, uint32_t *d, int w, int h, int rad)
{
    int div = 2 * rad + 1;
    uint32_t inv = 65536u / (uint32_t)div;
    for (int x = 0; x < w; x++) {
        int ar = 0, ag = 0, ab = 0;
        for (int y = -rad; y <= rad; y++) {
            uint32_t p = s[(uint32_t)iclamp(y, h - 1) * (uint32_t)w + (uint32_t)x];
            ar += (int)((p >> 16) & 0xFFu);
            ag += (int)((p >> 8) & 0xFFu);
            ab += (int)(p & 0xFFu);
        }
        for (int y = 0; y < h; y++) {
            d[(uint32_t)y * (uint32_t)w + (uint32_t)x] =
                ((uint32_t)((ar * (int)inv) >> 16) << 16) |
                ((uint32_t)((ag * (int)inv) >> 16) << 8) |
                (uint32_t)((ab * (int)inv) >> 16);
            uint32_t pin = s[(uint32_t)iclamp(y + rad + 1, h - 1) * (uint32_t)w + (uint32_t)x];
            uint32_t pout = s[(uint32_t)iclamp(y - rad, h - 1) * (uint32_t)w + (uint32_t)x];
            ar += (int)((pin >> 16) & 0xFFu) - (int)((pout >> 16) & 0xFFu);
            ag += (int)((pin >> 8) & 0xFFu) - (int)((pout >> 8) & 0xFFu);
            ab += (int)(pin & 0xFFu) - (int)(pout & 0xFFu);
        }
    }
}

void gfx_glass_panel(int x, int y, int w, int h, int r,
                     const uint32_t *src, int src_stride, int src_ox, int src_oy,
                     uint32_t tint, uint32_t tint_a, int blur)
{
    if (!src || w <= 0 || h <= 0 || w > GL_MAX_W || h > GL_MAX_H)
        return;
    int margin = blur + GL_DOWN;
    int sw = (w + 2 * margin + GL_DOWN - 1) / GL_DOWN + 2;
    int sh = (h + 2 * margin + GL_DOWN - 1) / GL_DOWN + 2;
    if (sw > GL_SW_MAX)
        sw = GL_SW_MAX;
    if (sh > GL_SH_MAX)
        sh = GL_SH_MAX;

    /* downsample: 4 taps per cell */
    for (int j = 0; j < sh; j++) {
        int py = -margin + j * GL_DOWN;
        for (int i = 0; i < sw; i++) {
            int px = -margin + i * GL_DOWN;
            gl_a[j * sw + i] =
                avg4(gl_sample(src, src_stride, src_ox, src_oy, w, h, px, py),
                     gl_sample(src, src_stride, src_ox, src_oy, w, h, px + 2, py),
                     gl_sample(src, src_stride, src_ox, src_oy, w, h, px, py + 2),
                     gl_sample(src, src_stride, src_ox, src_oy, w, h, px + 2, py + 2));
        }
    }

    /* two box passes ~ gaussian */
    int rad = blur / GL_DOWN;
    if (rad < 1)
        rad = 1;
    box_h(gl_a, gl_b, sw, sh, rad);
    box_v(gl_b, gl_a, sw, sh, rad);
    box_h(gl_a, gl_b, sw, sh, rad);
    box_v(gl_b, gl_a, sw, sh, rad);

    /* tint + top sheen at the low resolution (cheap, low frequency) */
    for (int j = 0; j < sh; j++) {
        int sy = j * GL_DOWN;
        uint32_t sheen = sy < h ? (uint32_t)((h - sy) * 26) / (uint32_t)h : 0;
        uint32_t *row = gl_a + j * sw;
        for (int i = 0; i < sw; i++) {
            uint32_t c = gfx_lerp(row[i], tint, tint_a);
            row[i] = sheen ? gfx_lerp(c, GFX_WHITE, sheen) : c;
        }
    }

    /* bilinear upsample inside the rounded mask */
    const uint8_t *cov = rrect_mask((uint32_t)w, (uint32_t)h, (uint32_t)r);
    if (!cov)
        return;
    for (int j = 0; j < h; j++) {
        int v = ((j + margin) << 16) / GL_DOWN;
        int v0 = v >> 16;
        uint32_t fy = (uint32_t)((v >> 8) & 0xFF);
        if (v0 > sh - 2) { v0 = sh - 2; fy = 255; }
        const uint32_t *r0 = gl_a + (uint32_t)v0 * (uint32_t)sw;
        const uint32_t *r1 = r0 + sw;
        for (int i = 0; i < w; i++) {
            uint32_t c8 = cov[j * w + i];
            if (!c8)
                continue;
            int u = ((i + margin) << 16) / GL_DOWN;
            int u0 = u >> 16;
            uint32_t fx = (uint32_t)((u >> 8) & 0xFF);
            if (u0 > sw - 2) { u0 = sw - 2; fx = 255; }
            uint32_t c0 = mix2(r0[u0], r0[u0 + 1], fx);
            uint32_t c1 = mix2(r1[u0], r1[u0 + 1], fx);
            uint32_t c = mix2(c0, c1, fy);
            gfx_blend((uint32_t)(x + i), (uint32_t)(y + j), c, c8);
        }
    }
}

void gfx_frame_blend(const uint32_t *src, uint32_t alpha)
{
    if (!src || alpha == 0)
        return;
    uint32_t ia = 255u - alpha;
    for (uint32_t y = 0; y < H; y++) {
        const uint32_t *s = src + y * W;
        uint32_t *d = FB + y * PITCH4;
        for (uint32_t x = 0; x < W; x++) {
            uint32_t p = s[x], q = d[x];
            uint32_t rr = (((p >> 16) & 0xFFu) * alpha + ((q >> 16) & 0xFFu) * ia) >> 8;
            uint32_t gg = (((p >> 8) & 0xFFu) * alpha + ((q >> 8) & 0xFFu) * ia) >> 8;
            uint32_t bb = ((p & 0xFFu) * alpha + (q & 0xFFu) * ia) >> 8;
            d[x] = (rr << 16) | (gg << 8) | bb;
        }
    }
}

/* ---------- text (8x8 font, scaled) ---------- */
void gfx_text(uint32_t x, uint32_t y, const char *s, uint32_t rgb, uint32_t scale)
{
    uint32_t cx = x;
    for (; *s; s++) {
        if (*s == '\n') {
            cx = x;
            y += 8u * scale;
            continue;
        }
        unsigned char c = (unsigned char)*s;
        if (c > 127)
            c = '?';
        for (uint32_t row = 0; row < 8; row++) {
            unsigned char bits = font8x8_basic[c][row];
            for (uint32_t col = 0; col < 8; col++) {
                if (bits & (1u << col)) {
                    for (uint32_t sy = 0; sy < scale; sy++)
                        for (uint32_t sx = 0; sx < scale; sx++)
                            gfx_put(cx + col * scale + sx, y + row * scale + sy, rgb);
                }
            }
        }
        cx += 8u * scale;
    }
}

uint32_t gfx_text_width(const char *s, uint32_t scale)
{
    uint32_t n = 0, best = 0;
    for (; *s; s++) {
        if (*s == '\n') {
            if (n > best)
                best = n;
            n = 0;
            continue;
        }
        n++;
    }
    if (n > best)
        best = n;
    return best * 8u * scale;
}

void gfx_text_centered(uint32_t y, const char *s, uint32_t rgb, uint32_t scale)
{
    uint32_t w = gfx_text_width(s, scale);
    gfx_text((W - w) / 2, y, s, rgb, scale);
}

/* ---------- sprites ---------- */
void gfx_sprite_blit(int x, int y, const gfx_sprite *s, uint32_t alpha)
{
    for (uint32_t j = 0; j < s->h; j++) {
        int py = y + (int)j;
        if (py < 0 || (uint32_t)py >= H)
            continue;
        for (uint32_t i = 0; i < s->w; i++) {
            int px = x + (int)i;
            if (px < 0 || (uint32_t)px >= W)
                continue;
            uint32_t p = s->pix[j * s->w + i];
            uint32_t a = (p >> 24) & 0xFFu;
            if (!a)
                continue;
            gfx_blend((uint32_t)px, (uint32_t)py, p & 0xFFFFFFu, (a * alpha) >> 8);
        }
    }
}

void gfx_sprite_blit_center(int cx, int cy, const gfx_sprite *s, uint32_t alpha)
{
    gfx_sprite_blit(cx - (int)s->w / 2, cy - (int)s->h / 2, s, alpha);
}

/* ---------- Q16 trig ---------- */
static int32_t sin_tab[256];

static void trig_init(void)
{
    for (int i = 0; i < 256; i++) {
        float a = (float)i * (6.28318530718f / 256.0f);
        float x = a;
        /* wrap to [-pi, pi] */
        if (x > 3.14159265359f)
            x -= 6.28318530718f;
        float x2 = x * x;
        float s = x * (1.0f - x2 * (1.0f / 6.0f) + x2 * x2 * (1.0f / 120.0f) -
                       x2 * x2 * x2 * (1.0f / 5040.0f));
        sin_tab[i] = (int32_t)(s * 65536.0f);
    }
}

int32_t gfx_sin(uint32_t a256)
{
    return sin_tab[a256 & 0xFFu];
}

int32_t gfx_cos(uint32_t a256)
{
    return sin_tab[(a256 + 64u) & 0xFFu];
}

/* High-resolution sine: phase is Q16 of the table index (256 steps per turn),
 * linearly interpolated between neighbouring entries. Removes the visible
 * stepping of the 256-step table when used for animation. */
int32_t gfx_sin_hp(uint32_t phase_q16)
{
    uint32_t idx = (phase_q16 >> 16) & 0xFFu;
    uint32_t frac = (phase_q16 >> 8) & 0xFFu; /* 8-bit fraction of a step */
    int32_t s0 = sin_tab[idx];
    int32_t s1 = sin_tab[(idx + 1u) & 0xFFu];
    return s0 + (((s1 - s0) * (int32_t)frac) >> 8);
}

int32_t gfx_cos_hp(uint32_t phase_q16)
{
    return gfx_sin_hp(phase_q16 + (64u << 16));
}

/* ---------- arcs ---------- */
void gfx_arc(int cx, int cy, int r, uint32_t a0, uint32_t a1, int thick,
             uint32_t rgb, uint32_t alpha)
{
    if (a1 < a0)
        return;
    float brush = (float)thick * 0.5f;
    if (brush < 1.0f)
        brush = 1.0f;
    for (uint32_t a = a0; a <= a1; a++) {
        int px = cx + (int)(((int64_t)gfx_cos(a) * r) >> 16);
        int py = cy + (int)(((int64_t)gfx_sin(a) * r) >> 16);
        gfx_circle(px, py, brush, rgb, alpha);
    }
}

/* ---------- glass ball (logo, procedural) ---------- */
void gfx_glass_ball(int cx, int cy, int r)
{
    if (r < 4)
        return;
    int32_t r2 = r * r;
    /* radial gradient, focus at 10-11 o'clock */
    int32_t fx = cx - r / 3;
    int32_t fy = cy - r / 3;
    int32_t gmax2 = (216 * r2) / 100;
    for (int32_t dy = -r; dy <= r; dy++) {
        for (int32_t dx = -r; dx <= r; dx++) {
            int32_t d2 = dx * dx + dy * dy;
            if (d2 > r2)
                continue;
            int32_t fx2 = dx + cx - fx;
            int32_t fy2 = dy + cy - fy;
            int32_t fd2 = fx2 * fx2 + fy2 * fy2;
            int32_t t = (fd2 * 256) / gmax2;
            if (t > 256)
                t = 256;
            gfx_put((uint32_t)(cx + dx), (uint32_t)(cy + dy), gfx_ice((uint32_t)t));
        }
    }
    /* glass rim */
    gfx_ring(cx, cy, (float)r - 1.0f, 2.0f, GFX_ICE_HI, 70);
    /* specular highlight arc, 10-11 o'clock (angle 142..176 of 256) */
    {
        int thick = r / 7;
        if (thick < 2)
            thick = 2;
        gfx_arc(cx, cy, (r * 72) / 100, 142, 176, thick, GFX_WHITE, 205);
    }
    /* refraction crescent, 4-5 o'clock (angle 20..46) */
    {
        int thick = r / 12;
        if (thick < 2)
            thick = 2;
        gfx_arc(cx, cy, (r * 72) / 100, 20, 46, thick, GFX_ICE_HI, 130);
    }
}

/* ---------- frame save/restore (rep movsl) ---------- */
/* copy n dwords (never writes back the bumped pointers) */
static void copy_row(uint32_t *dst, const uint32_t *src, uint32_t n)
{
    __asm__ volatile("rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

void gfx_save(uint32_t *dst)
{
    for (uint32_t y = 0; y < H; y++)
        for (uint32_t x = 0; x < W; x++)
            dst[y * W + x] = FB[y * PITCH4 + x];
}

void gfx_restore(const uint32_t *src)
{
    if (W == PITCH4) {
        /* NOTE: "rep movsl" bumps EDI/ESI/ECX, so use locals - writing back a
           "+D"(FB) constraint would corrupt the framebuffer pointer. */
        uint32_t *d = FB;
        uint32_t n = W * H;
        __asm__ volatile("rep movsl"
                         : "+D"(d), "+S"(src), "+c"(n)
                         :
                         : "memory");
    } else {
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++)
                FB[y * PITCH4 + x] = src[y * W + x];
    }
}

/* restore one rectangle of the backbuffer from a saved full-frame image */
void gfx_restore_rect(const uint32_t *src, int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)W) w = (int)W - x;
    if (y + h > (int)H) h = (int)H - y;
    if (w <= 0 || h <= 0)
        return;
    for (int r = 0; r < h; r++) {
        uint32_t *d = FB + (uint32_t)(y + r) * PITCH4 + (uint32_t)x;
        const uint32_t *s = src + (uint32_t)(y + r) * W + (uint32_t)x;
        copy_row(d, s, (uint32_t)w);
    }
}

/* ---------- init ---------- */
void gfx_init(uint32_t *buf, uint32_t w, uint32_t h, uint32_t pitch_bytes)
{
    VF = buf;
    VPITCH4 = pitch_bytes >> 2;
    W = w;
    H = h;
    PITCH4 = w;   /* backbuffer is contiguous */
    FB = backbuf;
    for (int i = 0; i < CACHE_SLOTS; i++)
        cache[i].kind = -1;
    arena_used = 0;
    trig_init();
    gfx_clip_reset();
}

/* ---------- present backbuffer -> video memory ---------- */
void gfx_present(void)
{
    if (!VF)
        return;
    for (uint32_t y = 0; y < H; y++)
        copy_row(VF + y * VPITCH4, FB + y * PITCH4, W);
}

void gfx_present_rect(int x, int y, int w, int h)
{
    if (!VF)
        return;
    /* clip */
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)W) w = (int)W - x;
    if (y + h > (int)H) h = (int)H - y;
    if (w <= 0 || h <= 0)
        return;
    for (int r = 0; r < h; r++)
        copy_row(VF + (uint32_t)(y + r) * VPITCH4 + (uint32_t)x,
                 FB + (uint32_t)(y + r) * PITCH4 + (uint32_t)x, (uint32_t)w);
}
