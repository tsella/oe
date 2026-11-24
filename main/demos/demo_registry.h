#pragma once

#include "demo_api.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const ws_demo_t g_demo_bayer_globe;
extern const ws_demo_t g_demo_matrix_rain;
extern const ws_demo_t g_demo_voyager;
extern const ws_demo_t g_demo_verlet_web;
extern const ws_demo_t g_demo_sandspiel;
extern const ws_demo_t g_demo_spring_grid;
extern const ws_demo_t g_demo_lcars_hud;
extern const ws_demo_t g_demo_bytebeat;
extern const ws_demo_t g_demo_ui_kit;
extern const ws_demo_t g_demo_plasma;
extern const ws_demo_t g_demo_smoke;
extern const ws_demo_t g_demo_3d_imu;

#define WS_DEMO_COUNT 12
extern const ws_demo_t * const g_demos[WS_DEMO_COUNT];

#ifdef __cplusplus
}
#endif
