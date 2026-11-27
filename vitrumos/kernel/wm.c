/* ============================================================
 * VitrumOS - M3: window manager + glass window compositing
 * by The CongaHub Team
 *
 *  - drag by title bar, click-to-focus with z-order
 *  - each window keeps two offscreen surfaces:
 *      bg   = frosted glass (blurs the real backdrop: wallpaper + lower windows)
 *             + chrome (title band, close button, border)
 *      surf = bg + content (recomposited when the content changes / animates)
 *  - desktop composite is damage-rect driven and clipped, so idle frames
 *    only touch the cursor
 * ============================================================ */
#include "gfx.h"
#include "wm.h"
#include "comp.h"
#include "ps2.h"
#include "timer.h"
#include "pmm.h"
#include "serial.h"

#define WM_MAX       8
#define WM_MAX_W     500
#define WM_MAX_H     420
#define SHADOW_SPREAD 18
#define SHADOW_ALPHA  110

#define WM_TINT   0x06263Bu
#define WM_TINT_A 176       /* tint strength 0..256 */
#define WM_BLUR   20        /* blur radius in pixels */

#define DOCK_ICON 56
#define DOCK_GAP  76
#define DOCK_H    76

struct wm_window {
    int x, y, w, h;
    int visible, focused;
    int bg_dirty, surf_dirty, anim;
    int hover_close;
    char title[24];
    uint32_t *bg, *surf;
    void (*content)(struct wm_window *);
    void *user;
};

static wm_window *wins[WM_MAX];
static int win_n;
static wm_window *focus_win;
static wm_window *drag_win;
static int drag_dx, drag_dy;
static int prev_btn;
static int cur_mx, cur_my;

typedef struct {
    wm_window *win;
    char label[4];
} dock_item;
static dock_item dock[6];
static int dock_n;
static int dock_hover = -1;

/* ---------- surface arena (physical pages, identity mapped) ---------- */
#define ARENA_BYTES (8u * 1024u * 1024u)
static uint32_t *arena;
static uint32_t arena_dwords;
static uint32_t arena_used;
static uint32_t *scratch;

static uint32_t *arena_alloc(uint32_t dwords)
{
    if (!arena || arena_used + dwords > arena_dwords)
        return 0;
    uint32_t *p = arena + arena_used;
    arena_used += dwords;
    return p;
}

/* ---------- small helpers ---------- */
static void copy_dwords(uint32_t *dst, const uint32_t *src, uint32_t n)
{
    __asm__ volatile("rep movsl" : "+D"(dst), "+S"(src), "+c"(n) : : "memory");
}

static int rect_hit(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh)
{
    return ax < bx + bw && bx < ax + aw && ay < by + bh && by < ay + ah;
}

static int index_of(wm_window *w)
{
    for (int i = 0; i < win_n; i++)
        if (wins[i] == w)
            return i;
    return -1;
}

static void dmg_window(wm_window *w)
{
    comp_damage(w->x - SHADOW_SPREAD - 2, w->y - SHADOW_SPREAD - 2,
                w->w + 2 * SHADOW_SPREAD + 4, w->h + 2 * SHADOW_SPREAD + 4);
}

/* windows above `w` lose/see a changed backdrop -> re-blur them */
static void mark_above_dirty(wm_window *w)
{
    int idx = index_of(w);
    for (int i = idx + 1; i < win_n; i++) {
        wins[i]->bg_dirty = 1;
        wins[i]->surf_dirty = 1;
    }
}

static void set_focus(wm_window *w)
{
    if (focus_win == w)
        return;
    if (focus_win) {
        focus_win->focused = 0;
        focus_win->bg_dirty = 1;
        focus_win->surf_dirty = 1;
    }
    focus_win = w;
    if (w) {
        w->focused = 1;
        w->bg_dirty = 1;
        w->surf_dirty = 1;
    }
}

void wm_focus(wm_window *w) { set_focus(w); }
wm_window *wm_focused(void) { return focus_win; }

