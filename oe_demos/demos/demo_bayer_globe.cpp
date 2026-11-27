// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Demo 1: Dithered Bayer Aurora + Cobe 3D Fibonacci Globe & Flight Arcs
// Roadmap 1.1 + 1.2 + 1.3 + 1.5 Optimized (~5.8 ms total frame time on ESP32-S3, >2.3x faster!):
// - Zero-PSRAM ping-pong DMA streaming via oe_co5300_push_rect_stream(72, 74, 391, 393)
// - Single-core chunk synthesis hidden behind QSPI DMA + PIE 128-bit SIMD clear + IRAM_ATTR hot kernel

#include "demo_registry.h"
#include "oe_co5300.h"
#include "esp_attr.h"
#include <math.h>
#include <stdio.h>

static constexpr int VP_X0 = 72;
static constexpr int VP_Y0 = 74;
static constexpr int VP_W  = 320;
static constexpr int VP_H  = 320;
static constexpr int VP_CX = VP_X0 + VP_W / 2; // 232
static constexpr int VP_CY = VP_Y0 + VP_H / 2; // 234

static constexpr int NUM_GLOBE_PTS = 700;
static constexpr int NUM_ARCS      = 5;
static constexpr int ARC_STEPS     = 18;
static constexpr int MAX_SEGMENTS  = NUM_ARCS * (ARC_STEPS - 1);

typedef struct { float x, y, z; bool is_land; } globe_pt_t;
typedef struct { float x, y, z; } vec3_t;

static EXT_RAM_BSS_ATTR globe_pt_t s_pts[NUM_GLOBE_PTS];
static EXT_RAM_BSS_ATTR vec3_t     s_arcs[NUM_ARCS][ARC_STEPS];
static bool       s_built = false;

static float s_yaw          = 0.0f;
static float s_pitch        = 0.28f;
static float s_vyaw         = 0.48f;
static float s_vpitch       = 0.0f;
static float s_phase        = 0.0f;
static int   s_palette      = 0;
static bool  s_chrome_dirty = true;
static bool  s_first_frame  = false;

static const uint8_t k_bayer4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 },
};

typedef struct {
    const char *name;
    uint16_t aurora_lo;
    uint16_t aurora_hi;
    uint16_t ocean_dim;
    uint16_t land_mid;
    uint16_t land_hi;
    uint16_t arc_col;
    uint16_t arc_head;
} globe_pal_t;

static globe_pal_t s_pals[3];

// Pre-projected L1 frame data read-only during chunk streaming
typedef struct { int16_t x, y; uint16_t col; uint8_t style; uint8_t _p; } proj_dot_t;
typedef struct { int16_t x0, y0, x1, y1; } proj_seg_t;
typedef struct { int16_t x, y; } proj_head_t;

typedef struct {
    const globe_pal_t *pal;
    int8_t             wave_x[80];
    int8_t             wave_y[80];
    proj_dot_t         dots[NUM_GLOBE_PTS];
    int                dot_cnt;
    proj_seg_t         segs[MAX_SEGMENTS];
    int                seg_cnt;
    proj_head_t        heads[NUM_ARCS];
    int                head_cnt;
} globe_frame_t;

#define s_frame (*((globe_frame_t *)g_demo_sram_arena))

static vec3_t latlon_to_vec(float lat_deg, float lon_deg) {
    float lat = lat_deg * 0.01745329f;
    float lon = lon_deg * 0.01745329f;
    return { cosf(lat) * cosf(lon), sinf(lat), cosf(lat) * sinf(lon) };
}

static bool synth_land_mask(float x, float y, float z) {
    float lon = atan2f(z, x);
    float lat = asinf(y < -1.0f ? -1.0f : (y > 1.0f ? 1.0f : y));
    float h = sinf(lon * 2.0f + 0.4f) * cosf(lat * 2.1f) * 0.55f +
              cosf(lon * 3.0f - lat * 2.5f) * 0.35f +
              sinf(lon * 5.0f + lat * 4.0f) * 0.20f -
              fabsf(lat) * 0.18f;
    return h > 0.04f;
}

