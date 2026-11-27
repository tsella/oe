// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 5: Sandspiel Falling Sand Cellular Automaton in a Circular Glass Bowl
// Optimized for < 6 ms active / 0 ms idle on ESP32-S3:
// - ZERO full-frame clear! Differential 4x4 cell blit: ONLY writes cells that changed this step!
// - Tracks exact dirty bounding box of moving grains (0 SPI bytes pushed once grains settle!)

#include "demo_registry.h"
#include "esp_heap_caps.h"
#include <stdio.h>
#include <string.h>

static constexpr int GRID_N  = 116;
static constexpr int CELL_PX = 4;
static constexpr int OFF_PX  = 1;

enum SandElem : uint8_t {
    EL_EMPTY = 0,
    EL_WALL  = 1,
    EL_SAND  = 2,
    EL_WATER = 3,
    EL_FIRE  = 4,
    EL_STONE = 5,
    EL_PLANT = 6,
};

typedef struct {
    uint8_t  grid[GRID_N][GRID_N];
    uint8_t  life[GRID_N][GRID_N];
    uint16_t prev_col[GRID_N][GRID_N];
    uint8_t  updated[GRID_N][GRID_N];
} sand_state_t;

static sand_state_t *s_st = NULL;
#define s_grid     (s_st->grid)
#define s_life     (s_st->life)
#define s_prev_col (s_st->prev_col)
#define s_updated  (s_st->updated)
static uint8_t  s_step_id     = 0;
static int      s_brush       = EL_SAND;
static bool     s_ui_dirty    = true;
static bool     s_reset_req   = false;
static uint32_t s_rng         = 0x5A17D00Du;

static uint16_t s_col_sand[4], s_col_water[4], s_col_fire[4], s_col_stone[4], s_col_plant[4];
static const char *k_el_names[5] = { "SAND", "WATER", "FIRE", "STONE", "PLANT" };

static inline uint32_t sand_rand(void) {
    uint32_t x = s_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s_rng = x;
    return x;
}

static void sand_reset_bowl(void) {
    memset(s_grid, EL_EMPTY, sizeof(s_grid));
    memset(s_life, 0, sizeof(s_life));

    const int cx = GRID_N / 2, cy = GRID_N / 2;
    const int r_in2 = 50 * 50;
    for (int y = 0; y < GRID_N; y++) {
        int dy = y - cy;
        for (int x = 0; x < GRID_N; x++) {
            int dx = x - cx;
            if (dx * dx + dy * dy >= r_in2 || y < 18 || y > 88) {
                s_grid[y][x] = EL_WALL;
            }
        }
    }
    for (int i = 0; i < 18; i++) {
        s_grid[54 + i / 3][30 + i] = EL_STONE;
        s_grid[62 + i / 4][66 + i] = EL_STONE;
        s_life[54 + i / 3][30 + i] = (uint8_t)(i & 3);
        s_life[62 + i / 4][66 + i] = (uint8_t)(i & 3);
    }
    for (int y = 24; y < 38; y++) {
        for (int x = 44; x < 72; x++) {
            if (s_grid[y][x] == EL_EMPTY && (sand_rand() & 3) != 0) {
                s_grid[y][x] = (x < 58) ? EL_SAND : EL_WATER;
                s_life[y][x] = (uint8_t)(sand_rand() & 3);
            }
        }
    }
    for (int x = 68; x < 80; x += 2) {
        if (s_grid[60][x] == EL_EMPTY) {
            s_grid[60][x] = EL_PLANT;
            s_life[60][x] = (uint8_t)(sand_rand() & 3);
        }
    }
}

