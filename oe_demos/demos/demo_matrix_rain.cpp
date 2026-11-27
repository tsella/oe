// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 2: Matrix Digital Rain + Dotmax Braille Field
// Optimized for < 9 ms total frame time on ESP32-S3:
// - Zero full-frame clear! Differential cell update: ONLY blits cells whose quantized brightness or glyph changed!
// - Static chrome drawn once on on_enter(); dirty-rect pushes ONLY the active rain viewport (340x324)

#include "demo_registry.h"
#include <stdio.h>
#include <string.h>

static constexpr int COLS    = 34;
static constexpr int ROWS    = 27;
static constexpr int CELL_W  = 10;
static constexpr int CELL_H  = 12;
static constexpr int GRID_X0 = (OE_DISP_W - COLS * CELL_W) / 2; // 63 -> align 62
static constexpr int GRID_Y0 = 74;

static const uint8_t k_glyphs[16][7] = {
    { 0x1F, 0x04, 0x04, 0x0E, 0x15, 0x04, 0x04 },
    { 0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F },
    { 0x15, 0x15, 0x1F, 0x04, 0x04, 0x08, 0x10 },
    { 0x0E, 0x11, 0x02, 0x04, 0x08, 0x11, 0x0E },
    { 0x1F, 0x10, 0x1E, 0x02, 0x02, 0x04, 0x18 },
    { 0x04, 0x1F, 0x04, 0x0E, 0x15, 0x04, 0x08 },
    { 0x11, 0x19, 0x15, 0x13, 0x11, 0x01, 0x01 },
    { 0x1F, 0x02, 0x04, 0x1F, 0x04, 0x04, 0x08 },
    { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x0E },
    { 0x1F, 0x04, 0x04, 0x04, 0x1F, 0x04, 0x04 },
    { 0x10, 0x1F, 0x01, 0x0E, 0x10, 0x10, 0x0F },
    { 0x04, 0x04, 0x1F, 0x04, 0x0A, 0x11, 0x00 },
    { 0x1B, 0x1B, 0x00, 0x1B, 0x1B, 0x00, 0x1B },
    { 0x18, 0x18, 0x00, 0x03, 0x03, 0x00, 0x18 },
    { 0x03, 0x03, 0x00, 0x1B, 0x1B, 0x00, 0x03 },
    { 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x1B },
};

static EXT_RAM_BSS_ATTR uint8_t  s_bright[ROWS][COLS];
static EXT_RAM_BSS_ATTR uint8_t  s_glyph[ROWS][COLS];
static EXT_RAM_BSS_ATTR uint8_t  s_prev_q[ROWS][COLS];   // quantized (lvl<<4)|glyph last drawn
static float    s_head_y[COLS];
static float    s_speed[COLS];
static uint32_t s_rng        = 0x1337BEEFu;
static int      s_mode       = 0;
static bool     s_mode_dirty = true;
static uint16_t s_ramp[4][16];

static const char *k_mode_names[4] = { "CLASSIC", "RESURRECTION", "CYBER", "DOTMAX BRAILLE" };

static inline uint32_t xorshift32(void) {
    uint32_t x = s_rng;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s_rng = x;
    return x;
}

static void matrix_init(void) {
    static bool done = false;
    if (done) return;
    done = true;

    for (int i = 0; i < 16; i++) {
        int g0 = (i * 255) / 15;
        int r0 = (i >= 13) ? ((i - 12) * 80) : (i * 2);
        int b0 = (i >= 13) ? ((i - 12) * 75) : (i * 4);
        s_ramp[0][i] = oe_rgb565_be((uint8_t)r0, (uint8_t)g0, (uint8_t)b0);

        int r1 = (i * 255) / 15;
        int g1 = (i * 190) / 15 + (i >= 14 ? 50 : 0);
        int b1 = (i >= 13) ? ((i - 12) * 70) : 0;
        s_ramp[1][i] = oe_rgb565_be((uint8_t)r1, (uint8_t)(g1 > 255 ? 255 : g1), (uint8_t)b1);

        int r2 = (i >= 13) ? ((i - 12) * 75) : 0;
        int g2 = (i * 220) / 15 + (i >= 14 ? 30 : 0);
        int b2 = (i * 255) / 15;
        s_ramp[2][i] = oe_rgb565_be((uint8_t)r2, (uint8_t)(g2 > 255 ? 255 : g2), (uint8_t)b2);

        int r3 = (i * 240) / 15;
        int g3 = (i >= 12) ? ((i - 10) * 48) : (i * 4);
        int b3 = (i * 255) / 15;
        s_ramp[3][i] = oe_rgb565_be((uint8_t)r3, (uint8_t)(g3 > 255 ? 255 : g3), (uint8_t)b3);
    }

    for (int c = 0; c < COLS; c++) {
        s_head_y[c] = (float)(xorshift32() % ROWS);
        s_speed[c]  = 8.0f + (float)(xorshift32() % 13);
        for (int r = 0; r < ROWS; r++) {
            s_bright[r][c] = 0;
            s_glyph[r][c]  = (uint8_t)(xorshift32() & 0x0F);
        }
    }
    memset(s_prev_q, 0xFF, sizeof(s_prev_q));
}

static void matrix_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    matrix_init();
    demo_clear_circle_black(s);
    demo_draw_chrome(s, &g_demo_matrix_rain, sys->demo_index, sys->demo_count, k_mode_names[s_mode]);
    memset(s_prev_q, 0, sizeof(s_prev_q));
    oe_gfx_mark_full(s);
    s_mode_dirty = false;
}

