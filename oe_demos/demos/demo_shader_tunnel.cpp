// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 13: Full-Screen 466x466 3D Polar Warp Tunnel & Vortex Shader (oe_shader + QMI8658 IMU)
// Zero-PSRAM stripe-streamed fragment shader (~11.5 ms/frame @ 60 FPS).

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

static EXT_RAM_BSS_ATTR uint32_t s_pal[4][256];
static bool     s_inited       = false;
static bool     s_first_frame  = false;
static bool     s_chrome_dirty = true;
static int      s_mode         = 0;
static float    s_time         = 0.0f;
static float    s_cx           = 58.0f * KF;
static float    s_cy           = 58.0f * KF;

static const char * const k_tunnel_modes[4] = {
    "HYPER TUNNEL",
    "CYBER GRID",
    "NEON VORTEX",
    "BAYER WARP",
};

typedef struct {
    int cx, cy;
    int speed;
    int twist;
} tunnel_priv_t;

static void IRAM_ATTR tunnel_eval_row(uint32_t *__restrict dst, int gx0, int count, int gy, const oe_shader_uniforms_t *u) {
    const tunnel_priv_t *p = (const tunnel_priv_t *)u->u_user;
    const uint32_t *pal    = u->u_pal32;
    const int dy           = gy - p->cy;
    const int mode         = u->u_mode;
    const int t            = u->u_time_i;

    for (int i = 0; i < count; i++) {
        int gx = gx0 + i;
        int dx = gx - p->cx;
        int r  = (oe_sh_dist(dx, dy) * SH_SCALE) >> 1; // Scale to 0..255 LUT space (sub-cell precision at K=2)
        if (r > 255) r = 255;

        uint8_t ang = oe_sh_atan2(dy, dx);
        int depth   = (int)g_oe_sh_inv_r[r];

        // Shade falls cleanly to deep black in the distant center vanishing point
        int shade;
        if (r < 8) {
            dst[i] = 0u;
            continue;
        }

        if (mode == 0) {
            // Smooth glowing rings + twisted perspective stripes
            int u_coord = (ang * 2 + (depth >> 2) + p->twist) & 255;
            int v_coord = (depth + t * 2) & 255;
            int w = oe_sh_sin(u_coord * 2) + oe_sh_sin(v_coord * 3) + oe_sh_cos(u_coord - v_coord);
            shade = ((w * 2) >> 3) + 128;
        } else if (mode == 1) {
            // Crisp Tron / Cyber Checkerboard 3D tunnel
            int u_coord = (ang * 3 + (t >> 1)) & 255;
            int v_coord = (depth + t * 3) & 255;
            int grid = ((u_coord & 31) < 4 || (v_coord & 31) < 4) ? 235 : (((u_coord ^ v_coord) & 32) ? 135 : 42);
            shade = grid;
        } else if (mode == 2) {
            // Logarithmic Neon Spiral Galaxy Vortex
            int lr = (int)g_oe_sh_log_r[r];
            int arm = oe_sh_sin((ang * 5 + lr * 3 - t * 2) & 255);
            int pulse = oe_sh_sin((lr * 4 - t * 3) & 255);
            shade = ((arm + pulse) >> 1) + 128;
        } else {
            // Retro Ordered-Bayer Warp Tunnel
            int u_coord = (ang * 2 + p->twist) & 255;
            int v_coord = (depth + t * 2) & 255;
            int val = ((oe_sh_sin(u_coord * 2) + oe_sh_sin(v_coord * 2)) >> 1) + 128;
            // Attenuate smoothly near vanishing point
            if (r < 48) val = (val * r) / 48;
            uint8_t b = oe_sh_bayer4(gx, gy);
            dst[i] = (val > b) ? pal[(uint8_t)val] : 0u;
            continue;
        }

        // Fog darkening in the deep center of tunnel
        if (r < 42) shade = (shade * r) / 42;
        if (shade < 0) shade = 0;
        if (shade > 255) shade = 255;
        dst[i] = pal[(uint8_t)shade];
    }
}

static const oe_shader_t s_tunnel_shader = {
    .name     = "warp-tunnel",
    .scale    = SH_SCALE,
    .eval_row = tunnel_eval_row,
};