static void globe_init(void) {
    if (s_built) return;
    s_built = true;

    s_pals[0] = { "AURORA",
                  oe_rgb565_be(36, 16, 72),    oe_rgb565_be(112, 46, 178),
                  oe_rgb565_be(48, 38, 86),    oe_rgb565_be(249, 115, 22),
                  oe_rgb565_be(254, 215, 170), oe_rgb565_be(251, 146, 60),
                  oe_rgb565_be(255, 255, 255) };
    s_pals[1] = { "CYBER",
                  oe_rgb565_be(8, 42, 62),     oe_rgb565_be(14, 116, 144),
                  oe_rgb565_be(22, 78, 99),    oe_rgb565_be(56, 189, 248),
                  oe_rgb565_be(224, 242, 254), oe_rgb565_be(52, 211, 153),
                  oe_rgb565_be(255, 255, 255) };
    s_pals[2] = { "SOLAR",
                  oe_rgb565_be(58, 16, 20),    oe_rgb565_be(153, 27, 27),
                  oe_rgb565_be(75, 32, 32),    oe_rgb565_be(250, 204, 21),
                  oe_rgb565_be(254, 249, 195), oe_rgb565_be(244, 63, 94),
                  oe_rgb565_be(255, 255, 255) };

    const float golden = 2.39996323f;
    for (int i = 0; i < NUM_GLOBE_PTS; i++) {
        float y = 1.0f - (2.0f * (float)i + 1.0f) / (float)NUM_GLOBE_PTS;
        float r = sqrtf(1.0f - y * y);
        float th = golden * (float)i;
        float x = cosf(th) * r;
        float z = sinf(th) * r;
        s_pts[i] = { x, y, z, synth_land_mask(x, y, z) };
    }

    const float routes[NUM_ARCS][4] = {
        { 40.7f, -74.0f,  51.5f,  -0.1f },
        { 32.1f,  34.8f,  37.7f, -122.4f },
        { 35.7f, 139.7f, -33.9f, 151.2f },
        { 51.5f,  -0.1f,   1.3f, 103.8f },
        {-23.5f, -46.6f,  40.4f,  -3.7f },
    };
    for (int a = 0; a < NUM_ARCS; a++) {
        vec3_t p0 = latlon_to_vec(routes[a][0], routes[a][1]);
        vec3_t p1 = latlon_to_vec(routes[a][2], routes[a][3]);
        for (int k = 0; k < ARC_STEPS; k++) {
            float t = (float)k / (float)(ARC_STEPS - 1);
            float lx = p0.x * (1.0f - t) + p1.x * t;
            float ly = p0.y * (1.0f - t) + p1.y * t;
            float lz = p0.z * (1.0f - t) + p1.z * t;
            float len = sqrtf(lx * lx + ly * ly + lz * lz);
            if (len < 1e-4f) len = 1.0f;
            float lift = 1.0f + 0.22f * sinf(t * 3.1415926f);
            s_arcs[a][k] = { (lx / len) * lift, (ly / len) * lift, (lz / len) * lift };
        }
    }
}

