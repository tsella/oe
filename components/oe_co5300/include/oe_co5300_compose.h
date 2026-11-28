// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Row compositors for animated screen loads (LVGL Pro parity Phase 1 M6). Header-only and free of
// ESP-IDF dependencies so the host render suite runs the exact code the band filler runs.
//
// Two full-screen RGB565-BE surfaces, each placed at an (x, y) offset: `top` is drawn over
// `bot`, and any pixel neither covers is black. Every MOVE / OVER / OUT screen-load direction is
// one such pair of offsets; a fade is a per-pixel blend of the two surfaces.
#include <stdint.h>
#include <string.h>
#include "oe_disp.h"
#include "oe_co5300_fsm.h" // OE_DISP_W / OE_DISP_H

#ifdef __cplusplus
extern "C" {
#endif

// dst[0 .. xb - xa] = screen pixels xa..xb of row y from `src` placed at (dx, dy); black where
// the layer does not cover them.
static inline void oe_co5300_layer_seg(uint16_t *dst, const uint16_t *src, int dx, int dy, int y,
                                       int xa, int xb) {
    int sy = y - dy;
    if (!src || sy < 0 || sy >= OE_DISP_H) {
        memset(dst, 0, (size_t)(xb - xa + 1) * sizeof(uint16_t));
        return;
    }
    int ca = xa > dx ? xa : dx;                                   // Covered screen columns
    int cb = xb < dx + OE_DISP_W - 1 ? xb : dx + OE_DISP_W - 1;
    if (ca > cb) {
        memset(dst, 0, (size_t)(xb - xa + 1) * sizeof(uint16_t));
        return;
    }
    if (ca > xa) memset(dst, 0, (size_t)(ca - xa) * sizeof(uint16_t));
    memcpy(dst + (ca - xa), src + (size_t)sy * OE_DISP_W + (ca - dx), (size_t)(cb - ca + 1) * sizeof(uint16_t));
    if (cb < xb) memset(dst + (cb - xa + 1), 0, (size_t)(xb - cb) * sizeof(uint16_t));
}

// One composited row segment (screen columns x0..x1 of row y). Each source pixel is read once:
// bottom only where the top layer leaves a gap.
static inline void oe_co5300_compose_row(uint16_t *dst, int x0, int x1, int y, const oe_co5300_layers_t *l) {
    int ty = y - l->tdy;
    int ta = x0, tb = x0 - 1; // Columns the top layer covers on this row (empty by default)
    if (l->top && ty >= 0 && ty < OE_DISP_H) {
        ta = x0 > l->tdx ? x0 : l->tdx;
        tb = x1 < l->tdx + OE_DISP_W - 1 ? x1 : l->tdx + OE_DISP_W - 1;
    }
    if (ta > tb) {
        oe_co5300_layer_seg(dst, l->bot, l->bdx, l->bdy, y, x0, x1);
        return;
    }
    if (ta > x0) oe_co5300_layer_seg(dst, l->bot, l->bdx, l->bdy, y, x0, ta - 1);
    memcpy(dst + (ta - x0), l->top + (size_t)ty * OE_DISP_W + (ta - l->tdx), (size_t)(tb - ta + 1) * sizeof(uint16_t));
    if (tb < x1) oe_co5300_layer_seg(dst + (tb - x0 + 1), l->bot, l->bdx, l->bdy, y, tb + 1, x1);
}

// dst[i] = a[i] blended toward b[i] by alpha/256 (alpha 0..256), RGB565-BE in and out. Classic
// 565 split-field blend: 5-bit weight, paired 32-bit PSRAM loads + dual-lane byte swap, no divide.
static inline void oe_co5300_crossfade_row(uint16_t * __restrict dst,
                                           const uint16_t * __restrict a,
                                           const uint16_t * __restrict b,
                                           int n, uint32_t alpha) {
    uint32_t w = alpha >> 3; // 0..32
    if (w == 0)  { memcpy(dst, a, (size_t)n * sizeof(uint16_t)); return; }
    if (w >= 32) { memcpy(dst, b, (size_t)n * sizeof(uint16_t)); return; }
    uint32_t iw = 32u - w;
    int i = 0;
    if ((((uintptr_t)dst | (uintptr_t)a | (uintptr_t)b) & 3u) == 0u) {
        for (; i + 1 < n; i += 2) {
            uint32_t a2 = *(const uint32_t *)(a + i);
            uint32_t b2 = *(const uint32_t *)(b + i);
            a2 = ((a2 >> 8) & 0x00FF00FFu) | ((a2 & 0x00FF00FFu) << 8);
            b2 = ((b2 >> 8) & 0x00FF00FFu) | ((b2 & 0x00FF00FFu) << 8);

            uint32_t pa0 = ((a2 & 0xFFFFu) | (a2 << 16)) & 0x07E0F81Fu;
            uint32_t pb0 = ((b2 & 0xFFFFu) | (b2 << 16)) & 0x07E0F81Fu;
            uint32_t m0  = ((pa0 * iw + pb0 * w) >> 5) & 0x07E0F81Fu;
            uint32_t c0  = (uint16_t)(m0 | (m0 >> 16));

            uint32_t ah  = a2 >> 16;
            uint32_t bh  = b2 >> 16;
            uint32_t pa1 = (ah | (ah << 16)) & 0x07E0F81Fu;
            uint32_t pb1 = (bh | (bh << 16)) & 0x07E0F81Fu;
            uint32_t m1  = ((pa1 * iw + pb1 * w) >> 5) & 0x07E0F81Fu;
            uint32_t c1  = (uint16_t)(m1 | (m1 >> 16));

            uint32_t out2 = c0 | (c1 << 16);
            *(uint32_t *)(dst + i) = ((out2 >> 8) & 0x00FF00FFu) | ((out2 & 0x00FF00FFu) << 8);
        }
    }
    for (; i < n; i++) {
        uint32_t pa = (uint16_t)((a[i] >> 8) | (a[i] << 8)); // BE -> native 565
        uint32_t pb = (uint16_t)((b[i] >> 8) | (b[i] << 8));
        pa = (pa | (pa << 16)) & 0x07E0F81Fu;                 // G in the high half, R/B low
        pb = (pb | (pb << 16)) & 0x07E0F81Fu;
        uint32_t m = ((pa * iw + pb * w) >> 5) & 0x07E0F81Fu;
        uint16_t c = (uint16_t)(m | (m >> 16));
        dst[i] = (uint16_t)((c >> 8) | (c << 8));
    }
}

#ifdef __cplusplus
}
#endif
