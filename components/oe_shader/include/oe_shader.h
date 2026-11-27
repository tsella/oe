// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_shader.h — Stripe-Streamed Full-Screen Fragment Shader Engine
// Renders 466x466 (2x2 shaded) fragment shaders directly into oe_co5300's
// 2x32 KB Internal SRAM ping-pong DMA buffers (0 PSRAM FB traffic -> ~11-13 ms!).
// ============================================================================

#include "oe_shader_math.h"
#include "oe_gfx.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OE_SHADER_GRID_W 233 // 233 * 2 = 466 px full round AMOLED
#define OE_SHADER_GRID_H 233

// Shadertoy-inspired per-frame uniforms passed to every scanline fragment kernel
typedef struct {
    float          u_time;        // Elapsed seconds
    int16_t        u_time_i;      // Monotonic integer phase (u_time * 64)
    int16_t        u_touch_gx;    // Touch X in shader grid coords [0..232]
    int16_t        u_touch_gy;    // Touch Y in shader grid coords [0..232]
    bool           u_touch_down;
    float          u_imu_x;       // QMI8658 smoothed tilt X [-1..+1]
    float          u_imu_y;       // QMI8658 smoothed tilt Y [-1..+1]
    float          u_imu_shake;   // Instantaneous shake magnitude
    int32_t        u_mode;        // User-selected shader variant / palette index
    bool           u_bayer;       // Enable 4x4 Bayer halftone quantization
    const uint32_t *u_pal32;      // Active 256-entry RGB565-BE pair palette
    const void     *u_user;       // Optional shader-private per-frame precomputed data
} oe_shader_uniforms_t;

// Scanline Fragment Kernel:
// Fills `count` 32-bit pixel pairs (each pair = 2 identical horizontally adjacent RGB565-BE pixels)
// starting at shader grid coordinate `(gx0, gy)`.
// Calling once per scanline (233x/frame instead of 42,600x/frame) eliminates indirect-call overhead.
typedef void (*oe_shader_row_fn_t)(uint32_t *dst_pairs,
                                   int gx0, int count, int gy,
                                   const oe_shader_uniforms_t *u);

typedef struct {
    const char         *name;
    uint8_t             scale;    // Pixel block size: 2 (233x233), 3 (156x156) or 4 (117x117) grid; 0 -> 2
    oe_shader_row_fn_t  eval_row;
} oe_shader_t;

// Stream shader directly to the 466x466 CO5300 panel via ping-pong Internal SRAM DMA.
// Optional `chrome_overlay_fb` (466x466 RGB565-BE, 0x0000 = transparent) composites
// top (y < 64) and bottom (y > 416) navigation chrome seamlessly on the fly!
uint32_t oe_shader_render_stream(const oe_shader_t *sh,
                                 const oe_shader_uniforms_t *u,
                                 const uint16_t *chrome_overlay_fb);

// Code Review P2-2: same, with the chrome bands as parameters instead of the showcase layout.
// Rows [0, chrome_top_rows) and [chrome_bottom_y, 466) composite `chrome_overlay_fb`.
#define OE_SHADER_CHROME_TOP_DEFAULT 64
#define OE_SHADER_CHROME_BOT_DEFAULT 417
uint32_t oe_shader_render_stream_ex(const oe_shader_t *sh,
                                    const oe_shader_uniforms_t *u,
                                    const uint16_t *chrome_overlay_fb,
                                    int chrome_top_rows, int chrome_bottom_y);

// Render a 1-frame full-screen snapshot into `dst` (used for zero-copy carousel swipes).
void oe_shader_render_surface(const oe_shader_t *sh,
                              const oe_shader_uniforms_t *u,
                              oe_gfx_surface_t *dst);

#ifdef __cplusplus
}
#endif
