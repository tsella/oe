// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "oe_disp.h"
#include "oe_gfx_dirty.h"
#include "oe_gfx_simd.h"
#include "oe_fonts.h"
#include "oe_text_bidi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t r, g, b;
} oe_rgb_t;

static inline oe_rgb_t oe_rgb(uint8_t r, uint8_t g, uint8_t b) {
    oe_rgb_t c = { r, g, b };
    return c;
}

static inline oe_rgb_t oe_rgb_hex(uint32_t hex) {
    oe_rgb_t c = { (uint8_t)((hex >> 16) & 0xFF),
                   (uint8_t)((hex >> 8) & 0xFF),
                   (uint8_t)(hex & 0xFF) };
    return c;
}

// Convert 8-bit RGB to CO5300 big-endian RGB565 (pre-swapped for zero-cost QSPI DMA)
static inline uint16_t oe_rgb565_be(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v >> 8) | (v << 8));
}

static inline uint16_t oe_rgb_to_be(oe_rgb_t c) {
    return oe_rgb565_be(c.r, c.g, c.b);
}

static inline oe_rgb_t oe_lerp_rgb(oe_rgb_t a, oe_rgb_t b, int num, int den) {
    if (den <= 0) return a;
    if (num <= 0) return a;
    if (num >= den) return b;
    oe_rgb_t out = {
        (uint8_t)(a.r + ((b.r - a.r) * num) / den),
        (uint8_t)(a.g + ((b.g - a.g) * num) / den),
        (uint8_t)(a.b + ((b.b - a.b) * num) / den),
    };
    return out;
}

typedef struct {
    uint16_t          *px;       // PSRAM framebuffer in big-endian RGB565 (OE_DISP_W * height)
    int16_t            height;   // OE_DISP_H (466) for screen buffers, or taller for scrolling views
    oe_dirty_tracker_t dirty;
} oe_gfx_surface_t;

// Surface & dirty-rectangle management
bool     oe_gfx_surface_alloc(oe_gfx_surface_t *s);
bool     oe_gfx_surface_alloc_h(oe_gfx_surface_t *s, int height);
void     oe_gfx_surface_init_static(oe_gfx_surface_t *s, uint16_t *px_be, int height);
void     oe_gfx_surface_free(oe_gfx_surface_t *s);
void     oe_gfx_mark_dirty(oe_gfx_surface_t *s, int x0, int y0, int x1, int y1);
void     oe_gfx_mark_full(oe_gfx_surface_t *s);
void     oe_gfx_clear_dirty(oe_gfx_surface_t *s);
bool     oe_gfx_is_dirty(const oe_gfx_surface_t *s);

// Flush dirty rectangles to CO5300 (returns 0 immediately if clean or if s->height != OE_DISP_H).
uint32_t oe_gfx_flush(oe_gfx_surface_t *s, int *out_rects);

// Flush a OE_DISP_H viewport window of a tall surface (s->height >= OE_DISP_H) starting at scroll_y.
uint32_t oe_gfx_flush_viewport(oe_gfx_surface_t *s, int scroll_y);

// Fast OLED/AA drawing primitives (all auto-mark dirty rectangles)
void oe_gfx_clear(oe_gfx_surface_t *s, oe_rgb_t col);
void oe_gfx_fill_rect(oe_gfx_surface_t *s, int x, int y, int w, int h, oe_rgb_t col);
void oe_gfx_fill_circle_aa(oe_gfx_surface_t *s, float cx, float cy, float r, oe_rgb_t col);
void oe_gfx_draw_ring_aa(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness, oe_rgb_t col);
void oe_gfx_draw_arc_aa(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness,
                        float start_deg, float end_deg, oe_rgb_t col, bool rounded_caps);
// Clipped variant: never writes (or marks dirty) outside `clip` (NULL = whole surface)
void oe_gfx_draw_arc_aa_clipped(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness,
                                float start_deg, float end_deg, oe_rgb_t col, bool rounded_caps,
                                const oe_gfx_rect_t *clip);
void oe_gfx_fill_rounded_rect_aa(oe_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                                 oe_rgb_t fill, oe_rgb_t border, bool has_border);
void oe_gfx_fill_rounded_rect_vgrad_aa(oe_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                                       oe_rgb_t top_col, oe_rgb_t bot_col,
                                       oe_rgb_t border, bool has_border);
void oe_gfx_draw_line_aa(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                         float thickness, oe_rgb_t col);
void oe_gfx_draw_line_aa_clipped(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                                 float thickness, oe_rgb_t col, const oe_gfx_rect_t *clip);
// Same with a choice of round or flat (butt) cap at each end; flat ends stop exactly at the point
void oe_gfx_draw_line_aa_caps(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                              float thickness, oe_rgb_t col, bool round_start, bool round_end,
                              const oe_gfx_rect_t *clip);
void oe_gfx_fill_triangle_aa(oe_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                             float x2, float y2, oe_rgb_t col);

// 4-bit AA Unicode bitmap fonts (UTF-8 + BiDi RTL + Arabic shaping) & rolling digits
int  oe_gfx_text_width_dir(const oe_bm_font_t *font, const char *str, oe_text_dir_t dir);
int  oe_gfx_text_width(const oe_bm_font_t *font, const char *str);
void oe_gfx_draw_text(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                      const char *str, oe_rgb_t col);
void oe_gfx_draw_text_centered(oe_gfx_surface_t *s, const oe_bm_font_t *font, int cx, int y,
                               const char *str, oe_rgb_t col);
void oe_gfx_draw_text_dir(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                          const char *str, oe_rgb_t col, uint8_t opacity,
                          const oe_gfx_rect_t *clip, oe_text_dir_t dir);
void oe_gfx_draw_text_clipped(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                              const char *str, oe_rgb_t col, uint8_t opacity, const oe_gfx_rect_t *clip);
void oe_gfx_draw_rolling_digits(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                const char *prev_str, const char *curr_str, float progress,
                                oe_rgb_t col, oe_rgb_t bg_col, bool redraw_unchanged);
void oe_gfx_draw_rolling_digits_vgrad(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                      const char *prev_str, const char *curr_str, float progress,
                                      oe_rgb_t col, oe_rgb_t top_bg, oe_rgb_t bot_bg,
                                      int grad_y0, int grad_h, bool redraw_unchanged);
void oe_gfx_draw_rolling_digits_clipped(oe_gfx_surface_t *s, const oe_bm_font_t *font, int x, int y,
                                        const char *prev_str, const char *curr_str, float progress,
                                        oe_rgb_t col, oe_rgb_t bg_col, bool redraw_unchanged,
                                        const oe_gfx_rect_t *clip);

#ifdef __cplusplus
}
#endif