/* ---------- glass surface rendering ---------- */
static void render_bg(wm_window *w)
{
    uint32_t W = (uint32_t)w->w, H = (uint32_t)w->h;
    if (!w->bg)
        return;

    /* 1. real backdrop: wallpaper, then everything below this window */
    gfx_target(w->bg, W, H);
    gfx_clip_reset();
    {
        const uint32_t *wall = comp_wall();
        int sw = (int)gfx_w();
        for (int r = 0; r < w->h; r++)
            copy_dwords(&w->bg[(uint32_t)r * W],
                        &wall[(uint32_t)(w->y + r) * (uint32_t)sw + (uint32_t)w->x], W);
    }
    int idx = index_of(w);
    for (int i = 0; i < idx; i++) {
        wm_window *l = wins[i];
        if (!l->visible || !l->surf)
            continue;
        int lx = l->x - w->x, ly = l->y - w->y;
        if (!rect_hit(lx, ly, l->w, l->h, 0, 0, w->w, w->h))
            continue;
        gfx_shadow(lx, ly, (uint32_t)l->w, (uint32_t)l->h, WM_RADIUS,
                   SHADOW_SPREAD, SHADOW_ALPHA);
        gfx_blit_rrect(lx, ly, (uint32_t)l->w, (uint32_t)l->h, WM_RADIUS, l->surf);
    }
    gfx_target_end();

    /* 2. snapshot for the blur sampler (we draw into bg, sample from scratch) */
    copy_dwords(scratch, w->bg, W * H);

    /* 3. frosted glass + chrome */
    gfx_target(w->bg, W, H);
    gfx_clip_reset();
    gfx_glass_panel(0, 0, w->w, w->h, WM_RADIUS, scratch, w->w, 0, 0,
                    WM_TINT, WM_TINT_A, WM_BLUR);
    gfx_round_rect_band(0, 0, W, H, WM_RADIUS, 0, WM_TITLE_H,
                        0xFFFFFF, w->focused ? 34u : 20u);
    gfx_rect_blend(1, WM_TITLE_H, W - 2, 1, 0xFFFFFF, 34);
    gfx_text(18, 10, w->title, w->focused ? 0xFFFFFF : 0xC6E6F2, 2);

    {
        int cx = w->w - 22, cy = WM_TITLE_H / 2;
        gfx_circle(cx, cy, 9, 0xFFFFFF, w->hover_close ? 130u : 55u);
        gfx_line(cx - 3, cy - 3, cx + 3, cy + 3, 0x07202F, 210);
        gfx_line(cx + 3, cy - 3, cx - 3, cy + 3, 0x07202F, 210);
    }

    gfx_round_rect_stroke(0, 0, W, H, WM_RADIUS, 2, 0xFFFFFF,
                          w->focused ? 120u : 70u);
    gfx_target_end();
}

static void render_surf(wm_window *w)
{
    int W = w->w, H = w->h;
    if (!w->surf || !w->bg)
        return;
    copy_dwords(w->surf, w->bg, (uint32_t)(W * H));
    gfx_target(w->surf, (uint32_t)W, (uint32_t)H);
    gfx_clip_set(3, WM_TITLE_H + 2, W - 6, H - WM_TITLE_H - 5);
    if (w->content)
        w->content(w);
    gfx_target_end();
    w->surf_dirty = 0;
}

/* ---------- creation ---------- */
void wm_init(void)
{
    win_n = 0;
    focus_win = 0;
    drag_win = 0;
    prev_btn = 0;
    dock_n = 0;
    dock_hover = -1;
    arena = 0;
    arena_used = 0;
    scratch = 0;

    uint32_t base = pmm_alloc_frames(ARENA_BYTES / 4096u);
    if (!base) {
        serial_puts("wm: FAILED to allocate surface arena\n");
        return;
    }
    arena = (uint32_t *)(uintptr_t)base;
    arena_dwords = ARENA_BYTES / 4u;
    scratch = arena_alloc((uint32_t)WM_MAX_W * WM_MAX_H);
    serial_puts("wm: surface arena at ");
    serial_hex(base);
    serial_puts("\n");
}

