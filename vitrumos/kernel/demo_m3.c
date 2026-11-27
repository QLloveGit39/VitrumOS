/* ============================================================
 * VitrumOS - M3 demo: glass desktop
 * by The CongaHub Team
 *
 *  - boot splash -> desktop fade
 *  - four draggable glass windows (system, notes, liquid, about)
 *  - dock, top bar clock, damage-driven compositor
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
#include "comp.h"
#include "wm.h"
#include "splash.h"
#include "brand.h"

#define VERSION "0.3.0"

/* content callbacks draw into the window surface, which includes the title
 * bar, so every content y is offset by WM_TITLE_H */
#define CY(y) (WM_TITLE_H + (y))

static int g_mx, g_my, g_btn;
static uint32_t g_fps, g_frames, g_px, g_uptime;
static uint32_t g_packets;

static wm_window *win_sys, *win_notes, *win_about, *win_liq;

static char notes[600];
static int notes_len;

/* ---------- string helpers ---------- */
static char *s_append(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    *p = 0;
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
    *p = 0;
    return p;
}

static char *s_mb(char *p, uint64_t bytes)
{
    return s_u32(p, (uint32_t)(bytes / (1024u * 1024u)));
}

static void fmt_uptime(char *out, uint32_t secs)
{
    char *p = out;
    p = s_u32(p, secs / 3600u);
    *p++ = ':';
    uint32_t m = (secs / 60u) % 60u, s = secs % 60u;
    if (m < 10) *p++ = '0';
    p = s_u32(p, m);
    *p++ = ':';
    if (s < 10) *p++ = '0';
    (void)s_u32(p, s);
}

/* ---------- shared drawing ---------- */
static void kv(int x, int y, const char *key, const char *val, uint32_t vcol)
{
    gfx_text((uint32_t)x, (uint32_t)y, key, 0x7FB6CCu, 1);
    gfx_text((uint32_t)(x + 74), (uint32_t)y, val, vcol, 1);
}

static void hairline(int x, int y, int w)
{
    gfx_rect_blend((uint32_t)x, (uint32_t)y, (uint32_t)w, 1, 0xFFFFFFu, 28);
}

/* ---------- System window ---------- */
static void sys_content(wm_window *w)
{
    (void)w;
    char line[96], *p;

    p = s_append(line, "usable ");
    p = s_mb(p, pmm_usable_bytes());
    p = s_append(p, " MB    free ");
    p = s_mb(p, pmm_free_bytes());
    s_append(p, " MB");
    kv(20, CY(8), "PMM", line, 0xEAFBFFu);

    p = line;
    p = s_u32(p, heap_used() / 1024u);
    p = s_append(p, " / ");
    p = s_u32(p, heap_capacity() / 1024u);
    s_append(p, " KB");
    kv(20, CY(26), "Heap", line, 0xEAFBFFu);

    p = line;
    p = s_u32(p, timer_hz());
    p = s_append(p, " Hz    IRQ 0/1/12");
    kv(20, CY(44), "Timer", line, 0xEAFBFFu);

    kv(20, CY(62), "FB", mtrr_wc_state == 1 ? "write-combining (MTRR)"
                                           : "UNCACHED (no MTRR WC)",
       mtrr_wc_state == 1 ? 0x9BF0D0u : 0xF0A090u);

    hairline(20, CY(84), 430 - 40);

    fmt_uptime(line, g_uptime);
    kv(20, CY(96), "Uptime", line, 0xEAFBFFu);

    p = line;
    p = s_u32(p, g_frames);
    p = s_append(p, " frames    ");
    p = s_u32(p, g_fps);
    s_append(p, " fps");
    kv(20, CY(114), "Loop", line, 0xEAFBFFu);

    p = line;
    p = s_u32(p, (uint32_t)g_mx);
    p = s_append(p, ",");
    p = s_u32(p, (uint32_t)g_my);
    p = s_append(p, "  btn ");
    p = s_u32(p, g_btn & 7u);
    p = s_append(p, "  ");
    p = s_u32(p, g_packets);
    p = s_append(p, " pkt  rs ");
    p = s_u32(p, mouse_resyncs());
    kv(20, CY(132), "Mouse", line, mouse_resyncs() ? 0xF3C88Eu : 0xEAFBFFu);

    p = line;
    p = s_u32(p, g_px / 1000u);
    s_append(p, "k px / frame");
    kv(20, CY(150), "Present", line, 0xEAFBFFu);

    hairline(20, CY(172), 430 - 40);
    gfx_text(20, CY(186), "Damage rects: only changed regions reach VRAM.", 0x8CC4D8u, 1);
    gfx_text(20, CY(202), "Drag a title bar, or click the X to close.", 0x8CC4D8u, 1);
}

