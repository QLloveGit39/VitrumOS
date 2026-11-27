/* ============================================================
 * VitrumOS - M2 demo: interactive frame loop
 *
 *  - draws into a cached RAM backbuffer, only damaged rects are
 *    pushed to video memory (VRAM is uncached MMIO on real hw)
 *  - 60 fps pacing via PIT
 *  - mouse cursor + keyboard input + system stats
 * ============================================================ */
#include "gfx.h"
#include "demo.h"
#include "serial.h"
#include "timer.h"
#include "ps2.h"
#include "pmm.h"
#include "heap.h"
#include "io.h"
#include "mtrr.h"

/* ---------- profiler ---------- */
static uint32_t prof_frames;
static uint32_t prof_restore, prof_draw, prof_present, prof_px;

static inline uint32_t rdtsc32(void)
{
    uint32_t lo;
    __asm__ volatile("rdtsc" : "=a"(lo) : : "edx");
    return lo;
}

/* ---------- small string helpers ---------- */
static char *s_append(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = '\0';
    return p;
}

static char *s_u32(char *p, uint32_t v)
{
    char tmp[10];
    int n = 0;
    if (v == 0)
        tmp[n++] = '0';
    while (v) {
        tmp[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n)
        *p++ = tmp[--n];
    *p = '\0';
    return p;
}

static char *s_mb(char *p, uint64_t bytes)
{
    return s_u32(p, (uint32_t)(bytes / (1024u * 1024u)));
}

/* ---------- damage tracking ---------- */
#define MAX_DAMAGE 24
typedef struct {
    int x, y, w, h;
} rect_t;

static rect_t dmg_list[MAX_DAMAGE];
static int dmg_n;
static int dmg_full;
static uint32_t dmg_px;

static void dmg_reset(void)
{
    dmg_n = 0;
    dmg_full = 0;
    dmg_px = 0;
}

static void dmg_add(int x, int y, int w, int h)
{
    if (dmg_full)
        return;
    if (w <= 0 || h <= 0)
        return;
    if (dmg_n >= MAX_DAMAGE) {
        dmg_full = 1; /* fall back to a whole-frame update */
        return;
    }
    dmg_list[dmg_n].x = x;
    dmg_list[dmg_n].y = y;
    dmg_list[dmg_n].w = w;
    dmg_list[dmg_n].h = h;
    dmg_n++;
    dmg_px += (uint32_t)(w * h);
}

/* ---------- glass card ---------- */
static void glass_card(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                       const char *title)
{
    gfx_shadow(x, y, w, h, 26, 16, 110);
    gfx_round_rect(x, y, w, h, 26, GFX_RGB(8, 34, 56), 145);
    gfx_round_rect(x, y, w, h, 26, GFX_ICE_MID, 30);
    gfx_round_rect_stroke(x, y, w, h, 26, 2, GFX_ICE_HI, 120);
    gfx_text(x + 22, y + 18, title, GFX_WHITE, 2);
}

/* ---------- cursor sprite (arrow, built once) ---------- */
#define CUR_W 22
#define CUR_H 28
static uint32_t cur_pix[CUR_W * CUR_H];
static gfx_sprite cursor;

static int point_in_poly(const int *poly, int n, float px, float py)
{
    int inside = 0;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = (float)poly[i * 2], yi = (float)poly[i * 2 + 1];
        float xj = (float)poly[j * 2], yj = (float)poly[j * 2 + 1];
        if (((yi > py) != (yj > py)) &&
            (px < (xj - xi) * (py - yi) / (yj - yi) + xi))
            inside = !inside;
    }
    return inside;
}

static void cursor_init(void)
{
    static const int poly[] = {
        2, 2,   2, 22,   7, 17,   11, 26,   14, 24,   10, 16,   17, 16
    };
    uint8_t mask[CUR_W * CUR_H];
    for (int y = 0; y < CUR_H; y++)
        for (int x = 0; x < CUR_W; x++)
            mask[y * CUR_W + x] = (uint8_t)point_in_poly(poly, 7, (float)x + 0.5f,
                                                         (float)y + 0.5f);
    for (int y = 0; y < CUR_H; y++) {
        for (int x = 0; x < CUR_W; x++) {
            uint32_t px = 0;
            if (mask[y * CUR_W + x]) {
                int edge = 0;
                if (x == 0 || !mask[y * CUR_W + x - 1])
                    edge = 1;
                if (x == CUR_W - 1 || !mask[y * CUR_W + x + 1])
                    edge = 1;
                if (y == 0 || !mask[(y - 1) * CUR_W + x])
                    edge = 1;
                if (y == CUR_H - 1 || !mask[(y + 1) * CUR_W + x])
                    edge = 1;
                px = edge ? (0xE0u << 24) | GFX_RGB(4, 22, 38)
                          : (0xFFu << 24) | GFX_WHITE;
            }
            cur_pix[y * CUR_W + x] = px;
        }
    }
    cursor.w = CUR_W;
    cursor.h = CUR_H;
    cursor.pix = cur_pix;
}

