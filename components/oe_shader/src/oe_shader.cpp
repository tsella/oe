// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_shader.h"
#include "oe_co5300.h"
#include "oe_gfx_simd.h"

#include <string.h>

typedef struct {
    const oe_shader_t          *sh;
    const oe_shader_uniforms_t *u;
    const uint16_t             *chrome_fb;
    int                         chrome_top; // Rows [0, chrome_top) composite chrome
    int                         chrome_bot; // Rows [chrome_bot, OE_DISP_H) composite chrome
} stream_wrap_t;

static inline int shader_scale(const oe_shader_t *sh) {
    return (sh->scale == 4 || sh->scale == 3) ? sh->scale : 2;
}

// Composite crisp navigation chrome (non-zero overlay pixels) onto rows outside
// [chrome_top, chrome_bot) for the `span_h` output rows starting at band row r (screen row py).
static inline bool chrome_overlaps(const stream_wrap_t *c, int py, int span_h) {
    return c->chrome_fb && (py < c->chrome_top || py + span_h > c->chrome_bot);
}

static inline void IRAM_ATTR composite_chrome_rows(uint16_t *dst, int x0, int w, int py, int r,
                                                   int span_h, const stream_wrap_t *c) {
    for (int sy = 0; sy < span_h; sy++) {
        int y = py + sy;
        if (y >= c->chrome_top && y < c->chrome_bot) continue;
        uint16_t *out_r = dst + (r + sy) * w;
        const uint16_t *ov = &c->chrome_fb[y * OE_DISP_W + x0];
        for (int x = 0; x < w; x++) {
            if (ov[x] != 0) out_r[x] = ov[x];
        }
    }
}

static void IRAM_ATTR shader_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const stream_wrap_t *wctx = (const stream_wrap_t *)vctx;
    const int scale = shader_scale(wctx->sh);

    if (scale == 3) {
        // 3x3 shading (156x156 grid): 2.25x the 4x4 evaluations, 0.56x of 2x2. Band x0/y0 are
        // arbitrary w.r.t. the 3-px cell grid, so the first cell may be partial on both axes.
        // (One `/ 3` per cell row only -> never inside the pixel loop.)
        const int gx0     = x0 / 3;
        const int cells   = (x0 + w - 1) / 3 - gx0 + 1;  // <= 157 per 466 px row
        const int x_first = 3 - (x0 - gx0 * 3);          // Width of leading partial cell (1..3)
        uint32_t cell_buf[160];
        int r = 0;
        while (r < h) {
            int py     = y0 + r;
            int gy     = py / 3;
            int span_h = 3 - (py - gy * 3);
            if (r + span_h > h) span_h = h - r;

            wctx->sh->eval_row(cell_buf, gx0, cells, gy, wctx->u);

            uint16_t *row0 = dst + r * w;
            int x = 0, c = 0;
            if (x_first < 3) {
                uint16_t v = (uint16_t)cell_buf[c++];
                for (; x < x_first && x < w; x++) row0[x] = v;
                // Align x to even pixel boundary (4-byte aligned for 32-bit packed stores)
                if ((x & 1) && x + 3 <= w) {
                    v = (uint16_t)cell_buf[c++];
                    row0[x] = v; row0[x + 1] = v; row0[x + 2] = v;
                    x += 3;
                }
            }
            // Pack pairs of cells (2 cells = 6 px) into 3 aligned 32-bit stores: [v0|v0], [v0|v1], [v1|v1]
            if ((x & 1) == 0) {
                uint32_t *dst32 = (uint32_t *)(row0 + x);
                while (x + 6 <= w) {
                    uint32_t p0 = cell_buf[c];
                    uint32_t p1 = cell_buf[c + 1];
                    dst32[0] = p0;
                    dst32[1] = (p0 & 0xFFFFu) | (p1 & 0xFFFF0000u);
                    dst32[2] = p1;
                    dst32 += 3;
                    c += 2;
                    x += 6;
                }
            }
            while (x + 3 <= w) {
                uint16_t v = (uint16_t)cell_buf[c++];
                row0[x] = v; row0[x + 1] = v; row0[x + 2] = v;
                x += 3;
            }
            if (x < w) {
                uint16_t v = (uint16_t)cell_buf[c];
                for (; x < w; x++) row0[x] = v;
            }
            size_t row_bytes = (size_t)w * sizeof(uint16_t);
            for (int sy = 1; sy < span_h; sy++) {
                memcpy(dst + (r + sy) * w, row0, row_bytes);
            }
            if (chrome_overlaps(wctx, py, span_h)) {
                composite_chrome_rows(dst, x0, w, py, r, span_h, wctx);
            }
            r += span_h;
        }
    } else if (scale == 2) {
        const int gx0   = x0 >> 1;
        const int pairs = w >> 1;
        for (int r = 0; r < h; r += 2) {
            int py = y0 + r;
            int gy = py >> 1;
            uint32_t *row0 = (uint32_t *)(dst + r * w);
            wctx->sh->eval_row(row0, gx0, pairs, gy, wctx->u);
            if (r + 1 < h) {
                memcpy(dst + (r + 1) * w, row0, (size_t)w * sizeof(uint16_t));
            }
            int span2 = (r + 1 < h) ? 2 : 1;
            if (chrome_overlaps(wctx, py, span2)) {
                composite_chrome_rows(dst, x0, w, py, r, span2, wctx);
            }
        }
    } else {
        // Ultra-fast 4x4 shading (4x fewer shader evaluations -> 100% hidden behind 10.3 ms DMA!)
        const int gx0   = x0 >> 2;
        const int cells = ((x0 + w - 1) >> 2) - gx0 + 1;
        const int x_rem = x0 & 3; // 0 or 2 (band x0 is always even!)
        uint32_t cell_buf[120];   // Max 117 cells per 466 px row (L1 stack!)

        int r = 0;
        while (r < h) {
            int py   = y0 + r;
            int gy   = py >> 2;
            int rem_y = 4 - (py & 3);
            int span_h = (r + rem_y <= h) ? rem_y : (h - r);

            wctx->sh->eval_row(cell_buf, gx0, cells, gy, wctx->u);

            // Expand 117 cells -> 466 pixels into row0 using 32-bit paired writes
            uint32_t *row0 = (uint32_t *)(dst + r * w);
            const int pairs = w >> 1;
            int p_idx = 0;
            int c_idx = 0;
            if (x_rem == 2 && p_idx < pairs) {
                row0[p_idx++] = cell_buf[c_idx++];
            }
            while (p_idx + 1 < pairs) {
                uint32_t v = cell_buf[c_idx++];
                row0[p_idx++] = v;
                row0[p_idx++] = v;
            }
            if (p_idx < pairs) {
                row0[p_idx++] = cell_buf[c_idx];
            }

            // Duplicate row0 across remaining scanlines of this 4-row block in L1 Internal SRAM
            size_t row_bytes = (size_t)w * sizeof(uint16_t);
            for (int sy = 1; sy < span_h; sy++) {
                memcpy(dst + (r + sy) * w, row0, row_bytes);
            }

            // Composite crisp navigation chrome in top/bottom bezel bands
            if (chrome_overlaps(wctx, py, span_h)) {
                composite_chrome_rows(dst, x0, w, py, r, span_h, wctx);
            }
            r += span_h;
        }
    }
}