wm_window *wm_add(const char *title, int x, int y, int w, int h,
                  void (*content)(wm_window *))
{
    if (!arena || win_n >= WM_MAX || w <= 0 || h <= 0 ||
        w > WM_MAX_W || h > WM_MAX_H)
        return 0;
    wm_window *win = (wm_window *)arena_alloc((sizeof(wm_window) + 3u) / 4u);
    if (!win)
        return 0;
    uint32_t *bg = arena_alloc((uint32_t)(w * h));
    uint32_t *surf = arena_alloc((uint32_t)(w * h));
    if (!bg || !surf) {
        serial_puts("wm: out of surface memory\n");
        return 0;
    }
    win->x = x;
    win->y = y;
    win->w = w;
    win->h = h;
    win->visible = 1;
    win->focused = 0;
    win->bg_dirty = 1;
    win->surf_dirty = 1;
    win->anim = 0;
    win->hover_close = 0;
    win->bg = bg;
    win->surf = surf;
    win->content = content;
    win->user = 0;
    int i = 0;
    for (; title[i] && i < (int)sizeof(win->title) - 1; i++)
        win->title[i] = title[i];
    win->title[i] = 0;

    wins[win_n++] = win;
    set_focus(win);
    return win;
}

void wm_set_user(wm_window *w, void *u) { if (w) w->user = u; }
void *wm_user(wm_window *w) { return w ? w->user : 0; }
void wm_invalidate(wm_window *w) { if (w) w->surf_dirty = 1; }
void wm_set_anim(wm_window *w, int on) { if (w) w->anim = on; }
int wm_visible(wm_window *w) { return w ? w->visible : 0; }
int wm_content_w(wm_window *w) { return w ? w->w : 0; }
int wm_content_h(wm_window *w) { return w ? w->h - WM_TITLE_H : 0; }

static void raise_window(wm_window *w)
{
    int idx = index_of(w);
    if (idx < 0 || idx == win_n - 1)
        return;
    for (int i = idx; i < win_n - 1; i++)
        wins[i] = wins[i + 1];
    wins[win_n - 1] = w;
    /* everything that was above w now sits below it: its blur is stale; so is w's */
    for (int i = idx; i < win_n; i++) {
        wins[i]->bg_dirty = 1;
        wins[i]->surf_dirty = 1;
    }
}

void wm_show(wm_window *w, int visible)
{
    if (!w || w->visible == visible)
        return;
    if (visible) {
        w->visible = 1;
        w->bg_dirty = 1;
        w->surf_dirty = 1;
        raise_window(w);
        set_focus(w);
    } else {
        dmg_window(w);
        w->visible = 0;
        mark_above_dirty(w);
        wm_damage_dock();
        if (focus_win == w) {
            focus_win = 0;
            for (int i = win_n - 1; i >= 0; i--)
                if (wins[i]->visible) {
                    set_focus(wins[i]);
                    break;
                }
        }
    }
    wm_damage_dock();
}

/* ---------- dock ---------- */
void wm_dock_add(wm_window *w, const char *label)
{
    if (dock_n >= 6)
        return;
    dock[dock_n].win = w;
    int i = 0;
    for (; label[i] && i < 3; i++)
        dock[dock_n].label[i] = label[i];
    dock[dock_n].label[i] = 0;
    dock_n++;
}

static void dock_geom(int *dx, int *dy, int *dw, int *dh)
{
    *dw = 28 + dock_n * DOCK_GAP;
    *dh = DOCK_H;
    *dx = ((int)gfx_w() - *dw) / 2;
    *dy = (int)gfx_h() - DOCK_H - 20;
}

void wm_damage_dock(void)
{
    if (!dock_n)
        return;
    int dx, dy, dw, dh;
    dock_geom(&dx, &dy, &dw, &dh);
    comp_damage(dx - 26, dy - 26, dw + 52, dh + 52);
}

