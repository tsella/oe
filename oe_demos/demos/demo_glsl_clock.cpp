// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 19: Native 466x466 (1:1) GLSL -> C++ Skeleton Mechanical Watchface
// Layer 1: examples/shaders/clock_dial.glsl transpiled via `tools/glslc.py --target cpp --scale 1`
//          and baked ONCE at full 466x466 1:1 native resolution into PSRAM (0.00 ms/frame!).
// Layer 2: 4 live meshing mechanical skeleton gears (Brass Great Wheel, Rhodium Third Wheel,
//          Rose-Gold Escape Wheel, and 4 Hz / 28,800 vph oscillating Balance Wheel) with ruby
//          jewel pivots, pre-baked as 8-bit metallic-shaded sprites and affine-blitted in SRAM.
// Layer 3: Time-precise native 466x466 anti-aliased hands (seconds/minutes/hours basis)
//          rasterized via tight per-hand scanline spans directly into oe_co5300's 32 KB
//          Internal SRAM ping-pong DMA bands (~12 ms @ locked 60 FPS, 0 slow frames!).

#include "demo_registry.h"
#include "oe_co5300.h"
#include "oe_shader.h"
#include "glsl_clock_gen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include "esp_attr.h"
#include "esp_heap_caps.h"

static uint16_t *s_dial_fb      = NULL;  // 466x466 PSRAM GLSL-baked dial (allocated lazily)
static bool      s_dial_done    = false;
static bool      s_quartz_tick  = false; // BOOT toggles smooth mechanical sweep <-> 1 Hz quartz tick
static bool      s_chrome_dirty = true;
static bool      s_first_frame  = false;
static int32_t   s_boot_base_s  = 10 * 3600 + 9 * 60 + 30; // fallback wall-clock anchor if SNTP unsynced

static constexpr uint16_t COL_HM_LE   = ((0xEC & 0xF8) << 8) | ((0xF4 & 0xFC) << 3) | (0xFF >> 3);
static constexpr uint16_t COL_SEC_LE  = ((0x38 & 0xF8) << 8) | ((0xE8 & 0xFC) << 3) | (0xFF >> 3);
static constexpr uint16_t COL_HUB_LE  = ((0xE0 & 0xF8) << 8) | ((0xFA & 0xFC) << 3) | (0xFF >> 3);
static constexpr uint16_t COL_TICK_LE = ((0x64 & 0xF8) << 8) | ((0x84 & 0xFC) << 3) | (0xA8 >> 3);

// -----------------------------------------------------------------------------
// Mechanical Skeleton Gear Train (4 gears, 8-bit indexed metallic sprites)
// -----------------------------------------------------------------------------
#define CLOCK_GEAR_COUNT 4

typedef struct {
    int      cx, cy;      // screen center
    int      teeth;       // tooth count (0 for balance wheel with timing screws)
    int      spokes;      // spoke count
    float    rp;          // pitch radius
    float    ro;          // outer radius
    float    rr;          // root radius
    float    ri;          // inner rim radius
    float    rh;          // hub radius
    int      sz;          // sprite width/height (odd, centered at half)
    int      half;        // sz / 2
    uint8_t *spr;         // sz * sz 8-bit palette indices (0 = transparent)
    uint32_t pal_swar[32];// pre-weighted SWAR RGB565 (fg * 13) for 40% semi-visible smoked blend
    uint8_t  hw_lut[64];  // precomputed half-width sqrtf(ro2 - ady*ady) per |dy|
} clock_gear_asset_t;

typedef struct {
    const uint8_t  *spr;
    const uint32_t *pal_swar;
    const uint8_t  *hw_lut;
    int32_t         cx, cy;
    int32_t         ro, ro2;
    int32_t         sz, half;
    int32_t         cos_q12, sin_q12;
} clock_gear_draw_t;

static clock_gear_asset_t s_gears[CLOCK_GEAR_COUNT] = {};
static bool               s_gears_done = false;
static float              s_phi21 = 0.0f;
static float              s_phi10 = 0.0f;

static inline uint32_t rgb565_swar_weighted(int r, int g, int b, uint32_t weight32) {
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    uint16_t le = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    uint32_t fs = (le | ((uint32_t)le << 16)) & 0x07E0F81Fu;
    return fs * weight32;
}