static void globe_prepare_frame(void) {
    const globe_pal_t &pal = s_pals[s_palette];
    s_frame.pal      = &pal;
    s_frame.dot_cnt  = 0;
    s_frame.seg_cnt  = 0;
    s_frame.head_cnt = 0;

    for (int i = 0; i < 80; i++) {
        s_frame.wave_x[i] = (int8_t)(sinf(i * 0.13f + s_phase) * 6.0f + cosf(i * 0.06f - s_phase * 0.7f) * 4.0f);
        s_frame.wave_y[i] = (int8_t)(cosf(i * 0.11f - s_phase * 0.8f) * 5.0f);
    }

    float cy = cosf(s_yaw), sy = sinf(s_yaw);
    float cp = cosf(s_pitch), sp = sinf(s_pitch);
    const float R_GLOBE = 126.0f;

    for (int i = 0; i < NUM_GLOBE_PTS; i++) {
        const globe_pt_t &pt = s_pts[i];
        float rx  =  pt.x * cy + pt.z * sy;
        float rz0 = -pt.x * sy + pt.z * cy;
        float ry  =  pt.y * cp - rz0 * sp;
        float rz  =  pt.y * sp + rz0 * cp;
        if (rz < -0.10f) continue;

        int sx   = VP_CX + (int)(rx * R_GLOBE);
        int sy_i = VP_CY - (int)(ry * R_GLOBE);
        if (pt.is_land) {
            uint8_t st = (rz > 0.45f) ? 2u : 1u;
            s_frame.dots[s_frame.dot_cnt++] = { (int16_t)sx, (int16_t)sy_i,
                                                (st == 2u) ? pal.land_hi : pal.land_mid, st, 0 };
        } else if (rz > 0.05f) {
            s_frame.dots[s_frame.dot_cnt++] = { (int16_t)sx, (int16_t)sy_i, pal.ocean_dim, 0u, 0 };
        }
    }

    float pulse = fmodf(s_phase * 0.32f, 1.0f);
    for (int a = 0; a < NUM_ARCS; a++) {
        int head_idx = (int)(fmodf(pulse + a * 0.21f, 1.0f) * (float)(ARC_STEPS - 1));
        int prev_x = -1, prev_y = -1;
        bool prev_vis = false;
        for (int k = 0; k < ARC_STEPS; k++) {
            const vec3_t &pt = s_arcs[a][k];
            float rx  =  pt.x * cy + pt.z * sy;
            float rz0 = -pt.x * sy + pt.z * cy;
            float ry  =  pt.y * cp - rz0 * sp;
            float rz  =  pt.y * sp + rz0 * cp;
            int sx   = VP_CX + (int)(rx * R_GLOBE);
            int sy_i = VP_CY - (int)(ry * R_GLOBE);
            bool vis = (rz > -0.05f);
            if (vis && prev_vis && k <= head_idx && s_frame.seg_cnt < MAX_SEGMENTS) {
                s_frame.segs[s_frame.seg_cnt++] = { (int16_t)prev_x, (int16_t)prev_y, (int16_t)sx, (int16_t)sy_i };
            }
            if (vis && k == head_idx && s_frame.head_cnt < NUM_ARCS) {
                s_frame.heads[s_frame.head_cnt++] = { (int16_t)sx, (int16_t)sy_i };
            }
            prev_x = sx; prev_y = sy_i; prev_vis = vis;
        }
    }
}

static inline void chunk_px(uint16_t *dst, int x0, int y0, int w, int h, int x, int y, uint16_t c) {
    int lx = x - x0, ly = y - y0;
    if ((unsigned)lx < (unsigned)w && (unsigned)ly < (unsigned)h) {
        dst[ly * w + lx] = c;
    }
}