static int dock_hit(int mx, int my)
{
    int dx, dy, dw, dh;
    if (!dock_n)
        return -1;
    dock_geom(&dx, &dy, &dw, &dh);
    for (int i = 0; i < dock_n; i++) {
        int ix = dx + 14 + i * DOCK_GAP, iy = dy + 10;
        if (mx >= ix && mx < ix + DOCK_ICON && my >= iy - 6 && my < iy + DOCK_ICON)
            return i;
    }
    return -1;
}

static void dock_click(int i)
{
    wm_window *w = dock[i].win;
    if (!w)
        return;
    if (!w->visible) {
        wm_show(w, 1);
    } else if (w == focus_win) {
        wm_show(w, 0);
    } else {
        raise_window(w);
        set_focus(w);
    }
}

static void dock_glyph(int i, int cx, int cy)
{
    uint32_t c = 0xEAFBFF;
    switch (i) {
    case 0: /* system: list */
        for (int k = 0; k < 3; k++) {
            gfx_rect_blend((uint32_t)(cx - 11), (uint32_t)(cy - 9 + k * 8), 22, 2, c, 230);
            gfx_rect_blend((uint32_t)(cx - 11), (uint32_t)(cy - 9 + k * 8), 4, 2, GFX_ICE_HI, 255);
        }
        break;
    case 1: /* notes: text lines */
        gfx_rect_blend((uint32_t)(cx - 11), (uint32_t)(cy - 10), 22, 2, c, 230);
        gfx_rect_blend((uint32_t)(cx - 11), (uint32_t)(cy - 3), 16, 2, c, 190);
        gfx_rect_blend((uint32_t)(cx - 11), (uint32_t)(cy + 4), 20, 2, c, 190);
        gfx_rect_blend((uint32_t)(cx - 11), (uint32_t)(cy + 11), 12, 2, c, 150);
        break;
    case 2: /* liquid glass */
        gfx_glass_ball(cx, cy + 1, 15);
        break;
    default: /* info */
        gfx_circle(cx, cy - 8, 2.6f, c, 235);
        gfx_rect_blend((uint32_t)(cx - 2), (uint32_t)(cy - 2), 4, 13, c, 235);
        break;
    }
}

static void draw_dock(void)
{
    int dx, dy, dw, dh;
    dock_geom(&dx, &dy, &dw, &dh);
    gfx_shadow(dx, dy, (uint32_t)dw, (uint32_t)dh, 34, 22, 95);
    gfx_round_rect((uint32_t)dx, (uint32_t)dy, (uint32_t)dw, (uint32_t)dh, 34,
                   0x061B2B, 122);
    gfx_round_rect_band((uint32_t)dx, (uint32_t)dy, (uint32_t)dw, (uint32_t)dh, 34,
                        0, 28, 0xFFFFFF, 28);
    gfx_round_rect_stroke((uint32_t)dx, (uint32_t)dy, (uint32_t)dw, (uint32_t)dh, 34,
                          2, 0xFFFFFF, 70);

    for (int i = 0; i < dock_n; i++) {
        int ix = dx + 14 + i * DOCK_GAP;
        int iy = dy + 10 - (dock_hover == i ? 4 : 0);
        int active = dock[i].win && dock[i].win->visible;
        gfx_round_rect((uint32_t)ix, (uint32_t)iy, DOCK_ICON, DOCK_ICON, 17,
                       0xFFFFFF, dock_hover == i ? 44u : (active ? 26u : 14u));
        gfx_round_rect_stroke((uint32_t)ix, (uint32_t)iy, DOCK_ICON, DOCK_ICON, 17,
                              1, 0xFFFFFF, dock_hover == i ? 120u : (active ? 80u : 45u));
        if (dock_hover == i)
            gfx_shadow((uint32_t)ix, (uint32_t)iy, DOCK_ICON, DOCK_ICON, 17, 10, 60);
        dock_glyph(i, ix + DOCK_ICON / 2, iy + DOCK_ICON / 2);
        if (active)
            gfx_circle(ix + DOCK_ICON / 2, dy + DOCK_H - 9, 2.5f, GFX_ICE_HI, 220);
    }
}

