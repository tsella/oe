// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 10: Full-Screen 466x466 Round AMOLED Plasma Shader (Zero-PSRAM Stripe-Streamed DMA!)
// Uses oe_co5300_push_circle_stream() to synthesize crisp 2x2 plasma directly into the
// 2x32 KB Internal SRAM ping-pong DMA buffers while the previous band transmits over
// 80 MHz QSPI! Zero PSRAM framebuffer writes, 100% CPU+DMA overlap => ~10.6 ms/frame!

#include "demo_registry.h"
#include "oe_co5300.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

static constexpr int PL_GRID = 233; // 233 * 2 = 466 px full round screen!

static int8_t   s_sin[256];
static EXT_RAM_BSS_ATTR uint16_t s_pal[3][256];
static bool     s_inited      = false;
static bool     s_first_frame = false;

static int   s_pal_idx = 0;
static float s_time    = 0.0f;
static float s_foc_x   = 116.0f;
static float s_foc_y   = 116.0f;
static float s_rip_x   = 116.0f;
static float s_rip_y   = 116.0f;
static float s_rip_amp = 0.0f;

// Pre-rendered compact top/bottom chrome overlay (pure black = transparent)
static const uint16_t *s_chrome_fb = NULL;
static bool            s_chrome_dirty = true;

static const char * const k_pal_names[3] = {
    "NEON PLASMA",
    "SOLAR THERMAL",
    "BAYER PHOSPHOR",
};

typedef struct {
    int            t1, t2, t3;
    int            fx, fy;
    int            rx, ry;
    bool           has_rip;
    int            rip_scale;
    const uint16_t *pal;
    bool           bayer_quant;
    const int8_t   *wx_lut;
    const uint16_t *chrome_fb; // Overlay for y < 66 or y > 414
} plasma_ctx_t;

static void plasma_init(void) {
    if (s_inited) return;
    s_inited = true;

    for (int i = 0; i < 256; i++) {
        float a = (float)i * (6.2831853f / 256.0f);
        s_sin[i] = (int8_t)roundf(sinf(a) * 127.0f);

        // Palette 0: Neon Cyan -> Violet -> Magenta -> Gold
        float r0 = 0.5f + 0.5f * sinf(a + 0.0f);
        float g0 = 0.5f + 0.5f * sinf(a + 2.094f);
        float b0 = 0.5f + 0.5f * sinf(a + 4.188f);
        s_pal[0][i] = oe_rgb565_be((uint8_t)(r0 * 255.0f),
                                   (uint8_t)(g0 * 235.0f),
                                   (uint8_t)(b0 * 255.0f));

        // Palette 1: Solar Thermal (Black -> Deep Red -> Amber -> White-Yellow)
        float t = 0.5f + 0.5f * sinf(a);
        uint8_t r1 = (uint8_t)fminf(255.0f, t * 420.0f);
        uint8_t g1 = (uint8_t)fminf(255.0f, fmaxf(0.0f, (t - 0.30f) * 380.0f));
        uint8_t b1 = (uint8_t)fminf(255.0f, fmaxf(0.0f, (t - 0.72f) * 820.0f));
        s_pal[1][i] = oe_rgb565_be(r1, g1, b1);

        // Palette 2: Electric Teal / Bayer Phosphor
        float m = 0.5f + 0.5f * sinf(a);
        s_pal[2][i] = oe_rgb565_be((uint8_t)(m * 45.0f),
                                   (uint8_t)(m * 255.0f),
                                   (uint8_t)(m * 215.0f));
    }
}

