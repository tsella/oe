// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 15: Full-Screen 466x466 Voronoi / Worley Cellular Caustics Shader (oe_shader + IMU)
// 6 animated Voronoi sites computing (d2 - d1) glowing membrane ridges & cellular fields
// using pure integer octagonal distance (zero sqrtf, zero division -> ~12.2 ms @ 60 FPS!).

#include "demo_registry.h"
#include "oe_shader.h"
#include "esp_attr.h"

#include <math.h>
#include <string.h>

// Shader grid block size: 2 (233x233 cells), 3 (156x156) or 4 (117x117). Constants below were
// tuned on the 4x4 grid: positions scale by KF = 4/SH_SCALE, and distances map back to the
// original 0..255 LUT range via `* SH_SCALE / 4` (integer mul + shift, no per-pixel divide).
static constexpr int   SH_SCALE = 4; // 3x3 measured 18.6 ms avg (6-site search) -> stays 4x4
static constexpr float KF       = 4.0f / (float)SH_SCALE;

static constexpr int VN_COUNT = 6;

typedef struct {
    int sx[VN_COUNT];
    int sy[VN_COUNT];
} voronoi_priv_t;

static EXT_RAM_BSS_ATTR uint32_t s_pal[4][256];
static bool     s_inited       = false;
static bool     s_first_frame  = false;
static bool     s_chrome_dirty = true;
static int      s_mode         = 0;
static float    s_time         = 0.0f;
static float    s_drift_x      = 0.0f;
static float    s_drift_y      = 0.0f;
static float    s_touch_x      = 116.0f;
static float    s_touch_y      = 116.0f;
static bool     s_touch_active = false;

static const char * const k_vn_modes[4] = {
    "OCEAN CAUSTICS",
    "BIO FORCEFIELD",
    "STAINED GLASS",
    "BAYER CELLS",
};

static void IRAM_ATTR voronoi_eval_row(uint32_t *__restrict dst, int gx0, int count, int gy, const oe_shader_uniforms_t *u) {
    const voronoi_priv_t *p = (const voronoi_priv_t *)u->u_user;
    const uint32_t *pal     = u->u_pal32;
    const int mode          = u->u_mode;

    int sx[VN_COUNT];
    int dy[VN_COUNT];
    for (int k = 0; k < VN_COUNT; k++) {
        sx[k] = p->sx[k];
        int d = gy - p->sy[k];
        dy[k] = d < 0 ? -d : d;
    }

    for (int i = 0; i < count; i++) {
        int gx = gx0 + i;
        int d1 = 9999;
        int d2 = 9999;
        int best_k = 0;

        for (int k = 0; k < VN_COUNT; k++) {
            int ax = gx - sx[k];
            if (ax < 0) ax = -ax;
            int ay = dy[k];
            int dist = (ax > ay) ? (ax + ((ay * 3) >> 3)) : (ay + ((ax * 3) >> 3));
            if (dist < d1) {
                d2 = d1;
                d1 = dist;
                best_k = k;
            } else if (dist < d2) {
                d2 = dist;
            }
        }

        int edge = ((d2 - d1) * SH_SCALE) >> 1; // Scale to match 0..255 dynamic range
        int idx;
        if (mode == 0) {
            idx = 255 - (edge * 7);
            if (idx < 0) idx = 0;
        } else if (mode == 1) {
            int ridge = 255 - (edge * 9);
            int core  = 180 - ((d1 * SH_SCALE) << 1);
            idx = (ridge > core) ? ridge : core;
            if (idx < 0) idx = 0;
        } else if (mode == 2) {
            if (edge < 4) {
                dst[i] = 0u;
                continue;
            }
            idx = ((best_k * 42) + (d1 * SH_SCALE)) & 255;
        } else {
            int val = 255 - (edge * 7);
            if (val < 0) val = 0;
            dst[i] = (val > oe_sh_bayer4(gx, gy)) ? pal[(uint8_t)val] : 0u;
            continue;
        }

        if (idx > 255) idx = 255;
        dst[i] = pal[(uint8_t)idx];
    }
}

static const oe_shader_t s_vn_shader = {
    .name     = "voronoi-caustics",
    .scale    = SH_SCALE,
    .eval_row = voronoi_eval_row,
};