/* ---------- top bar ---------- */
static void fmt_clock(char *out)
{
    int hh, mm, ss;
    rtc_time(&hh, &mm, &ss);
    out[0] = (char)('0' + (hh / 10) % 10);
    out[1] = (char)('0' + hh % 10);
    out[2] = ':';
    out[3] = (char)('0' + (mm / 10) % 10);
    out[4] = (char)('0' + mm % 10);
    out[5] = 0;
}

static void draw_topbar(void)
{
    int W = (int)gfx_w();
    gfx_rect_blend(0, 0, (uint32_t)W, 30, 0x03141F, 46);
    gfx_rect_blend(0, 29, (uint32_t)W, 1, 0xFFFFFF, 26);
    gfx_text(14, 11, "VitrumOS 0.3  -  M3 glass desktop", 0xEAFBFF, 1);
    char clock[8];
    fmt_clock(clock);
    int tw = (int)gfx_text_width(clock, 1);
    gfx_text((uint32_t)(W - 14 - tw), 11, clock, 0xEAFBFF, 1);
}

/* ---------- hit testing ---------- */
static wm_window *top_at(int mx, int my)
{
    for (int i = win_n - 1; i >= 0; i--) {
        wm_window *w = wins[i];
        if (!w->visible)
            continue;
        if (mx >= w->x && mx < w->x + w->w && my >= w->y && my < w->y + w->h)
            return w;
    }
    return 0;
}

static int close_hit(wm_window *w, int mx, int my)
{
    if (!w->visible)
        return 0;
    int cx = w->x + w->w - 22, cy = w->y + WM_TITLE_H / 2;
    int dx = mx - cx, dy = my - cy;
    return dx * dx + dy * dy <= 121;
}

/* ---------- composite ---------- */
static void draw_layers(void)
{
    int cx, cy, cw, ch;
    gfx_clip_get(&cx, &cy, &cw, &ch);

    for (int i = 0; i < win_n; i++) {
        wm_window *w = wins[i];
        if (!w->visible || !w->surf)
            continue;
        if (!rect_hit(cx, cy, cw, ch, w->x - SHADOW_SPREAD, w->y - SHADOW_SPREAD,
                      w->w + 2 * SHADOW_SPREAD, w->h + 2 * SHADOW_SPREAD))
            continue;
        gfx_shadow(w->x, w->y, (uint32_t)w->w, (uint32_t)w->h, WM_RADIUS,
                   SHADOW_SPREAD, SHADOW_ALPHA);
        gfx_blit_rrect(w->x, w->y, (uint32_t)w->w, (uint32_t)w->h, WM_RADIUS, w->surf);
    }

    if (rect_hit(cx, cy, cw, ch, 0, 0, (int)gfx_w(), 30))
        draw_topbar();

    if (dock_n) {
        int dx, dy, dw, dh;
        dock_geom(&dx, &dy, &dw, &dh);
        if (rect_hit(cx, cy, cw, ch, dx - 26, dy - 26, dw + 52, dh + 52))
            draw_dock();
    }

    comp_draw_cursor(cur_mx, cur_my);
}

static void compose_all(void)
{
    gfx_clip_reset();
    comp_restore_all();
    draw_layers();
    comp_present_all();
}

static void compose_rects(void)
{
    int n = comp_damage_count();
    for (int i = 0; i < n; i++) {
        const comp_rect *r = comp_damage_at(i);
        gfx_clip_set(r->x, r->y, r->w, r->h);
        comp_restore(r);
        draw_layers();
        gfx_clip_reset();
        comp_present(r);
    }
}

static void rebuild_dirty(void)
{
    for (int i = 0; i < win_n; i++) {
        wm_window *w = wins[i];
        if (!w->visible)
            continue;
        if (w->anim)
            w->surf_dirty = 1;
        if (w->bg_dirty) {
            render_bg(w);
            w->bg_dirty = 0;
            w->surf_dirty = 1;
        }
        if (w->surf_dirty) {
            render_surf(w);
            dmg_window(w);
        }
    }
}

