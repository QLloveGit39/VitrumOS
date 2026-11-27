/* ============================================================
 * VitrumOS - boot splash
 * by The CongaHub Team
 *
 * Full-screen software splash: glass logo, progress ring + bar,
 * status line, and the CongaHub Team brand mark (assets/brand.png,
 * converted to kernel/brand.h by tools/png2c.py).
 * ============================================================ */
#include "gfx.h"
#include "splash.h"
#include "wm.h"
#include "timer.h"
#include "io.h"

#define SPLASH_MAX (1024u * 768u)
static uint32_t splash_img[SPLASH_MAX];
static int splash_saved;
static char status_line[64];

static void str_copy(char *dst, const char *src, int max)
{
    int i = 0;
    for (; src[i] && i < max - 1; i++)
        dst[i] = src[i];
    dst[i] = 0;
}

static uint32_t lerp3(uint32_t a, uint32_t b, uint32_t c, uint32_t t)
{
    if (t < 128u)
        return gfx_lerp(a, b, t << 1);
    return gfx_lerp(b, c, (t - 128u) << 1);
}

static void splash_bg(void)
{
    uint32_t W = gfx_w(), H = gfx_h();
    for (uint32_t y = 0; y < H; y++) {
        uint32_t t = (y << 8) / H;
        gfx_rect(0, y, W, 1, lerp3(0x0B2740u, 0x11496Au, 0x04121Bu, t));
    }
    /* soft aurora behind the logo */
    int cx = (int)W / 2, cy = (int)H * 37 / 100;
    int rad = 430, r2 = rad * rad;
    for (int y = cy - rad; y <= cy + rad; y++) {
        int dy = y - cy;
        for (int x = cx - rad; x <= cx + rad; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 >= r2)
                continue;
            uint32_t t = (uint32_t)(r2 - d2) * 256u / (uint32_t)r2;
            uint32_t a = (52u * t * t) >> 16;
            if (a)
                gfx_blend((uint32_t)x, (uint32_t)y, 0x38BDF8u, a);
        }
    }
}

static void splash_draw(int pct)
{
    uint32_t W = gfx_w(), H = gfx_h();
    int cx = (int)W / 2;

    gfx_clip_reset();
    splash_bg();

    /* glass ball logo + progress ring */
    gfx_glass_ball(cx, (int)H * 37 / 100, 72);
    gfx_ring(cx, (int)H * 37 / 100, 100.0f, 2.0f, 0xFFFFFF, 26);
    if (pct > 0)
        gfx_arc(cx, (int)H * 37 / 100, 100, 192, 192 + (uint32_t)(pct * 256 / 100),
                4, 0x9BE7FBu, 225);

    /* wordmark + tagline */
    gfx_text_centered(376, "VitrumOS", 0xF2FDFFu, 5);
    gfx_text_centered(428, "liquid glass, made simple", 0x9FD8ECu, 1);

    /* status + bar */
    gfx_text_centered(470, status_line, 0xCFEFFFu, 1);

    int bx = cx - 190, by = 492, bw = 380, bh = 8;
    gfx_round_rect((uint32_t)bx, (uint32_t)by, (uint32_t)bw, (uint32_t)bh, 4,
                   0xFFFFFFu, 34);
    if (pct > 0) {
        int fw = bw * pct / 100;
        if (fw < bh)
            fw = bh;
        gfx_round_rect((uint32_t)bx, (uint32_t)by, (uint32_t)fw, (uint32_t)bh, 4,
                       0x9BE7FBu, 235);
    }

    /* percentage */
    {
        char pc[8];
        int n = 0, v = pct;
        if (v >= 100) {
            pc[n++] = '1';
            pc[n++] = '0';
            pc[n++] = '0';
        } else {
            if (v >= 10)
                pc[n++] = (char)('0' + v / 10);
            pc[n++] = (char)('0' + v % 10);
        }
        pc[n++] = '%';
        pc[n] = 0;
        gfx_text((uint32_t)(bx + bw - n * 8), (uint32_t)(by + 16), pc, 0x7FB6CCu, 1);
    }

    /* brand mark lives in About only (winver style); the splash keeps text */
    gfx_text_centered(604, "by The CongaHub Team", 0x8FC9DDu, 1);

    gfx_present();
}

void splash_begin(void)
{
    splash_saved = 0;
    str_copy(status_line, "Starting VitrumOS ...", (int)sizeof(status_line));
    splash_draw(2);
}

void splash_progress(int pct, const char *msg)
{
    if (pct < 0)
        pct = 0;
    if (pct > 100)
        pct = 100;
    if (msg)
        str_copy(status_line, msg, (int)sizeof(status_line));
    splash_draw(pct);
    if (pct >= 100 && !splash_saved && gfx_w() * gfx_h() <= SPLASH_MAX) {
        gfx_save(splash_img);
        splash_saved = 1;
    }
}

void splash_fade_out(void)
{
    if (!splash_saved) {
        wm_composite_all();
        return;
    }
    for (int a = 208; a > 0; a -= 26) {
        wm_composite_all();
        gfx_frame_blend(splash_img, (uint32_t)a);
        gfx_present();
        uint32_t t0 = timer_ticks();
        while ((uint32_t)(timer_ticks() - t0) < 2u)
            cpu_hlt();
    }
    wm_composite_all();
}
