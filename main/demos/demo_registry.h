#pragma once

#include "demo_api.h"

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
extern const oe_demo_t g_demo_smoke;
extern const oe_demo_t g_demo_3d_imu;
extern const oe_demo_t g_demo_shader_tunnel;
extern const oe_demo_t g_demo_shader_metaballs;
extern const oe_demo_t g_demo_shader_voronoi;
extern const oe_demo_t g_demo_spaceballs;
extern const oe_demo_t g_demo_dot_cube;
extern const oe_demo_t g_demo_rgb_cube;

#define OE_DEMO_COUNT 18
extern const oe_demo_t * const g_demos[OE_DEMO_COUNT];

#ifdef __cplusplus
}
#endif