/* ---------- Notes window ---------- */
static void notes_content(wm_window *w)
{
    int cw = wm_content_w(w);
    int x = 18, y = CY(10);

    if (notes_len == 0) {
        gfx_text((uint32_t)x, (uint32_t)y, "Click the title bar, then type...", 0x7FB6CCu, 1);
        gfx_text((uint32_t)x, (uint32_t)(y + 20), "Backspace deletes, Enter adds a line.", 0x5E93A8u, 1);
    }

    int line_h = 18;
    for (int i = 0; i < notes_len; i++) {
        char c = notes[i];
        if (c == '\n') {
            x = 18;
            y += line_h;
            continue;
        }
        if (x > cw - 26) {
            x = 18;
            y += line_h;
        }
        if (y > (int)gfx_h() - 34)
            break;
        gfx_text((uint32_t)x, (uint32_t)y, (char[2]){ c, 0 }, 0xF2FDFFu, 2);
        x += 16;
    }

    /* caret (only once there is text, so it never sits on the hint) */
    if (notes_len > 0 && ((timer_ticks() / 500u) & 1u) && y < (int)gfx_h() - 34)
        gfx_rect((uint32_t)(x + 1), (uint32_t)y, 11, 16, 0x9BE7FBu);

    /* footer */
    gfx_rect_blend(0, (uint32_t)gfx_h() - 26, (uint32_t)cw, 1, 0xFFFFFFu, 22);
    gfx_text(18, (uint32_t)gfx_h() - 20, "notes.txt", 0x6FA8BEu, 1);
    {
        char n[16], *p = s_u32(n, (uint32_t)notes_len);
        p = s_append(p, " bytes");
        gfx_text((uint32_t)(cw - 90), (uint32_t)gfx_h() - 20, n, 0x6FA8BEu, 1);
    }
}

/* ---------- Liquid Glass window ---------- */
static void liq_content(wm_window *w)
{
    int cw = wm_content_w(w);
    int ch = wm_content_h(w);
    uint32_t t = timer_ticks();
    int cx = cw / 2, cy = WM_TITLE_H + ch / 2 - 20;

    /* orbit in 1/16 px so the motion stays smooth (phase ~0.25 turn/s) */
    int32_t ox16 = (int32_t)(((int64_t)gfx_cos_hp(t * 16u) * (46 * 16)) >> 16);
    int32_t oy16 = (int32_t)(((int64_t)gfx_sin_hp(t * 21u) * (24 * 16)) >> 16);
    int bx16 = cx * 16 + ox16, by16 = cy * 16 + oy16;

    /* soft rings */
    gfx_ring(cx, cy, 84.0f, 1.0f, 0xFFFFFFu, 30);
    gfx_ring(cx, cy, 60.0f + (float)((t / 40u) % 12u), 1.0f, 0x9BE7FBu, 44);

    /* rotating highlight arc */
    gfx_arc(cx, cy, 84, (t / 4u) & 255u, ((t / 4u) & 255u) + 40u, 2, 0xBFF4FFu, 190);

    /* glass orb (same raster as the VitrumOS logo) */
    gfx_glass_ball(bx16 >> 4, by16 >> 4, 40);

    /* companion bubbles, sub-pixel */
    gfx_circle_fx(bx16 + 96 * 16, by16 - 52 * 16, 11 * 16, 0x9ADCF5u, 70);
    gfx_ring_fx(bx16 + 96 * 16, by16 - 52 * 16, 11 * 16, 16, 0xE8FBFFu, 160);
    gfx_circle_fx(bx16 - 104 * 16, by16 + 34 * 16, 7 * 16, 0x9ADCF5u, 60);
    gfx_ring_fx(bx16 - 104 * 16, by16 + 34 * 16, 7 * 16, 16, 0xE8FBFFu, 140);

    /* fps badge */
    {
        char n[16], *p = s_u32(n, g_fps);
        p = s_append(p, " fps");
        gfx_text_centered((uint32_t)(WM_TITLE_H + ch - 30), n, 0xEAFBFFu, 2);
        gfx_text_centered((uint32_t)(WM_TITLE_H + ch - 11), "damage-driven glass compositor", 0x7FB6CCu, 1);
    }
}

