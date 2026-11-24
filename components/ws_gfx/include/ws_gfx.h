#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "ws_co5300_fsm.h"
#include "ws_gfx_dirty.h"
#include "ws_fonts.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t r, g, b;
} ws_rgb_t;

static inline ws_rgb_t ws_rgb(uint8_t r, uint8_t g, uint8_t b) {
    ws_rgb_t c = { r, g, b };
    return c;
}

static inline ws_rgb_t ws_rgb_hex(uint32_t hex) {
    ws_rgb_t c = { (uint8_t)((hex >> 16) & 0xFF),
                   (uint8_t)((hex >> 8) & 0xFF),
                   (uint8_t)(hex & 0xFF) };
    return c;
}

// Convert 8-bit RGB to CO5300 big-endian RGB565 (pre-swapped for zero-cost QSPI DMA)
static inline uint16_t ws_rgb565_be(uint8_t r, uint8_t g, uint8_t b) {
    uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
    return (uint16_t)((v >> 8) | (v << 8));
}

static inline uint16_t ws_rgb_to_be(ws_rgb_t c) {
    return ws_rgb565_be(c.r, c.g, c.b);
}

static inline ws_rgb_t ws_lerp_rgb(ws_rgb_t a, ws_rgb_t b, int num, int den) {
    if (den <= 0) return a;
    if (num <= 0) return a;
    if (num >= den) return b;
    ws_rgb_t out = {
        (uint8_t)(a.r + ((b.r - a.r) * num) / den),
        (uint8_t)(a.g + ((b.g - a.g) * num) / den),
        (uint8_t)(a.b + ((b.b - a.b) * num) / den),
    };
    return out;
}

typedef struct {
    uint16_t          *px;       // PSRAM framebuffer in big-endian RGB565 (WS_DISP_W * height)
    int16_t            height;   // WS_DISP_H (466) for screen buffers, or taller for scrolling views
    ws_dirty_tracker_t dirty;
} ws_gfx_surface_t;

// Surface & dirty-rectangle management
bool     ws_gfx_surface_alloc(ws_gfx_surface_t *s);
bool     ws_gfx_surface_alloc_h(ws_gfx_surface_t *s, int height);
void     ws_gfx_surface_free(ws_gfx_surface_t *s);
void     ws_gfx_mark_dirty(ws_gfx_surface_t *s, int x0, int y0, int x1, int y1);
void     ws_gfx_mark_full(ws_gfx_surface_t *s);
void     ws_gfx_clear_dirty(ws_gfx_surface_t *s);
bool     ws_gfx_is_dirty(const ws_gfx_surface_t *s);

// Flush dirty rectangles to CO5300 (returns 0 immediately if clean or if s->height != WS_DISP_H).
uint32_t ws_gfx_flush(ws_gfx_surface_t *s, int *out_rects);

// Flush a WS_DISP_H viewport window of a tall surface (s->height >= WS_DISP_H) starting at scroll_y.
uint32_t ws_gfx_flush_viewport(ws_gfx_surface_t *s, int scroll_y);

// Fast OLED/AA drawing primitives (all auto-mark dirty rectangles)
void ws_gfx_clear(ws_gfx_surface_t *s, ws_rgb_t col);
void ws_gfx_fill_rect(ws_gfx_surface_t *s, int x, int y, int w, int h, ws_rgb_t col);
void ws_gfx_fill_circle_aa(ws_gfx_surface_t *s, float cx, float cy, float r, ws_rgb_t col);
void ws_gfx_draw_ring_aa(ws_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness, ws_rgb_t col);
void ws_gfx_draw_arc_aa(ws_gfx_surface_t *s, float cx, float cy, float r_mid, float thickness,
                        float start_deg, float end_deg, ws_rgb_t col, bool rounded_caps);
void ws_gfx_fill_rounded_rect_aa(ws_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                                 ws_rgb_t fill, ws_rgb_t border, bool has_border);
void ws_gfx_fill_rounded_rect_vgrad_aa(ws_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                                       ws_rgb_t top_col, ws_rgb_t bot_col,
                                       ws_rgb_t border, bool has_border);
void ws_gfx_draw_line_aa(ws_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                         float thickness, ws_rgb_t col);
void ws_gfx_fill_triangle_aa(ws_gfx_surface_t *s, float x0, float y0, float x1, float y1,
                             float x2, float y2, ws_rgb_t col);

// 4-bit AA bitmap fonts & rolling digits
int  ws_gfx_text_width(const ws_bm_font_t *font, const char *str);
void ws_gfx_draw_text(ws_gfx_surface_t *s, const ws_bm_font_t *font, int x, int y,
                      const char *str, ws_rgb_t col);
void ws_gfx_draw_text_centered(ws_gfx_surface_t *s, const ws_bm_font_t *font, int cx, int y,
                               const char *str, ws_rgb_t col);
void ws_gfx_draw_text_clipped(ws_gfx_surface_t *s, const ws_bm_font_t *font, int x, int y,
                              const char *str, ws_rgb_t col, uint8_t opacity, const ws_gfx_rect_t *clip);
void ws_gfx_draw_rolling_digits(ws_gfx_surface_t *s, const ws_bm_font_t *font, int x, int y,
                                const char *prev_str, const char *curr_str, float progress,
                                ws_rgb_t col, ws_rgb_t bg_col, bool redraw_unchanged);
void ws_gfx_draw_rolling_digits_vgrad(ws_gfx_surface_t *s, const ws_bm_font_t *font, int x, int y,
                                      const char *prev_str, const char *curr_str, float progress,
                                      ws_rgb_t col, ws_rgb_t top_bg, ws_rgb_t bot_bg,
                                      int grad_y0, int grad_h, bool redraw_unchanged);

#ifdef __cplusplus
}
#endif