// Synthesize one circular QSPI DMA band directly in Internal SRAM (0 PSRAM writes!)
static void plasma_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const plasma_ctx_t *p = (const plasma_ctx_t *)vctx;
    static const uint8_t b2[2][2] = { { 0, 128 }, { 192, 64 } };
    const int gx0 = x0 >> 1;
    const int pairs = w >> 1;

    // Band height is always even; synthesize 1 row at a time into Internal SRAM and duplicate to y+1
    for (int r = 0; r < h; r += 2) {
        int py = y0 + r;
        int gy = py >> 1;
        uint32_t *row0 = (uint32_t *)(dst + r * w);
        uint32_t *row1 = (r + 1 < h) ? (uint32_t *)(dst + (r + 1) * w) : NULL;

        int dyf  = gy - p->fy;
        int adyf = dyf < 0 ? -dyf : dyf;
        int wy   = s_sin[(gy * 2 + p->t2) & 255];
        int diag_base = (gy << 1) - p->t2;

        if (!p->has_rip && !p->bayer_quant) {
            for (int i = 0; i < pairs; i++) {
                int gx = gx0 + i;
                int adxf = gx - p->fx;
                if (adxf < 0) adxf = -adxf;
                int dist = (adxf > adyf) ? (adxf + ((adyf * 3) >> 3)) : (adyf + ((adxf * 3) >> 3));
                int v = p->wx_lut[gx] + wy
                      + s_sin[((gx << 1) + diag_base) & 255]
                      + s_sin[((dist * 3) - p->t3) & 255];
                uint16_t c = p->pal[(uint8_t)((v >> 2) + 128)];
                uint32_t pair = ((uint32_t)c << 16) | c;
                row0[i] = pair;
                if (row1) row1[i] = pair;
            }
        } else {
            int dyr  = gy - p->ry;
            int adyr = dyr < 0 ? -dyr : dyr;
            for (int i = 0; i < pairs; i++) {
                int gx = gx0 + i;
                int adxf = gx - p->fx;
                if (adxf < 0) adxf = -adxf;
                int dist = (adxf > adyf) ? (adxf + ((adyf * 3) >> 3)) : (adyf + ((adxf * 3) >> 3));
                int v = p->wx_lut[gx] + wy
                      + s_sin[((gx << 1) + diag_base) & 255]
                      + s_sin[((dist * 3) - p->t3) & 255];
                if (p->has_rip) {
                    int adxr = gx - p->rx;
                    if (adxr < 0) adxr = -adxr;
                    int rdist = (adxr > adyr) ? (adxr + ((adyr * 3) >> 3)) : (adyr + ((adxr * 3) >> 3));
                    v += (s_sin[(rdist * 5 - (p->t3 << 1)) & 255] * p->rip_scale) >> 6;
                }
                uint8_t idx = (uint8_t)((v >> 2) + 128);
                uint16_t c = (!p->bayer_quant || idx > b2[gy & 1][gx & 1]) ? p->pal[idx] : 0u;
                uint32_t pair = ((uint32_t)c << 16) | c;
                row0[i] = pair;
                if (row1) row1[i] = pair;
            }
        }

        // Composite crisp top/bottom navigation chrome in the tiny bezel bands (y < 64 or y > 416)
        if (p->chrome_fb && (py < 64 || py > 416)) {
            for (int sy = 0; sy < 2 && (r + sy) < h; sy++) {
                int y = py + sy;
                if (y >= 64 && y <= 416) continue;
                uint16_t *out_r = dst + (r + sy) * w;
                const uint16_t *ov = &p->chrome_fb[y * OE_DISP_W + x0];
                for (int x = 0; x < w; x++) {
                    if (ov[x] != 0) out_r[x] = ov[x];
                }
            }
        }
    }
}

static void build_plasma_ctx(plasma_ctx_t *p, int8_t *wx_lut) {
    p->t1          = (int)(s_time * 68.0f);
    p->t2          = (int)(s_time * 49.0f);
    p->t3          = (int)(s_time * 88.0f);
    p->fx          = (int)s_foc_x;
    p->fy          = (int)s_foc_y;
    p->rx          = (int)s_rip_x;
    p->ry          = (int)s_rip_y;
    p->has_rip     = (s_rip_amp > 0.04f);
    p->rip_scale   = (int)(s_rip_amp * 48.0f);
    p->pal         = s_pal[s_pal_idx];
    p->bayer_quant = (s_pal_idx == 2);
    for (int gx = 0; gx < PL_GRID; gx++) {
        wx_lut[gx] = s_sin[(gx * 2 + p->t1) & 255];
    }
    p->wx_lut      = wx_lut;
    p->chrome_fb   = s_chrome_fb;
}

