// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include "demo_api.h"
#include "esp_attr.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const oe_demo_t g_demo_bayer_globe;
extern const oe_demo_t g_demo_matrix_rain;
extern const oe_demo_t g_demo_voyager;
extern const oe_demo_t g_demo_verlet_web;
extern const oe_demo_t g_demo_sandspiel;
extern const oe_demo_t g_demo_spring_grid;
extern const oe_demo_t g_demo_lcars_hud;
extern const oe_demo_t g_demo_bytebeat;
extern const oe_demo_t g_demo_ui_kit;
extern const oe_demo_t g_demo_plasma;
extern const oe_demo_t g_demo_fluid;
extern const oe_demo_t g_demo_3d_imu;
extern const oe_demo_t g_demo_shader_tunnel;
extern const oe_demo_t g_demo_shader_metaballs;
extern const oe_demo_t g_demo_shader_voronoi;
extern const oe_demo_t g_demo_spaceballs;
extern const oe_demo_t g_demo_dot_cube;
extern const oe_demo_t g_demo_rgb_cube;
extern const oe_demo_t g_demo_glsl_clock;
extern const oe_demo_t g_demo_xml_fitness;
extern const oe_demo_t g_demo_hw_diag;

#define OE_DEMO_COUNT 21

// Hands-free test hook: scroll oe-ui-kit to its Easing Lab card and play it (serial 'l')
void demo_ui_kit_play_easing_lab(void);
void demo_ui_kit_play_timeline(void);  // Phase 1 M3 timeline card (serial 't')
void demo_ui_kit_next_language(void);  // Phase 1 M4 language card (serial 'r')
void demo_ui_kit_cycle_backdrop(void); // Phase 1 M5 gradient bench + screen backdrop (serial 'k')
void demo_ui_kit_next_screen_anim(void); // Phase 1 M6 animated screen loads (serial 'w')
void demo_ui_kit_widgets_load(void);    // Phase 2 M1 spinner / LED / line card (serial 'v')
void demo_ui_kit_images_spin(void);     // Phase 2 M2 image card (serial 'x')
void demo_ui_kit_images_bench(void);    // Phase 2 M2 image painter timings (serial 'q')
void demo_ui_kit_scale_sweep(void);     // Phase 2 M3 scale card (serial 'y')
void demo_ui_kit_roller_fling(void);    // Phase 2 M4 roller card (serial 'o')
void demo_ui_kit_composites_step(void); // Phase 2 M5 list / menu / msgbox card (serial 'u')
void demo_ui_kit_tiles_step(void);      // Phase 2 M6 tabview / tileview card + TILES screen (serial 'z')
void demo_ui_kit_grid_step(void);       // Phase 2 M7 button matrix / spinbox / table card (serial ';')
void demo_ui_kit_xml_step(void);        // Phase 3 oe XML watch app (serial '['): open, settings, back, exit
void demo_dot_cube_print_stats(void);    // Serial '@': dot-cube per-mode project / stream timings
// Thread-safe (any task): feeds the UI kit's `battery` subject (Phase 1 M2 data binding).
void demo_ui_kit_set_battery_async(int percent);
// Wi-Fi scan callback for Demo 21 (HW DIAG) interactive Wi-Fi setup.
void demo_hw_diag_on_wifi_scan(const char *newline_ssids, int unique_count, void *user_ctx);
extern const oe_demo_t * const g_demos[OE_DEMO_COUNT];

#ifdef __cplusplus
}
#endif
