#include "oe_shader.h"
#include "oe_co5300.h"
#include "oe_gfx_simd.h"

#include <string.h>

typedef struct {
    const oe_shader_t          *sh;
    const oe_shader_uniforms_t *u;
    const uint16_t             *chrome_fb;
} stream_wrap_t;

static void IRAM_ATTR shader_fill_band(uint16_t *dst, int x0, int y0, int w, int h, void *vctx) {
    const stream_wrap_t *wctx = (const stream_wrap_t *)vctx;
    const int scale = (wctx->sh->scale == 4) ? 4 : 2;

    if (scale == 2) {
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
            if (wctx->chrome_fb && (py < 64 || py > 416)) {
                for (int sy = 0; sy < 2 && (r + sy) < h; sy++) {
                    int y = py + sy;
                    if (y >= 64 && y <= 416) continue;
                    uint16_t *out_r = dst + (r + sy) * w;
                    const uint16_t *ov = &wctx->chrome_fb[y * OE_DISP_W + x0];
                    for (int x = 0; x < w; x++) {
                        if (ov[x] != 0) out_r[x] = ov[x];
                    }
                }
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
            if (wctx->chrome_fb && (py < 64 || py + span_h > 417)) {
                for (int sy = 0; sy < span_h; sy++) {
                    int y = py + sy;
                    if (y >= 64 && y <= 416) continue;
                    uint16_t *out_r = dst + (r + sy) * w;
                    const uint16_t *ov = &wctx->chrome_fb[y * OE_DISP_W + x0];
                    for (int x = 0; x < w; x++) {
                        if (ov[x] != 0) out_r[x] = ov[x];
                    }
                }
            }
            r += span_h;
        }
    }
}

uint32_t oe_shader_render_stream(const oe_shader_t *sh,
                                 const oe_shader_uniforms_t *u,
                                 const uint16_t *chrome_overlay_fb) {
    if (!sh || !sh->eval_row || !u) return 0;
    stream_wrap_t wctx = { sh, u, chrome_overlay_fb };
    return oe_co5300_push_circle_stream(shader_fill_band, &wctx);
}

void oe_shader_render_surface(const oe_shader_t *sh,
                              const oe_shader_uniforms_t *u,
                              oe_gfx_surface_t *dst) {
    if (!sh || !sh->eval_row || !u || !dst || !dst->px) return;
    stream_wrap_t wctx = { sh, u, NULL };
    int step = (sh->scale == 4) ? 4 : 2;
    // Code Review P1-7: never write past a shorter destination surface, and mark it dirty
    int rows = (dst->height < OE_DISP_H) ? (int)dst->height : OE_DISP_H;
    if (rows <= 0) return;
    for (int y = 0; y < rows; y += step) {
        int bh = (y + step <= rows) ? step : (rows - y);
        shader_fill_band(&dst->px[y * OE_DISP_W], 0, y, OE_DISP_W, bh, &wctx);
    }
    oe_gfx_mark_dirty(dst, 0, 0, OE_DISP_W - 1, rows - 1);
}
