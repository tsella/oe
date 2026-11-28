// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_gfx.h"
#include "oe_disp.h"
#include "oe_mem.h"

#include <string.h>
#include <math.h>
#include "esp_log.h"

static const char *TAG = "oe_gfx";

static inline int min_i(int a, int b) { return a < b ? a : b; }
static inline int max_i(int a, int b) { return a > b ? a : b; }
static inline float clamp_f(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static inline IRAM_ATTR uint16_t blend_be(uint16_t bg_be, uint8_t fr, uint8_t fg, uint8_t fb, uint8_t a) {
    if (a == 0) return bg_be;
    if (a >= 252) return oe_rgb565_be(fr, fg, fb);
    // 5-bit packed-lane SWAR blend (G | R | B spread into 32 bits via 0x07E0F81Fu): 1-2 multiplies
    constexpr uint32_t kM = 0x07E0F81Fu;
    uint32_t fg565 = ((uint32_t)(fr & 0xF8) << 8) | ((uint32_t)(fg & 0xFC) << 3) | (fb >> 3);
    uint32_t pf = (fg565 | (fg565 << 16)) & kM;
    uint32_t t5 = ((uint32_t)a + 4u) >> 3;
    if (bg_be == 0) {
        // Pure-black OLED fast path: skips bg unpack & inverse-alpha multiply
        uint32_t mix = ((pf * t5 + 0x02008010u) >> 5) & kM;
        uint16_t out = (uint16_t)(mix | (mix >> 16));
        return (uint16_t)((out >> 8) | (out << 8));
    }
    uint32_t bg = (uint32_t)((uint16_t)((bg_be >> 8) | (bg_be << 8)));
    uint32_t pb = (bg | (bg << 16)) & kM;
    uint32_t mix = ((pb * (32u - t5) + pf * t5 + 0x02008010u) >> 5) & kM;
    uint16_t out = (uint16_t)(mix | (mix >> 16));
    return (uint16_t)((out >> 8) | (out << 8));
}

static inline void blend_px_h(uint16_t *fb, int surf_h, int x, int y, oe_rgb_t c, uint8_t a) {
    if ((unsigned)x >= OE_DISP_W || (unsigned)y >= (unsigned)surf_h || a == 0) return;
    uint16_t *p = &fb[y * OE_DISP_W + x];
    *p = (a >= 252) ? oe_rgb_to_be(c) : blend_be(*p, c.r, c.g, c.b, a);
}
#define blend_px(fb, x, y, c, a) blend_px_h((fb), s->height, (x), (y), (c), (a))

static inline IRAM_ATTR void fill_span(uint16_t *row, int x0, int x1, uint16_t c_be) {
    if (x0 < 0) x0 = 0;
    if (x1 >= OE_DISP_W) x1 = OE_DISP_W - 1;
    if (x0 > x1) return;
    oe_simd_fill_u16(row + x0, c_be, (size_t)(x1 - x0 + 1));
}

// ============================================================================
// Surface & Dirty-Rectangle State Machine (SM-5)
// ============================================================================
bool oe_gfx_surface_alloc_h(oe_gfx_surface_t *s, int height) {
    if (!s || height <= 0) return false;
    memset(s, 0, sizeof(*s));
    s->height = (int16_t)height;
    oe_dirty_init(&s->dirty, OE_DISP_W, (int16_t)height);
    s->px = (uint16_t *)oe_calloc_ext((size_t)OE_DISP_W * (size_t)height, sizeof(uint16_t));
    return s->px != NULL;
}

bool oe_gfx_surface_alloc(oe_gfx_surface_t *s) {
    return oe_gfx_surface_alloc_h(s, OE_DISP_H);
}

static inline void ensure_dirty_dims(oe_gfx_surface_t *s) {
    if (s && s->height > 0 && (s->dirty.width == 0 || s->dirty.height == 0)) {
        s->dirty.width  = OE_DISP_W;
        s->dirty.height = s->height;
    }
}

void oe_gfx_surface_init_static(oe_gfx_surface_t *s, uint16_t *px_be, int height) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->px     = px_be;
    s->height = (int16_t)(height > 0 ? height : OE_DISP_H);
    oe_dirty_init(&s->dirty, OE_DISP_W, s->height);
}

void oe_gfx_surface_free(oe_gfx_surface_t *s) {
    if (!s) return;
    if (s->px) {
        oe_free_ext(s->px);
        s->px = NULL;
    }
    s->height = 0;
    oe_dirty_clear(&s->dirty);
}

void oe_gfx_mark_full(oe_gfx_surface_t *s) {
    if (!s) return;
    ensure_dirty_dims(s);
    oe_dirty_mark_full(&s->dirty);
}

void oe_gfx_clear_dirty(oe_gfx_surface_t *s) {
    if (!s) return;
    ensure_dirty_dims(s);
    oe_dirty_clear(&s->dirty);
}

bool oe_gfx_is_dirty(const oe_gfx_surface_t *s) {
    return s && oe_dirty_is_dirty(&s->dirty);
}

void oe_gfx_mark_dirty(oe_gfx_surface_t *s, int x0, int y0, int x1, int y1) {
    if (!s) return;
    ensure_dirty_dims(s);
    oe_dirty_mark(&s->dirty, x0, y0, x1, y1);
}