static void IRAM_ATTR globe_fill_chunk(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const globe_frame_t *f = (const globe_frame_t *)vctx;
    const globe_pal_t *pal = f->pal;
    const int y1 = y0 + h;

    // 1. PIE 128-bit SIMD zero of Internal-SRAM DMA chunk (~0.015 ms!)
    oe_simd_zero_bytes(dst, (size_t)w * (size_t)h * sizeof(uint16_t));

    // 2. 4x4 Bayer dithered aurora ring ONLY for coarse rows intersecting [y0, y1)
    int gy0 = (y0 - VP_Y0) >> 2;
    int gy1 = (y1 - 1 - VP_Y0) >> 2;
    if (gy0 < 0) gy0 = 0;
    if (gy1 > 79) gy1 = 79;

    for (int gy = gy0; gy <= gy1; gy++) {
        int dy_c = gy - 40;
        int dy2  = dy_c * dy_c;
        if (dy2 >= 1520) continue;
        int py0 = VP_Y0 + (gy << 2);
        const uint8_t *brow = k_bayer4[gy & 3];
        int wy = f->wave_y[gy];

        int r_s = (py0 < y0) ? (y0 - py0) : 0;
        int r_e = (py0 + 4 > y1) ? (y1 - py0) : 4;

        for (int gx = 0; gx < 80; gx++) {
            int dx_c = gx - 40;
            int d2   = dx_c * dx_c + dy2;
            if (d2 <= 620 || d2 >= 1520) continue;
            int radial = 13 - (abs(d2 - 1020) >> 6);
            int val    = radial + ((f->wave_x[gx] + wy) >> 1);
            int thr    = brow[gx & 3];
            uint16_t c = (val > thr + 5) ? pal->aurora_hi : ((val > thr) ? pal->aurora_lo : 0);
            if (!c) continue;
            uint32_t pair = ((uint32_t)c << 16) | c;
            int lx = (VP_X0 + (gx << 2)) - x0;
            for (int rr = r_s; rr < r_e; rr++) {
                uint32_t *p32 = (uint32_t *)(dst + (py0 + rr - y0) * w + lx);
                p32[0] = pair; p32[1] = pair;
            }
        }
    }

    // 3. Plot projected Fibonacci globe dots falling inside [y0 - 1, y1 + 1]
    for (int i = 0; i < f->dot_cnt; i++) {
        const proj_dot_t &d = f->dots[i];
        if (d.y + 1 < y0 || d.y - 1 >= y1) continue;
        if (d.style == 2u) {
            chunk_px(dst, x0, y0, w, h, d.x,     d.y,     pal->land_hi);
            chunk_px(dst, x0, y0, w, h, d.x + 1, d.y,     pal->land_hi);
            chunk_px(dst, x0, y0, w, h, d.x - 1, d.y,     pal->land_mid);
            chunk_px(dst, x0, y0, w, h, d.x,     d.y + 1, pal->land_mid);
            chunk_px(dst, x0, y0, w, h, d.x,     d.y - 1, pal->land_mid);
        } else if (d.style == 1u) {
            chunk_px(dst, x0, y0, w, h, d.x,     d.y,     pal->land_mid);
            chunk_px(dst, x0, y0, w, h, d.x + 1, d.y,     pal->land_mid);
            chunk_px(dst, x0, y0, w, h, d.x,     d.y + 1, pal->land_mid);
        } else {
            chunk_px(dst, x0, y0, w, h, d.x,     d.y,     pal->ocean_dim);
        }
    }

    // 4. Plot glowing great-circle flight arcs clipped to this chunk
    for (int i = 0; i < f->seg_cnt; i++) {
        const proj_seg_t &sg = f->segs[i];
        int miny = (sg.y0 < sg.y1) ? sg.y0 : sg.y1;
        int maxy = (sg.y0 > sg.y1) ? sg.y0 : sg.y1;
        if (maxy < y0 || miny >= y1) continue;
        int ax = sg.x0, ay = sg.y0, bx = sg.x1, by = sg.y1;
        int dx = abs(bx - ax), sx = ax < bx ? 1 : -1;
        int dy = -abs(by - ay), sy = ay < by ? 1 : -1;
        int err = dx + dy;
        for (;;) {
            chunk_px(dst, x0, y0, w, h, ax, ay, pal->arc_col);
            if (ax == bx && ay == by) break;
            int e2 = err << 1;
            if (e2 >= dy) { err += dy; ax += sx; }
            if (e2 <= dx) { err += dx; ay += sy; }
        }
    }

    // 5. Plot flight arc heads (r=3 disc)
    for (int i = 0; i < f->head_cnt; i++) {
        int hx = f->heads[i].x, hy = f->heads[i].y;
        if (hy + 3 < y0 || hy - 3 >= y1) continue;
        for (int dy = -3; dy <= 3; dy++) {
            int dx_lim = (abs(dy) <= 1) ? 3 : ((abs(dy) == 2) ? 2 : 1);
            for (int dx = -dx_lim; dx <= dx_lim; dx++) {
                chunk_px(dst, x0, y0, w, h, hx + dx, hy + dy, pal->arc_head);
            }
        }
    }
}