static void plasma_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    plasma_init();
    // Pre-render full-screen plasma + chrome snapshot into `s` for zero-copy carousel swipes!
    int8_t wx_lut[PL_GRID];
    plasma_ctx_t p = {};
    build_plasma_ctx(&p, wx_lut);
    p.chrome_fb = NULL;
    for (int y = 0; y < OE_DISP_H; y += 2) {
        plasma_fill_band(&s->px[y * OE_DISP_W], 0, y, OE_DISP_W, 2, &p);
    }
    // Keep clean top/bottom bezel strips of `s` pure black behind chrome for fast streaming overlay?
    // Even better: draw chrome right onto `s` for swipe-in, and we draw chrome mask on a black strip below!
    demo_draw_chrome(s, &g_demo_plasma, sys->demo_index, sys->demo_count, k_pal_names[s_pal_idx]);
    oe_gfx_mark_full(s);
    s_first_frame  = true;
    s_chrome_dirty = true;
}

static void plasma_on_boot(void) {
    s_pal_idx = (s_pal_idx + 1) % 3;
    s_chrome_dirty = true;
}

static bool plasma_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                        bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) {
        // First call is start_transition() offscreen prep: s already holds full-screen plasma snapshot!
        s_first_frame = false;
        return false;
    }

    s_time += sys->dt_s;

    // Steer focal center smoothly across full 466x466 circle via QMI8658 IMU tilt
    float target_fx = 116.0f + (sys->imu.present ? (sys->imu.tilt_x * 78.0f) : (sinf(s_time * 0.9f) * 48.0f));
    float target_fy = 116.0f + (sys->imu.present ? (sys->imu.tilt_y * 78.0f) : (cosf(s_time * 0.7f) * 48.0f));
    s_foc_x += (target_fx - s_foc_x) * 0.18f;
    s_foc_y += (target_fy - s_foc_y) * 0.18f;

    if (sys->imu.present && sys->imu.shake > 0.85f) {
        s_rip_x   = 116.0f;
        s_rip_y   = 116.0f;
        s_rip_amp = 1.0f;
    }

    if (touch_for_demo && tp && tp->pressed) {
        s_rip_x   = (float)tp->x * 0.5f;
        s_rip_y   = (float)tp->y * 0.5f;
        s_rip_amp = 1.0f;
    } else {
        s_rip_amp *= 0.94f;
    }

    // Prepare pure-black-keyed chrome strip in top (0..63) & bottom (417..465) of `s` only when palette changes
    if (s_chrome_dirty) {
        memset(&s->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
        memset(&s->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
        demo_draw_chrome(s, &g_demo_plasma, sys->demo_index, sys->demo_count, k_pal_names[s_pal_idx]);
        s_chrome_fb    = s->px;
        s_chrome_dirty = false;
    }

    int8_t wx_lut[PL_GRID];
    plasma_ctx_t p = {};
    build_plasma_ctx(&p, wx_lut);

    // Zero-PSRAM stripe-streamed full-screen 466x466 QSPI DMA! (~10.5 ms total!)
    oe_co5300_push_circle_stream(plasma_fill_band, &p);
    oe_gfx_clear_dirty(s); // Already streamed directly to CO5300!
    return true;
}

const oe_demo_t g_demo_plasma = {
    .id              = "plasma-imu",
    .title           = "PLASMA SHADER",
    .family          = "Demoscene + IMU",
    .hint            = "TILT / TOUCH / BOOT PALETTE",
    .init            = plasma_init,
    .on_enter        = plasma_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = plasma_on_boot,
    .step_and_render = plasma_step,
    .needs_imu       = true,
};
