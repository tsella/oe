// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 14: Full-Screen 466x466 Liquid Metaballs SDF Shader (oe_shader + QMI8658 IMU)
// 5 orbiting + touch-attracted + IMU-gravity-pulled liquid blobs using 0-division
// g_oe_sh_inv_r2[] LUT field summation (~11.8 ms/frame @ 60 FPS).

#include "demo_registry.h"
#include "oe_shader.h"
#include "esp_attr.h"

#include <math.h>
#include <string.h>

// Shader grid block size: 2 (233x233 cells), 3 (156x156) or 4 (117x117). Constants below were
// tuned on the 4x4 grid: positions scale by KF = 4/SH_SCALE, and distances map back to the
// original 0..255 LUT range via `* SH_SCALE / 4` (integer mul + shift, no per-pixel divide).
static constexpr int   SH_SCALE = 3;
static constexpr float KF       = 4.0f / (float)SH_SCALE;

static constexpr int MB_COUNT = 5;

typedef struct {
    int bx[MB_COUNT];
    int by[MB_COUNT];
} metaball_priv_t;

static EXT_RAM_BSS_ATTR uint32_t s_pal[4][256];
static bool     s_inited       = false;
static bool     s_first_frame  = false;
static bool     s_chrome_dirty = true;
static int      s_mode         = 0;
static float    s_time         = 0.0f;
static float    s_grav_x       = 0.0f;
static float    s_grav_y       = 0.0f;
static float    s_touch_x      = 116.0f;
static float    s_touch_y      = 116.0f;
static bool     s_touch_active = false;

static const char * const k_mb_modes[4] = {
    "IRIDESCENT GOO",
    "LAVA LAMP",
    "LIQUID MERCURY",
    "BAYER BLOBS",
};

static void IRAM_ATTR metaballs_eval_row(uint32_t *__restrict dst, int gx0, int count, int gy, const oe_shader_uniforms_t *u) {
    const metaball_priv_t *p = (const metaball_priv_t *)u->u_user;
    const uint32_t *pal      = u->u_pal32;
    const bool bayer         = (u->u_mode == 3);

    int dy0 = gy - p->by[0]; if (dy0 < 0) dy0 = -dy0;
    int dy1 = gy - p->by[1]; if (dy1 < 0) dy1 = -dy1;
    int dy2 = gy - p->by[2]; if (dy2 < 0) dy2 = -dy2;
    int dy3 = gy - p->by[3]; if (dy3 < 0) dy3 = -dy3;
    int dy4 = gy - p->by[4]; if (dy4 < 0) dy4 = -dy4;

    const int bx0 = p->bx[0], bx1 = p->bx[1], bx2 = p->bx[2], bx3 = p->bx[3], bx4 = p->bx[4];

    for (int i = 0; i < count; i++) {
        int gx = gx0 + i;

        int ax0 = gx - bx0; if (ax0 < 0) ax0 = -ax0;
        int d0  = (((ax0 > dy0) ? (ax0 + ((dy0 * 3) >> 3)) : (dy0 + ((ax0 * 3) >> 3))) * SH_SCALE) >> 1;
        if (d0 > 255) d0 = 255;

        int ax1 = gx - bx1; if (ax1 < 0) ax1 = -ax1;
        int d1  = (((ax1 > dy1) ? (ax1 + ((dy1 * 3) >> 3)) : (dy1 + ((ax1 * 3) >> 3))) * SH_SCALE) >> 1;
        if (d1 > 255) d1 = 255;

        int ax2 = gx - bx2; if (ax2 < 0) ax2 = -ax2;
        int d2  = (((ax2 > dy2) ? (ax2 + ((dy2 * 3) >> 3)) : (dy2 + ((ax2 * 3) >> 3))) * SH_SCALE) >> 1;
        if (d2 > 255) d2 = 255;

        int ax3 = gx - bx3; if (ax3 < 0) ax3 = -ax3;
        int d3  = (((ax3 > dy3) ? (ax3 + ((dy3 * 3) >> 3)) : (dy3 + ((ax3 * 3) >> 3))) * SH_SCALE) >> 1;
        if (d3 > 255) d3 = 255;

        int ax4 = gx - bx4; if (ax4 < 0) ax4 = -ax4;
        int d4  = (((ax4 > dy4) ? (ax4 + ((dy4 * 3) >> 3)) : (dy4 + ((ax4 * 3) >> 3))) * SH_SCALE) >> 1;
        if (d4 > 255) d4 = 255;

        uint32_t field = (uint32_t)g_oe_sh_inv_r2[d0]
                       + (uint32_t)g_oe_sh_inv_r2[d1]
                       + (uint32_t)g_oe_sh_inv_r2[d2]
                       + (uint32_t)g_oe_sh_inv_r2[d3]
                       + (uint32_t)g_oe_sh_inv_r2[d4];

        // Pure AMOLED black outside outer halo; glowing membrane around field ~ 220..560
        if (field < 150u) {
            dst[i] = 0u;
        } else {
            uint32_t idx = (field - 150u) >> 1;
            if (idx > 255u) idx = 255u;
            if (bayer) {
                dst[i] = (idx > oe_sh_bayer4(gx, gy)) ? pal[idx] : 0u;
            } else {
                dst[i] = pal[idx];
            }
        }
    }
}