// 13/32 (~40%) foreground weight over 19/32 (~60%) sapphire dial -> darker, semi-visible skeleton look
static constexpr uint32_t GEAR_FG_W = 13u;
static constexpr uint32_t GEAR_BG_W = 32u - GEAR_FG_W;

static void gear_build_palette(uint32_t pal[32],
                               int r0, int g0, int b0,
                               int r1, int g1, int b1) {
    pal[0] = 0;
    // 1..24: dark smoked metallic brushed ramp
    for (int i = 1; i <= 24; i++) {
        float t = (float)(i - 1) / 23.0f;
        int r = (int)(r0 + (r1 - r0) * t);
        int g = (int)(g0 + (g1 - g0) * t);
        int b = (int)(b0 + (b1 - b0) * t);
        pal[i] = rgb565_swar_weighted(r, g, b, GEAR_FG_W);
    }
    // 25..27: muted antique brass collet ring around pivot
    pal[25] = rgb565_swar_weighted(62, 48, 22, GEAR_FG_W);
    pal[26] = rgb565_swar_weighted(88, 68, 32, GEAR_FG_W);
    pal[27] = rgb565_swar_weighted(112, 88, 44, GEAR_FG_W);
    // 28..31: smoked synthetic ruby bearing jewel
    pal[28] = rgb565_swar_weighted(66, 10, 24, GEAR_FG_W);
    pal[29] = rgb565_swar_weighted(102, 16, 36, GEAR_FG_W);
    pal[30] = rgb565_swar_weighted(136, 28, 52, GEAR_FG_W);
    pal[31] = rgb565_swar_weighted(168, 72, 92, GEAR_FG_W);
}

