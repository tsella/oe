// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "demo_registry.h"
#include "oe_gfx_geom.h"
#include <math.h>
#include <stdio.h>

int16_t g_demo_cx0[OE_DISP_H];
int16_t g_demo_cx1[OE_DISP_H];
alignas(16) uint8_t g_demo_sram_arena[OE_DEMO_SRAM_ARENA_BYTES];

const oe_demo_t * const g_demos[OE_DEMO_COUNT] = {
    &g_demo_bayer_globe,
    &g_demo_matrix_rain,
    &g_demo_voyager,
    &g_demo_verlet_web,
    &g_demo_sandspiel,
    &g_demo_spring_grid,
    &g_demo_lcars_hud,
    &g_demo_bytebeat,
    &g_demo_ui_kit,
    &g_demo_plasma,
    &g_demo_fluid,
    &g_demo_3d_imu,
    &g_demo_shader_tunnel,
    &g_demo_shader_metaballs,
    &g_demo_shader_voronoi,
    &g_demo_spaceballs,
    &g_demo_dot_cube,
    &g_demo_rgb_cube,
    &g_demo_glsl_clock,
    &g_demo_xml_fitness,
    &g_demo_hw_diag,
};

void demo_helpers_init(void) {
#if OE_DISP_SHAPE_ROUND
    const float R  = (float)dg::R_INSCRIBED;
    const float R2 = R * R;
    for (int y = 0; y < dg::H; y++) {
        float dy = (float)y - dg::CYF;
        float rem = R2 - dy * dy;
        if (rem <= 0.0f) {
            g_demo_cx0[y] = (int16_t)dg::CX;
            g_demo_cx1[y] = (int16_t)(dg::CX - 1);
        } else {
            float hw = sqrtf(rem);
            int x0 = (int)floorf(dg::CXF - hw);
            int x1 = (int)ceilf(dg::CXF + hw);
            if (x0 < 0) x0 = 0;
            if (x1 >= dg::W) x1 = dg::W - 1;
            g_demo_cx0[y] = (int16_t)x0;
            g_demo_cx1[y] = (int16_t)x1;
        }
    }
#else
    for (int y = 0; y < dg::H; y++) {
        g_demo_cx0[y] = 0;
        g_demo_cx1[y] = (int16_t)(dg::W - 1);
    }
#endif
}

static void chrome_text(oe_gfx_surface_t *s, const oe_bm_font_t *f, int cx, int y, const char *str,
                        oe_rgb_t col, const oe_gfx_rect_t *clip) {
    int w = oe_gfx_text_width(f, str);
    oe_gfx_draw_text_clipped(s, f, cx - (w >> 1), y, str, col, 255, clip);
}

static void chrome_disc(oe_gfx_surface_t *s, int cx, int cy, int r, uint16_t c_be, const oe_gfx_rect_t *clip) {
    for (int dy = -r; dy <= r; dy++) {
        int y = cy + dy;
        if (clip && (y < clip->y0 || y > clip->y1)) continue;
        int dx = r;
        while (dx > 0 && dx * dx + dy * dy > r * r) dx--;
        int x0 = cx - dx, x1 = cx + dx;
        if (clip) { if (x0 < clip->x0) x0 = clip->x0; if (x1 > clip->x1) x1 = clip->x1; }
        demo_hline_be(s->px, x0, x1, y, c_be);
    }
}

void demo_draw_chrome_clipped(oe_gfx_surface_t *s, const oe_demo_t *d, int idx, int count,
                              const char *badge_override, const oe_gfx_rect_t *clip) {
    if (!s || !d) return;
    // Top title centered inside the upper safe area
    chrome_text(s, &oe_font_ui_15, dg::CX, dg::px(24), d->title, oe_rgb_hex(0xE2E8F0), clip);
    const char *sub = (badge_override && badge_override[0]) ? badge_override : d->hint;
    if (sub && sub[0]) {
        chrome_text(s, &oe_font_ui_15, dg::CX, dg::px(44), sub, oe_rgb_hex(0x64748B), clip);
    }

    // Bottom compact carousel navigation pill: <  o o * o o o o o  >
    const int cy = dg::H - dg::px(32);
    chrome_text(s, &oe_font_ui_20, dg::CX - dg::px(87), cy - 11, "<", oe_rgb_hex(0x94A3B8), clip);
    chrome_text(s, &oe_font_ui_20, dg::CX + dg::px(87), cy - 11, ">", oe_rgb_hex(0x94A3B8), clip);

    const int spacing = (count > 12) ? 8 : (count > 9) ? 10 : 14;
    int start_x = dg::CX - ((count - 1) * spacing) / 2;
    uint16_t active_be   = oe_rgb565_be(56, 189, 248);
    uint16_t inactive_be = oe_rgb565_be(51, 65, 85);
    for (int i = 0; i < count; i++) {
        int dx = start_x + i * spacing;
        chrome_disc(s, dx, cy, (i == idx) ? 4 : 2, (i == idx) ? active_be : inactive_be, clip);
    }
}

void demo_draw_chrome(oe_gfx_surface_t *s, const oe_demo_t *d, int idx, int count,
                      const char *badge_override) {
    demo_draw_chrome_clipped(s, d, idx, count, badge_override, NULL);
}

oe_gfx_surface_t *demo_shared_chrome(void) {
    static oe_gfx_surface_t s_shared = {};
    if (!s_shared.px && !oe_gfx_surface_alloc(&s_shared)) return NULL;
    return &s_shared;
}

bool demo_hit_prev_btn(int x, int y) {
    return (y >= (dg::H - dg::px(64)) && y <= (dg::H - dg::px(4)) &&
            x >= (dg::CX - dg::px(121)) && x <= (dg::CX - dg::px(45)));
}

bool demo_hit_next_btn(int x, int y) {
    return (y >= (dg::H - dg::px(64)) && y <= (dg::H - dg::px(4)) &&
            x >= (dg::CX + dg::px(45)) && x <= (dg::CX + dg::px(121)));
}