/* ---------- bubbles ----------
 * Motion: absolute phase in Q16 of the 256-step sine table, derived from
 * milliseconds (phase_from_ms), linearly interpolated (gfx_sin_hp), positions
 * in 1/16 px so the AA rasteriser draws the fractional part.
 * Old code used t_ms/12 (integer) + the raw table + int() rounding, i.e. three
 * layers of quantisation, which made the bubbles stall and jump.
 */
#define N_BUBBLES 4
static int bub_r[N_BUBBLES];
static int bub_x16[N_BUBBLES], bub_y16[N_BUBBLES];   /* current, 1/16 px */
static int bub_px16[N_BUBBLES], bub_py16[N_BUBBLES]; /* previous frame */

/* phase in Q16 of the table index, from absolute milliseconds.
 * (whole<<16 + (rem<<16)/step) has 1 ms resolution (~0.009 px of motion),
 * and the 32-bit wrap is invisible because the sine index is mod 2^24. */
static uint32_t phase_from_ms(uint32_t t_ms, uint32_t step_ms)
{
    uint32_t whole = t_ms / step_ms;
    uint32_t rem = t_ms - whole * step_ms;
    return (whole << 16) + ((rem << 16) / step_ms);
}

static void bubbles_init(void)
{
    for (int i = 0; i < N_BUBBLES; i++) {
        bub_r[i] = 27 + i * 3;
    }
}

static void bubbles_step(uint32_t t_ms)
{
    for (int i = 0; i < N_BUBBLES; i++) {
        /* bubbles differ by 64 table steps (x) and 40 steps (y) */
        int32_t sx = gfx_cos_hp(phase_from_ms(t_ms + i * 64u * 12u, 12u));
        int32_t sy = gfx_sin_hp(phase_from_ms(t_ms + i * 40u * 9u, 9u));
        bub_x16[i] = (660 + i * 78) * 16 + (int)(((int64_t)sx * (26 * 16)) >> 16);
        bub_y16[i] = (250 + i * 62) * 16 + (int)(((int64_t)sy * (30 * 16)) >> 16);
    }
}

/* ---------- baked static scene ---------- */
#define BUF_MAX (1024u * 768u)
static uint32_t bake_buf[BUF_MAX];
static int baked;

static void draw_static_scene(void)
{
    uint32_t H = gfx_h();
    gfx_background_ice();

    gfx_text_centered(16, "VitrumOS - M2 Kernel Core", GFX_RGB(6, 40, 66), 2);
    gfx_text_centered(42, "GDT | IDT | PIC | PIT 1000Hz | PMM | heap | PS/2 kbd+mouse | 60fps",
                      GFX_RGB(10, 62, 92), 1);

    glass_card(60, 80, 430, 200, "System");
    glass_card(60, 310, 430, 330, "Input");
    glass_card(530, 80, 430, 560, "Animation & Timing");

    {
        char line[96], *p;
        p = s_append(line, "PMM usable: ");
        p = s_mb(p, pmm_usable_bytes());
        p = s_append(p, " MB   free: ");
        p = s_mb(p, pmm_free_bytes());
        s_append(p, " MB");
        gfx_text(82, 136, line, GFX_ICE_HI, 1);
    }

    gfx_text(82, 282, mtrr_wc_state == 1 ? "FB cache: write-combining (MTRR)"
                                         : "FB cache: UNCACHED - no MTRR WC (slow)",
             mtrr_wc_state == 1 ? GFX_RGB(6, 40, 66) : GFX_RGB(138, 43, 30), 1);

    gfx_text(82, 366, "Type on the keyboard (QEMU sendkey / VM):", GFX_ICE_HI, 1);
    gfx_glass_ball(700, 530, 60);

    gfx_text(16, H - 36,
             "M2 OK - move the mouse, type, watch 60fps pacing", GFX_ICE_HI, 1);
}

/* ---------- dynamic layer ---------- */
static int text_height_for(const char *s, int len)
{
    int cols = (430 - 60) / 16; /* glyph advance at scale 2 */
    if (cols < 1)
        cols = 1;
    int lines = 1;
    int x = 0;
    for (int i = 0; i < len; i++) {
        if (s[i] == '\n') {
            x = 0;
            lines++;
            continue;
        }
        if (x >= cols) {
            x = 0;
            lines++;
        }
        x++;
    }
    int h = lines * 16 + 6;
    if (h > 330 - 84)
        h = 330 - 84;
    return h;
}