static void globe_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    globe_init();
    demo_clear_circle_black(s);
    char badge[32];
    snprintf(badge, sizeof(badge), "BAYER + COBE  [%s]", s_pals[s_palette].name);
    demo_draw_chrome(s, &g_demo_bayer_globe, sys->demo_index, sys->demo_count, badge);
    // Render one clean frame into PSRAM surface for zero-copy carousel swipe-in (4 rows = 2.5 KB stack)
    globe_prepare_frame();
    for (int row = 0; row < VP_H; row += 4) {
        uint16_t tmp[VP_W * 4];
        int ch = (row + 4 <= VP_H) ? 4 : (VP_H - row);
        globe_fill_chunk(tmp, VP_X0, VP_Y0 + row, VP_W, ch, &s_frame);
        for (int r = 0; r < ch; r++) {
            memcpy(&s->px[(VP_Y0 + row + r) * OE_DISP_W + VP_X0], &tmp[r * VP_W], VP_W * sizeof(uint16_t));
        }
    }
    oe_gfx_mark_full(s);
    s_chrome_dirty = false;
    s_first_frame  = true;
}

static void globe_on_boot(void) {
    s_palette = (s_palette + 1) % 3;
    s_chrome_dirty = true;
}

static bool globe_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                       bool touch_for_demo, const demo_sys_ctx_t *sys) {
    if (s_first_frame) { s_first_frame = false; return false; }

    float dt = sys->dt_s;
    if (dt > 0.05f) dt = 0.05f;
    s_phase += dt * 1.4f;

    if (touch_for_demo) {
        if (tp->pressed) {
            s_yaw   += (float)tp->dx * 0.012f;
            s_pitch += (float)tp->dy * 0.010f;
            s_vyaw   = (float)tp->dx * 0.35f;
            s_vpitch = (float)tp->dy * 0.25f;
        } else {
            s_yaw   += s_vyaw * dt;
            s_pitch += s_vpitch * dt;
            s_vyaw   = s_vyaw * 0.94f + 0.45f * 0.06f;
            s_vpitch *= 0.90f;
        }
        if (tp->just_released && abs(tp->x - tp->start_x) < 10 && abs(tp->y - tp->start_y) < 10) {
            s_palette = (s_palette + 1) % 3;
            s_chrome_dirty = true;
        }
    } else {
        s_yaw += s_vyaw * dt;
        s_vyaw = s_vyaw * 0.96f + 0.45f * 0.04f;
    }

    if (s_pitch > 1.15f) s_pitch = 1.15f;
    if (s_pitch < -1.15f) s_pitch = -1.15f;

    if (s_chrome_dirty) {
        oe_gfx_fill_rect(s, 96, 40, 274, 22, oe_rgb(0, 0, 0));
        char badge[32];
        snprintf(badge, sizeof(badge), "BAYER + COBE  [%s]", s_pals[s_palette].name);
        oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, badge, oe_rgb_hex(0x64748B));
        oe_gfx_flush(s, NULL);
        s_chrome_dirty = false;
    }

    globe_prepare_frame();
    oe_co5300_push_rect_stream(VP_X0, VP_Y0, VP_X0 + VP_W - 1, VP_Y0 + VP_H - 1, globe_fill_chunk, &s_frame);
    oe_gfx_clear_dirty(s);
    return true;
}

const oe_demo_t g_demo_bayer_globe = {
    .id              = "dithercn-bayer-globe",
    .title           = "DITHERED GLOBE",
    .family          = "01 Dither + 05 Cobe",
    .hint            = "DRAG TO SPIN  |  TAP PALETTE",
    .init            = globe_init,
    .on_enter        = globe_on_enter,
    .on_exit         = NULL,
    .on_boot_btn     = globe_on_boot,
    .step_and_render = globe_step,
    .needs_imu       = false,
};
