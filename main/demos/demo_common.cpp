#include "demo_registry.h"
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
    &g_demo_smoke,
    &g_demo_3d_imu,
    &g_demo_shader_tunnel,
    &g_demo_shader_metaballs,
    &g_demo_shader_voronoi,
    &g_demo_spaceballs,
    &g_demo_dot_cube,
    &g_demo_rgb_cube,
};

void demo_helpers_init(void) {
    const float R  = 233.0f;
    const float R2 = R * R;
    for (int y = 0; y < OE_DISP_H; y++) {
        float dy = (float)y - 232.5f;
        float rem = R2 - dy * dy;
        if (rem <= 0.0f) {
            g_demo_cx0[y] = 233;
            g_demo_cx1[y] = 232;
        } else {
            float hw = sqrtf(rem);
            int x0 = (int)floorf(232.5f - hw);
            int x1 = (int)ceilf(232.5f + hw);
            if (x0 < 0) x0 = 0;
            if (x1 >= OE_DISP_W) x1 = OE_DISP_W - 1;
            g_demo_cx0[y] = (int16_t)x0;
            g_demo_cx1[y] = (int16_t)x1;
        }
    }
}

void demo_draw_chrome(oe_gfx_surface_t *s, const oe_demo_t *d, int idx, int count,
                      const char *badge_override) {
    if (!s || !d) return;
    // Top title centered inside the upper circular chord (y = 26..52)
    oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 24, d->title, oe_rgb_hex(0xE2E8F0));
    const char *sub = (badge_override && badge_override[0]) ? badge_override : d->hint;
    if (sub && sub[0]) {
        oe_gfx_draw_text_centered(s, &oe_font_ui_15, 233, 44, sub, oe_rgb_hex(0x64748B));
    }

    // Bottom compact carousel navigation pill: <  o o * o o o o o  >
    const int cy = 434;
    oe_gfx_draw_text_centered(s, &oe_font_ui_20, 146, cy - 11, "<", oe_rgb_hex(0x94A3B8));
    oe_gfx_draw_text_centered(s, &oe_font_ui_20, 320, cy - 11, ">", oe_rgb_hex(0x94A3B8));

    const int spacing = (count > 12) ? 8 : (count > 9) ? 10 : 14;
    int start_x = 233 - ((count - 1) * spacing) / 2;
    uint16_t active_be   = oe_rgb565_be(56, 189, 248);
    uint16_t inactive_be = oe_rgb565_be(51, 65, 85);
    for (int i = 0; i < count; i++) {
        int dx = start_x + i * spacing;
        demo_disc_be(s->px, dx, cy, (i == idx) ? 4 : 2, (i == idx) ? active_be : inactive_be);
    }
}

oe_gfx_surface_t *demo_shared_chrome(void) {
    static oe_gfx_surface_t s_shared = {};
    if (!s_shared.px && !oe_gfx_surface_alloc(&s_shared)) return NULL;
    return &s_shared;
}

bool demo_hit_prev_btn(int x, int y) {
    return (y >= 402 && y <= 462 && x >= 112 && x <= 188);
}

bool demo_hit_next_btn(int x, int y) {
    return (y >= 402 && y <= 462 && x >= 278 && x <= 354);
}
