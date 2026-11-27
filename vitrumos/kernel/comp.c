/* ============================================================
 * VitrumOS - M3: compositor
 * by The CongaHub Team
 *
 *  - baked wallpaper (gradient + aurora glows + glass orbs)
 *  - damage-rect list: only changed regions are recomposited/presented
 *  - software cursor
 *  - wallpaper restore + VRAM present helpers
 * ============================================================ */
#include "gfx.h"
#include "comp.h"
#include "timer.h"
#include "serial.h"

#define SCR_MAX_W 1024u
#define SCR_MAX_H 768u

static uint32_t wall[SCR_MAX_W * SCR_MAX_H]; /* baked wallpaper (W*H) */
static int wall_ready;

/* ---------- damage ---------- */
static comp_rect dmg[COMP_MAX_DAMAGE];
static int dmg_n;
static int dmg_full;
static uint32_t dmg_px;

void comp_damage_reset(void)
{
    dmg_n = 0;
    dmg_full = 0;
    dmg_px = 0;
}

void comp_damage(int x, int y, int w, int h)
{
    if (dmg_full || w <= 0 || h <= 0)
        return;
    if (dmg_n >= COMP_MAX_DAMAGE) {
        dmg_full = 1;
        return;
    }
    dmg[dmg_n].x = x;
    dmg[dmg_n].y = y;
    dmg[dmg_n].w = w;
    dmg[dmg_n].h = h;
    dmg_n++;
    dmg_px += (uint32_t)(w * h);
}

void comp_damage_all(void)
{
    dmg_full = 1;
}

int comp_damage_count(void) { return dmg_n; }
int comp_damage_is_full(void) { return dmg_full; }
const comp_rect *comp_damage_at(int i) { return &dmg[i]; }
uint32_t comp_damage_pixels(void) { return dmg_full ? gfx_w() * gfx_h() : dmg_px; }

/* ---------- wallpaper ---------- */
static uint32_t blend_rgb(uint32_t dst, uint32_t src, uint32_t a) /* a 0..255 */
{
    uint32_t ia = 255u - a;
    uint32_t r = ((((src >> 16) & 0xFFu) * a + ((dst >> 16) & 0xFFu) * ia) >> 8) & 0xFFu;
    uint32_t g = ((((src >> 8) & 0xFFu) * a + ((dst >> 8) & 0xFFu) * ia) >> 8) & 0xFFu;
    uint32_t b = (((src & 0xFFu) * a + (dst & 0xFFu) * ia) >> 8) & 0xFFu;
    return (r << 16) | (g << 8) | b;
}

static int wall_put(int x, int y, uint32_t c, uint32_t a)
{
    if (x < 0 || y < 0 || (uint32_t)x >= gfx_w() || (uint32_t)y >= gfx_h())
        return 0;
    uint32_t i = (uint32_t)y * gfx_w() + (uint32_t)x;
    wall[i] = a >= 255 ? c : blend_rgb(wall[i], c, a);
    return 1;
}

static void wall_glow(int cx, int cy, int rad, uint32_t rgb, uint32_t amax)
{
    int r2 = rad * rad;
    for (int y = cy - rad; y <= cy + rad; y++) {
        int dy = y - cy;
        for (int x = cx - rad; x <= cx + rad; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy * dy;
            if (d2 >= r2)
                continue;
            uint32_t t = (uint32_t)(r2 - d2) * 256u / (uint32_t)r2;
            uint32_t a = (amax * t * t) >> 16;
            if (a)
                wall_put(x, y, rgb, a);
        }
    }
}

static void wall_orb(int cx, int cy, int r)
{
    gfx_circle(cx, cy, (float)r, GFX_ICE_MID, 34);
    gfx_circle(cx, cy, (float)r * 0.84f, GFX_ICE_HI, 30);
    gfx_ring(cx, cy, (float)r, 2.0f, GFX_WHITE, 95);
    gfx_arc(cx, cy, (r * 70) / 100, 140, 176, r / 9 + 2, GFX_WHITE, 165);
    gfx_arc(cx, cy, (r * 70) / 100, 20, 46, r / 14 + 1, GFX_ICE_HI, 110);
}

typedef void (*wall_progress_fn)(int pct, const char *msg);

void comp_bake_wall(wall_progress_fn progress)
{
    uint32_t W = gfx_w(), H = gfx_h();
    if (W > SCR_MAX_W || H > SCR_MAX_H)
        return;
    if (progress)
        progress(6, "Painting wallpaper");

    /* vertical 3-stop ice gradient */
    for (uint32_t y = 0; y < H; y++) {
        uint32_t t = (y << 8) / H;
        uint32_t c = t < 128u ? gfx_lerp(0xBCEFFDu, 0x55B7DCu, t << 1)
                              : gfx_lerp(0x55B7DCu, 0x08283Du, (t - 128u) << 1);
        uint32_t *row = wall + y * W;
        for (uint32_t x = 0; x < W; x++)
            row[x] = c;
        if (progress && (y & 63u) == 0)
            progress(6 + (int)(y * 24u / H), "Painting wallpaper");
    }

    /* aurora glows */
    wall_glow(150, 90, 560, 0xE9FCFF, 70);
    if (progress)
        progress(32, "Adding aurora light");
    wall_glow(900, 640, 480, 0x35D6C4, 34);
    if (progress)
        progress(38, "Adding aurora light");
    wall_glow(960, 100, 400, 0xA8F0FF, 52);

    /* decorative glass orbs (visible strips around the window area) */
    if (progress)
        progress(46, "Placing glass orbs");
    gfx_target(wall, W, H);
    gfx_clip_reset();
    wall_orb(944, 150, 118);
    wall_orb(936, 566, 64);
    wall_orb(70, 706, 96);
    wall_orb(884, 700, 26);
    wall_orb(128, 676, 16);
    gfx_target_end();

    /* vignette */
    int vden = (int)(W * W + H * H);
    for (uint32_t y = 0; y < H; y++) {
        int dy = (int)(y * 2) - (int)H;
        for (uint32_t x = 0; x < W; x++) {
            int dx = (int)(x * 2) - (int)W;
            uint32_t t = (uint32_t)(dx * dx + dy * dy) * 256u / (uint32_t)vden;
            uint32_t a = (t * 64u) >> 8;
            uint32_t i = y * W + x;
            wall[i] = blend_rgb(wall[i], 0x03141Fu, a);
        }
        if (progress && (y & 127u) == 0)
            progress(48 + (int)(y * 10u / H), "Shaping light");
    }

    wall_ready = 1;
    serial_puts("wallpaper baked\n");
}

/* ---------- damage restore / present ---------- */
void comp_restore(const comp_rect *r)
{
    if (!wall_ready)
        return;
    gfx_restore_rect(wall, r->x, r->y, r->w, r->h);
}

void comp_present(const comp_rect *r)
{
    gfx_present_rect(r->x, r->y, r->w, r->h);
}

void comp_present_all(void)
{
    gfx_present();
}

void comp_restore_all(void)
{
    if (!wall_ready)
        return;
    gfx_restore(wall);
}

const uint32_t *comp_wall(void) { return wall; }

/* ---------- software cursor ---------- */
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

void comp_draw_cursor(int x, int y)
{
    gfx_sprite_blit(x, y, &cursor, 255);
}

int comp_cursor_w(void) { return CUR_W; }
int comp_cursor_h(void) { return CUR_H; }

void comp_init(void)
{
    cursor_init();
    wall_ready = 0;
    comp_damage_reset();
}
