/* ============================================================
 * VitrumOS - M1 demo scene
 * Showcases every graphics primitive in the engine.
 * ============================================================ */
#include "gfx.h"
#include "demo.h"
#include "serial.h"

/* ---------- bubble sprite (generated once) ---------- */
#define BUB_S 128
static uint32_t bub_pix[BUB_S * BUB_S];
static gfx_sprite bubble;

static void bubble_init(void)
{
    const float c = (BUB_S - 1) * 0.5f;
    const float mr = BUB_S * 0.5f;
    /* specular point at 10-11 o'clock */
    const float sx = c - mr * 0.34f;
    const float sy = c - mr * 0.34f;
    const float sr = mr * 0.30f;

    for (int y = 0; y < BUB_S; y++) {
        for (int x = 0; x < BUB_S; x++) {
            float dx = (float)x - c, dy = (float)y - c;
            float d = gfx_sqrtf(dx * dx + dy * dy);
            float t = d / mr;
            uint32_t col = gfx_lerp(GFX_WHITE, GFX_ICE_MID, (uint32_t)(t * 256.0f));
            int a = 0;
            if (t < 1.0f) {
                /* faint interior */
                a = (int)(46.0f * (1.0f - t));
                /* bright rim */
                float rim = t - 0.92f;
                if (rim < 0.0f)
                    rim = -rim;
                if (rim < 0.09f)
                    a += (int)(210.0f * (1.0f - rim / 0.09f));
                col = gfx_lerp(col, GFX_ICE_HI, (uint32_t)((1.0f - t) * 128.0f));
            }
            /* specular blob */
            float dsx = (float)x - sx, dsy = (float)y - sy;
            float ds = gfx_sqrtf(dsx * dsx + dsy * dsy);
            if (ds < sr) {
                a += (int)(230.0f * (1.0f - ds / sr));
                col = GFX_WHITE;
            }
            if (a > 255)
                a = 255;
            bub_pix[y * BUB_S + x] = ((uint32_t)a << 24) | col;
        }
    }
    bubble.w = BUB_S;
    bubble.h = BUB_S;
    bubble.pix = bub_pix;
}

/* ---------- glass card ---------- */
static void glass_card(uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                       const char *title, const char *body)
{
    gfx_shadow(x, y, w, h, 26, 16, 110);
    gfx_round_rect(x, y, w, h, 26, GFX_RGB(8, 34, 56), 140);   /* dark glass base */
    gfx_round_rect(x, y, w, h, 26, GFX_ICE_MID, 30);           /* icy overlay */
    gfx_round_rect_stroke(x, y, w, h, 26, 2, GFX_ICE_HI, 120); /* 1px glass edge */
    gfx_text(x + 22, y + 18, title, GFX_WHITE, 2);
    if (body && body[0])
        gfx_text(x + 22, y + 52, body, GFX_ICE_HI, 1);
}

/* ---------- timing ---------- */
static inline uint64_t rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

/* ---------- scene ---------- */
void demo_m1_run(void)
{
    uint32_t W = gfx_w(), H = gfx_h();
    (void)W;
    uint64_t t0 = rdtsc();

    gfx_background_ice();
    bubble_init();

    /* headline */
    gfx_text_centered(18, "VitrumOS - M1 Graphics Primitives", GFX_RGB(6, 40, 66), 2);
    gfx_text_centered(44, "SDF rounded-rect | soft shadow | alpha | sprites | arcs | Q16 trig",
                      GFX_RGB(10, 62, 92), 1);

    /* card 1: glass card */
    glass_card(60, 80, 400, 240, "Glass Card",
               "SDF rounded rect (mask cached)\n"
               "soft shadow from blurred mask\n"
               "1px ICE stroke + dark tint\n"
               "bubble sprite blit on top");
    gfx_sprite_blit_center(60 + 330, 80 + 175, &bubble, 190);

    /* card 2: bubbles */
    glass_card(564, 80, 400, 240, "Bubbles (sprite blit)", "");
    gfx_sprite_blit_center(700, 190, &bubble, 110);
    gfx_sprite_blit_center(790, 235, &bubble, 150);
    gfx_sprite_blit_center(880, 185, &bubble, 90);
    gfx_sprite_blit_center(760, 140, &bubble, 70);

    /* card 3: shapes */
    glass_card(60, 360, 400, 310, "Shapes", "");
    for (int i = 0; i < 5; i++)
        gfx_circle(120 + i * 66, 470, 24.0f,
                   gfx_lerp(GFX_ICE_HI, GFX_ICE_LO, (uint32_t)(i * 60 + 30)), 235);
    /* metaball blob */
    gfx_circle(160, 585, 32.0f, GFX_ICE_MID, 160);
    gfx_circle(212, 570, 38.0f, GFX_ICE_MID, 160);
    gfx_circle(258, 592, 30.0f, GFX_ICE_MID, 160);
    /* ring */
    gfx_ring(340, 580, 36.0f, 10.0f, GFX_ICE_HI, 210);
    /* line bundle */
    for (int i = 0; i < 8; i++)
        gfx_line(100, 632 + i * 5, 400, 556 + i * 8, GFX_ICE_HI, 130);

    /* card 4: arcs & trig */
    glass_card(564, 360, 400, 310, "Arcs & Ball", "");
    gfx_arc(680, 500, 55, 0, 255, 8, GFX_ICE_MID, 200);
    gfx_arc(680, 500, 40, 20, 130, 4, GFX_ICE_HI, 170);
    gfx_glass_ball(850, 505, 72);

    /* footer */
    gfx_text(16, H - 36, "M1 OK - primitives ready - next: M2 kernel core (paging, IRQ, input)",
             GFX_ICE_HI, 1);

    uint64_t dt = rdtsc() - t0;
    serial_puts("M1 demo cycles: ");
    serial_hex((uint32_t)(dt & 0xFFFFFFFFu));
    serial_puts("\n");
}