static void draw_dynamic(uint32_t t_ms, uint32_t mx, uint32_t my, uint32_t btn,
                         uint32_t fps, uint32_t frames, const char *input,
                         int input_len)
{
    char line[96], *p;

    p = s_append(line, "Heap used: ");
    p = s_u32(p, heap_used() / 1024u);
    p = s_append(p, " KB / ");
    p = s_u32(p, heap_capacity() / 1024u);
    s_append(p, " KB");
    gfx_text(82, 156, line, GFX_ICE_HI, 1);

    p = s_append(line, "Timer ticks: ");
    p = s_u32(p, timer_ticks());
    p = s_append(p, " @ ");
    p = s_u32(p, timer_hz());
    s_append(p, " Hz");
    gfx_text(82, 176, line, GFX_ICE_HI, 1);

    p = s_append(line, "Frames: ");
    p = s_u32(p, frames);
    p = s_append(p, "   FPS: ");
    p = s_u32(p, fps);
    s_append(p, "  (target 60)");
    gfx_text(82, 196, line, GFX_ICE_HI, 1);

    p = s_append(line, "Mouse: ");
    p = s_u32(p, mx);
    p = s_append(p, ",");
    p = s_u32(p, my);
    p = s_append(p, "  btn=");
    p = s_u32(p, btn);
    p = s_append(p, "  pkts=");
    p = s_u32(p, mouse_packets());
    gfx_text(82, 216, line, GFX_ICE_HI, 1);

    p = s_append(line, "Keys: ");
    p = s_u32(p, kbd_events());
    s_append(p, "  (type below)");
    gfx_text(82, 236, line, GFX_ICE_HI, 1);

    p = s_append(line, "Present: ");
    p = s_u32(p, dmg_px / 1000u);
    p = s_append(p, "k px/frame");
    gfx_text(82, 256, line, GFX_ICE_HI, 1);

    /* typed input with blinking caret */
    {
        int x = 82, y = 394;
        int caret_visible = (int)((t_ms / 500) & 1);
        for (int i = 0; i < input_len; i++) {
            char c = input[i];
            if (c == '\n') {
                x = 82;
                y += 16;
                continue;
            }
            if (x > (int)(60 + 430 - 30)) {
                x = 82;
                y += 16;
            }
            if (y > 310 + 330 - 26)
                break;
            gfx_text((uint32_t)x, (uint32_t)y, (char[2]){ c, 0 }, GFX_WHITE, 2);
            x += 16;
        }
        if (caret_visible)
            gfx_rect((uint32_t)x, (uint32_t)y, 12, 16, GFX_ICE_HI);
    }

    /* bubbles */
    for (int i = 0; i < N_BUBBLES; i++) {
        gfx_circle_fx(bub_x16[i], bub_y16[i], bub_r[i] * 16, GFX_ICE_MID, 120);
        gfx_ring_fx(bub_x16[i], bub_y16[i], bub_r[i] * 16, 2 * 16, GFX_ICE_HI, 180);
    }

    {
        char big[16];
        s_u32(big, fps);
        gfx_text(760, 470, big, GFX_WHITE, 5);
        gfx_text(760, 520, "fps", GFX_ICE_HI, 2);
    }

    gfx_sprite_blit((int)mx, (int)my, &cursor, 255);
}

/* ---------- M2 scene ---------- */
static char input[512];
static int input_len;

