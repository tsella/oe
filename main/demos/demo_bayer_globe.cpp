// Demo 1: Dithered Bayer Aurora + Cobe 3D Fibonacci Globe & Flight Arcs
// Optimized for < 11 ms total frame time on ESP32-S3:
// - Static chrome drawn ONCE on on_enter()
// - 320x320 active viewport (x=72..391, y=74..393) -> 5.6 ms QSPI dirty-rect push
// - 4x4 coarse Bayer ordered-dither halo + 700 Fibonacci dots + 5 glowing flight arcs

#include "demo_registry.h"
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

typedef struct { float x, y, z; bool is_land; } globe_pt_t;
typedef struct { float x, y, z; } vec3_t;

static globe_pt_t s_pts[NUM_GLOBE_PTS];
static vec3_t     s_arcs[NUM_ARCS][ARC_STEPS];
static bool       s_built = false;

static float s_yaw       = 0.0f;
static float s_pitch     = 0.28f;
static float s_vyaw      = 0.48f;
static float s_vpitch    = 0.0f;
static float s_phase     = 0.0f;
static int   s_palette   = 0;
static bool  s_chrome_dirty = true;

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
                  oe_rgb565_be(36, 16, 72),   oe_rgb565_be(112, 46, 178),
                  oe_rgb565_be(48, 38, 86),   oe_rgb565_be(249, 115, 22),
                  oe_rgb565_be(254, 215, 170), oe_rgb565_be(251, 146, 60),
                  oe_rgb565_be(255, 255, 255) };
    s_pals[1] = { "CYBER",
                  oe_rgb565_be(8, 42, 62),    oe_rgb565_be(14, 116, 144),
                  oe_rgb565_be(22, 78, 99),   oe_rgb565_be(56, 189, 248),
                  oe_rgb565_be(224, 242, 254), oe_rgb565_be(52, 211, 153),
                  oe_rgb565_be(255, 255, 255) };
    s_pals[2] = { "SOLAR",
                  oe_rgb565_be(58, 16, 20),   oe_rgb565_be(153, 27, 27),
                  oe_rgb565_be(75, 32, 32),   oe_rgb565_be(250, 204, 21),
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

static void globe_draw_static(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    demo_clear_circle_black(s);
    char badge[32];
    snprintf(badge, sizeof(badge), "BAYER + COBE  [%s]", s_pals[s_palette].name);
    demo_draw_chrome(s, &g_demo_bayer_globe, sys->demo_index, sys->demo_count, badge);
    oe_gfx_mark_full(s);
    s_chrome_dirty = false;
}

static void globe_on_enter(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys) {
    globe_init();
    globe_draw_static(s, sys);
}

static void globe_on_boot(void) {
    s_palette = (s_palette + 1) % 3;
    s_chrome_dirty = true;
}

static bool globe_step(oe_gfx_surface_t *s, const oe_touch_sample_t *tp,
                       bool touch_for_demo, const demo_sys_ctx_t *sys) {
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
        s_chrome_dirty = false;
    }

    const globe_pal_t &pal = s_pals[s_palette];
    uint16_t *fb = s->px;

    // 1. Clear ONLY the 320x320 viewport (~1.5 ms PSRAM sequential memset)
    for (int y = VP_Y0; y < VP_Y0 + VP_H; y++) {
        memset(&fb[y * OE_DISP_W + VP_X0], 0, VP_W * sizeof(uint16_t));
    }

    // 2. 4x4 ordered Bayer dithered aurora ring inside the 80x80 coarse grid (~0.4 ms)
    int8_t wave_x[80], wave_y[80];
    for (int i = 0; i < 80; i++) {
        wave_x[i] = (int8_t)(sinf(i * 0.13f + s_phase) * 6.0f + cosf(i * 0.06f - s_phase * 0.7f) * 4.0f);
        wave_y[i] = (int8_t)(cosf(i * 0.11f - s_phase * 0.8f) * 5.0f);
    }
    for (int gy = 0; gy < 80; gy++) {
        int dy_c = gy - 40;
        int dy2 = dy_c * dy_c;
        if (dy2 >= 1520) continue;
        int py = VP_Y0 + (gy << 2);
        const uint8_t *brow = k_bayer4[gy & 3];
        int wy = wave_y[gy];
        uint16_t *r0 = &fb[(py + 0) * OE_DISP_W + VP_X0];
        uint16_t *r1 = &fb[(py + 1) * OE_DISP_W + VP_X0];
        uint16_t *r2 = &fb[(py + 2) * OE_DISP_W + VP_X0];
        uint16_t *r3 = &fb[(py + 3) * OE_DISP_W + VP_X0];

        for (int gx = 0; gx < 80; gx++) {
            int dx_c = gx - 40;
            int d2 = dx_c * dx_c + dy2;
            if (d2 <= 620 || d2 >= 1520) continue;
            int radial = 13 - (abs(d2 - 1020) >> 6);
            int val = radial + ((wave_x[gx] + wy) >> 1);
            int thr = brow[gx & 3];
            uint16_t c = (val > thr + 5) ? pal.aurora_hi : ((val > thr) ? pal.aurora_lo : 0);
            if (!c) continue;
            uint32_t pair = ((uint32_t)c << 16) | c;
            int px = gx << 2;
            ((uint32_t *)(r0 + px))[0] = pair; ((uint32_t *)(r0 + px))[1] = pair;
            ((uint32_t *)(r1 + px))[0] = pair; ((uint32_t *)(r1 + px))[1] = pair;
            ((uint32_t *)(r2 + px))[0] = pair; ((uint32_t *)(r2 + px))[1] = pair;
            ((uint32_t *)(r3 + px))[0] = pair; ((uint32_t *)(r3 + px))[1] = pair;
        }
    }

    // 3. Project 3D Fibonacci globe dots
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
            if (rz > 0.45f) {
                demo_px_be(fb, sx, sy_i, pal.land_hi);
                demo_px_be(fb, sx + 1, sy_i, pal.land_hi);
                demo_px_be(fb, sx - 1, sy_i, pal.land_mid);
                demo_px_be(fb, sx, sy_i + 1, pal.land_mid);
                demo_px_be(fb, sx, sy_i - 1, pal.land_mid);
            } else {
                demo_px_be(fb, sx, sy_i, pal.land_mid);
                demo_px_be(fb, sx + 1, sy_i, pal.land_mid);
                demo_px_be(fb, sx, sy_i + 1, pal.land_mid);
            }
        } else if (rz > 0.05f) {
            demo_px_be(fb, sx, sy_i, pal.ocean_dim);
        }
    }

    // 4. Animated glowing great-circle flight arcs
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
            if (vis && prev_vis && k <= head_idx) {
                demo_line_be(fb, prev_x, prev_y, sx, sy_i, pal.arc_col, false);
            }
            if (vis && k == head_idx) {
                demo_disc_be(fb, sx, sy_i, 3, pal.arc_head);
            }
            prev_x = sx; prev_y = sy_i; prev_vis = vis;
        }
    }

    oe_gfx_mark_dirty(s, VP_X0, VP_Y0, VP_X0 + VP_W - 1, VP_Y0 + VP_H - 1);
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
};