static void vn_init(void) {
    if (s_inited) return;
    s_inited = true;
    oe_shader_math_init();

    // 0: Deep Ocean -> Turquoise -> Bright Caustic White-Cyan
    oe_shader_build_cosine_palette(s_pal[0], 0.08f, 0.42f, 0.62f, 0.35f, 0.48f, 0.38f,
                                   0.55f, 0.55f, 0.50f, 0.55f, 0.50f, 0.45f);
    // 1: Bio-Luminescent Emerald / Violet Forcefield
    oe_shader_build_cosine_palette(s_pal[1], 0.25f, 0.50f, 0.45f, 0.35f, 0.50f, 0.50f,
                                   0.85f, 0.85f, 0.85f, 0.65f, 0.45f, 0.25f);
    // 2: Vibrant Stained Glass Spectrum
    oe_shader_build_cosine_palette(s_pal[2], 0.50f, 0.50f, 0.50f, 0.48f, 0.48f, 0.48f,
                                   1.00f, 1.00f, 1.00f, 0.00f, 0.33f, 0.67f);
    // 3: High-Contrast Amber / Cyan Bayer Caustics
    oe_shader_build_cosine_palette(s_pal[3], 0.50f, 0.50f, 0.45f, 0.50f, 0.45f, 0.50f,
                                   0.80f, 0.80f, 0.80f, 0.20f, 0.40f, 0.65f);
}

static void fill_uniforms(oe_shader_uniforms_t *u, voronoi_priv_t *p) {
    static const float freq_x[VN_COUNT] = { 0.71f, 0.93f, 1.17f, 0.62f, 1.05f, 0.84f };
    static const float freq_y[VN_COUNT] = { 0.88f, 0.67f, 0.95f, 1.12f, 0.76f, 1.24f };
    static const float ph_x[VN_COUNT]   = { 0.0f, 1.1f, 2.3f, 3.5f, 4.7f, 5.6f };
    static const float ph_y[VN_COUNT]   = { 0.8f, 2.1f, 3.2f, 4.4f, 5.3f, 1.5f };

    float ox = 58.0f + s_drift_x * 14.0f;
    float oy = 58.0f + s_drift_y * 14.0f;

    for (int k = 0; k < VN_COUNT; k++) {
        p->sx[k] = (int)(KF * (ox + sinf(s_time * freq_x[k] + ph_x[k]) * 39.0f));
        p->sy[k] = (int)(KF * (oy + cosf(s_time * freq_y[k] + ph_y[k]) * 39.0f));
    }
    if (s_touch_active) {
        p->sx[0] = (int)(KF * (s_touch_x * 0.5f));
        p->sy[0] = (int)(KF * (s_touch_y * 0.5f));
    }

    memset(u, 0, sizeof(*u));
    u->u_time   = s_time;
    u->u_time_i = (int16_t)(s_time * 64.0f);
    u->u_mode   = s_mode;
    u->u_pal32  = s_pal[s_mode];
    u->u_user   = p;
}

static void vn_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    vn_init();
    oe_shader_uniforms_t u;
    voronoi_priv_t p;
    fill_uniforms(&u, &p);
    oe_shader_render_surface(&s_vn_shader, &u, s);
    demo_draw_chrome(s, &g_demo_shader_voronoi, sys->demo_index, sys->demo_count, k_vn_modes[s_mode]);
    oe_gfx_mark_full(s);
    s_first_frame  = true;
    s_chrome_dirty = true;
}

static void vn_on_boot(void) {
    s_mode = (s_mode + 1) % 4;
    s_chrome_dirty = true;
}

static bool vn_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                    bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    s_time += sys->dt_s;
    if (sys->imu.present) {
        s_drift_x += (sys->imu.tilt_x - s_drift_x) * 0.16f;
        s_drift_y += (sys->imu.tilt_y - s_drift_y) * 0.16f;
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
        demo_draw_chrome(s, &g_demo_shader_voronoi, sys->demo_index, sys->demo_count, k_vn_modes[s_mode]);
        s_chrome_dirty = false;
    }

    oe_shader_uniforms_t u;
    voronoi_priv_t p;
    fill_uniforms(&u, &p);
    oe_shader_render_stream(&s_vn_shader, &u, s->px);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_shader_voronoi = {
    .id              = "shader-voronoi",
    .title           = "SHADER: VORONOI",
    .family          = "oe_shader + IMU",
    .hint            = "TILT / TOUCH / BOOT STYLE",
    .init            = vn_init,
    .on_enter        = vn_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = vn_on_boot,
    .step_and_render = vn_step,
    .needs_imu       = true,
};