static void gear_bake_sprite(clock_gear_asset_t *g, bool is_balance) {
    g->half = (int)ceilf(g->ro) + 2;
    g->sz   = g->half * 2 + 1;
    const int ro_i = (int)ceilf(g->ro);
    const int ro2_i = ro_i * ro_i;
    memset(g->hw_lut, 0, sizeof(g->hw_lut));
    for (int ady = 0; ady <= ro_i && ady < 64; ady++) {
        const int rem = ro2_i - ady * ady;
        g->hw_lut[ady] = (rem > 0) ? (uint8_t)sqrtf((float)rem) : 0;
    }
    if (!g->spr) {
        g->spr = (uint8_t *)heap_caps_malloc((size_t)g->sz * (size_t)g->sz,
                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!g->spr) return;
    memset(g->spr, 0, (size_t)g->sz * (size_t)g->sz);

    const float two_pi = 6.283185307f;
    const float tooth_step = (g->teeth > 0) ? (two_pi / (float)g->teeth) : 0.0f;
    const float spoke_step = two_pi / (float)g->spokes;

    for (int py = 0; py < g->sz; py++) {
        const float dy = (float)(py - g->half);
        for (int px = 0; px < g->sz; px++) {
            const float dx = (float)(px - g->half);
            const float r  = sqrtf(dx * dx + dy * dy);
            if (r > g->ro + 0.5f) continue;

            const float a = atan2f(dy, dx);
            bool solid = false;
            float bevel = 0.5f;

            // 1. Center ruby jewel + brass collet
            if (r < 4.5f) {
                float hi = 0.5f - (dx * 0.12f + dy * 0.12f);
                int idx = 28 + (int)(hi * 3.5f);
                if (idx < 28) idx = 28; else if (idx > 31) idx = 31;
                g->spr[py * g->sz + px] = (uint8_t)idx;
                continue;
            }
            if (r < 6.8f) {
                int idx = (r < 5.6f) ? 26 : 25;
                g->spr[py * g->sz + px] = (uint8_t)idx;
                continue;
            }

            // 2. Center hub boss
            if (r <= g->rh) {
                solid = true;
                bevel = 0.35f + 0.55f * (1.0f - fabsf(r - (g->rh * 0.72f)) / (g->rh * 0.45f));
            }
            // 3. Outer rim
            else if (r >= g->ri && r <= g->rr) {
                solid = true;
                float mid = 0.5f * (g->ri + g->rr);
                float hw  = 0.5f * (g->rr - g->ri);
                float rim_profile = 1.0f - fabsf(r - mid) / (hw + 0.01f);
                bevel = 0.25f + 0.70f * rim_profile;
            }
            // 4. Involute-style tapered gear teeth (or balance-wheel timing weights)
            else if (r > g->rr && r <= g->ro && g->teeth > 0) {
                float frac = fmodf(a + two_pi * 2.0f, tooth_step) / tooth_step; // [0..1)
                float dist = fabsf(frac - 0.5f); // 0 at tooth center, 0.5 at valley
                float tr   = (r - g->rr) / (g->ro - g->rr); // 0 at root, 1 at tip
                float half_w = is_balance ? 0.13f : (0.28f - 0.11f * tr);
                if (dist <= half_w) {
                    solid = true;
                    bevel = 0.35f + 0.55f * (1.0f - dist / (half_w + 0.01f)) * (0.7f + 0.3f * tr);
                }
            }
            // 5. Tapered radial spokes between hub and inner rim
            else if (r > g->rh && r < g->ri) {
                float sfrac = fmodf(a + two_pi * 2.0f, spoke_step) / spoke_step;
                float sdist = fabsf(sfrac - 0.5f) * spoke_step * r; // perpendicular px distance
                float spoke_hw = is_balance ? 2.4f : (3.4f - 0.9f * ((r - g->rh) / (g->ri - g->rh)));
                if (sdist <= spoke_hw) {
                    solid = true;
                    bevel = 0.30f + 0.60f * (1.0f - sdist / (spoke_hw + 0.01f));
                }
            }

            if (solid) {
                // Radial brushed satin sheen + top-left directional specular
                float brush = 0.14f * sinf(a * 6.0f + r * 0.22f);
                float dir   = (r > 1.0f) ? (-0.20f * (dx + dy) / r) : 0.0f;
                float lum   = bevel + brush + dir;
                if (lum < 0.0f) lum = 0.0f; else if (lum > 1.0f) lum = 1.0f;
                int idx = 1 + (int)(lum * 23.0f + 0.5f);
                if (idx < 1) idx = 1; else if (idx > 24) idx = 24;
                g->spr[py * g->sz + px] = (uint8_t)idx;
            }
        }
    }
}

static void glsl_clock_bake_gears(void) {
    if (s_gears_done) return;
    // Module m = 4.6 px -> exact pitch radii Rp = N * m / 2
    // Darker, smoked-sapphire metallic palettes so gears are subtly visible beneath the hands
    // Gear 0: Great Wheel (Smoked Antique Brass, 24T, Rp=55.2, center 184,206)
    s_gears[0] = { 184, 206, 24, 5, 55.2f, 59.4f, 50.4f, 41.5f, 15.0f, 0, 0, NULL, {}, {} };
    gear_build_palette(s_gears[0].pal_swar, 18, 13, 6, 98, 76, 36);
    gear_bake_sprite(&s_gears[0], false);

    // Gear 1: Third Wheel (Smoked Rhodium Steel, 18T, Rp=41.4, meshed with G0 at D=96.6 px, 22 deg)
    s_gears[1] = { 274, 242, 18, 5, 41.4f, 45.6f, 36.6f, 29.0f, 13.0f, 0, 0, NULL, {}, {} };
    gear_build_palette(s_gears[1].pal_swar, 14, 18, 26, 80, 94, 114);
    gear_bake_sprite(&s_gears[1], false);

    // Gear 2: Escape / Seconds Wheel (Smoked Rose Copper, 14T, Rp=32.2, meshed with G1 at D=73.6 px, 132 deg)
    s_gears[2] = { 225, 297, 14, 4, 32.2f, 36.4f, 27.4f, 21.0f, 11.0f, 0, 0, NULL, {}, {} };
    gear_build_palette(s_gears[2].pal_swar, 22, 11, 9, 106, 62, 48);
    gear_bake_sprite(&s_gears[2], false);

    // Gear 3: Balance Wheel Regulator (Smoked Blued Steel, 12 timing weights, 3 spokes, 4 Hz Swiss beat)
    s_gears[3] = { 292, 162, 12, 3, 30.0f, 34.0f, 30.0f, 24.5f, 10.5f, 0, 0, NULL, {}, {} };
    gear_build_palette(s_gears[3].pal_swar, 12, 22, 40, 58, 94, 138);
    gear_bake_sprite(&s_gears[3], true);

    s_phi21 = atan2f((float)(s_gears[1].cy - s_gears[2].cy),
                     (float)(s_gears[1].cx - s_gears[2].cx));
    s_phi10 = atan2f((float)(s_gears[0].cy - s_gears[1].cy),
                     (float)(s_gears[0].cx - s_gears[1].cx));
    s_gears_done = true;
}

static inline void gear_prep_draw(clock_gear_draw_t *d, const clock_gear_asset_t *a, float angle_rad) {
    d->spr      = a->spr;
    d->pal_swar = a->pal_swar;
    d->hw_lut   = a->hw_lut;
    d->cx       = a->cx;
    d->cy       = a->cy;
    d->ro       = (int32_t)ceilf(a->ro);
    d->ro2      = d->ro * d->ro;
    d->sz       = a->sz;
    d->half     = a->half;
    // Inverse rotation (screen -> sprite) so positive angle_rad rotates clockwise on screen
    d->cos_q12  = (int32_t)lroundf(cosf(angle_rad) * 4096.0f);
    d->sin_q12  = (int32_t)lroundf(sinf(angle_rad) * 4096.0f);
}

static inline void IRAM_ATTR clock_draw_gear_row(uint16_t *__restrict row,
                                                 int x0, int x1, int y,
                                                 const clock_gear_draw_t *g) {
    if (!g->spr) return;
    const int32_t dy = y - g->cy;
    const int32_t ady = dy < 0 ? -dy : dy;
    if (ady > g->ro || ady >= 64) return;

    const int32_t hw = g->hw_lut[ady];
    if (hw <= 0) return;
    int gx0 = g->cx - hw;
    int gx1 = g->cx + hw;
    if (gx0 < x0) gx0 = x0;
    if (gx1 > x1) gx1 = x1;
    if (gx0 > gx1) return;

    const int32_t cs = g->cos_q12;
    const int32_t sn = g->sin_q12;
    const int32_t sz = g->sz;
    const int32_t half_q12 = (g->half << 12) + 2048;
    const int32_t dx0 = gx0 - g->cx;

    // Inverse-rotate (dx, dy) into sprite coordinates (u, v) using 2 integer adds/pixel
    int32_t u = half_q12 + dx0 * cs + dy * sn;
    int32_t v = half_q12 - dx0 * sn + dy * cs;

    const uint8_t  *__restrict spr = g->spr;
    const uint32_t *__restrict pal = g->pal_swar;

    for (int x = gx0; x <= gx1; x++) {
        const int32_t iu = u >> 12;
        const int32_t iv = v >> 12;
        if ((uint32_t)iu < (uint32_t)sz && (uint32_t)iv < (uint32_t)sz) {
            const uint8_t idx = spr[iv * sz + iu];
            if (idx) {
                const uint16_t bg_be = row[x - x0];
                const uint16_t bg = (uint16_t)((bg_be >> 8) | (bg_be << 8));
                const uint32_t bs = (bg | ((uint32_t)bg << 16)) & 0x07E0F81Fu;
                const uint32_t o  = ((bs * GEAR_BG_W + pal[idx] + 0x02008010u) >> 5) & 0x07E0F81Fu;
                const uint16_t c  = (uint16_t)(o | (o >> 16));
                row[x - x0] = (uint16_t)((c >> 8) | (c << 8));
            }
        }
        u += cs;
        v -= sn;
    }
}

// -----------------------------------------------------------------------------
// Anti-Aliased Hands (Tight Per-Row Span Rasterizer, 0 Multiplies/Pixel)
// -----------------------------------------------------------------------------
typedef struct {
    int32_t  dx_q12, dy_q12; // unit direction Q12 (sin(a), -cos(a))
    int32_t  a_min, a_max;   // along-axis range in pixels
    int32_t  hw_q2, aa_q2;   // opaque & outer-AA half-width in Q2 pixels
    int32_t  aa_scale;       // alpha slope per Q2 step
    int32_t  y_min, y_max;   // tight screen Y bounds [0..465]
    int32_t  x_min, x_max;   // tight screen X bounds [0..465]
    int32_t  slope_q12;      // (dx_q12 << 12) / dy_q12 when use_slope
    int32_t  half_span;      // half X width along each scanline when use_slope
    bool     use_slope;
    uint16_t col_le;
} clock_hand_t;

typedef struct {
    const uint16_t   *dial;
    const uint16_t   *chrome;
    clock_gear_draw_t gears[CLOCK_GEAR_COUNT];
    clock_hand_t      hour;
    clock_hand_t      minute;
    clock_hand_t      second;
} clock_band_ctx_t;

static inline uint16_t IRAM_ATTR blend_be_alpha(uint16_t bg_be, uint16_t fg_le, int a) {
    if (a >= 255) return (uint16_t)((fg_le >> 8) | (fg_le << 8));
    if (a <= 0) return bg_be;
    uint16_t bg = (uint16_t)((bg_be >> 8) | (bg_be << 8));
    uint32_t bs = (bg | ((uint32_t)bg << 16)) & 0x07E0F81Fu;
    uint32_t fs = (fg_le | ((uint32_t)fg_le << 16)) & 0x07E0F81Fu;
    uint32_t t5 = (uint32_t)((a + 4) >> 3);
    uint32_t o  = ((bs * (32u - t5) + fs * t5 + 0x02008010u) >> 5) & 0x07E0F81Fu;
    uint16_t c  = (uint16_t)(o | (o >> 16));
    return (uint16_t)((c >> 8) | (c << 8));
}

static void clock_prep_hand(clock_hand_t *h, float angle_rad,
                            int32_t a_min, int32_t a_max,
                            int32_t hw_q2, int32_t aa_q2, uint16_t col_le) {
    const int32_t dx = (int32_t)lroundf(sinf(angle_rad) * 4096.0f);
    const int32_t dy = (int32_t)lroundf(-cosf(angle_rad) * 4096.0f);
    h->dx_q12   = dx;
    h->dy_q12   = dy;
    h->a_min    = a_min;
    h->a_max    = a_max;
    h->hw_q2    = hw_q2;
    h->aa_q2    = aa_q2;
    h->aa_scale = (aa_q2 > hw_q2) ? (255 / (aa_q2 - hw_q2)) : 255;
    h->col_le   = col_le;

    const int32_t x0 = 233 + ((a_min * dx) >> 12);
    const int32_t y0 = 233 + ((a_min * dy) >> 12);
    const int32_t x1 = 233 + ((a_max * dx) >> 12);
    const int32_t y1 = 233 + ((a_max * dy) >> 12);
    const int32_t pad = (aa_q2 >> 2) + 3;

    int32_t xmin = (x0 < x1 ? x0 : x1) - pad;
    int32_t xmax = (x0 > x1 ? x0 : x1) + pad;
    int32_t ymin = (y0 < y1 ? y0 : y1) - pad;
    int32_t ymax = (y0 > y1 ? y0 : y1) + pad;
    if (xmin < 0) xmin = 0;
    if (xmax >= OE_DISP_W) xmax = OE_DISP_W - 1;
    if (ymin < 0) ymin = 0;
    if (ymax >= OE_DISP_H) ymax = OE_DISP_H - 1;
    h->x_min = xmin;
    h->x_max = xmax;
    h->y_min = ymin;
    h->y_max = ymax;

    const int32_t ady = dy < 0 ? -dy : dy;
    if (ady >= 512) {
        h->use_slope = true;
        h->slope_q12 = (dx * 4096) / dy;
        h->half_span = ((aa_q2 * 1024 + ady - 1) / ady) + 2;
    } else {
        h->use_slope = false;
        h->slope_q12 = 0;
        h->half_span = 0;
    }
}

static inline void IRAM_ATTR clock_draw_hand_row(uint16_t *__restrict row,
                                                 int x0, int x1, int y,
                                                 const clock_hand_t *h) {
    if (y < h->y_min || y > h->y_max) return;
    const int32_t dy = y - 233;
    int rx0 = h->x_min;
    int rx1 = h->x_max;
    if (h->use_slope) {
        const int xc = 233 + ((dy * h->slope_q12) >> 12);
        if (xc - h->half_span > rx0) rx0 = xc - h->half_span;
        if (xc + h->half_span < rx1) rx1 = xc + h->half_span;
    }
    if (rx0 < x0) rx0 = x0;
    if (rx1 > x1) rx1 = x1;
    if (rx0 > rx1) return;

    const int32_t dx_step = h->dx_q12;
    const int32_t dy_step = h->dy_q12;
    const int32_t a_min_q12 = h->a_min << 12;
    const int32_t a_max_q12 = h->a_max << 12;
    const int32_t hw_q2 = h->hw_q2;
    const int32_t aa_q2 = h->aa_q2;
    const int32_t aa_scale = h->aa_scale;
    const uint16_t col_le = h->col_le;

    int32_t dx0 = rx0 - 233;
    int32_t a_acc = dx0 * dx_step + dy * dy_step;
    int32_t p_acc = dx0 * dy_step - dy * dx_step;

    for (int x = rx0; x <= rx1; x++) {
        if (a_acc >= a_min_q12 && a_acc <= a_max_q12) {
            int32_t p = p_acc >> 10;
            if (p < 0) p = -p;
            if (p < aa_q2) {
                int a = (p <= hw_q2) ? 255 : ((aa_q2 - p) * aa_scale);
                row[x - x0] = blend_be_alpha(row[x - x0], col_le, a);
            }
        }
        a_acc += dx_step;
        p_acc += dy_step;
    }
}

static void IRAM_ATTR clock_fill_band(uint16_t *__restrict dst, int x0, int y0, int w, int h, void *user) {
    const clock_band_ctx_t *c = (const clock_band_ctx_t *)user;
    const uint16_t *dial = c->dial;
    const uint16_t *chrome = c->chrome;
    const int x1 = x0 + w - 1;

    for (int r = 0; r < h; r++) {
        const int y = y0 + r;
        uint16_t *__restrict row = dst + (size_t)r * (size_t)w;

        // 1. Copy full-resolution 466x466 GLSL-baked dial row into Internal SRAM DMA band
        if (dial) {
            memcpy(row, dial + (size_t)y * OE_DISP_W + x0, (size_t)w * sizeof(uint16_t));
        } else {
            memset(row, 0, (size_t)w * sizeof(uint16_t));
        }

        // 2. Blit 4 live meshing mechanical skeleton gears behind the hands
        clock_draw_gear_row(row, x0, x1, y, &c->gears[0]);
        clock_draw_gear_row(row, x0, x1, y, &c->gears[1]);
        clock_draw_gear_row(row, x0, x1, y, &c->gears[2]);
        clock_draw_gear_row(row, x0, x1, y, &c->gears[3]);

        // 3. Rasterize Hour, Minute, and Second hands along their tight per-row X spans
        clock_draw_hand_row(row, x0, x1, y, &c->hour);
        clock_draw_hand_row(row, x0, x1, y, &c->minute);
        clock_draw_hand_row(row, x0, x1, y, &c->second);

        // 4. Center jewel pin (radius 10 px with AA rim — only touches 23x23 px box)
        if (y >= 222 && y <= 244) {
            const int32_t dy = y - 233;
            const int32_t dy2 = dy * dy;
            int hx0 = x0 > 222 ? x0 : 222;
            int hx1 = x1 < 244 ? x1 : 244;
            for (int x = hx0; x <= hx1; x++) {
                const int32_t dx = x - 233;
                const int32_t r2 = dx * dx + dy2;
                if (r2 < 121) {
                    int a = (r2 <= 81) ? 255 : ((121 - r2) * 6);
                    row[x - x0] = blend_be_alpha(row[x - x0], COL_HUB_LE, a > 255 ? 255 : a);
                }
            }
        }

        // 5. Composite black-keyed top/bottom gallery chrome
        if (chrome && (y < 64 || y >= 417)) {
            const uint16_t *cr = chrome + (size_t)y * OE_DISP_W + x0;
            for (int x = 0; x < w; x++) {
                if (cr[x]) row[x] = cr[x];
            }
        }
    }
}

static void glsl_clock_bake_dial(void) {
    if (s_dial_done) return;
    if (!s_dial_fb) {
        s_dial_fb = (uint16_t *)heap_caps_malloc((size_t)OE_DISP_W * OE_DISP_H * sizeof(uint16_t),
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_dial_fb) return;

    // 1. Evaluate GLSL -> C++ transpiled dial shader at native 466x466 (1:1)
    oe_shader_uniforms_t u = {};
    for (int y = 0; y < OE_DISP_H; y++) {
        glsl_dial_eval_row(s_dial_fb + (size_t)y * OE_DISP_W, 0, OE_DISP_W, y, &u);
    }

    // 2. Bake 48 crisp anti-aliased minute ticks (skipping the 12 hour indices already drawn by GLSL)
    for (int i = 0; i < 60; i++) {
        if ((i % 5) == 0) continue;
        clock_hand_t tick;
        clock_prep_hand(&tick, (float)i * (6.2831853f / 60.0f), 198, 210, 3, 7, COL_TICK_LE);
        for (int y = tick.y_min; y <= tick.y_max; y++) {
            clock_draw_hand_row(s_dial_fb + (size_t)y * OE_DISP_W, 0, OE_DISP_W - 1, y, &tick);
        }
    }
    s_dial_done = true;
}

static int32_t parse_compile_time_s(void) {
    const char *t = __TIME__; // "HH:MM:SS"
    if (t && strlen(t) >= 8 && t[2] == ':' && t[5] == ':') {
        int hh = (t[0] - '0') * 10 + (t[1] - '0');
        int mm = (t[3] - '0') * 10 + (t[4] - '0');
        int ss = (t[6] - '0') * 10 + (t[7] - '0');
        if (hh >= 0 && hh < 24 && mm >= 0 && mm < 60 && ss >= 0 && ss < 60) {
            return (int32_t)(hh * 3600 + mm * 60 + ss);
        }
    }
    return 10 * 3600 + 9 * 60 + 30;
}

static void glsl_clock_fill_ctx(clock_band_ctx_t *c, const demo_sys_ctx_t *sys, const uint16_t *chrome) {
    double sec_f = 0.0, min_f = 0.0, hr_f = 0.0;
    double cont_s = (double)sys->now_us * 1e-6;

    struct timeval tv = {};
    struct tm tm_loc = {};
    gettimeofday(&tv, NULL);
    localtime_r(&tv.tv_sec, &tm_loc);

    if (tm_loc.tm_year + 1900 >= 2024) {
        double frac = s_quartz_tick ? 0.0 : ((double)tv.tv_usec * 1e-6);
        sec_f = (double)tm_loc.tm_sec + frac;
        min_f = (double)tm_loc.tm_min + sec_f / 60.0;
        hr_f  = (double)(tm_loc.tm_hour % 12) + min_f / 60.0;
    } else {
        double total_s = (double)s_boot_base_s + cont_s;
        if (s_quartz_tick) total_s = floor(total_s);
        total_s = fmod(total_s, 43200.0);
        if (total_s < 0.0) total_s += 43200.0;
        sec_f = fmod(total_s, 60.0);
        min_f = fmod(total_s / 60.0, 60.0);
        hr_f  = total_s / 3600.0;
    }

    // Exact time-precise hand angles: 12 o'clock = 0 rad, clockwise
    //   Seconds hand: 1 full turn / 60 seconds
    //   Minutes hand: 1 full turn / 60 minutes (3,600 seconds)
    //   Hours hand:   1 full turn / 12 hours   (43,200 seconds)
    const float sec_a = (float)(sec_f * (6.283185307179586 / 60.0));
    const float min_a = (float)(min_f * (6.283185307179586 / 60.0));
    const float hr_a  = (float)(hr_f  * (6.283185307179586 / 12.0));

    // Exact meshing gear train kinematics (tooth-locked counter-rotation!)
    // Drive Escape/Seconds wheel (G2, 14T) at 1 rev / 30 s (2x seconds rate, time-locked)
    const float drive_s = (float)(s_quartz_tick ? floor(cont_s) : cont_s);
    const float th2 = drive_s * (6.2831853f / 30.0f);
    // G1 (18T) meshes with G2 (14T) along precomputed s_phi21 = atan2(242-297, 274-225)
    const float th1 = s_phi21 + 3.14159265f + (3.14159265f / 18.0f) - (th2 - s_phi21) * (14.0f / 18.0f);
    // G0 (24T) meshes with G1 (18T) along precomputed s_phi10 = atan2(206-242, 184-274)
    const float th0 = s_phi10 + 3.14159265f + (3.14159265f / 24.0f) - (th1 - s_phi10) * (18.0f / 24.0f);
    // G3 (Balance wheel): 4 Hz (28,800 vph) sinusoidal Swiss mechanical oscillation (±42 deg)
    const float th3 = 0.73f * sinf((float)cont_s * (6.2831853f * 4.0f));

    c->dial   = s_dial_fb;
    c->chrome = chrome;
    gear_prep_draw(&c->gears[0], &s_gears[0], th0);
    gear_prep_draw(&c->gears[1], &s_gears[1], th1);
    gear_prep_draw(&c->gears[2], &s_gears[2], th2);
    gear_prep_draw(&c->gears[3], &s_gears[3], th3);

    clock_prep_hand(&c->hour,   hr_a,  -12, 108, 18, 26, COL_HM_LE);
    clock_prep_hand(&c->minute, min_a, -16, 154, 12, 20, COL_HM_LE);
    clock_prep_hand(&c->second, sec_a, -28, 176,  5, 11, COL_SEC_LE);
}

static void glsl_clock_init(void) {
    oe_shader_math_init();
    s_boot_base_s = parse_compile_time_s();
}

static void glsl_clock_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    s_chrome_dirty = true;
    glsl_clock_bake_dial();
    glsl_clock_bake_gears();
    clock_band_ctx_t ctx;
    glsl_clock_fill_ctx(&ctx, sys, NULL);
    for (int y = 0; y < OE_DISP_H; y += 32) {
        int h = (y + 32 > OE_DISP_H) ? (OE_DISP_H - y) : 32;
        clock_fill_band(s->px + (size_t)y * OE_DISP_W, 0, y, OE_DISP_W, h, &ctx);
    }
    demo_draw_chrome(s, &g_demo_glsl_clock, sys->demo_index, sys->demo_count,
                     s_quartz_tick ? "quartz" : "sweep");
    oe_gfx_mark_full(s);
    s_first_frame = true;
}

static void glsl_clock_on_boot(void) {
    s_quartz_tick = !s_quartz_tick;
    s_chrome_dirty = true;
}

static bool glsl_clock_step_render(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                                   bool touch_for_demo, const demo_sys_ctx_t *sys) {
    (void)tp; (void)touch_for_demo;
    if (s_first_frame) { s_first_frame = false; return false; }
    glsl_clock_bake_dial();
    glsl_clock_bake_gears();
    oe_gfx_surface_t *cs = demo_shared_chrome();
    if (s_chrome_dirty && cs && cs->px) {
        memset(&cs->px[0], 0, 64 * OE_DISP_W * sizeof(uint16_t));
        memset(&cs->px[417 * OE_DISP_W], 0, (OE_DISP_H - 417) * OE_DISP_W * sizeof(uint16_t));
        demo_draw_chrome(cs, &g_demo_glsl_clock, sys->demo_index, sys->demo_count,
                         s_quartz_tick ? "quartz" : "sweep");
        s_chrome_dirty = false;
    }
    clock_band_ctx_t ctx;
    glsl_clock_fill_ctx(&ctx, sys, (cs && cs->px) ? cs->px : NULL);
    oe_co5300_push_circle_stream(clock_fill_band, &ctx);
    oe_gfx_clear_dirty(s);
    return true;
}

extern const oe_demo_t g_demo_glsl_clock = {
    .id              = "glsl-clock",
    .title           = "GLSL CLOCK",
    .family          = "glslc 1:1",
    .hint            = "sweep",
    .init            = glsl_clock_init,
    .on_enter        = glsl_clock_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = glsl_clock_on_boot,
    .step_and_render = glsl_clock_step_render,
    .needs_imu       = false,
};