/* ---------- About window ---------- */
static void about_content(wm_window *w)
{
    int cw = wm_content_w(w);
    int sx = (cw - (int)BRAND_W) / 2;
    int sy = CY(14);

    for (uint32_t j = 0; j < BRAND_H; j++)
        for (uint32_t i = 0; i < BRAND_W; i++) {
            uint32_t p = BRAND_pix[j * BRAND_W + i];
            uint32_t a = (p >> 24) & 0xFFu;
            if (a)
                gfx_blend((uint32_t)(sx + (int)i), (uint32_t)(sy + (int)j),
                          p & 0xFFFFFFu, a);
        }

    gfx_text_centered(CY(96), "VitrumOS " VERSION, 0xF2FDFFu, 2);
    gfx_text_centered(CY(122), "M3 - compositor + window manager", 0x9FD8ECu, 1);
    hairline(22, CY(140), cw - 44);
    gfx_text_centered(CY(150), "by The CongaHub Team", 0xCFEFFFu, 1);
    gfx_text_centered(CY(174), "1024x768x32 - 100% software raster", 0x7FB6CCu, 1);
    gfx_text_centered(CY(190), "GRUB multiboot2 / BIOS / PS-2", 0x7FB6CCu, 1);
    gfx_text_centered(CY(206), "glass blur - damage rects - z-order", 0x7FB6CCu, 1);
    (void)w;
}

/* ---------- main ---------- */
static inline uint32_t rdtsc32(void)
{
    uint32_t lo;
    __asm__ volatile("rdtsc" : "=a"(lo) : : "edx");
    return lo;
}

void demo_m3_run(void)
{
    comp_init();
    splash_begin();

    comp_bake_wall(splash_progress);
    splash_progress(58, "Starting window manager");
    wm_init();

    win_sys = wm_add("System", 24, 44, 430, 290, sys_content);
    splash_progress(62, "Building glass surfaces");
    win_notes = wm_add("Notes", 24, 348, 430, 290, notes_content);
    win_liq = wm_add("Liquid Glass", 478, 44, 348, 290, liq_content);
    splash_progress(72, "Building glass surfaces");
    win_about = wm_add("About", 478, 348, 348, 290, about_content);
    splash_progress(80, "Mounting desktop");

    wm_dock_add(win_sys, "SYS");
    wm_dock_add(win_notes, "TXT");
    wm_dock_add(win_liq, "LIQ");
    wm_dock_add(win_about, "INF");
    wm_set_anim(win_liq, 1);
    wm_focus(win_notes); /* the caret invites typing right away */

    wm_render_all(splash_progress, 82, 96);
    splash_progress(100, "Welcome");
    wm_composite_all();
    splash_fade_out();

    serial_puts("M3 desktop up\n");

    uint32_t start = timer_ticks();
    uint32_t frame = 0, pace_frame = 0;
    uint32_t last_report = start, frames_at_report = 0;
    uint32_t last_sys = start, last_log = start;
    uint32_t last_caret = 0xFFFFFFFFu;
    uint32_t px_acc = 0, px_frames = 0, cyc_acc = 0;
    g_fps = 60;

    for (;;) {
        uint32_t target = start + (pace_frame * 1000u) / 60u;
        while ((int32_t)(timer_ticks() - target) < 0)
            cpu_hlt();

        uint32_t now = timer_ticks();
        uint32_t t_ms = now - start;
        g_uptime = t_ms / 1000u;

        int typed = 0;
        for (int c; (c = kbd_getc()) >= 0;) {
            if (wm_focused() != win_notes)
                continue;
            if (c == '\b') {
                if (notes_len)
                    notes_len--;
            } else if (c == '\n' || c == '\t') {
                if (notes_len < (int)sizeof(notes) - 1)
                    notes[notes_len++] = '\n';
            } else if (c >= 32 && notes_len < (int)sizeof(notes) - 1) {
                notes[notes_len++] = (char)c;
            }
            typed = 1;
        }
        if (typed)
            wm_invalidate(win_notes);

        uint32_t caret = (t_ms / 500u) & 1u;
        if (caret != last_caret) {
            last_caret = caret;
            if (wm_focused() == win_notes)
                wm_invalidate(win_notes);
        }

        mouse_get(&g_mx, &g_my, &g_btn);
        g_packets = mouse_packets();

        if ((int32_t)(now - last_sys) >= 500) {
            last_sys = now;
            wm_invalidate(win_sys);
        }

        uint32_t t0 = rdtsc32();
        wm_frame();
        cyc_acc += rdtsc32() - t0;
        px_acc += comp_damage_pixels();
        px_frames++;

        frame++;
        pace_frame++;
        g_frames = frame;
        g_px = comp_damage_pixels();

        if ((int32_t)(now - last_report) >= 1000) {
            uint32_t df = frame - frames_at_report;
            uint32_t dt = now - last_report;
            g_fps = df * 1000u / (dt ? dt : 1);
            last_report = now;
            frames_at_report = frame;
        }
        if ((int32_t)(now - last_log) >= 5000) {
            last_log = now;
            serial_puts("perf: ");
            serial_dec(g_fps);
            serial_puts(" fps frame=");
            serial_dec(px_frames ? cyc_acc / px_frames : 0);
            serial_puts(" cyc px=");
            serial_dec(px_frames ? px_acc / px_frames : 0);
            serial_puts("\n");
            cyc_acc = px_acc = px_frames = 0;
        }
    }
}