void demo_m2_run(void)
{
    cursor_init();

    void *a = kmalloc(1024);
    void *b = kmalloc(4096);
    void *c = kmalloc(16384);
    kfree(b);
    serial_puts("heap test: 1K=");
    serial_hex((uint32_t)(uintptr_t)a);
    serial_puts(" 4K=");
    serial_hex((uint32_t)(uintptr_t)b);
    serial_puts(" 16K=");
    serial_hex((uint32_t)(uintptr_t)c);
    serial_puts("\n");

    uint32_t start = timer_ticks();
    uint32_t frame = 0;
    uint32_t pace_start = start;
    uint32_t pace_frame = 0;
    uint32_t last_report = start;
    uint32_t last_log = start;
    uint32_t frames_at_report = 0;
    uint32_t fps_now = 0;
    int cur_x = -100, cur_y = -100; /* previous cursor position */
    input_len = 0;
    baked = 0;
    bubbles_init();
    bubbles_step(0);
    for (int i = 0; i < N_BUBBLES; i++) {
        bub_px16[i] = bub_x16[i];
        bub_py16[i] = bub_y16[i];
    }

    for (;;) {
        uint32_t target = pace_start + (pace_frame * 1000u) / 60u;
        while ((int32_t)(timer_ticks() - target) < 0)
            cpu_hlt();

        uint32_t now = timer_ticks();

        for (int c2; (c2 = kbd_getc()) >= 0;) {
            if (c2 == '\b') {
                if (input_len)
                    input_len--;
            } else if (c2 == '\n') {
                if (input_len < (int)sizeof(input) - 1)
                    input[input_len++] = '\n';
            } else if (input_len < (int)sizeof(input) - 1) {
                input[input_len++] = (char)c2;
            }
        }

        int mx, my, btn;
        mouse_get(&mx, &my, &btn);

        uint32_t t_ms = now - start;
        bubbles_step(t_ms);

        dmg_reset();

        if (!baked || gfx_w() * gfx_h() > BUF_MAX) {
            uint32_t tb = timer_ticks();
            draw_static_scene();
            if (gfx_w() * gfx_h() <= BUF_MAX) {
                gfx_save(bake_buf);
                baked = 1;
            }
            gfx_present(); /* first look at the scene */
            serial_puts("baked static scene in ");
            serial_dec(timer_ticks() - tb);
            serial_puts(" ms\n");
            pace_start = timer_ticks();
            pace_frame = 0;
            last_report = pace_start;
            last_log = pace_start;
            frames_at_report = frame;
            fps_now = 60; /* placeholder until the first 1s window closes */
        } else {
            /* damage: stats text, typed text, bubbles (old+new), fps, cursor */
            dmg_add(78, 148, 392, 118);
            dmg_add(78, 388, 400, text_height_for(input, input_len));
            for (int i = 0; i < N_BUBBLES; i++) {
                int r = bub_r[i] + 4; /* AA edge can reach one pixel further */
                dmg_add((bub_px16[i] >> 4) - r, (bub_py16[i] >> 4) - r, 2 * r, 2 * r);
                dmg_add((bub_x16[i] >> 4) - r, (bub_y16[i] >> 4) - r, 2 * r, 2 * r);
            }
            dmg_add(748, 455, 170, 95);
            dmg_add(cur_x - 2, cur_y - 2, CUR_W + 4, CUR_H + 4);
            dmg_add(mx - 2, my - 2, CUR_W + 4, CUR_H + 4);

            uint32_t t0 = rdtsc32();
            if (dmg_full) {
                gfx_restore(bake_buf);
            } else {
                for (int i = 0; i < dmg_n; i++) {
                    gfx_restore_rect(bake_buf, dmg_list[i].x, dmg_list[i].y,
                                     dmg_list[i].w, dmg_list[i].h);
                    prof_px += (uint32_t)(dmg_list[i].w * dmg_list[i].h);
                }
            }
            uint32_t t1 = rdtsc32();
            prof_restore += t1 - t0;

            draw_dynamic(t_ms, (uint32_t)mx, (uint32_t)my, (uint32_t)btn,
                         fps_now, frame, input, input_len);
            uint32_t t2 = rdtsc32();
            prof_draw += t2 - t1;

            /* push only the damaged rects to video memory */
            if (dmg_full) {
                gfx_present();
            } else {
                for (int i = 0; i < dmg_n; i++)
                    gfx_present_rect(dmg_list[i].x, dmg_list[i].y,
                                     dmg_list[i].w, dmg_list[i].h);
            }
            prof_present += rdtsc32() - t2;
        }

        for (int i = 0; i < N_BUBBLES; i++) {
            bub_px16[i] = bub_x16[i];
            bub_py16[i] = bub_y16[i];
        }
        cur_x = mx;
        cur_y = my;

        frame++;
        pace_frame++;
        if ((int32_t)(now - last_report) >= 1000) {
            uint32_t df = frame - frames_at_report;
            uint32_t dt = now - last_report;
            fps_now = df * 1000u / (dt ? dt : 1);
            last_report = now;
            frames_at_report = frame;
        }
        if ((int32_t)(now - last_log) >= 5000) {
            last_log = now;
            serial_puts("perf: ");
            serial_dec(fps_now);
            serial_puts(" fps  restore=");
            serial_dec(prof_frames ? prof_restore / prof_frames : 0);
            serial_puts(" draw=");
            serial_dec(prof_frames ? prof_draw / prof_frames : 0);
            serial_puts(" present=");
            serial_dec(prof_frames ? prof_present / prof_frames : 0);
            serial_puts(" px=");
            serial_dec(prof_frames ? prof_px / prof_frames : 0);
            serial_puts("\n");
            prof_restore = prof_draw = prof_present = prof_px = 0;
            prof_frames = 0;
        }
        prof_frames++;
    }
}