uint32_t oe_gfx_flush(oe_gfx_surface_t *s, int *out_rects) {
    if (out_rects) *out_rects = 0;
    if (!s || !s->px) return 0;
    ensure_dirty_dims(s);

    // INV-G4: Never pass a tall/non-screen surface directly to oe_co5300_push_*!
    if (!oe_dirty_can_flush_direct(&s->dirty, OE_DISP_H)) {
        ESP_LOGW(TAG, "oe_gfx_flush rejected surface height=%d (expected %d; use oe_gfx_flush_viewport)",
                 (int)s->height, OE_DISP_H);
        return 0;
    }

    // INV-G1: Clean surface flushes 0 SPI bytes!
    oe_dirty_state_t st = oe_dirty_get_state(&s->dirty);
    if (st == OE_DIRTY_CLEAN) {
        return 0;
    }

    // Code Review P1-6: only clear dirty state when the display actually accepted pixels
    // (push returns 0 while SLEEPING / on s_disp_mutex timeout -> retry on next flush).
    if (st == OE_DIRTY_FULL) {
        uint32_t px = oe_disp_push_frame_full(s->px);
        if (px > 0) oe_dirty_clear(&s->dirty);
        if (out_rects) *out_rects = 16;
        return px;
    }

    // If total dirty pixel area exceeds ~65% of the frame, full-frame banded push is faster.
    uint32_t est_px = 0;
    for (int i = 0; i < s->dirty.count; i++) {
        const oe_gfx_rect_t *r = &s->dirty.rects[i];
        est_px += (uint32_t)(r->x1 - r->x0 + 1) * (uint32_t)(r->y1 - r->y0 + 1);
    }
    const uint32_t full_thresh = ((uint32_t)OE_DISP_W * (uint32_t)OE_DISP_H * 65U) / 100U;
    if (est_px > full_thresh) {
        uint32_t px = oe_disp_push_frame_full(s->px);
        if (px > 0) oe_dirty_clear(&s->dirty);
        if (out_rects) *out_rects = 16;
        return px;
    }

    uint32_t total_px = 0;
    int n        = s->dirty.count;
    int pushed_n = 0;
    int rem_n    = 0;
    for (int i = 0; i < n; i++) {
        const oe_gfx_rect_t r = s->dirty.rects[i];
        uint32_t px = oe_disp_push_rect(s->px, r.x0, r.y0, r.x1, r.y1);
        if (px > 0) {
            total_px += px;
            pushed_n++;
        } else {
            s->dirty.rects[rem_n++] = r;
        }
    }
    if (rem_n == 0) {
        oe_dirty_clear(&s->dirty);
    } else {
        s->dirty.count = rem_n;
    }
    if (out_rects) *out_rects = pushed_n;
    return total_px;
}

uint32_t oe_gfx_flush_viewport(oe_gfx_surface_t *s, int scroll_y) {
    if (!s || !s->px || s->height < OE_DISP_H) return 0;
    int max_scroll = s->height - OE_DISP_H;
    if (scroll_y < 0) scroll_y = 0;
    if (scroll_y > max_scroll) scroll_y = max_scroll;
    uint32_t px = oe_disp_push_frame_full(s->px + (size_t)scroll_y * OE_DISP_W);
    if (px > 0) oe_dirty_clear(&s->dirty);
    return px;
}

// ============================================================================
// Drawing Primitives
// ============================================================================
void oe_gfx_clear(oe_gfx_surface_t *s, oe_rgb_t col) {
    if (!s || !s->px) return;
    uint16_t c_be = oe_rgb_to_be(col);
    const size_t total = (size_t)OE_DISP_W * (size_t)s->height;
    if (c_be == 0) {
        oe_simd_zero_bytes(s->px, total * sizeof(uint16_t));
    } else {
        oe_simd_fill_u16(s->px, c_be, total);
    }
    oe_gfx_mark_full(s);
}

void oe_gfx_fill_rect(oe_gfx_surface_t *s, int x, int y, int w, int h, oe_rgb_t col) {
    if (!s || !s->px || w <= 0 || h <= 0) return;
    int x0 = max_i(0, x);
    int y0 = max_i(0, y);
    int x1 = min_i(OE_DISP_W - 1, x + w - 1);
    int y1 = min_i(s->height - 1, y + h - 1);
    if (x0 > x1 || y0 > y1) return;

    uint16_t c_be = oe_rgb_to_be(col);
    for (int yy = y0; yy <= y1; yy++) {
        fill_span(&s->px[yy * OE_DISP_W], x0, x1, c_be);
    }
    oe_gfx_mark_dirty(s, x0, y0, x1, y1);
}