/* ---------- frame ---------- */
void wm_frame(void)
{
    int mx, my, btn;
    mouse_get(&mx, &my, &btn);
    int W = (int)gfx_w(), H = (int)gfx_h();

    comp_damage_reset();

    int press = (btn & 1) && !(prev_btn & 1);
    int release = !(btn & 1) && (prev_btn & 1);
    int moved = (mx != cur_mx || my != cur_my);
    int old_mx = cur_mx, old_my = cur_my;
    /* the compositor draws the cursor at (cur_mx, cur_my): move it now so the
     * pointer never lags a frame behind the mouse (which left trails) */
    cur_mx = mx;
    cur_my = my;

    /* dock hover */
    int nh = dock_hit(mx, my);
    if (nh != dock_hover) {
        dock_hover = nh;
        wm_damage_dock();
    }

    /* close-button hover */
    wm_window *top = top_at(mx, my);
    for (int i = 0; i < win_n; i++) {
        wm_window *w = wins[i];
        int hov = (w == top) && close_hit(w, mx, my);
        if (hov != w->hover_close) {
            w->hover_close = hov;
            w->bg_dirty = 1;
            w->surf_dirty = 1;
        }
    }

    if (press) {
        int di = dock_hit(mx, my);
        if (di >= 0) {
            dock_click(di);
        } else if (top) {
            if (close_hit(top, mx, my)) {
                wm_show(top, 0);
            } else {
                raise_window(top);
                set_focus(top);
                if (my < top->y + WM_TITLE_H) {
                    drag_win = top;
                    drag_dx = mx - top->x;
                    drag_dy = my - top->y;
                }
            }
        }
    }

    if (drag_win && (btn & 1)) {
        int nx = mx - drag_dx, ny = my - drag_dy;
        if (nx < 0) nx = 0;
        if (ny < 0) ny = 0;
        if (nx > W - drag_win->w) nx = W - drag_win->w;
        if (ny > H - drag_win->h) ny = H - drag_win->h;
        if (nx != drag_win->x || ny != drag_win->y) {
            dmg_window(drag_win);
            drag_win->x = nx;
            drag_win->y = ny;
            drag_win->bg_dirty = 1;
            drag_win->surf_dirty = 1;
            mark_above_dirty(drag_win);
            dmg_window(drag_win);
        }
    }
    if (release)
        drag_win = 0;

    rebuild_dirty();

    if (moved || press || release) {
        comp_damage(old_mx - 2, old_my - 2, comp_cursor_w() + 4, comp_cursor_h() + 4);
        comp_damage(mx - 2, my - 2, comp_cursor_w() + 4, comp_cursor_h() + 4);
    }

    /* the top bar clock: repaint once a second */
    static int last_sec = -1;
    int hh, mm, ss;
    rtc_time(&hh, &mm, &ss);
    if (ss != last_sec) {
        last_sec = ss;
        comp_damage(W - 100, 0, 100, 30);
    }

    if (comp_damage_is_full())
        compose_all();
    else if (comp_damage_count())
        compose_rects();

    prev_btn = btn;
}

void wm_composite_all(void)
{
    int mx, my, btn;
    mouse_get(&mx, &my, &btn);
    cur_mx = mx;
    cur_my = my;
    prev_btn = btn;

    comp_damage_reset();
    rebuild_dirty();
    comp_damage_all();
    compose_all();
}

void wm_render_all(void (*progress)(int pct, const char *msg), int p0, int p1)
{
    int vis = 0, done = 0;
    for (int i = 0; i < win_n; i++)
        if (wins[i]->visible)
            vis++;
    for (int i = 0; i < win_n; i++) {
        wm_window *w = wins[i];
        if (!w->visible)
            continue;
        if (w->bg_dirty) {
            render_bg(w);
            w->bg_dirty = 0;
            w->surf_dirty = 1;
        }
        if (w->surf_dirty) {
            render_surf(w);
            w->surf_dirty = 0;
        }
        done++;
        if (progress)
            progress(p0 + (p1 - p0) * done / (vis ? vis : 1), "Building glass surfaces");
    }
}
