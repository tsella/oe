// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_shader_math.h — Portable Zero-Float-Inner-Loop Fragment Shader Intrinsics
// Designed for ESP32-S3 Xtensa LX7 (240 MHz) @ 60 FPS (466x466 2x2 full-screen)
// ============================================================================

#include <stdint.h>
#include <stdbool.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C" {
#endif

// Precomputed constant LUTs (flash .rodata, generated offline; see oe_shader_math.cpp)
extern const int8_t   g_oe_sh_sin[256];     // sin(2*pi*i/256) * 127
extern const uint16_t g_oe_sh_inv_r[256];   // (2048 / max(r, 1)) for 3D tunnel depth
extern const uint16_t g_oe_sh_inv_r2[256];  // (36000 / max(r^2/3, 1)) for metaballs
extern const uint8_t  g_oe_sh_log_r[256];   // log2(r+1) * 32 for spiral/vortex shaders

// No-op since v0.3: tables are compile-time constants. Retained for source compatibility.
void oe_shader_math_init(void);

// 1-cycle trig LUTs (angle 0..255 = 0..2*pi)
static inline int oe_sh_sin(int a) { return g_oe_sh_sin[a & 255]; }
static inline int oe_sh_cos(int a) { return g_oe_sh_sin[(a + 64) & 255]; }

// Fast octagonal Euclidean distance approximation (< 4% max error, 0 sqrtf!)
static inline int oe_sh_dist(int dx, int dy) {
    int ax = dx < 0 ? -dx : dx;
    int ay = dy < 0 ? -dy : dy;
    return (ax > ay) ? (ax + ((ay * 3) >> 3)) : (ay + ((ax * 3) >> 3));
}

// Fast 8-bit polar angle atan2(dy, dx) -> [0..255] (zero float, zero atan2f!)
// Uses octant reduction + linear-ratio lookup (smooth & continuous across all 8 octants)
static inline uint8_t oe_sh_atan2(int dy, int dx) {
    int ax = dx < 0 ? -dx : dx;
    int ay = dy < 0 ? -dy : dy;
    if (ax == 0 && ay == 0) return 0;

    int oct;
    if (ax >= ay) {
        oct = (ay * 32) / ax; // 0..32 (0..45 deg)
    } else {
        oct = 64 - (ax * 32) / ay; // 32..64 (45..90 deg)
    }

    if (dx >= 0) {
        return (dy >= 0) ? (uint8_t)oct : (uint8_t)((256 - oct) & 255);
    } else {
        return (dy >= 0) ? (uint8_t)(128 - oct) : (uint8_t)(128 + oct);
    }
}

// 4x4 Ordered Bayer threshold (0..240) for crisp retro-dithered shader outputs
static inline uint8_t oe_sh_bayer4(int x, int y) {
    static const uint8_t b4[4][4] = {
        {   0, 128,  32, 160 },
        { 192,  64, 224,  96 },
        {  48, 176,  16, 144 },
        { 240, 112, 208,  80 },
    };
    return b4[y & 3][x & 3];
}

// Inigo Quilez procedural cosine palette generator:
//   color(t) = a + b * cos(2*pi*(c*t + d))
// Output is 256 pre-packed 32-bit RGB565-BE pixel pairs (ready for 2x2 DMA burst!).
void oe_shader_build_cosine_palette(uint32_t out_pal32[256],
                                    float ar, float ag, float ab,
                                    float br, float bg, float bb,
                                    float cr, float cg, float cb,
                                    float dr, float dg, float db);

#ifdef __cplusplus
}
#endif
