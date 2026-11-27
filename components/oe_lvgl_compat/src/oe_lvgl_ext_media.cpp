// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_MEDIA) && OE_LVGL_EXT_MEDIA

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#define OE_BMP_MAX_DIM  4096
#define OE_SVG_MAX_SEGS 4096

#define OE_LVGL_MAX_CANVASES 4
static oe_lv_canvas_t s_canvases[OE_LVGL_MAX_CANVASES];

void oe_lvgl_ext_media_reset(void) {
    memset(s_canvases, 0, sizeof(s_canvases));
}

void oe_lvgl_ext_media_on_delete(const lv_obj_t *obj) {
    for (uint8_t i = 0; i < OE_LVGL_MAX_CANVASES; i++) {
        if (s_canvases[i].obj == obj) {
            s_canvases[i].obj    = NULL;
            s_canvases[i].buf_be = NULL;
        }
    }
}

static inline uint16_t col_to_rgb565_be(lv_color_t c) {
    uint16_t v = (uint16_t)(((c.r & 0xF8) << 8) | ((c.g & 0xFC) << 3) | (c.b >> 3));
    return (uint16_t)((v >> 8) | (v << 8));
}

oe_lv_canvas_t *oe_lv_canvas_bind(lv_obj_t *parent, uint16_t *buf_rgb565_be, int16_t w, int16_t h) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !buf_rgb565_be || w <= 0 || h <= 0) return NULL;
    oe_lv_canvas_t *c = NULL;
    for (uint8_t i = 0; i < OE_LVGL_MAX_CANVASES; i++) {
        if (s_canvases[i].obj == NULL || !s_canvases[i].obj->in_use) {
            c = &s_canvases[i];
            break;
        }
    }
    if (!c) return NULL;
    oe_ui_obj_t *card = oe_ui_card_create(ctx, parent, w, h);
    if (!card) return NULL;
    c->obj    = card;
    c->buf_be = buf_rgb565_be;
    c->w      = w;
    c->h      = h;
    // Code Review P1-9: the card now actually renders the canvas pixels
    oe_ui_card_set_image(ctx, card, buf_rgb565_be, w, h);
    return c;
}

static inline void canvas_invalidate(oe_lv_canvas_t *c) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && c && c->obj) oe_ui_invalidate(ctx, c->obj);
}

void oe_lv_canvas_fill_bg(oe_lv_canvas_t *c, lv_color_t col) {
    if (!c || !c->buf_be) return;
    uint16_t be = col_to_rgb565_be(col);
    size_t n = (size_t)c->w * (size_t)c->h;
    for (size_t i = 0; i < n; i++) c->buf_be[i] = be;
    canvas_invalidate(c);
}

void oe_lv_canvas_set_px(oe_lv_canvas_t *c, int16_t x, int16_t y, lv_color_t col) {
    if (!c || !c->buf_be || x < 0 || y < 0 || x >= c->w || y >= c->h) return;
    c->buf_be[y * c->w + x] = col_to_rgb565_be(col);
    canvas_invalidate(c);
}

void oe_lv_canvas_draw_rect(oe_lv_canvas_t *c, int16_t x, int16_t y, int16_t w, int16_t h, lv_color_t col) {
    if (!c || !c->buf_be || w <= 0 || h <= 0) return;
    uint16_t be = col_to_rgb565_be(col);
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = (x + w > c->w) ? c->w : (x + w);
    int y1 = (y + h > c->h) ? c->h : (y + h);
    for (int yy = y0; yy < y1; yy++) {
        uint16_t *row = &c->buf_be[yy * c->w];
        for (int xx = x0; xx < x1; xx++) row[xx] = be;
    }
    canvas_invalidate(c);
}

