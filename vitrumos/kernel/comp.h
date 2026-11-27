#pragma once
#include <stdint.h>

#define COMP_MAX_DAMAGE 32

typedef struct {
    int x, y, w, h;
} comp_rect;

/* cursor dimensions (damage padding) */
int comp_cursor_w(void);
int comp_cursor_h(void);

void comp_init(void);

/* bake the wallpaper; progress() is optional (boot splash) */
void comp_bake_wall(void (*progress)(int pct, const char *msg));

/* damage collection (reset once per frame) */
void comp_damage_reset(void);
void comp_damage(int x, int y, int w, int h);
void comp_damage_all(void);
int comp_damage_count(void);
int comp_damage_is_full(void);
const comp_rect *comp_damage_at(int i);
uint32_t comp_damage_pixels(void);

/* wallpaper restore + VRAM present for one damage rect */
void comp_restore(const comp_rect *r);
void comp_restore_all(void);
void comp_present(const comp_rect *r);
void comp_present_all(void);

/* baked wallpaper pixels (stride = gfx_w()) for window backdrop composition */
const uint32_t *comp_wall(void);

void comp_draw_cursor(int x, int y);