uint32_t oe_shader_render_stream_ex(const oe_shader_t *sh,
                                    const oe_shader_uniforms_t *u,
                                    const uint16_t *chrome_overlay_fb,
                                    int chrome_top_rows, int chrome_bottom_y) {
    if (!sh || !sh->eval_row || !u) return 0;
    stream_wrap_t wctx = { sh, u, chrome_overlay_fb, chrome_top_rows, chrome_bottom_y };
    return oe_co5300_push_circle_stream(shader_fill_band, &wctx);
}

uint32_t oe_shader_render_stream(const oe_shader_t *sh,
                                 const oe_shader_uniforms_t *u,
                                 const uint16_t *chrome_overlay_fb) {
    return oe_shader_render_stream_ex(sh, u, chrome_overlay_fb,
                                      OE_SHADER_CHROME_TOP_DEFAULT, OE_SHADER_CHROME_BOT_DEFAULT);
}

void oe_shader_render_surface(const oe_shader_t *sh,
                              const oe_shader_uniforms_t *u,
                              oe_gfx_surface_t *dst) {
    if (!sh || !sh->eval_row || !u || !dst || !dst->px) return;
    stream_wrap_t wctx = { sh, u, NULL, 0, OE_DISP_H };
    int step = shader_scale(sh);
    // Code Review P1-7: never write past a shorter destination surface, and mark it dirty
    int rows = (dst->height < OE_DISP_H) ? (int)dst->height : OE_DISP_H;
    if (rows <= 0) return;
    for (int y = 0; y < rows; y += step) {
        int bh = (y + step <= rows) ? step : (rows - y);
        shader_fill_band(&dst->px[y * OE_DISP_W], 0, y, OE_DISP_W, bh, &wctx);
    }
    oe_gfx_mark_dirty(dst, 0, 0, OE_DISP_W - 1, rows - 1);
}