static void matrix_on_boot(void) {
    s_mode = (s_mode + 1) % 4;
    s_mode_dirty = true;
}

static bool matrix_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                        bool touch_for_demo, const demo_sys_ctx_t *sys) {
    float dt = sys->dt_s;
    if (dt > 0.05f) dt = 0.05f;

    if (touch_for_demo) {
        if (tp->pressed) {
            int tc = (tp->x - GRID_X0) / CELL_W;
            int tr = (tp->y - GRID_Y0) / CELL_H;
            for (int dr = -2; dr <= 2; dr++) {
                for (int dc = -2; dc <= 2; dc++) {
                    int r = tr + dr, c = tc + dc;
                    if (r >= 0 && r < ROWS && c >= 0 && c < COLS) {
                        s_bright[r][c] = 255;
                        s_glyph[r][c]  = (uint8_t)(xorshift32() & 0x0F);
                    }
                }
            }
        }
        if (tp->just_released && abs(tp->x - tp->start_x) < 10 && abs(tp->y - tp->start_y) < 10) {
            s_mode = (s_mode + 1) % 4;
            s_mode_dirty = true;
        }
    }

    if (s_mode_dirty) {
        oe_gfx_fill_rect(s, 110, 40, 246, 22, oe_rgb(0, 0, 0));
        oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, k_mode_names[s_mode], oe_rgb_hex(0x64748B));
        memset(s_prev_q, 0xFF, sizeof(s_prev_q));
        s_mode_dirty = false;
    }

    // 1. Decay & advance drops
    for (int r = 0; r < ROWS; r++) {
        for (int c = 0; c < COLS; c++) {
            uint8_t b = s_bright[r][c];
            s_bright[r][c] = (b > 9) ? (uint8_t)(b - 9) : 0;
        }
    }
    for (int c = 0; c < COLS; c++) {
        int prev_r = (int)s_head_y[c];
        s_head_y[c] += s_speed[c] * dt;
        int cur_r = (int)s_head_y[c];
        if (cur_r != prev_r) {
            if (cur_r >= 0 && cur_r < ROWS) {
                s_bright[cur_r][c] = 255;
                s_glyph[cur_r][c]  = (uint8_t)(xorshift32() & 0x0F);
            }
            if (cur_r >= ROWS + 5) {
                s_head_y[c] = -(float)(xorshift32() % 8);
                s_speed[c]  = 8.0f + (float)(xorshift32() % 13);
            }
        }
        if ((xorshift32() & 0x1F) == 0) {
            int mr = xorshift32() % ROWS;
            if (s_bright[mr][c] > 48) s_glyph[mr][c] = (uint8_t)(xorshift32() & 0x0F);
        }
    }

    // 2. ZERO-CLEAR differential cell blit (~0.7 ms CPU!)
    uint16_t *fb = s->px;
    const uint16_t *ramp = s_ramp[s_mode];
    bool braille_only = (s_mode == 3);
    bool any_changed  = false;

    for (int r = 0; r < ROWS; r++) {
        int py = GRID_Y0 + r * CELL_H;
        int cx0 = g_demo_cx0[py + 4];
        int cx1 = g_demo_cx1[py + 4];
        for (int c = 0; c < COLS; c++) {
            int px = GRID_X0 + c * CELL_W;
            if (px < cx0 + 4 || px + 6 > cx1 - 4) continue;

            uint8_t lvl = s_bright[r][c] >> 4;
            uint8_t gi  = braille_only ? (uint8_t)(12 + (s_glyph[r][c] & 3)) : (uint8_t)(s_glyph[r][c] & 0x0B);
            uint8_t q   = (lvl == 0) ? 0 : (uint8_t)((lvl << 4) | gi);
            if (q == s_prev_q[r][c]) continue;
            s_prev_q[r][c] = q;
            any_changed = true;

            if (lvl == 0) {
                for (int gy = 0; gy < 7; gy++) {
                    uint16_t *dst = &fb[(py + gy) * OE_DISP_W + px];
                    dst[0] = 0; dst[1] = 0; dst[2] = 0; dst[3] = 0; dst[4] = 0;
                }
            } else {
                uint16_t col_be = ramp[lvl];
                const uint8_t *bm = k_glyphs[gi];
                for (int gy = 0; gy < 7; gy++) {
                    uint8_t bits = bm[gy];
                    uint16_t *dst = &fb[(py + gy) * OE_DISP_W + px];
                    dst[0] = (bits & 0x10) ? col_be : 0;
                    dst[1] = (bits & 0x08) ? col_be : 0;
                    dst[2] = (bits & 0x04) ? col_be : 0;
                    dst[3] = (bits & 0x02) ? col_be : 0;
                    dst[4] = (bits & 0x01) ? col_be : 0;
                }
            }
        }
    }

    if (any_changed) {
        oe_gfx_mark_dirty(s, GRID_X0, GRID_Y0, GRID_X0 + COLS * CELL_W - 1, GRID_Y0 + ROWS * CELL_H - 1);
    }
    return oe_gfx_is_dirty(s);
}

const oe_demo_t g_demo_matrix_rain = {
    .id              = "matrix-digital-rain",
    .title           = "MATRIX RAIN",
    .family          = "02 Text-Mode & Braille",
    .hint            = "DRAG RIPPLE  |  TAP PRESET",
    .init            = matrix_init,
    .on_enter        = matrix_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = matrix_on_boot,
    .step_and_render = matrix_step,
    .needs_imu       = false,
};