static void sand_init(void) {
    static bool done = false;
    if (done) return;
    s_st = (sand_state_t *)heap_caps_calloc(1, sizeof(sand_state_t), MALLOC_CAP_SPIRAM);
    if (!s_st) return;
    done = true;

    s_col_sand[0]  = oe_rgb565_be(246, 211, 122); s_col_sand[1]  = oe_rgb565_be(234, 190, 98);
    s_col_sand[2]  = oe_rgb565_be(252, 224, 148); s_col_sand[3]  = oe_rgb565_be(222, 174, 86);
    s_col_water[0] = oe_rgb565_be(56, 189, 248);  s_col_water[1] = oe_rgb565_be(34, 155, 232);
    s_col_water[2] = oe_rgb565_be(96, 208, 255);  s_col_water[3] = oe_rgb565_be(14, 138, 218);
    s_col_fire[0]  = oe_rgb565_be(255, 240, 120); s_col_fire[1]  = oe_rgb565_be(251, 146, 60);
    s_col_fire[2]  = oe_rgb565_be(239, 68, 68);   s_col_fire[3]  = oe_rgb565_be(185, 28, 28);
    s_col_stone[0] = oe_rgb565_be(100, 116, 139); s_col_stone[1] = oe_rgb565_be(82, 96, 118);
    s_col_stone[2] = oe_rgb565_be(120, 136, 158); s_col_stone[3] = oe_rgb565_be(71, 85, 105);
    s_col_plant[0] = oe_rgb565_be(52, 211, 153);  s_col_plant[1] = oe_rgb565_be(34, 197, 94);
    s_col_plant[2] = oe_rgb565_be(74, 222, 128);  s_col_plant[3] = oe_rgb565_be(22, 163, 74);

    sand_reset_bowl();
}

static void draw_palette_bar(oe_gfx_surface_t *s) {
    oe_gfx_fill_rect(s, 96, 366, 274, 36, oe_rgb(0, 0, 0));
    static const uint16_t k_pill_cols[5] = {
        oe_rgb565_be(246, 211, 122), oe_rgb565_be(56, 189, 248), oe_rgb565_be(251, 146, 60),
        oe_rgb565_be(148, 163, 184), oe_rgb565_be(52, 211, 153),
    };
    uint16_t sel_ring = oe_rgb565_be(255, 255, 255);
    for (int i = 0; i < 5; i++) {
        int cx = 123 + i * 55, cy = 384;
        bool active = (s_brush == EL_SAND + i);
        if (active) demo_disc_be(s->px, cx, cy, 15, sel_ring);
        demo_disc_be(s->px, cx, cy, active ? 12 : 10, k_pill_cols[i]);
    }
    oe_gfx_fill_rect(s, 96, 40, 274, 22, oe_rgb(0, 0, 0));
    char badge[32];
    snprintf(badge, sizeof(badge), "POURING: %s  (BOOT=CLEAR)", k_el_names[s_brush - EL_SAND]);
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, badge, oe_rgb_hex(0x64748B));
    s_ui_dirty = false;
}

static void sand_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    sand_init();
    demo_clear_circle_black(s);
    if (s_st) memset(s_prev_col, 0, sizeof(s_prev_col)); // Code Review P1-9: PSRAM alloc may fail
    char badge[32];
    snprintf(badge, sizeof(badge), "POURING: %s  (BOOT=CLEAR)", k_el_names[s_brush - EL_SAND]);
    demo_draw_chrome(s, &g_demo_sandspiel, sys->demo_index, sys->demo_count, badge);
    draw_palette_bar(s);
    oe_gfx_mark_full(s);
}

static void sand_on_boot(void) {
    s_reset_req = true;
}

static inline void swap_cells(int x0, int y0, int x1, int y1, uint8_t sid) {
    uint8_t t = s_grid[y0][x0]; s_grid[y0][x0] = s_grid[y1][x1]; s_grid[y1][x1] = t;
    uint8_t l = s_life[y0][x0]; s_life[y0][x0] = s_life[y1][x1]; s_life[y1][x1] = l;
    s_updated[y1][x1] = sid;
}