static void draw_line_buf(uint16_t *buf, int16_t bw, int16_t bh,
                          int64_t x0_in, int64_t y0_in, int64_t x1_in, int64_t y1_in,
                          uint16_t be) {
    if (!buf || bw <= 0 || bh <= 0) return;

    const double xmin = 0.0;
    const double ymin = 0.0;
    const double xmax = (double)(bw - 1);
    const double ymax = (double)(bh - 1);

    auto outcode = [&](double x, double y) -> uint8_t {
        uint8_t c = 0;
        if (x < xmin) c |= 1u;
        else if (x > xmax) c |= 2u;
        if (y < ymin) c |= 4u;
        else if (y > ymax) c |= 8u;
        return c;
    };

    double fx0 = (double)x0_in, fy0 = (double)y0_in;
    double fx1 = (double)x1_in, fy1 = (double)y1_in;
    uint8_t c0 = outcode(fx0, fy0);
    uint8_t c1 = outcode(fx1, fy1);
    bool accept = false;

    for (int iter = 0; iter < 16; iter++) {
        if ((c0 | c1) == 0u) {
            accept = true;
            break;
        }
        if ((c0 & c1) != 0u) {
            break;
        }
        uint8_t out = c0 ? c0 : c1;
        double x = 0.0, y = 0.0;
        if (out & 8u) {
            x = fx0 + (fx1 - fx0) * (ymax - fy0) / (fy1 - fy0);
            y = ymax;
        } else if (out & 4u) {
            x = fx0 + (fx1 - fx0) * (ymin - fy0) / (fy1 - fy0);
            y = ymin;
        } else if (out & 2u) {
            y = fy0 + (fy1 - fy0) * (xmax - fx0) / (fx1 - fx0);
            x = xmax;
        } else {
            y = fy0 + (fy1 - fy0) * (xmin - fx0) / (fx1 - fx0);
            x = xmin;
        }
        if (out == c0) {
            fx0 = x; fy0 = y; c0 = outcode(fx0, fy0);
        } else {
            fx1 = x; fy1 = y; c1 = outcode(fx1, fy1);
        }
    }
    if (!accept) return;

    int32_t x0 = (int32_t)llround(fx0);
    int32_t y0 = (int32_t)llround(fy0);
    int32_t x1 = (int32_t)llround(fx1);
    int32_t y1 = (int32_t)llround(fy1);
    if (x0 < 0) x0 = 0; else if (x0 >= bw) x0 = bw - 1;
    if (y0 < 0) y0 = 0; else if (y0 >= bh) y0 = bh - 1;
    if (x1 < 0) x1 = 0; else if (x1 >= bw) x1 = bw - 1;
    if (y1 < 0) y1 = 0; else if (y1 >= bh) y1 = bh - 1;

    int32_t dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int32_t dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int32_t err = dx + dy;
    for (;;) {
        buf[(size_t)y0 * (size_t)bw + (size_t)x0] = be;
        if (x0 == x1 && y0 == y1) break;
        int32_t e2 = err << 1;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

void oe_lv_canvas_draw_line(oe_lv_canvas_t *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1, lv_color_t col) {
    if (!c || !c->buf_be) return;
    draw_line_buf(c->buf_be, c->w, c->h, x0, y0, x1, y1, col_to_rgb565_be(col));
    canvas_invalidate(c);
}

void oe_lv_img_blit_buf(uint16_t *dst_be, int16_t dst_w, int16_t dst_h,
                        int16_t x, int16_t y, const lv_img_dsc_t *img) {
    oe_ui_img_blit_buf(dst_be, dst_w, dst_h, x, y, img);
}

static inline uint16_t rd_u16_le(const uint8_t *p) { return (uint16_t)(p[0] | ((uint16_t)p[1] << 8)); }
static inline uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

// Zero-dependency 24-bit & 32-bit uncompressed Windows BMP decoder -> RGB565-BE
bool oe_bmp_decode_rgb565_be(const uint8_t *bmp, size_t len,
                             uint16_t *out_be, size_t max_pixels,
                             uint16_t *out_w, uint16_t *out_h) {
    if (!bmp || !out_be || len < 54 || bmp[0] != 'B' || bmp[1] != 'M') return false;
    uint32_t pix_off = rd_u32_le(bmp + 10);
    int32_t  w       = (int32_t)rd_u32_le(bmp + 18);
    int32_t  h_raw   = (int32_t)rd_u32_le(bmp + 22);
    uint16_t bpp     = rd_u16_le(bmp + 28);
    uint32_t comp    = rd_u32_le(bmp + 30);

    // Code Review P0-6: reject INT32_MIN (negation UB), cap dimensions, and do all
    // size/offset arithmetic in 64-bit so malformed headers cannot wrap on 32-bit size_t.
    if (h_raw == INT32_MIN) return false;
    bool top_down = (h_raw < 0);
    int32_t h = top_down ? -h_raw : h_raw;
    if (w <= 0 || h <= 0 || (bpp != 24 && bpp != 32) || comp != 0) return false;
    if (w > OE_BMP_MAX_DIM || h > OE_BMP_MAX_DIM) return false;
    if ((uint64_t)w * (uint64_t)h > (uint64_t)max_pixels) return false;

    size_t   bpp_bytes  = bpp / 8u;
    uint64_t stride64   = ((uint64_t)w * bpp_bytes + 3u) & ~(uint64_t)3u;
    if ((uint64_t)pix_off + stride64 * (uint64_t)h > (uint64_t)len) return false;
    size_t   row_stride = (size_t)stride64;

    for (int32_t y = 0; y < h; y++) {
        int32_t src_y = top_down ? y : (h - 1 - y);
        const uint8_t *src = bmp + pix_off + (size_t)src_y * row_stride;
        uint16_t *dst = out_be + (size_t)y * (size_t)w;
        for (int32_t x = 0; x < w; x++) {
            uint8_t b = src[x * bpp_bytes + 0];
            uint8_t g = src[x * bpp_bytes + 1];
            uint8_t r = src[x * bpp_bytes + 2];
            uint16_t v = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
            dst[x] = (uint16_t)((v >> 8) | (v << 8));
        }
    }
    if (out_w) *out_w = (uint16_t)w;
    if (out_h) *out_h = (uint16_t)h;
    return true;
}

static bool parse_svg_num(const char **pp, float *out) {
    const char *p = *pp;
    while (*p && (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n')) p++;
    if (!*p || (!isdigit((unsigned char)*p) && *p != '-' && *p != '+' && *p != '.')) return false;
    char *end = NULL;
    float val = strtof(p, &end);
    if (end == p || !isfinite(val) || fabsf(val) > 1e6f) return false;
    *out = val;
    *pp = end;
    return true;
}

static bool svg_coord_i64(float v, float scale, float off, int64_t *out) {
    double d = round((double)v * (double)scale + (double)off);
    if (!isfinite(d) || d < -1e12 || d > 1e12) return false;
    *out = (int64_t)d;
    return true;
}

// Compact SVG vector path rasterizer (M/m, L/l, H/h, V/v, Z/z) -> returns segments drawn
int oe_svg_draw_path_buf(uint16_t *dst_be, int16_t dst_w, int16_t dst_h,
                         const char *svg_d, float scale, float off_x, float off_y,
                         lv_color_t stroke_col) {
    if (!dst_be || dst_w <= 0 || dst_h <= 0 || !svg_d) return 0;
    if (!isfinite(scale) || !isfinite(off_x) || !isfinite(off_y)) return 0;
    uint16_t be = col_to_rgb565_be(stroke_col);
    float cx = 0.0f, cy = 0.0f, sx = 0.0f, sy = 0.0f;
    char cmd = 0;
    int segs = 0;
    const char *p = svg_d;

    while (*p && segs < OE_SVG_MAX_SEGS) {
        while (*p && (*p == ' ' || *p == ',' || *p == '\t' || *p == '\n')) p++;
        if (!*p) break;
        if (isalpha((unsigned char)*p)) {
            cmd = *p++;
        }
        if (cmd == 'Z' || cmd == 'z') {
            int64_t x0, y0, x1, y1;
            if (!svg_coord_i64(cx, scale, off_x, &x0) || !svg_coord_i64(cy, scale, off_y, &y0) ||
                !svg_coord_i64(sx, scale, off_x, &x1) || !svg_coord_i64(sy, scale, off_y, &y1)) {
                break;
            }
            draw_line_buf(dst_be, dst_w, dst_h, x0, y0, x1, y1, be);
            cx = sx; cy = sy;
            segs++;
            cmd = 0;
        } else if (cmd == 'M' || cmd == 'm' || cmd == 'L' || cmd == 'l') {
            float x = 0.0f, y = 0.0f;
            if (!parse_svg_num(&p, &x) || !parse_svg_num(&p, &y)) break;
            float nx = (cmd == 'm' || cmd == 'l') ? (cx + x) : x;
            float ny = (cmd == 'm' || cmd == 'l') ? (cy + y) : y;
            if (!isfinite(nx) || !isfinite(ny) || fabsf(nx) > 1e6f || fabsf(ny) > 1e6f) break;
            if (cmd == 'M' || cmd == 'm') {
                sx = nx; sy = ny;
                cmd = (cmd == 'm') ? 'l' : 'L';
            } else {
                int64_t x0, y0, x1, y1;
                if (!svg_coord_i64(cx, scale, off_x, &x0) || !svg_coord_i64(cy, scale, off_y, &y0) ||
                    !svg_coord_i64(nx, scale, off_x, &x1) || !svg_coord_i64(ny, scale, off_y, &y1)) {
                    break;
                }
                draw_line_buf(dst_be, dst_w, dst_h, x0, y0, x1, y1, be);
                segs++;
            }
            cx = nx; cy = ny;
        } else if (cmd == 'H' || cmd == 'h') {
            float x = 0.0f;
            if (!parse_svg_num(&p, &x)) break;
            float nx = (cmd == 'h') ? (cx + x) : x;
            if (!isfinite(nx) || fabsf(nx) > 1e6f) break;
            int64_t x0, y0, x1;
            if (!svg_coord_i64(cx, scale, off_x, &x0) || !svg_coord_i64(cy, scale, off_y, &y0) ||
                !svg_coord_i64(nx, scale, off_x, &x1)) {
                break;
            }
            draw_line_buf(dst_be, dst_w, dst_h, x0, y0, x1, y0, be);
            cx = nx;
            segs++;
        } else if (cmd == 'V' || cmd == 'v') {
            float y = 0.0f;
            if (!parse_svg_num(&p, &y)) break;
            float ny = (cmd == 'v') ? (cy + y) : y;
            if (!isfinite(ny) || fabsf(ny) > 1e6f) break;
            int64_t x0, y0, y1;
            if (!svg_coord_i64(cx, scale, off_x, &x0) || !svg_coord_i64(cy, scale, off_y, &y0) ||
                !svg_coord_i64(ny, scale, off_y, &y1)) {
                break;
            }
            draw_line_buf(dst_be, dst_w, dst_h, x0, y0, x0, y1, be);
            cy = ny;
            segs++;
        } else {
            // Unsupported command or unexpected token: reset cmd and only advance
            // over a non-NUL, non-letter character so we never read past '\0' or loop.
            cmd = 0;
            if (*p != '\0' && !isalpha((unsigned char)*p)) {
                p++;
            }
        }
    }
    return segs;
}

#endif // OE_LVGL_EXT_MEDIA