void oe_gfx_fill_circle_aa(oe_gfx_surface_t *s, float cx, float cy, float r, oe_rgb_t col) {
    if (!s || !s->px || r <= 0.0f) return;
    int y0   = max_i(0, (int)floorf(cy - r - 1.0f));
    int y1   = min_i(s->height - 1, (int)ceilf(cy + r + 1.0f));
    int x0_b = max_i(0, (int)floorf(cx - r - 1.0f));
    int x1_b = min_i(OE_DISP_W - 1, (int)ceilf(cx + r + 1.0f));
    if (x0_b > x1_b || y0 > y1) return;

    uint16_t c_be = oe_rgb_to_be(col);
    float r_out   = r + 0.5f;
    float r_in    = (r > 0.5f) ? (r - 0.5f) : 0.0f;
    float r_out2  = r_out * r_out;
    float r_in2   = r_in * r_in;

    for (int y = y0; y <= y1; y++) {
        float dy = (float)y - cy;
        float dy2 = dy * dy;
        if (dy2 >= r_out2) continue;

        float hw_out = sqrtf(r_out2 - dy2);
        int lx = max_i(x0_b, (int)floorf(cx - hw_out));
        int rx = min_i(x1_b, (int)ceilf(cx + hw_out));

        if (dy2 < r_in2) {
            float hw_in = sqrtf(r_in2 - dy2);
            int ix0 = (int)ceilf(cx - hw_in);
            int ix1 = (int)floorf(cx + hw_in);
            if (ix0 <= ix1) {
                fill_span(&s->px[y * OE_DISP_W], max_i(lx, ix0), min_i(rx, ix1), c_be);
            }
            int l_end = min_i(rx, ix0 - 1);
            for (int x = lx; x <= l_end; x++) {
                float dx = (float)x - cx;
                float d = sqrtf(dx * dx + dy2) - r;
                float cov = clamp_f(0.5f - d, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(s->px, x, y, col, (uint8_t)(cov * 255.0f));
            }
            int r_start = max_i(lx, ix1 + 1);
            for (int x = r_start; x <= rx; x++) {
                float dx = (float)x - cx;
                float d = sqrtf(dx * dx + dy2) - r;
                float cov = clamp_f(0.5f - d, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(s->px, x, y, col, (uint8_t)(cov * 255.0f));
            }
        } else {
            for (int x = lx; x <= rx; x++) {
                float dx = (float)x - cx;
                float d = sqrtf(dx * dx + dy2) - r;
                float cov = clamp_f(0.5f - d, 0.0f, 1.0f);
                if (cov > 0.0f) blend_px(s->px, x, y, col, (uint8_t)(cov * 255.0f));
            }
        }
    }
    oe_gfx_mark_dirty(s, x0_b, y0, x1_b, y1);
}

void IRAM_ATTR oe_gfx_draw_ring_aa(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness, oe_rgb_t col) {
    if (!s || !s->px) return;
    float half_t = thickness * 0.5f;
    float r_outer = r_mid + half_t;
    float r_inner = (r_mid > half_t) ? (r_mid - half_t) : 0.0f;

    int y0   = max_i(0, (int)floorf(cy - r_outer - 1.5f));
    int y1   = min_i(s->height - 1, (int)ceilf(cy + r_outer + 1.5f));
    int x0_b = max_i(0, (int)floorf(cx - r_outer - 1.5f));
    int x1_b = min_i(OE_DISP_W - 1, (int)ceilf(cx + r_outer + 1.5f));
    if (x0_b > x1_b || y0 > y1) return;

    uint16_t solid_be = oe_rgb_to_be(col);
    float ro_aa   = r_outer + 0.6f;
    float ri_aa   = (r_inner > 0.6f) ? (r_inner - 0.6f) : 0.0f;
    float ro_aa2  = ro_aa * ro_aa;
    float ri_aa2  = ri_aa * ri_aa;
    // Roadmap 3.5: Zero-sqrtf solid-interior band & first-order annular SDF
    float ro_sol  = (r_outer > 0.5f) ? (r_outer - 0.5f) : 0.0f;
    float ri_sol  = r_inner + 0.5f;
    float ro_sol2 = ro_sol * ro_sol;
    float ri_sol2 = ri_sol * ri_sol;
    float r_mid2  = r_mid * r_mid;
    float inv_2rm = (r_mid > 1.0f) ? (0.5f / r_mid) : 0.5f;

    auto draw_span_ring = [&](int y, int sx0, int sx1, float dy2) {
        uint16_t *row_ptr = &s->px[y * OE_DISP_W];
        for (int x = sx0; x <= sx1; x++) {
            float dx = (float)x - cx;
            float r2 = dx * dx + dy2;
            if (r2 >= ri_sol2 && r2 <= ro_sol2) {
                row_ptr[x] = solid_be;
            } else if (r2 <= ro_aa2 && r2 >= ri_aa2) {
                float d = fabsf((r2 - r_mid2) * inv_2rm) - half_t;
                if (d <= -0.5f) {
                    row_ptr[x] = solid_be;
                } else if (d < 0.5f) {
                    uint8_t a = (uint8_t)((0.5f - d) * 255.0f);
                    row_ptr[x] = blend_be(row_ptr[x], col.r, col.g, col.b, a);
                }
            }
        }
    };

    for (int y = y0; y <= y1; y++) {
        float dy = (float)y - cy;
        float dy2 = dy * dy;
        if (dy2 >= ro_aa2) continue;

        float hw_out = sqrtf(ro_aa2 - dy2);
        int lx = max_i(x0_b, (int)floorf(cx - hw_out));
        int rx = min_i(x1_b, (int)ceilf(cx + hw_out));

        if (dy2 < ri_aa2) {
            float hw_in = sqrtf(ri_aa2 - dy2);
            int ilx = min_i(rx, (int)ceilf(cx - hw_in));
            int irx = max_i(lx, (int)floorf(cx + hw_in));
            draw_span_ring(y, lx, ilx, dy2);
            draw_span_ring(y, irx, rx, dy2);
        } else {
            draw_span_ring(y, lx, rx, dy2);
        }
    }
    oe_gfx_mark_dirty(s, x0_b, y0, x1_b, y1);
}

void IRAM_ATTR oe_gfx_draw_arc_aa(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness,
                        float start_deg, float end_deg, oe_rgb_t col, bool rounded_caps) {
    oe_gfx_draw_arc_aa_clipped(s, cx, cy, r_mid, thickness, start_deg, end_deg, col, rounded_caps, NULL);
}

void IRAM_ATTR oe_gfx_draw_arc_aa_clipped(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness,
                                          float start_deg, float end_deg, oe_rgb_t col, bool rounded_caps,
                                          const oe_gfx_rect_t *clip) {
    if (!s || !s->px) return;
    float sweep = end_deg - start_deg;
    if (sweep <= 0.05f) return;
    if (sweep >= 359.95f) {
        if (!clip) {
            oe_gfx_draw_ring_aa(s, cx, cy, r_mid, thickness, col);
            return;
        }
        sweep = 359.9f; // Clipped path: rasterize as a near-full arc through the clipped span walker
    }

    const float deg2rad = 0.0174532925f;
    float s_deg = fmodf(start_deg, 360.0f);
    if (s_deg < 0.0f) s_deg += 360.0f;
    float e_deg = s_deg + sweep;

    float half_t  = thickness * 0.5f;
    float r_outer = r_mid + half_t;
    float r_inner = (r_mid > half_t) ? (r_mid - half_t) : 0.0f;
    float pad     = half_t + 1.5f;

    float s_rad = s_deg * deg2rad;
    float e_rad = e_deg * deg2rad;
    float sx = sinf(s_rad), sy = -cosf(s_rad);
    float ex = sinf(e_rad), ey = -cosf(e_rad);

    float min_x = fminf(cx + sx * r_mid, cx + ex * r_mid);
    float max_x = fmaxf(cx + sx * r_mid, cx + ex * r_mid);
    float min_y = fminf(cy + sy * r_mid, cy + ey * r_mid);
    float max_y = fmaxf(cy + sy * r_mid, cy + ey * r_mid);

    auto includes_angle = [&](float a_deg) -> bool {
        float d = a_deg - s_deg;
        while (d < 0.0f) d += 360.0f;
        return d <= sweep;
    };
    if (includes_angle(0.0f))   min_y = fminf(min_y, cy - r_mid);
    if (includes_angle(90.0f))  max_x = fmaxf(max_x, cx + r_mid);
    if (includes_angle(180.0f)) max_y = fmaxf(max_y, cy + r_mid);
    if (includes_angle(270.0f)) min_x = fminf(min_x, cx - r_mid);

    int bx0 = max_i(0, (int)floorf(min_x - pad));
    int by0 = max_i(0, (int)floorf(min_y - pad));
    int bx1 = min_i(OE_DISP_W - 1, (int)ceilf(max_x + pad));
    int by1 = min_i(s->height - 1, (int)ceilf(max_y + pad));
    if (clip) {
        bx0 = max_i(bx0, clip->x0); by0 = max_i(by0, clip->y0);
        bx1 = min_i(bx1, clip->x1); by1 = min_i(by1, clip->y1);
    }
    if (bx0 > bx1 || by0 > by1) return;

    float half_sweep_rad = (sweep * 0.5f) * deg2rad;
    float mid_rad = (s_deg + sweep * 0.5f) * deg2rad;
    float mx = sinf(mid_rad);
    float my = -cosf(mid_rad);
    float sc_x = sinf(half_sweep_rad);
    float sc_y = cosf(half_sweep_rad);
    float cap_x = sc_x * r_mid;
    float cap_y = sc_y * r_mid;

    uint16_t solid_be = oe_rgb_to_be(col);
    float ro_aa   = r_outer + 0.8f;
    float ri_aa   = (r_inner > 0.8f) ? (r_inner - 0.8f) : 0.0f;
    float ro_aa2  = ro_aa * ro_aa;
    float ri_aa2  = ri_aa * ri_aa;
    float ro_sol  = (r_outer > 0.5f) ? (r_outer - 0.5f) : 0.0f;
    float ri_sol  = r_inner + 0.5f;
    float ro_sol2 = ro_sol * ro_sol;
    float ri_sol2 = ri_sol * ri_sol;
    float r_mid2  = r_mid * r_mid;
    float inv_2rm = (r_mid > 1.0f) ? (0.5f / r_mid) : 0.5f;
    float cap_r2  = (half_t + 0.6f) * (half_t + 0.6f);

    auto draw_span_arc = [&](int y, int x_start, int x_end, float dy, float dy2) {
        if (x_start > x_end) return;
        uint16_t *row_ptr = &s->px[y * OE_DISP_W];
        for (int x = x_start; x <= x_end; x++) {
            float dx = (float)x - cx;
            float r2 = dx * dx + dy2;
            if (r2 > ro_aa2 || r2 < ri_aa2) continue;

            float lx = fabsf(dx * (-my) + dy * mx);
            float ly = dx * mx + dy * my;

            if (sc_y * lx > sc_x * ly) {
                if (!rounded_caps) continue;
                float ex_l = lx - cap_x;
                float ey_l = ly - cap_y;
                float c2 = ex_l * ex_l + ey_l * ey_l;
                if (c2 > cap_r2) continue;
                float d = sqrtf(c2) - half_t;
                if (d <= -0.5f) row_ptr[x] = solid_be;
                else if (d < 0.5f) {
                    uint8_t a = (uint8_t)((0.5f - d) * 255.0f);
                    row_ptr[x] = blend_be(row_ptr[x], col.r, col.g, col.b, a);
                }
            } else {
                // Zero-sqrtf solid interior + first-order annular SDF (Roadmap 3.5)
                if (r2 >= ri_sol2 && r2 <= ro_sol2) {
                    row_ptr[x] = solid_be;
                } else {
                    float d = fabsf((r2 - r_mid2) * inv_2rm) - half_t;
                    if (d <= -0.5f) row_ptr[x] = solid_be;
                    else if (d < 0.5f) {
                        uint8_t a = (uint8_t)((0.5f - d) * 255.0f);
                        row_ptr[x] = blend_be(row_ptr[x], col.r, col.g, col.b, a);
                    }
                }
            }
        }
    };

    // Row-wise annular chord culling: skips the entire empty interior of the circle
    for (int y = by0; y <= by1; y++) {
        float dy = (float)y - cy;
        float dy2 = dy * dy;
        if (dy2 >= ro_aa2) continue;

        float hw_out = sqrtf(ro_aa2 - dy2);
        int lx = max_i(bx0, (int)floorf(cx - hw_out));
        int rx = min_i(bx1, (int)ceilf(cx + hw_out));
        if (lx > rx) continue;

        if (dy2 < ri_aa2) {
            float hw_in = sqrtf(ri_aa2 - dy2);
            int ilx = min_i(rx, (int)ceilf(cx - hw_in));
            int irx = max_i(lx, (int)floorf(cx + hw_in));
            draw_span_arc(y, lx, ilx, dy, dy2);
            draw_span_arc(y, irx, rx, dy, dy2);
        } else {
            draw_span_arc(y, lx, rx, dy, dy2);
        }
    }
    oe_gfx_mark_dirty(s, bx0, by0, bx1, by1);
}

void oe_gfx_fill_rounded_rect_vgrad_aa(oe_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                                       oe_rgb_t top_col, oe_rgb_t bot_col,
                                       oe_rgb_t border, bool has_border) {
    if (!s || !s->px || w <= 0 || h <= 0) return;
    int r = min_i(radius, min_i(w / 2, h / 2));
    if (r < 0) r = 0;

    int x0 = max_i(0, x);
    int y0 = max_i(0, y);
    int x1 = min_i(OE_DISP_W - 1, x + w - 1);
    int y1 = min_i(s->height - 1, y + h - 1);
    if (x0 > x1 || y0 > y1) return;

    bool is_grad = (top_col.r != bot_col.r || top_col.g != bot_col.g || top_col.b != bot_col.b);
    uint16_t border_be = oe_rgb_to_be(border);
    float rf   = (float)r;
    float cx_l = (float)(x + r);
    float cx_r = (float)(x + w - 1 - r);
    float cy_t = (float)(y + r);
    float cy_b = (float)(y + h - 1 - r);

    for (int yy = y0; yy <= y1; yy++) {
        oe_rgb_t row_col = is_grad ? oe_lerp_rgb(top_col, bot_col, yy - y, max_i(1, h - 1)) : top_col;
        uint16_t row_be  = oe_rgb_to_be(row_col);
        uint16_t *row_ptr = &s->px[yy * OE_DISP_W];

        bool in_top = (yy < y + r);
        bool in_bot = (yy > y + h - 1 - r);

        if (!in_top && !in_bot) {
            if (has_border) {
                if (x >= x0 && x <= x1) row_ptr[x] = border_be;
                if (x + w - 1 >= x0 && x + w - 1 <= x1) row_ptr[x + w - 1] = border_be;
                fill_span(row_ptr, max_i(x0, x + 1), min_i(x1, x + w - 2), row_be);
            } else {
                fill_span(row_ptr, x0, x1, row_be);
            }
        } else {
            float cy_c = in_top ? cy_t : cy_b;
            float dy   = (float)yy - cy_c;

            int mid_l = max_i(x0, x + r);
            int mid_r = min_i(x1, x + w - 1 - r);
            bool on_tb_edge = has_border && (yy == y || yy == y + h - 1);
            if (mid_l <= mid_r) {
                fill_span(row_ptr, mid_l, mid_r, on_tb_edge ? border_be : row_be);
            }

            int lc_end = min_i(x1, x + r - 1);
            for (int xx = x0; xx <= lc_end; xx++) {
                float dx = (float)xx - cx_l;
                float dist = sqrtf(dx * dx + dy * dy) - rf;
                float cov = clamp_f(0.5f - dist, 0.0f, 1.0f);
                if (cov > 0.0f) {
                    oe_rgb_t c = (has_border && dist >= -1.25f) ? border : row_col;
                    blend_px(s->px, xx, yy, c, (uint8_t)(cov * 255.0f));
                }
            }
            int rc_start = max_i(x0, x + w - r);
            for (int xx = rc_start; xx <= x1; xx++) {
                float dx = (float)xx - cx_r;
                float dist = sqrtf(dx * dx + dy * dy) - rf;
                float cov = clamp_f(0.5f - dist, 0.0f, 1.0f);
                if (cov > 0.0f) {
                    oe_rgb_t c = (has_border && dist >= -1.25f) ? border : row_col;
                    blend_px(s->px, xx, yy, c, (uint8_t)(cov * 255.0f));
                }
            }
        }
    }
    oe_gfx_mark_dirty(s, x0, y0, x1, y1);
}

void oe_gfx_fill_rounded_rect_aa(oe_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                                 oe_rgb_t fill, oe_rgb_t border, bool has_border) {
    oe_gfx_fill_rounded_rect_vgrad_aa(s, x, y, w, h, radius, fill, fill, border, has_border);
}

void oe_gfx_draw_line_aa(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                         float thickness, oe_rgb_t col) {
    oe_gfx_draw_line_aa_clipped(s, x0, y0, x1, y1, thickness, col, NULL);
}

void oe_gfx_draw_line_aa_clipped(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                                 float thickness, oe_rgb_t col, const oe_gfx_rect_t *clip) {
    oe_gfx_draw_line_aa_caps(s, x0, y0, x1, y1, thickness, col, true, true, clip);
}

void oe_gfx_draw_line_aa_caps(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                              float thickness, oe_rgb_t col, bool round_start, bool round_end,
                              const oe_gfx_rect_t *clip) {
    if (!s || !s->px) return;
    float half_t = thickness * 0.5f;
    float pad    = half_t + 1.5f;
    int bx0 = max_i(0, (int)floorf(fminf(x0, x1) - pad));
    int by0 = max_i(0, (int)floorf(fminf(y0, y1) - pad));
    int bx1 = min_i(OE_DISP_W - 1, (int)ceilf(fmaxf(x0, x1) + pad));
    int by1 = min_i(s->height - 1, (int)ceilf(fmaxf(y0, y1) + pad));
    if (clip) {
        bx0 = max_i(bx0, clip->x0); by0 = max_i(by0, clip->y0);
        bx1 = min_i(bx1, clip->x1); by1 = min_i(by1, clip->y1);
    }
    if (bx0 > bx1 || by0 > by1) return;

    float bax = x1 - x0, bay = y1 - y0;
    float denom = bax * bax + bay * bay;
    float inv_denom = (denom > 1e-6f) ? (1.0f / denom) : 0.0f;
    const bool butt  = (!round_start || !round_end) && denom > 1e-6f;
    const float len  = butt ? sqrtf(denom) : 0.0f;
    const float inv_len = butt ? 1.0f / len : 0.0f;

    // Code Review P2-6: scanline-bounded capsule walk. Any pixel within `pad` of the segment is
    // within `pad` of its infinite line, whose horizontal offset on row y is <= pad*len/|bay|.
    // This replaces O(W*H) bounding-box evaluation with O(H * thickness) for steep/diagonal lines.
    bool  row_bound = fabsf(bay) >= 1.0f;
    float inv_bay   = row_bound ? (1.0f / bay) : 0.0f;
    float row_hw    = row_bound ? (pad * sqrtf(denom) * fabsf(inv_bay)) : 0.0f;

    for (int y = by0; y <= by1; y++) {
        float pay = (float)y - y0;
        int rx0 = bx0, rx1 = bx1;
        if (row_bound) {
            float xc = x0 + bax * pay * inv_bay;
            rx0 = max_i(bx0, (int)floorf(xc - row_hw));
            rx1 = min_i(bx1, (int)ceilf(xc + row_hw));
        }
        for (int x = rx0; x <= rx1; x++) {
            float pax = (float)x - x0;
            float tp = (pax * bax + pay * bay) * inv_denom; // Projection along the segment, 0..1 inside
            float d;
            if (butt && ((tp < 0.0f && !round_start) || (tp > 1.0f && !round_end))) {
                // Flat (butt) end: the stroke stops exactly at the end point
                float perp = fabsf(pax * bay - pay * bax) * inv_len - half_t;
                float past = (tp < 0.0f ? -tp : tp - 1.0f) * len;
                d = perp > past ? perp : past;
            } else {
                float h = clamp_f(tp, 0.0f, 1.0f);
                float dx = pax - bax * h;
                float dy = pay - bay * h;
                d = sqrtf(dx * dx + dy * dy) - half_t;
            }
            float cov = clamp_f(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f) {
                blend_px(s->px, x, y, col, (uint8_t)(cov * 255.0f));
            }
        }
    }
    oe_gfx_mark_dirty(s, bx0, by0, bx1, by1);
}

void oe_gfx_fill_triangle_aa(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                             float x2, float y2, oe_rgb_t col) {
    if (!s || !s->px) return;
    int bx0 = max_i(0, (int)floorf(fminf(x0, fminf(x1, x2)) - 1.0f));
    int by0 = max_i(0, (int)floorf(fminf(y0, fminf(y1, y2)) - 1.0f));
    int bx1 = min_i(OE_DISP_W - 1, (int)ceilf(fmaxf(x0, fmaxf(x1, x2)) + 1.0f));
    int by1 = min_i(s->height - 1, (int)ceilf(fmaxf(y0, fmaxf(y1, y2)) + 1.0f));
    if (bx0 > bx1 || by0 > by1) return;

    float area = (x1 - x0) * (y2 - y0) - (y1 - y0) * (x2 - x0);
    if (area < 0.0f) {
        float tx = x1, ty = y1; x1 = x2; y1 = y2; x2 = tx; y2 = ty;
    }

    auto edge_inv_len = [](float ax, float ay, float bx, float by) -> float {
        float l = sqrtf((bx - ax) * (bx - ax) + (by - ay) * (by - ay));
        return (l > 1e-4f) ? (1.0f / l) : 1.0f;
    };
    float il0 = edge_inv_len(x0, y0, x1, y1);
    float il1 = edge_inv_len(x1, y1, x2, y2);
    float il2 = edge_inv_len(x2, y2, x0, y0);

    for (int y = by0; y <= by1; y++) {
        for (int x = bx0; x <= bx1; x++) {
            float d0 = ((x1 - x0) * ((float)y - y0) - (y1 - y0) * ((float)x - x0)) * il0;
            float d1 = ((x2 - x1) * ((float)y - y1) - (y2 - y1) * ((float)x - x1)) * il1;
            float d2 = ((x0 - x2) * ((float)y - y2) - (y0 - y2) * ((float)x - x2)) * il2;
            float d_min = fminf(d0, fminf(d1, d2));
            float cov = clamp_f(d_min + 0.5f, 0.0f, 1.0f);
            if (cov > 0.0f) {
                blend_px(s->px, x, y, col, (uint8_t)(cov * 255.0f));
            }
        }
    }
    oe_gfx_mark_dirty(s, bx0, by0, bx1, by1);
}

// ============================================================================
// 4-Bit AA Unicode Bitmap Fonts (UTF-8 + BiDi RTL + Arabic Shaping) & Rollers
// ============================================================================
static const oe_bm_glyph_t *find_glyph_in(const oe_bm_font_t *font, uint16_t code) {
    if (!font || font->glyph_count == 0) return NULL;
    uint16_t first = font->glyphs[0].code;
    if (code >= first) {
        int idx = (int)code - (int)first;
        if (idx < (int)font->glyph_count && font->glyphs[idx].code == code) {
            return &font->glyphs[idx];
        }
    }
    int lo = 0, hi = (int)font->glyph_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint16_t c = font->glyphs[mid].code;
        if (c == code) return &font->glyphs[mid];
        if (c < code) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

// Resolve glyph in `font`, falling back to Unicode multi-script font for non-ASCII glyphs
static const oe_bm_glyph_t *find_glyph_resolved(const oe_bm_font_t *font, uint16_t code,
                                                const oe_bm_font_t **out_font) {
    const oe_bm_glyph_t *g = find_glyph_in(font, code);
    if (g) {
        if (out_font) *out_font = font;
        return g;
    }
    if (code >= 0x0080u) {
        const oe_bm_font_t *fb = (font && font->line_height >= 20) ? &oe_font_ui_20 : &oe_font_ui_15;
        if (fb != font) {
            g = find_glyph_in(fb, code);
            if (g) {
                if (out_font) *out_font = fb;
                return g;
            }
        }
    }
    if (out_font) *out_font = font;
    return NULL;
}

static const oe_bm_glyph_t *find_glyph(const oe_bm_font_t *font, uint16_t code) {
    return find_glyph_in(font, code);
}

static void IRAM_ATTR blit_glyph_4bit(oe_gfx_surface_t *s, const oe_bm_font_t *font, const oe_bm_glyph_t *g,
                            int gx, int gy, oe_rgb_t col, uint8_t opacity, const oe_gfx_rect_t *clip) {
    if (!g || g->w == 0 || g->h == 0 || opacity == 0) return;

    int x0  = gx + g->x_off;
    int y0  = gy + g->y_off;
    int cx0 = clip ? max_i(0, clip->x0) : 0;
    int cy0 = clip ? max_i(0, clip->y0) : 0;
    int cx1 = clip ? min_i(OE_DISP_W - 1, clip->x1) : (OE_DISP_W - 1);
    int cy1 = clip ? min_i(s->height - 1, clip->y1) : (s->height - 1);

    int sy_start = max_i(0, cy0 - y0);
    int sy_end   = min_i((int)g->h - 1, cy1 - y0);
    int sx_start = max_i(0, cx0 - x0);
    int sx_end   = min_i((int)g->w - 1, cx1 - x0);
    if (sy_start > sy_end || sx_start > sx_end) return;

    const int stride = (g->w + 1) >> 1;
    const uint8_t *bm = font->bitmap + g->offset;
    uint16_t solid_be = oe_rgb_to_be(col);

    // Precompute 16-entry alpha & black-AMOLED fast-path LUT once per glyph
    uint8_t a8_lut[16];
    uint16_t black_lut[16];
    a8_lut[0] = 0;
    black_lut[0] = 0;
    for (int i = 1; i < 16; i++) {
        uint8_t a8 = (uint8_t)((i << 4) | i);
        if (opacity < 255) {
            a8 = (uint8_t)((a8 * opacity + 128) >> 8);
        }
        a8_lut[i] = a8;
        black_lut[i] = (a8 >= 252) ? solid_be : blend_be(0, col.r, col.g, col.b, a8);
    }

    auto put_nibble = [&](uint16_t *d, uint8_t a4) {
        uint8_t a8 = a8_lut[a4];
        if (a8 == 0) return;
        if (a8 >= 252) {
            *d = solid_be;
        } else {
            uint16_t bg = *d;
            *d = (bg == 0) ? black_lut[a4] : blend_be(bg, col.r, col.g, col.b, a8);
        }
    };

    for (int sy = sy_start; sy <= sy_end; sy++) {
        const uint8_t *row_bm = bm + sy * stride;
        uint16_t *dst_row = &s->px[(y0 + sy) * OE_DISP_W];
        int sx = sx_start;
        if (sx <= sx_end && (sx & 1)) {
            uint8_t a4 = row_bm[sx >> 1] & 0x0F;
            if (a4) put_nibble(&dst_row[x0 + sx], a4);
            sx++;
        }
        for (; sx + 1 <= sx_end; sx += 2) {
            uint8_t packed = row_bm[sx >> 1];
            if (packed == 0) continue; // Skip 2 transparent pixels in 1 branch
            uint8_t hi = packed >> 4;
            if (hi) put_nibble(&dst_row[x0 + sx], hi);
            uint8_t lo = packed & 0x0F;
            if (lo) put_nibble(&dst_row[x0 + sx + 1], lo);
        }
        if (sx <= sx_end) {
            uint8_t a4 = row_bm[sx >> 1] >> 4;
            if (a4) put_nibble(&dst_row[x0 + sx], a4);
        }
    }
}

int oe_gfx_text_width_dir(const oe_bm_font_t *font, const char *str, oe_text_dir_t dir) {
    if (!font || !str || !*str) return 0;
    uint16_t vis[64];
    int n = oe_bidi_to_visual(str, dir, vis, 64, NULL);
    int w = 0;
    for (int i = 0; i < n; i++) {
        const oe_bm_font_t *rf = font;
        const oe_bm_glyph_t *g = find_glyph_resolved(font, vis[i], &rf);
        if (g) w += g->adv;
    }
    return w;
}

int oe_gfx_text_width(const oe_bm_font_t *font, const char *str) {
    return oe_gfx_text_width_dir(font, str, OE_TEXT_DIR_AUTO);
}

void oe_gfx_draw_text_dir(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                          const char *str, oe_rgb_t col, uint8_t opacity,
                          const oe_gfx_rect_t *clip, oe_text_dir_t dir) {
    if (!s || !s->px || !font || !str || !*str) return;
    uint16_t vis[64];
    int n = oe_bidi_to_visual(str, dir, vis, 64, NULL);
    int cur_x = x;
    int min_x = OE_DISP_W, min_y = s->height, max_x = -1, max_y = -1;

    for (int i = 0; i < n; i++) {
        const oe_bm_font_t *rf = font;
        const oe_bm_glyph_t *g = find_glyph_resolved(font, vis[i], &rf);
        if (!g) continue;
        int y_adj = (rf != font) ? ((int)font->ascent - (int)rf->ascent) : 0;
        if (g->w > 0 && g->h > 0) {
            blit_glyph_4bit(s, rf, g, cur_x, y + y_adj, col, opacity, clip);
            int gx0 = cur_x + g->x_off;
            int gy0 = y + y_adj + g->y_off;
            int gx1 = gx0 + g->w - 1;
            int gy1 = gy0 + g->h - 1;
            if (gx0 < min_x) min_x = gx0;
            if (gy0 < min_y) min_y = gy0;
            if (gx1 > max_x) max_x = gx1;
            if (gy1 > max_y) max_y = gy1;
        }
        cur_x += g->adv;
    }

    if (max_x >= min_x && max_y >= min_y) {
        if (clip) {
            min_x = max_i(min_x, clip->x0);
            min_y = max_i(min_y, clip->y0);
            max_x = min_i(max_x, clip->x1);
            max_y = min_i(max_y, clip->y1);
        }
        oe_gfx_mark_dirty(s, min_x, min_y, max_x, max_y);
    }
}

void oe_gfx_draw_text_clipped(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                              const char *str, oe_rgb_t col, uint8_t opacity, const oe_gfx_rect_t *clip) {
    oe_gfx_draw_text_dir(s, font, x, y, str, col, opacity, clip, OE_TEXT_DIR_AUTO);
}

void oe_gfx_draw_text(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                      const char *str, oe_rgb_t col) {
    oe_gfx_draw_text_clipped(s, font, x, y, str, col, 255, NULL);
}

void oe_gfx_draw_text_centered(oe_gfx_surface_t *s, const oe_bm_font_t *font, int cx, int y,
                               const char *str, oe_rgb_t col) {
    int w = oe_gfx_text_width(font, str);
    oe_gfx_draw_text_clipped(s, font, cx - (w >> 1), y, str, col, 255, NULL);
}

static void rolling_digits_impl(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                const char *prev_str, const char *curr_str, float progress,
                                oe_rgb_t col, oe_rgb_t top_bg, oe_rgb_t bot_bg,
                                int grad_y0, int grad_h, bool redraw_unchanged,
                                const oe_gfx_rect_t *outer_clip) {
    if (!s || !s->px || !font || !curr_str) return;
    if (!prev_str) prev_str = curr_str;

    float t = clamp_f(progress, 0.0f, 1.0f);
    float inv = 1.0f - t;
    float ease = 1.0f - inv * inv * inv;

    int slot_top = y + font->digit_top - 3;
    int slot_bot = y + font->digit_bot + 3;
    int slot_h   = slot_bot - slot_top + 1;
    if (slot_h < 8) slot_h = font->line_height;

    bool is_grad = (grad_h > 1) &&
                   (top_bg.r != bot_bg.r || top_bg.g != bot_bg.g || top_bg.b != bot_bg.b);

    auto clear_slot = [&](const oe_gfx_rect_t &clip) {
        if (!is_grad) {
            oe_gfx_fill_rect(s, clip.x0, clip.y0, clip.x1 - clip.x0 + 1, clip.y1 - clip.y0 + 1, top_bg);
        } else {
            for (int yy = clip.y0; yy <= clip.y1; yy++) {
                oe_rgb_t rc = oe_lerp_rgb(top_bg, bot_bg, yy - grad_y0, grad_h - 1);
                fill_span(&s->px[yy * OE_DISP_W], clip.x0, clip.x1, oe_rgb_to_be(rc));
            }
            oe_gfx_mark_dirty(s, clip.x0, clip.y0, clip.x1, clip.y1);
        }
    };

    int len_new = (int)strlen(curr_str);
    int len_old = (int)strlen(prev_str);
    int max_len = (len_new > len_old) ? len_new : len_old;

    int cur_x = x;
    for (int i = 0; i < max_len; i++) {
        uint8_t c_new = (i < len_new) ? (uint8_t)curr_str[i] : 0;
        uint8_t c_old = (i < len_old) ? (uint8_t)prev_str[i] : 0;
        const oe_bm_glyph_t *g_new = c_new ? find_glyph(font, c_new) : NULL;
        const oe_bm_glyph_t *g_old = c_old ? find_glyph(font, c_old) : NULL;
        int adv = g_new ? g_new->adv : (g_old ? g_old->adv : font->digit_adv);

        bool differs = (c_old != c_new);
        bool rolling = differs && (t < 0.999f);
        if (differs || redraw_unchanged) {
            oe_gfx_rect_t clip = {
                (int16_t)max_i(0, cur_x - 1),
                (int16_t)max_i(0, slot_top),
                (int16_t)min_i(OE_DISP_W - 1, cur_x + adv),
                (int16_t)min_i(s->height - 1, slot_bot),
            };
            if (outer_clip) {
                clip.x0 = (int16_t)max_i(clip.x0, outer_clip->x0);
                clip.y0 = (int16_t)max_i(clip.y0, outer_clip->y0);
                clip.x1 = (int16_t)min_i(clip.x1, outer_clip->x1);
                clip.y1 = (int16_t)min_i(clip.y1, outer_clip->y1);
                if (clip.x0 > clip.x1 || clip.y0 > clip.y1) {
                    cur_x += adv;
                    continue;
                }
            }
            clear_slot(clip);

            if (rolling) {
                int shift_px = (int)roundf(ease * (float)slot_h);
                uint8_t a_out = (uint8_t)clamp_f((1.0f - ease) * 255.0f, 0.0f, 255.0f);
                uint8_t a_in  = (uint8_t)clamp_f(ease * 255.0f, 0.0f, 255.0f);
                if (g_old && a_out > 4) {
                    blit_glyph_4bit(s, font, g_old, cur_x, y - shift_px, col, a_out, &clip);
                }
                if (g_new && a_in > 4) {
                    blit_glyph_4bit(s, font, g_new, cur_x, y + (slot_h - shift_px), col, a_in, &clip);
                }
            } else if (g_new) {
                blit_glyph_4bit(s, font, g_new, cur_x, y, col, 255, &clip);
            }
            oe_gfx_mark_dirty(s, clip.x0, clip.y0, clip.x1, clip.y1);
        }
        cur_x += adv;
    }
}

void oe_gfx_draw_rolling_digits_vgrad(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                      const char *prev_str, const char *curr_str, float progress,
                                      oe_rgb_t col, oe_rgb_t top_bg, oe_rgb_t bot_bg,
                                      int grad_y0, int grad_h, bool redraw_unchanged) {
    rolling_digits_impl(s, font, x, y, prev_str, curr_str, progress, col, top_bg, bot_bg,
                        grad_y0, grad_h, redraw_unchanged, NULL);
}

void oe_gfx_draw_rolling_digits_clipped(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                        const char *prev_str, const char *curr_str, float progress,
                                        oe_rgb_t col, oe_rgb_t bg_col, bool redraw_unchanged,
                                        const oe_gfx_rect_t *clip) {
    rolling_digits_impl(s, font, x, y, prev_str, curr_str, progress, col, bg_col, bg_col,
                        0, 0, redraw_unchanged, clip);
}

void oe_gfx_draw_rolling_digits(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                const char *prev_str, const char *curr_str, float progress,
                                oe_rgb_t col, oe_rgb_t bg_col, bool redraw_unchanged) {
    oe_gfx_draw_rolling_digits_vgrad(s, font, x, y, prev_str, curr_str, progress,
                                     col, bg_col, bg_col, 0, 0, redraw_unchanged);
}
