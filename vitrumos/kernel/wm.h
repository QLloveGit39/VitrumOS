#pragma once
#include <stdint.h>

typedef struct wm_window wm_window;

#define WM_TITLE_H 34
#define WM_RADIUS  22

void wm_init(void);

/* create a window; content() is called with the window's surface as the
 * current gfx target, so it must draw in window-local coordinates. */
wm_window *wm_add(const char *title, int x, int y, int w, int h,
                  void (*content)(wm_window *));

void wm_set_user(wm_window *w, void *u);
void *wm_user(wm_window *w);
void wm_invalidate(wm_window *w); /* content changed -> redraw surface */
void wm_set_anim(wm_window *w, int on);
void wm_show(wm_window *w, int visible);
int wm_visible(wm_window *w);
void wm_focus(wm_window *w);
wm_window *wm_focused(void);
int wm_content_w(wm_window *w);
int wm_content_h(wm_window *w);

/* dock */
void wm_dock_add(wm_window *w, const char *label);
void wm_damage_dock(void);

/* one desktop frame: input, surface rebuild, composite + present */
void wm_frame(void);
/* render every window surface now (boot splash progress); pct range p0..p1 */
void wm_render_all(void (*progress)(int pct, const char *msg), int p0, int p1);
/* composite the whole desktop once (used when the boot splash fades out) */
void wm_composite_all(void);