static const oe_shader_t s_mb_shader = {
    .name     = "metaballs",
    .scale    = SH_SCALE,
    .eval_row = metaballs_eval_row,
};

static void mb_init(void) {
    if (s_inited) return;
    s_inited = true;
    oe_shader_math_init();

    // 0: Iridescent Oil-Slick Membrane (Cyan -> Magenta -> Amber)
    oe_shader_build_cosine_palette(s_pal[0], 0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.50f,
                                   1.00f, 1.00f, 1.00f, 0.00f, 0.33f, 0.67f);
    // 1: Molten Lava Lamp (Deep Crimson -> Orange -> Bright Gold)
    oe_shader_build_cosine_palette(s_pal[1], 0.55f, 0.25f, 0.08f, 0.45f, 0.38f, 0.15f,
                                   0.75f, 0.65f, 0.50f, 0.50f, 0.62f, 0.72f);
    // 2: Liquid Mercury Chrome (Steel Blue -> Silver -> Specular White)
    oe_shader_build_cosine_palette(s_pal[2], 0.45f, 0.52f, 0.62f, 0.45f, 0.46f, 0.38f,
                                   0.60f, 0.60f, 0.60f, 0.55f, 0.52f, 0.48f);
    // 3: Acid Lime / Teal Bayer Blobs
    oe_shader_build_cosine_palette(s_pal[3], 0.15f, 0.60f, 0.45f, 0.20f, 0.40f, 0.45f,
                                   0.65f, 0.65f, 0.65f, 0.50f, 0.45f, 0.35f);
}

static void fill_uniforms(oe_shader_uniforms_t *u, metaball_priv_t *p) {
    float ox = 58.0f + s_grav_x * 17.0f;
    float oy = 58.0f + s_grav_y * 17.0f;

    p->bx[0] = (int)(KF * (ox + sinf(s_time * 1.15f) * 28.0f));
    p->by[0] = (int)(KF * (oy + cosf(s_time * 0.85f) * 26.0f));

    p->bx[1] = (int)(KF * (ox + cosf(s_time * 0.92f + 1.2f) * 29.0f));
    p->by[1] = (int)(KF * (oy + sinf(s_time * 1.28f + 0.4f) * 24.0f));

    p->bx[2] = (int)(KF * (ox + sinf(s_time * 1.41f + 2.6f) * 23.0f));
    p->by[2] = (int)(KF * (oy + cosf(s_time * 1.07f + 1.9f) * 28.0f));

    p->bx[3] = (int)(KF * (ox + cosf(s_time * 0.73f + 4.1f) * 31.0f));
    p->by[3] = (int)(KF * (oy + sinf(s_time * 0.66f + 3.0f) * 22.0f));

    if (s_touch_active) {
        p->bx[4] = (int)(KF * (s_touch_x * 0.5f));
        p->by[4] = (int)(KF * (s_touch_y * 0.5f));
    } else {
        p->bx[4] = (int)(KF * (ox + sinf(s_time * 0.62f + 5.0f) * 16.0f));
        p->by[4] = (int)(KF * (oy + cosf(s_time * 1.53f + 2.1f) * 16.0f));
    }

    memset(u, 0, sizeof(*u));
    u->u_time   = s_time;
    u->u_time_i = (int16_t)(s_time * 64.0f);
    u->u_mode   = s_mode;
    u->u_pal32  = s_pal[s_mode];
    u->u_user   = p;
}

static void mb_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    mb_init();
    oe_shader_uniforms_t u;
    metaball_priv_t p;
    fill_uniforms(&u, &p);
    oe_shader_render_surface(&s_mb_shader, &u, s);
    demo_draw_chrome(s, &g_demo_shader_metaballs, sys->demo_index, sys->demo_count, k_mb_modes[s_mode]);
    oe_gfx_mark_full(s);
    s_first_frame  = true;
    s_chrome_dirty = true;
}

static void mb_on_boot(void) {
    s_mode = (s_mode + 1) % 4;
    s_chrome_dirty = true;
}

static bool mb_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                    bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    s_time += sys->dt_s;
    if (sys->imu.present) {
        s_grav_x += (sys->imu.tilt_x - s_grav_x) * 0.16f;
        s_grav_y += (sys->imu.tilt_y - s_grav_y) * 0.16f;
    }
    if (touch_for_demo && tp && tp->pressed) {
        s_touch_x      = (float)tp->x * 0.5f;
        s_touch_y      = (float)tp->y * 0.5f;
        s_touch_active = true;
    } else {
        s_touch_active = false;
    }

    if (s_chrome_dirty) {
        memset(&s->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
        memset(&s->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
        demo_draw_chrome(s, &g_demo_shader_metaballs, sys->demo_index, sys->demo_count, k_mb_modes[s_mode]);
        s_chrome_dirty = false;
    }

    oe_shader_uniforms_t u;
    metaball_priv_t p;
    fill_uniforms(&u, &p);
    oe_shader_render_stream(&s_mb_shader, &u, s->px);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_shader_metaballs = {
    .id              = "shader-metaballs",
    .title           = "SHADER: METABALLS",
    .family          = "oe_shader + IMU",
    .hint            = "TILT / TOUCH / BOOT STYLE",
    .init            = mb_init,
    .on_enter        = mb_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = mb_on_boot,
    .step_and_render = mb_step,
    .needs_imu       = true,
};