static void tunnel_init(void) {
    if (s_inited) return;
    s_inited = true;
    oe_shader_math_init();

    // 0: Electric Cyan -> Indigo -> Magenta (IQ cosine palette)
    oe_shader_build_cosine_palette(s_pal[0], 0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.50f,
                                   1.00f, 1.00f, 1.00f, 0.00f, 0.10f, 0.25f);
    // 1: Cyber Tron Cyan/Blue
    oe_shader_build_cosine_palette(s_pal[1], 0.08f, 0.48f, 0.62f, 0.12f, 0.48f, 0.38f,
                                   0.75f, 0.75f, 0.75f, 0.55f, 0.50f, 0.45f);
    // 2: Sunset Violet -> Gold Galaxy
    oe_shader_build_cosine_palette(s_pal[2], 0.50f, 0.45f, 0.55f, 0.50f, 0.45f, 0.45f,
                                   1.00f, 1.00f, 0.80f, 0.80f, 0.90f, 0.30f);
    // 3: Phosphor Emerald / Cyan Bayer
    oe_shader_build_cosine_palette(s_pal[3], 0.10f, 0.55f, 0.50f, 0.10f, 0.45f, 0.50f,
                                   0.50f, 0.50f, 0.50f, 0.50f, 0.50f, 0.40f);
}

static void fill_uniforms(oe_shader_uniforms_t *u, tunnel_priv_t *priv) {
    priv->cx    = (int)s_cx;
    priv->cy    = (int)s_cy;
    priv->speed = 2;
    priv->twist = (int)(sinf(s_time * 0.7f) * 64.0f);

    memset(u, 0, sizeof(*u));
    u->u_time   = s_time;
    u->u_time_i = (int16_t)(s_time * 52.0f);
    u->u_mode   = s_mode;
    u->u_pal32  = s_pal[s_mode];
    u->u_user   = priv;
}

static void tunnel_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    tunnel_init();
    oe_shader_uniforms_t u;
    tunnel_priv_t priv;
    fill_uniforms(&u, &priv);
    oe_shader_render_surface(&s_tunnel_shader, &u, s);
    demo_draw_chrome(s, &g_demo_shader_tunnel, sys->demo_index, sys->demo_count, k_tunnel_modes[s_mode]);
    oe_gfx_mark_full(s);
    s_first_frame  = true;
    s_chrome_dirty = true;
}

static void tunnel_on_boot(void) {
    s_mode = (s_mode + 1) % 4;
    s_chrome_dirty = true;
}

static bool tunnel_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                        bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    s_time += sys->dt_s;

    float tx = KF * (58.0f + (sys->imu.present ? (sys->imu.tilt_x * 34.0f) : (sinf(s_time * 0.8f) * 18.0f)));
    float ty = KF * (58.0f + (sys->imu.present ? (sys->imu.tilt_y * 34.0f) : (cosf(s_time * 0.6f) * 18.0f)));
    if (touch_for_demo && tp && tp->pressed) {
        tx = (float)tp->x * (0.25f * KF);
        ty = (float)tp->y * (0.25f * KF);
    }
    s_cx += (tx - s_cx) * 0.20f;
    s_cy += (ty - s_cy) * 0.20f;

    if (s_chrome_dirty) {
        memset(&s->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
        memset(&s->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
        demo_draw_chrome(s, &g_demo_shader_tunnel, sys->demo_index, sys->demo_count, k_tunnel_modes[s_mode]);
        s_chrome_dirty = false;
    }

    oe_shader_uniforms_t u;
    tunnel_priv_t priv;
    fill_uniforms(&u, &priv);
    oe_shader_render_stream(&s_tunnel_shader, &u, s->px);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_shader_tunnel = {
    .id              = "shader-tunnel",
    .title           = "SHADER: TUNNEL",
    .family          = "oe_shader + IMU",
    .hint            = "TILT / TOUCH / BOOT MODE",
    .init            = tunnel_init,
    .on_enter        = tunnel_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = tunnel_on_boot,
    .step_and_render = tunnel_step,
    .needs_imu       = true,
};
