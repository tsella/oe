#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdlib.h>

#include "oe_gfx.h"
#include "oe_cst9217_fsm.h"
#include "oe_i2c_bus.h"
#include "oe_qmi8658.h"
#include "oe_wifi.h"

#ifdef __cplusplus
extern "C" {
#endif

// Live system telemetry passed into every demo frame (used by LCARS HUD, Voyager, IMU demos, etc.)
typedef struct {
    int64_t          now_us;
    float            dt_s;
    float            last_frame_ms;
    float            avg_frame_ms;
    uint32_t         slow_frames;
    oe_pmic_status_t pmic;
    oe_wifi_status_t wifi;
    oe_imu_sample_t  imu;
    int              demo_index;
    int              demo_count;
    bool             bench_mode;
} demo_sys_ctx_t;

// Unified bare-metal demo interface
typedef struct {
    const char *id;         // Short slug matching webdev.teknium.io inspiration
    const char *title;      // Short HUD title (fits top circular arc)
    const char *family;     // Source family on webdev.teknium.io
    const char *hint;       // Concise interaction hint
    void (*init)(void);
    void (*on_enter)(oe_gfx_surface_t *s, const demo_sys_ctx_t *sys);
    void (*on_exit)(void);
    void (*on_boot_btn)(void);
    // Returns true if surface was modified (false = 0 SPI bytes flushed!)
    bool (*step_and_render)(oe_gfx_surface_t *s,
                            const oe_touch_sample_t *tp,
                            bool touch_for_demo,
                            const demo_sys_ctx_t *sys);
    // True if this demo consumes QMI8658 IMU data (enables on-demand IMU standby gating on other demos)
    bool needs_imu;
} oe_demo_t;

// ============================================================================
// Shared Ultra-Fast Circular AMOLED Drawing Helpers (Xtensa LX7 Optimized)
// ============================================================================
extern int16_t g_demo_cx0[OE_DISP_H];
extern int16_t g_demo_cx1[OE_DISP_H];

void demo_helpers_init(void);

// Clear ONLY the visible circular region to pure OLED black (~1.1 ms vs 1.8 ms full square)
static inline void demo_clear_circle_black(oe_gfx_surface_t *s) {
    uint16_t *fb = s->px;
    for (int y = 0; y < OE_DISP_H; y++) {
        int x0 = g_demo_cx0[y];
        int x1 = g_demo_cx1[y];
        if (x0 <= x1) {
            memset(&fb[y * OE_DISP_W + x0], 0, (size_t)(x1 - x0 + 1) * sizeof(uint16_t));
        }
    }
}

// Clear circular region to any big-endian RGB565 color using 32-bit stores
static inline void demo_clear_circle_be(oe_gfx_surface_t *s, uint16_t c_be) {
    if (c_be == 0) {
        demo_clear_circle_black(s);
        return;
    }
    uint32_t pair = ((uint32_t)c_be << 16) | (uint32_t)c_be;
    uint16_t *fb = s->px;
    for (int y = 0; y < OE_DISP_H; y++) {
        int x0 = g_demo_cx0[y];
        int x1 = g_demo_cx1[y];
        uint16_t *row = &fb[y * OE_DISP_W];
        int x = x0;
        if ((x & 1) && x <= x1) row[x++] = c_be;
        uint32_t *p32 = (uint32_t *)(row + x);
        int pairs = (x1 - x + 1) >> 1;
        for (int i = 0; i < pairs; i++) p32[i] = pair;
        x += pairs << 1;
        if (x <= x1) row[x] = c_be;
    }
}

static inline void demo_px_be(uint16_t *fb, int x, int y, uint16_t c_be) {
    if ((unsigned)x < OE_DISP_W && (unsigned)y < OE_DISP_H) {
        fb[y * OE_DISP_W + x] = c_be;
    }
}

static inline void demo_hline_be(uint16_t *fb, int x0, int x1, int y, uint16_t c_be) {
    if ((unsigned)y >= OE_DISP_H) return;
    if (x0 < 0) x0 = 0;
    if (x1 >= OE_DISP_W) x1 = OE_DISP_W - 1;
    if (x0 > x1) return;
    uint16_t *row = &fb[y * OE_DISP_W];
    int x = x0;
    if ((x & 1) && x <= x1) row[x++] = c_be;
    uint32_t pair = ((uint32_t)c_be << 16) | (uint32_t)c_be;
    uint32_t *p32 = (uint32_t *)(row + x);
    int pairs = (x1 - x + 1) >> 1;
    for (int i = 0; i < pairs; i++) p32[i] = pair;
    x += pairs << 1;
    if (x <= x1) row[x] = c_be;
}

// Fast integer Bresenham line (zero sqrtf, ideal for 150+ dynamic strands/frame)
static inline void demo_line_be(uint16_t *fb, int x0, int y0, int x1, int y1, uint16_t c_be, bool thick) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        demo_px_be(fb, x0, y0, c_be);
        if (thick) {
            demo_px_be(fb, x0 + 1, y0, c_be);
            demo_px_be(fb, x0, y0 + 1, c_be);
        }
        if (x0 == x1 && y0 == y1) break;
        int e2 = err << 1;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

// Fast integer filled disc (zero float math)
static inline void demo_disc_be(uint16_t *fb, int cx, int cy, int r, uint16_t c_be) {
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        int y = cy + dy;
        if ((unsigned)y >= OE_DISP_H) continue;
        int dy2 = dy * dy;
        int dx = r;
        while (dx > 0 && dx * dx + dy2 > r2) dx--;
        demo_hline_be(fb, cx - dx, cx + dx, y, c_be);
    }
}

// Compact translucent-style top header & bottom carousel indicator pill (drawn in < 0.25 ms)
void demo_draw_chrome(oe_gfx_surface_t *s, const oe_demo_t *d, int idx, int count,
                      const char *badge_override);

// Hit-test helpers for bottom navigation chevrons (< and >)
bool demo_hit_prev_btn(int x, int y);
bool demo_hit_next_btn(int x, int y);

#ifdef __cplusplus
}
#endif