static bool sand_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                      bool touch_for_demo, const demo_sys_ctx_t *sys) {
    (void)sys;
    if (!s_st) return false; // PSRAM allocation failed in sand_init(): render nothing safely
    if (s_reset_req) {
        sand_reset_bowl();
        s_reset_req = false;
    }

    if (touch_for_demo && tp->pressed) {
        if (tp->y >= 364 && tp->y <= 402 && tp->x >= 96 && tp->x <= 370) {
            int idx = (tp->x - 96) / 55;
            if (idx >= 0 && idx < 5 && s_brush != EL_SAND + idx) {
                s_brush = EL_SAND + idx;
                s_ui_dirty = true;
            }
        } else {
            int gx = (tp->x - OFF_PX) / CELL_PX;
            int gy = (tp->y - OFF_PX) / CELL_PX;
            int rad = (s_brush == EL_STONE) ? 2 : 3;
            for (int dy = -rad; dy <= rad; dy++) {
                for (int dx = -rad; dx <= rad; dx++) {
                    if (dx * dx + dy * dy > rad * rad) continue;
                    int x = gx + dx, y = gy + dy;
                    if (x < 1 || x >= GRID_N - 1 || y < 18 || y >= 88) continue;
                    if (s_grid[y][x] == EL_WALL) continue;
                    if (s_brush == EL_STONE || s_grid[y][x] == EL_EMPTY || (sand_rand() & 1)) {
                        s_grid[y][x] = (uint8_t)s_brush;
                        s_life[y][x] = (s_brush == EL_FIRE) ? (uint8_t)(24 + (sand_rand() & 31))
                                                            : (uint8_t)(sand_rand() & 3);
                    }
                }
            }
        }
    }

    if (s_ui_dirty) draw_palette_bar(s);

    // 1. Step cellular automaton (~0.4 ms)
    s_step_id++;
    if (s_step_id == 0) { memset(s_updated, 0, sizeof(s_updated)); s_step_id = 1; }
    const uint8_t sid = s_step_id;

    for (int y = 87; y >= 18; y--) {
        bool rtl = ((y ^ sid) & 1) != 0;
        for (int xi = 1; xi < GRID_N - 1; xi++) {
            int x = rtl ? (GRID_N - 1 - xi) : xi;
            uint8_t el = s_grid[y][x];
            if (el <= EL_WALL || el == EL_STONE || s_updated[y][x] == sid) continue;

            if (el == EL_SAND) {
                uint8_t below = s_grid[y + 1][x];
                if (below == EL_EMPTY || below == EL_WATER) {
                    swap_cells(x, y, x, y + 1, sid);
                } else {
                    int dir = (sand_rand() & 1) ? 1 : -1;
                    uint8_t d1 = s_grid[y + 1][x + dir];
                    uint8_t d2 = s_grid[y + 1][x - dir];
                    if (d1 == EL_EMPTY || d1 == EL_WATER) swap_cells(x, y, x + dir, y + 1, sid);
                    else if (d2 == EL_EMPTY || d2 == EL_WATER) swap_cells(x, y, x - dir, y + 1, sid);
                }
            } else if (el == EL_WATER) {
                if (s_grid[y + 1][x] == EL_EMPTY) swap_cells(x, y, x, y + 1, sid);
                else {
                    int dir = (sand_rand() & 1) ? 1 : -1;
                    if (s_grid[y + 1][x + dir] == EL_EMPTY) swap_cells(x, y, x + dir, y + 1, sid);
                    else if (s_grid[y][x + dir] == EL_EMPTY) swap_cells(x, y, x + dir, y, sid);
                    else if (s_grid[y][x - dir] == EL_EMPTY) swap_cells(x, y, x - dir, y, sid);
                }
                if ((sand_rand() & 0x1F) == 0 &&
                    (s_grid[y + 1][x] == EL_PLANT || s_grid[y][x + 1] == EL_PLANT || s_grid[y][x - 1] == EL_PLANT)) {
                    s_grid[y][x] = EL_PLANT;
                    s_life[y][x] = (uint8_t)(sand_rand() & 3);
                }
            } else if (el == EL_FIRE) {
                if (s_life[y][x] <= 1) { s_grid[y][x] = EL_EMPTY; continue; }
                s_life[y][x]--;
                if (s_grid[y - 1][x] == EL_WATER || s_grid[y + 1][x] == EL_WATER) { s_grid[y][x] = EL_EMPTY; continue; }
                int nx = x + ((int)(sand_rand() % 3) - 1), ny = y - 1;
                if (s_grid[ny][nx] == EL_PLANT) {
                    s_grid[ny][nx] = EL_FIRE;
                    s_life[ny][nx] = (uint8_t)(30 + (sand_rand() & 31));
                    s_updated[ny][nx] = sid;
                } else if (s_grid[ny][nx] == EL_EMPTY) {
                    swap_cells(x, y, nx, ny, sid);
                }
            }
        }
    }

    // 2. Differential 4x4 cell blit -> tracks tight dirty rect, 0 SPI bytes when settled!
    uint16_t *fb = s->px;
    int min_gx = GRID_N, max_gx = -1, min_gy = GRID_N, max_gy = -1;

    for (int gy = 18; gy <= 88; gy++) {
        int py = OFF_PX + gy * CELL_PX;
        uint16_t *r0 = &fb[(py + 0) * OE_DISP_W + OFF_PX];
        uint16_t *r1 = &fb[(py + 1) * OE_DISP_W + OFF_PX];
        uint16_t *r2 = &fb[(py + 2) * OE_DISP_W + OFF_PX];
        uint16_t *r3 = &fb[(py + 3) * OE_DISP_W + OFF_PX];

        for (int gx = 6; gx < GRID_N - 6; gx++) {
            uint8_t el = s_grid[gy][gx];
            uint16_t c_be = 0;
            if (el > EL_WALL) {
                uint8_t v = s_life[gy][gx];
                switch (el) {
                    case EL_SAND:  c_be = s_col_sand[v & 3]; break;
                    case EL_WATER: c_be = s_col_water[v & 3]; break;
                    case EL_FIRE:  c_be = s_col_fire[(v > 32) ? 0 : (v > 18 ? 1 : (v > 8 ? 2 : 3))]; break;
                    case EL_STONE: c_be = s_col_stone[v & 3]; break;
                    case EL_PLANT: c_be = s_col_plant[v & 3]; break;
                    default:       c_be = 0; break;
                }
            }
            if (c_be == s_prev_col[gy][gx]) continue;
            s_prev_col[gy][gx] = c_be;

            if (gx < min_gx) min_gx = gx;
            if (gx > max_gx) max_gx = gx;
            if (gy < min_gy) min_gy = gy;
            if (gy > max_gy) max_gy = gy;

            int px = gx << 2;
            uint32_t pair = ((uint32_t)c_be << 16) | c_be;
            ((uint32_t *)(r0 + px))[0] = pair; ((uint32_t *)(r0 + px))[1] = pair;
            ((uint32_t *)(r1 + px))[0] = pair; ((uint32_t *)(r1 + px))[1] = pair;
            ((uint32_t *)(r2 + px))[0] = pair; ((uint32_t *)(r2 + px))[1] = pair;
            ((uint32_t *)(r3 + px))[0] = pair; ((uint32_t *)(r3 + px))[1] = pair;
        }
    }

    if (max_gx >= min_gx && max_gy >= min_gy) {
        oe_gfx_mark_dirty(s,
                          OFF_PX + min_gx * CELL_PX,
                          OFF_PX + min_gy * CELL_PX,
                          OFF_PX + (max_gx + 1) * CELL_PX - 1,
                          OFF_PX + (max_gy + 1) * CELL_PX - 1);
    }
    return oe_gfx_is_dirty(s);
}

const oe_demo_t g_demo_sandspiel = {
    .id              = "sandspiel-falling-sand",
    .title           = "SANDSPIEL",
    .family          = "23 Games & Sandboxes",
    .hint            = "DRAG TO POUR  |  PICK ELEMENT",
    .init            = sand_init,
    .on_enter        = sand_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = sand_on_boot,
    .step_and_render = sand_step,
    .needs_imu       = false,
};
