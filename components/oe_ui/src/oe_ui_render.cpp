// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static inline oe_rgb_t to_rgb(oe_ui_color_t c) { return oe_rgb(c.r, c.g, c.b); }
static inline int min_i(int a, int b) { return a < b ? a : b; }
static inline int max_i(int a, int b) { return a > b ? a : b; }

// 4x4 Ordered Bayer threshold matrix (0..15)
static const uint8_t k_bayer4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 },
};

static inline bool rect_intersect(const oe_gfx_rect_t *a, const oe_gfx_rect_t *b, oe_gfx_rect_t *out) {
    int16_t x0 = (int16_t)max_i(a->x0, b->x0);
    int16_t y0 = (int16_t)max_i(a->y0, b->y0);
    int16_t x1 = (int16_t)min_i(a->x1, b->x1);
    int16_t y1 = (int16_t)min_i(a->y1, b->y1);
    if (x0 > x1 || y0 > y1) return false;
    if (out) { out->x0 = x0; out->y0 = y0; out->x1 = x1; out->y1 = y1; }
    return true;
}

static inline oe_ui_color_t dim_color(oe_ui_color_t c, int pct) {
    return oe_ui_rgb((uint8_t)((c.r * pct) / 100),
                     (uint8_t)((c.g * pct) / 100),
                     (uint8_t)((c.b * pct) / 100));
}

static inline oe_ui_color_t lift_color(oe_ui_color_t c, int add) {
    int r = (int)c.r + add; if (r > 255) r = 255;
    int g = (int)c.g + add; if (g > 255) g = 255;
    int b = (int)c.b + add; if (b > 255) b = 255;
    return oe_ui_rgb((uint8_t)r, (uint8_t)g, (uint8_t)b);
}

static inline oe_ui_color_t lerp_uicol(oe_ui_color_t a, oe_ui_color_t b, float t) {
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    return oe_ui_rgb((uint8_t)(a.r + (b.r - a.r) * t),
                     (uint8_t)(a.g + (b.g - a.g) * t),
                     (uint8_t)(a.b + (b.b - a.b) * t));
}

// Derive high-contrast ordered-dither tone pair for any fill color on AMOLED
static inline void dither_pair_for(oe_ui_color_t fill, uint16_t *hi_be, uint16_t *lo_be) {
    int luma = (int)fill.r + (int)fill.g + (int)fill.b;
    if (luma < 110) {
        // Dark surface (cards, inputs, tracks): lift highlights slightly so Bayer stipple pops cleanly
        *hi_be = oe_rgb_to_be(to_rgb(lift_color(fill, 26)));
        *lo_be = oe_rgb_to_be(to_rgb(dim_color(fill, 30)));
    } else {
        // Bright accent / button / fill: crisp halftone against deep shadow tone
        *hi_be = oe_rgb_to_be(to_rgb(fill));
        *lo_be = oe_rgb_to_be(to_rgb(dim_color(fill, 26)));
    }
}

static inline void fill_span_clipped(oe_gfx_surface_t *s, int x0, int x1, int y,
                                     uint16_t c_be, const oe_gfx_rect_t *clip) {
    if (y < clip->y0 || y > clip->y1) return;
    if (x0 < clip->x0) x0 = clip->x0;
    if (x1 > clip->x1) x1 = clip->x1;
    if (x0 > x1) return;
    // Code Review P2-6: PIE 128-bit SIMD fill (handles unaligned heads/tails; no aliasing casts)
    oe_simd_fill_u16(&s->px[y * OE_DISP_W + x0], c_be, (size_t)(x1 - x0 + 1));
}

// Fast 32-bit aligned 4x4 Bayer ordered-dithered span fill (zero per-pixel branches)
static inline void fill_span_bayer_clipped(oe_gfx_surface_t *s, int x0, int x1, int y,
                                           uint16_t hi_be, uint16_t lo_be, int thr,
                                           const oe_gfx_rect_t *clip) {
    if (y < clip->y0 || y > clip->y1) return;
    if (x0 < clip->x0) x0 = clip->x0;
    if (x1 > clip->x1) x1 = clip->x1;
    if (x0 > x1) return;

    const uint8_t *brow = k_bayer4[y & 3];
    uint16_t pat[4] = {
        (thr > brow[0]) ? hi_be : lo_be,
        (thr > brow[1]) ? hi_be : lo_be,
        (thr > brow[2]) ? hi_be : lo_be,
        (thr > brow[3]) ? hi_be : lo_be,
    };

    uint16_t *row = &s->px[y * OE_DISP_W];
    int x = x0;
    // Align to 4-pixel boundary
    while ((x & 3) && x <= x1) {
        row[x] = pat[x & 3];
        x++;
    }
    if (x + 3 <= x1) {
        uint32_t w01 = ((uint32_t)pat[1] << 16) | pat[0];
        uint32_t w23 = ((uint32_t)pat[3] << 16) | pat[2];
        uint32_t *p32 = (uint32_t *)(row + x);
        int quads = (x1 - x + 1) >> 2;
        for (int i = 0; i < quads; i++) {
            p32[0] = w01;
            p32[1] = w23;
            p32 += 2;
        }
        x += quads << 2;
    }
    while (x <= x1) {
        row[x] = pat[x & 3];
        x++;
    }
}

// Fast clipped rounded rect with optional 4x4 Bayer ordered dithering (solid, flat halftone, or vertical gradient)
static void draw_rrect_styled(oe_gfx_surface_t *s, int x, int y, int w, int h, int radius,
                              oe_ui_color_t fill_u, oe_ui_color_t border_u, bool has_border,
                              oe_ui_dither_t dither, const oe_gfx_rect_t *clip) {
    if (w <= 0 || h <= 0) return;
    int r = min_i(radius, min_i(w / 2, h / 2));
    if (r < 0) r = 0;

    int x0 = max_i(clip->x0, x);
    int y0 = max_i(clip->y0, y);
    int x1 = min_i(clip->x1, x + w - 1);
    int y1 = min_i(clip->y1, y + h - 1);
    if (x0 > x1 || y0 > y1) return;

    uint16_t fill_be   = oe_rgb_to_be(to_rgb(fill_u));
    uint16_t border_be = oe_rgb_to_be(to_rgb(border_u));
    uint16_t hi_be = fill_be, lo_be = fill_be;
    bool use_dither = (dither == OE_UI_DITHER_BAYER4 || dither == OE_UI_DITHER_BAYER4_GRAD);
    if (use_dither) {
        dither_pair_for(fill_u, &hi_be, &lo_be);
    }

    int r2 = r * r;
    int ri = (r > 1) ? (r - 1) : 0;
    int ri2 = ri * ri;
    int h_den = (h > 1) ? (h - 1) : 1;

    for (int yy = y0; yy <= y1; yy++) {
        int thr = 10;
        if (dither == OE_UI_DITHER_BAYER4_GRAD) {
            // Top-bright -> bottom-dark Bayer vertical gradient (15 down to 2)
            thr = 15 - ((yy - y) * 13) / h_den;
        }

        bool in_top = (yy < y + r);
        bool in_bot = (yy > y + h - 1 - r);
        if (!in_top && !in_bot) {
            if (has_border) {
                if (x >= x0 && x <= x1) s->px[yy * OE_DISP_W + x] = border_be;
                if (x + w - 1 >= x0 && x + w - 1 <= x1) s->px[yy * OE_DISP_W + x + w - 1] = border_be;
                if (use_dither) fill_span_bayer_clipped(s, x + 1, x + w - 2, yy, hi_be, lo_be, thr, clip);
                else            fill_span_clipped(s, x + 1, x + w - 2, yy, fill_be, clip);
            } else {
                if (use_dither) fill_span_bayer_clipped(s, x, x + w - 1, yy, hi_be, lo_be, thr, clip);
                else            fill_span_clipped(s, x, x + w - 1, yy, fill_be, clip);
            }
        } else {
            int cy = in_top ? (y + r) : (y + h - 1 - r);
            int dy = yy - cy;
            int dy2 = dy * dy;
            int dx_out = r;
            while (dx_out > 0 && dx_out * dx_out + dy2 > r2) dx_out--;

            int lx = x + r - dx_out;
            int rx = x + w - 1 - r + dx_out;
            if (!has_border) {
                if (use_dither) fill_span_bayer_clipped(s, lx, rx, yy, hi_be, lo_be, thr, clip);
                else            fill_span_clipped(s, lx, rx, yy, fill_be, clip);
            } else if (yy == y || yy == y + h - 1) {
                fill_span_clipped(s, lx, rx, yy, border_be, clip);
            } else {
                int dx_in = ri;
                while (dx_in > 0 && dx_in * dx_in + dy2 > ri2) dx_in--;
                int ilx = x + r - dx_in;
                int irx = x + w - 1 - r + dx_in;
                fill_span_clipped(s, lx, ilx - 1, yy, border_be, clip);
                if (use_dither) fill_span_bayer_clipped(s, ilx, irx, yy, hi_be, lo_be, thr, clip);
                else            fill_span_clipped(s, ilx, irx, yy, fill_be, clip);
                fill_span_clipped(s, irx + 1, rx, yy, border_be, clip);
            }
        }
    }
}

#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
// Gradient to paint `o` with, or NULL for a solid fill. Descriptors flagged MAIN_IS_BG (built by
// the bg_grad_color style props) take stop 0 from the current bg colour, so bg_color
// transitions and state dimming carry into the gradient.
static const oe_ui_grad_t *obj_grad(const oe_ui_obj_t *o, oe_ui_color_t bg, oe_ui_grad_t *tmp) {
    const oe_ui_grad_t *g = o->style.grad;
    if (!g || g->dir == OE_UI_GRAD_DIR_NONE || g->stops_count == 0) return NULL;
    if (g->flags & OE_UI_GRAD_F_MAIN_IS_BG) {
        *tmp = *g;
        tmp->stops[0].color = bg;
        return tmp;
    }
    return g;
}
#endif

// Solid or gradient rounded-rect background (+ optional 1 px border)
static void draw_bg_rrect(const oe_ui_obj_t *o, oe_gfx_surface_t *s, int x, int y, int w, int h,
                          int radius, oe_ui_color_t bg, oe_ui_color_t bd, bool has_border,
                          oe_ui_dither_t dither, const oe_gfx_rect_t *clip) {
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
    oe_ui_grad_t tmp;
    const oe_ui_grad_t *g = obj_grad(o, bg, &tmp);
    if (g) {
        oe_ui_grad_fill_rrect(s, g, x, y, w, h, radius, bd, has_border, clip);
        return;
    }
#else
    (void)o;
#endif
    draw_rrect_styled(s, x, y, w, h, radius, bg, bd, has_border, dither, clip);
}

static void draw_disc_clipped(oe_gfx_surface_t *s, int cx, int cy, int r, uint16_t c_be,
                              const oe_gfx_rect_t *clip) {
    int r2 = r * r;
    int y0 = max_i(clip->y0, cy - r);
    int y1 = min_i(clip->y1, cy + r);
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        int dy2 = dy * dy;
        int dx = r;
        while (dx > 0 && dx * dx + dy2 > r2) dx--;
        fill_span_clipped(s, cx - dx, cx + dx, y, c_be, clip);
    }
}

// Full AA ring / disc limited to clip. A single 360-degree clipped arc leaves a 1 px seam at
// 12:00 where its end caps meet, so draw two half rings that share their diameter.
static void ring_aa_clipped(oe_gfx_surface_t *s, float cx, float cy, float r_mid, float th, oe_rgb_t c,
                            const oe_gfx_rect_t *clip) {
    oe_gfx_draw_arc_aa_clipped(s, cx, cy, r_mid, th, 0.0f, 180.0f, c, false, clip);
    oe_gfx_draw_arc_aa_clipped(s, cx, cy, r_mid, th, 180.0f, 360.0f, c, false, clip);
}
static void disc_aa_clipped(oe_gfx_surface_t *s, float cx, float cy, float r, oe_rgb_t c,
                            const oe_gfx_rect_t *clip) {
    ring_aa_clipped(s, cx, cy, r * 0.5f, r, c, clip);
}

// Code Review P1-8: max == min (or inverted range) must yield 0, never NaN/Inf that bypasses clamps
static inline float range_frac(float v, int32_t min_v, int32_t max_v) {
    float span = (float)max_v - (float)min_v;
    if (!(span > 0.0f)) return 0.0f;
    float f = (v - (float)min_v) / span;
    return (f < 0.0f) ? 0.0f : (f > 1.0f ? 1.0f : f);
}

static void draw_aligned_text_dir(oe_gfx_surface_t *s, const oe_bm_font_t *font,
                                  int rx, int ry, int rw, int rh,
                                  const char *str, oe_rgb_t col, oe_ui_text_align_t align,
                                  const oe_gfx_rect_t *clip, oe_text_dir_t dir) {
    if (!str || !*str) return;
    if (!font) font = &oe_font_ui_15;
    if (align == OE_UI_TEXT_AUTO) {
        bool rtl = (dir == OE_TEXT_DIR_RTL) || (dir == OE_TEXT_DIR_AUTO && oe_text_detect_rtl(str, false));
        align = rtl ? OE_UI_TEXT_RIGHT : OE_UI_TEXT_LEFT;
    }
    int tw = oe_gfx_text_width_dir(font, str, dir);
    int tx = rx;
    if (align == OE_UI_TEXT_CENTER) tx = rx + (rw - tw) / 2;
    else if (align == OE_UI_TEXT_RIGHT) tx = rx + rw - tw;
    int ty = ry + (rh - (int)font->line_height) / 2;
    oe_gfx_draw_text_dir(s, font, tx, ty, str, col, 255, clip, dir);
}

static void draw_aligned_text(oe_gfx_surface_t *s, const oe_bm_font_t *font,
                              int rx, int ry, int rw, int rh,
                              const char *str, oe_rgb_t col, oe_ui_text_align_t align,
                              const oe_gfx_rect_t *clip) {
    draw_aligned_text_dir(s, font, rx, ry, rw, rh, str, col, align, clip, OE_TEXT_DIR_AUTO);
}

// Halve 1 RGB565-BE pixel in-place with zero byte-swaps (bit-exact with bswap((bswap(p)>>1)&0x7BEF))
static inline uint16_t dim_px_be(uint16_t be) {
    if (be == 0) return 0;
    return (uint16_t)(((be >> 1) & 0x6F7Bu) | ((be & 0x0001u) << 15));
}

static void dim_surface_region(oe_gfx_surface_t *s, const oe_gfx_rect_t *clip) {
    for (int y = clip->y0; y <= clip->y1; y++) {
        uint16_t *row = &s->px[y * OE_DISP_W];
        int x = clip->x0;
        const int x1 = clip->x1;
        if (x <= x1 && (((uintptr_t)&row[x]) & 3u)) {
            row[x] = dim_px_be(row[x]);
            x++;
        }
        // Halve 2 RGB565-BE pixels in-place with zero byte-swaps:
        // In LE uint16 p = (lo<<8)|hi: R4..R0=bits 7..3, G5..G3=bits 2..0, G2..G0=bits 15..13, B4..B0=bits 12..8
        // Shifting right by 1 shifts R4..R1->R3..R0, G5..G4->G4..G3, G2..G1->G1..G0, B4..B1->B3..B0;
        // bit 0 (G3) wraps into bit 15 (G2) via (w & 0x00010001u) << 15; mask 0x6F7B6F7Bu clears bleed bits.
        for (; x + 1 <= x1; x += 2) {
            uint32_t w;
            memcpy(&w, &row[x], sizeof(w));
            if (w != 0) {
                w = ((w >> 1) & 0x6F7B6F7Bu) | ((w & 0x00010001u) << 15);
                memcpy(&row[x], &w, sizeof(w));
            }
        }
        if (x <= x1) {
            row[x] = dim_px_be(row[x]);
        }
    }
}

// Apply crisp 4x4 Bayer halftone mask over an already-painted region (used for curved arcs)
static void apply_bayer_mask_region(oe_gfx_surface_t *s, int wy, int wh,
                                    oe_ui_dither_t dither, const oe_gfx_rect_t *clip) {
    if (dither != OE_UI_DITHER_BAYER4 && dither != OE_UI_DITHER_BAYER4_GRAD) return;
    int h_den = (wh > 1) ? (wh - 1) : 1;
    for (int y = clip->y0; y <= clip->y1; y++) {
        int thr = (dither == OE_UI_DITHER_BAYER4_GRAD)
                      ? (15 - ((y - wy) * 12) / h_den)
                      : 10;
        const uint8_t *brow = k_bayer4[y & 3];
        uint16_t *row = &s->px[y * OE_DISP_W];
        for (int x = clip->x0; x <= clip->x1; x++) {
            if (thr <= brow[x & 3]) {
                uint16_t be = row[x];
                if (be == 0) continue;
                uint16_t v = (uint16_t)((be >> 8) | (be << 8));
                v = (uint16_t)((v >> 2) & 0x39E7); // Quarter-brightness shadow dot
                row[x] = (uint16_t)((v >> 8) | (v << 8));
            }
        }
    }
}

// Format UTF-8 text or codepoint-accurate password bullets into `out`
static void format_input_display(const oe_ui_obj_t *inp, char *out, size_t out_sz) {
    if (!inp || out_sz == 0) return;
    if (inp->data.is_password) {
        size_t n = oe_utf8_char_count(inp->data.text);
        if (n >= out_sz) n = out_sz - 1;
        for (size_t i = 0; i < n; i++) out[i] = '*';
        out[n] = '\0';
    } else {
        snprintf(out, out_sz, "%s", inp->data.text);
    }
}

// ============================================================================
// Top-Level Overlays (Dropdown Popup & Built-In QWERTY Keyboard)
// ============================================================================
static void paint_dropdown_popup(const oe_ui_ctx_t *ctx, oe_gfx_surface_t *s,
                                 const oe_ui_obj_t *dd, const oe_gfx_rect_t *clip) {
    if (!dd || !dd->data.dd_open || dd->data.dd_count == 0) return;
    dim_surface_region(s, clip);

    oe_ui_dither_t dither = oe_ui_resolve_dither(ctx, dd);
    int count = dd->data.dd_count;
    int row_h = 44;
    int pop_w = 276;
    int pop_h = count * row_h + 16;
    int pop_x = (OE_DISP_W - pop_w) / 2;
    int pop_y = (OE_DISP_H - pop_h) / 2;

    draw_rrect_styled(s, pop_x, pop_y, pop_w, pop_h, 16,
                      ctx->theme.bg_card_elevated, ctx->theme.primary, true,
                      dither, clip);

    const oe_bm_font_t *pfont = ctx->default_font ? ctx->default_font : &oe_font_ui_15;
    for (int i = 0; i < count; i++) {
        int ry = pop_y + 8 + i * row_h;
        bool sel = (i == (int)dd->data.dd_selected);
        if (sel) {
            draw_rrect_styled(s, pop_x + 8, ry + 3, pop_w - 16, row_h - 6, 10,
                              ctx->theme.primary, ctx->theme.primary, false,
                              dither, clip);
            draw_aligned_text(s, pfont, pop_x + 18, ry, pop_w - 36, row_h,
                              dd->data.dd_options[i], oe_rgb(0, 0, 0),
                              OE_UI_TEXT_LEFT, clip);
            // Selected bullet on right
            draw_disc_clipped(s, pop_x + pop_w - 24, ry + row_h / 2, 4,
                              oe_rgb565_be(0, 0, 0), clip);
        } else {
            draw_aligned_text(s, pfont, pop_x + 18, ry, pop_w - 36, row_h,
                              dd->data.dd_options[i], to_rgb(ctx->theme.text_primary),
                              OE_UI_TEXT_LEFT, clip);
            if (i + 1 < count) {
                fill_span_clipped(s, pop_x + 16, pop_x + pop_w - 16, ry + row_h - 1,
                                  oe_rgb_to_be(to_rgb(ctx->theme.border)), clip);
            }
        }
    }
}

static void paint_keyboard_overlay(const oe_ui_ctx_t *ctx, oe_gfx_surface_t *s,
                                   const oe_ui_obj_t *kb, const oe_gfx_rect_t *clip) {
    if (!kb || !kb->in_use || !(kb->flags & OE_UI_FLAG_VISIBLE) || (kb->flags & OE_UI_FLAG_HIDDEN)) {
        return;
    }

    // Opaque pure-black AMOLED backdrop inside clip
    for (int y = clip->y0; y <= clip->y1; y++) {
        fill_span_clipped(s, clip->x0, clip->x1, y, 0x0000, clip);
    }

    oe_ui_dither_t dither = oe_ui_resolve_dither(ctx, kb);
    const oe_ui_obj_t *target = kb->data.kb_target;
    const oe_ui_kb_layout_t *lay = oe_ui_kb_get_layout(kb->data.kb_lang, kb->data.kb_custom);
    bool is_rtl = oe_ui_resolve_is_rtl(target, kb);
    oe_text_dir_t eff_dir = is_rtl ? OE_TEXT_DIR_RTL : OE_TEXT_DIR_LTR;

    // Header label safely inside circular bezel (y = 52..76)
    char hdr[40];
    if (kb->data.kb_symbols) {
        snprintf(hdr, sizeof(hdr), "123 & SYMBOLS [%s]", lay->code ? lay->code : "EN");
    } else {
        snprintf(hdr, sizeof(hdr), "%s", (lay->name && lay->name[0]) ? lay->name : "TEXT INPUT");
    }
    draw_aligned_text(s, &oe_font_ui_15, 96, 52, 274, 24,
                      hdr, to_rgb(ctx->theme.text_muted), OE_UI_TEXT_CENTER, clip);

    // Active Text Input Preview Box strictly ABOVE keys (x = 74..392, y = 92..140)
    int bx = 74, by = 92, bw = 318, bh = 48;
    oe_gfx_rect_t box_r = { (int16_t)(bx - 2), (int16_t)(by - 2),
                            (int16_t)(bx + bw + 2), (int16_t)(by + bh + 2) };
    if (rect_intersect(&box_r, clip, NULL)) {
        draw_rrect_styled(s, bx, by, bw, bh, 12,
                          ctx->theme.bg_card, ctx->theme.primary, true,
                          dither, clip);
        char disp[OE_UI_TEXT_MAX];
        disp[0] = '\0';
        bool has_text = false;
        if (target && target->data.text[0]) {
            format_input_display(target, disp, sizeof(disp));
            has_text = true;
        }
        uint16_t c_be = oe_rgb_to_be(to_rgb(ctx->theme.primary));
        if (has_text) {
            oe_gfx_rect_t tclip = { (int16_t)(bx + 12), (int16_t)by,
                                    (int16_t)(bx + bw - 12), (int16_t)(by + bh - 1) };
            oe_gfx_rect_t eff_t;
            if (rect_intersect(&tclip, clip, &eff_t)) {
                int tw = oe_gfx_text_width_dir(&oe_font_ui_20, disp, eff_dir);
                int ty = by + (bh - (int)oe_font_ui_20.line_height) / 2;
                int tx = 0;
                int cx = 0;
                if (is_rtl) {
                    // RTL: anchor right edge; if overflowing, keep newest RTL tail visible on the left
                    tx = bx + bw - 14 - tw;
                    if (tw > bw - 34) tx = bx + 20;
                    cx = tx - 4;
                } else {
                    // LTR: anchor left edge; if overflowing, keep newest tail visible on the right
                    tx = bx + 14;
                    if (tw > bw - 34) tx = bx + bw - 20 - tw;
                    cx = tx + tw + 3;
                }
                oe_gfx_draw_text_dir(s, &oe_font_ui_20, tx, ty, disp,
                                     to_rgb(ctx->theme.text_primary), 255, &eff_t, eff_dir);
                // Crisp vertical caret bar (left edge for RTL, right edge for LTR)
                if (cx >= bx + 10 && cx < bx + bw - 10) {
                    for (int cy = by + 11; cy <= by + bh - 11; cy++) {
                        fill_span_clipped(s, cx, cx + 1, cy, c_be, clip);
                    }
                }
            }
        } else {
            const char *ph = (target && target->data.placeholder[0])
                                 ? target->data.placeholder : "TYPE HERE...";
            draw_aligned_text(s, &oe_font_ui_15, bx + 16, by, bw - 32, bh,
                              ph, to_rgb(ctx->theme.text_muted),
                              is_rtl ? OE_UI_TEXT_RIGHT : OE_UI_TEXT_LEFT, clip);
            // Empty-state caret at start edge (right for RTL, left for LTR)
            int cx = is_rtl ? (bx + bw - 14) : (bx + 12);
            for (int cy = by + 11; cy <= by + bh - 11; cy++) {
                fill_span_clipped(s, cx, cx + 1, cy, c_be, clip);
            }
        }
    }

    // 4 Rows of Keys (y = 164..358) — dynamically sized for EN / HE / AR / ES / RU / custom!
    for (int r = 0; r < 4; r++) {
        int cols = oe_ui_kb_row_len_ex(kb->data.kb_lang, kb->data.kb_custom, kb->data.kb_symbols, r);
        for (int c = 0; c < cols; c++) {
            int kx, ky, kw, kh;
            const char *lbl = "";
            oe_ui_kb_get_key_rect_ex(kb->data.kb_lang, kb->data.kb_custom, kb->data.kb_symbols,
                                     r, c, &kx, &ky, &kw, &kh, &lbl);
            oe_gfx_rect_t kr = { (int16_t)kx, (int16_t)ky,
                                 (int16_t)(kx + kw - 1), (int16_t)(ky + kh - 1) };
            oe_gfx_rect_t kc;
            if (!rect_intersect(&kr, clip, &kc)) continue;

            oe_ui_color_t kbg = ctx->theme.bg_card_elevated;
            oe_ui_color_t kbd = ctx->theme.border;
            oe_ui_color_t kfg = ctx->theme.text_primary;
            if (r == 3 && c == 1) {
                // Highlighted Multi-Language Switcher key (EN / עב / ع / ES / RU)
                kbg = dim_color(ctx->theme.primary, 38);
                kbd = ctx->theme.primary;
                kfg = ctx->theme.primary;
            } else if (strcmp(lbl, "OK") == 0) {
                kbg = ctx->theme.success;
                kbd = ctx->theme.success;
                kfg = oe_ui_rgb(0, 0, 0);
            } else if (strcmp(lbl, "DEL") == 0 || strcmp(lbl, "CLR") == 0) {
                kbg = dim_color(ctx->theme.danger, 45);
                kbd = ctx->theme.danger;
            } else if (strcmp(lbl, "123") == 0 || strcmp(lbl, "ABC") == 0) {
                kbg = dim_color(ctx->theme.secondary, 50);
                kbd = ctx->theme.secondary;
            }
            draw_rrect_styled(s, kx, ky, kw, kh, 8, kbg, kbd, true, dither, &kc);
            const oe_bm_font_t *kfont = (r < 3 && (uint8_t)lbl[0] >= 0x80u) ? &oe_font_ui_20 : &oe_font_ui_15;
            draw_aligned_text(s, kfont, kx, ky, kw, kh,
                              lbl, to_rgb(kfg), OE_UI_TEXT_CENTER, &kc);
        }
    }

    // Bottom circular bezel hint
    draw_aligned_text(s, &oe_font_ui_15, 96, 382, 274, 22,
                      is_rtl ? "RTL ACTIVE  |  TAP LANG/OK" : "TAP LANG TO SWITCH  |  OK",
                      to_rgb(ctx->theme.text_muted), OE_UI_TEXT_CENTER, clip);
}

// ============================================================================
// Recursive Widget Paint (Strict Dirty-Rect Clipping)
// ============================================================================
static void paint_widget(const oe_ui_ctx_t *ctx, oe_gfx_surface_t *s,
                         const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    if (!o || !o->in_use || !(o->flags & OE_UI_FLAG_VISIBLE) || (o->flags & OE_UI_FLAG_HIDDEN)) {
        return;
    }
    // Keyboard overlay is painted at the top level in oe_ui_render()
    if (o->type == OE_UI_TYPE_KEYBOARD) return;

    // Modal overlay dims the clipped region behind it before rendering its card
    if (o->type == OE_UI_TYPE_MODAL) {
        dim_surface_region(s, clip);
    }

    const int ext = oe_ui_obj_ext(o);
    oe_gfx_rect_t ob = {
        (int16_t)(o->abs_x - 2 - ext),
        (int16_t)(o->abs_y - 2 - ext),
        (int16_t)(o->abs_x + o->w + 1 + ext),
        (int16_t)(o->abs_y + o->h + 1 + ext),
    };
    oe_gfx_rect_t eff_clip;
    if (o->type != OE_UI_TYPE_SCREEN && !rect_intersect(&ob, clip, &eff_clip)) {
        return; // Completely outside dirty region -> culled!
    }
    if (o->type == OE_UI_TYPE_SCREEN) eff_clip = *clip;

    const bool pressed  = (o->state & OE_UI_STATE_PRESSED) != 0;
    const bool checked  = (o->state & OE_UI_STATE_CHECKED) != 0;
    const bool disabled = (o->state & OE_UI_STATE_DISABLED) != 0;
    const bool focused  = (o->state & OE_UI_STATE_FOCUSED) != 0;
    const oe_bm_font_t *def_font = ctx->default_font ? ctx->default_font : &oe_font_ui_15;
    const oe_bm_font_t *font = o->style.font ? o->style.font : def_font;
    const oe_ui_dither_t dither = oe_ui_resolve_dither(ctx, o);

    switch (o->type) {
        case OE_UI_TYPE_SCREEN:
            // Screen backdrop was already cleared for `clip`
            break;

        case OE_UI_TYPE_CARD:
        case OE_UI_TYPE_MODAL: {
            if (o->style.has_bg || o->style.border_width > 0) {
                oe_ui_color_t bg = o->style.bg_color;
                oe_ui_color_t bd = o->style.border_color;
                draw_bg_rrect(o, s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              bg, bd, o->style.border_width > 0, dither, &eff_clip);
            }
            if (o->data.img_be && o->data.img_w > 0 && o->data.img_h > 0) {
                // Code Review P1-9: blit bound canvas / image buffer (clipped, row memcpy)
                int ix0 = max_i(o->abs_x, eff_clip.x0);
                int ix1 = min_i(o->abs_x + min_i(o->w, o->data.img_w) - 1, eff_clip.x1);
                int iy0 = max_i(o->abs_y, eff_clip.y0);
                int iy1 = min_i(o->abs_y + min_i(o->h, o->data.img_h) - 1, eff_clip.y1);
                if (ix0 < 0) ix0 = 0;
                if (ix1 >= OE_DISP_W) ix1 = OE_DISP_W - 1;
                if (iy0 < 0) iy0 = 0;
                if (iy1 >= s->height) iy1 = s->height - 1;
                if (ix0 <= ix1) {
                    for (int yy = iy0; yy <= iy1; yy++) {
                        const uint16_t *src = &o->data.img_be[(yy - o->abs_y) * o->data.img_w + (ix0 - o->abs_x)];
                        memcpy(&s->px[yy * OE_DISP_W + ix0], src, (size_t)(ix1 - ix0 + 1) * sizeof(uint16_t));
                    }
                }
            }
            if (o->type == OE_UI_TYPE_MODAL && o->data.text[0]) {
                draw_aligned_text(s, &oe_font_ui_20, o->abs_x + 10, o->abs_y + 12,
                                  o->w - 20, 26, o->data.text, to_rgb(ctx->theme.text_primary),
                                  OE_UI_TEXT_CENTER, &eff_clip);
            }
            break;
        }

        case OE_UI_TYPE_LABEL: {
            oe_ui_color_t fg = disabled ? dim_color(o->style.text_color, 45) : o->style.text_color;
            draw_aligned_text_dir(s, font, o->abs_x, o->abs_y, o->w, o->h,
                                  o->data.text, to_rgb(fg), o->style.text_align, &eff_clip,
                                  o->style.text_dir);
            break;
        }

        case OE_UI_TYPE_BUTTON: {
            oe_ui_color_t bg = o->style.bg_color;
            oe_ui_color_t fg = o->style.text_color;
            if (disabled) { bg = dim_color(bg, 35); fg = dim_color(fg, 50); }
            else if (pressed) { bg = dim_color(bg, 72); }
            int inset = pressed ? 1 : 0;
            draw_bg_rrect(o, s, o->abs_x + inset, o->abs_y + inset,
                          o->w - 2 * inset, o->h - 2 * inset, o->style.radius,
                          bg, o->style.border_color, o->style.border_width > 0,
                          dither, &eff_clip);
            if (o->style.text_align == OE_UI_TEXT_CENTER) {
                draw_aligned_text(s, font, o->abs_x, o->abs_y, o->w, o->h,
                                  o->data.text, to_rgb(fg), OE_UI_TEXT_CENTER, &eff_clip);
            } else { // List rows (lv_list), menu items: text inset by the padding
                draw_aligned_text(s, font, o->abs_x + o->style.pad_x, o->abs_y, o->w - 2 * o->style.pad_x, o->h,
                                  o->data.text, to_rgb(fg), o->style.text_align, &eff_clip);
            }
            break;
        }

        case OE_UI_TYPE_SWITCH: {
            float t = o->data.anim_val;
            if (t < 0.0f) t = 0.0f;
            if (t > 1.0f) t = 1.0f;
            oe_ui_color_t track = lerp_uicol(o->style.track_color, o->style.accent_color, t);
            if (disabled) track = dim_color(track, 40);
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->h / 2,
                              track, o->style.border_color, !checked, dither, &eff_clip);
            int r_knob = (o->h / 2) - 4;
            int min_cx = o->abs_x + r_knob + 4;
            int max_cx = o->abs_x + o->w - r_knob - 4;
            int kx = min_cx + (int)roundf((float)(max_cx - min_cx) * t);
            int ky = o->abs_y + o->h / 2;
            draw_disc_clipped(s, kx, ky, r_knob, oe_rgb565_be(255, 255, 255), &eff_clip);
            break;
        }

        case OE_UI_TYPE_CHECKBOX: {
            int box = 24;
            int bx = o->abs_x;
            int by = o->abs_y + (o->h - box) / 2;
            oe_ui_color_t bg = checked ? o->style.accent_color : o->style.track_color;
            draw_rrect_styled(s, bx, by, box, box, 6, bg,
                              checked ? o->style.accent_color : o->style.border_color,
                              true, dither, &eff_clip);
            if (checked) {
                oe_gfx_draw_line_aa_clipped(s, (float)(bx + 5), (float)(by + 12),
                                            (float)(bx + 10), (float)(by + 18), 2.5f, oe_rgb(0, 0, 0),
                                            &eff_clip);
                oe_gfx_draw_line_aa_clipped(s, (float)(bx + 10), (float)(by + 18),
                                            (float)(bx + 19), (float)(by + 7), 2.5f, oe_rgb(0, 0, 0),
                                            &eff_clip);
            }
            draw_aligned_text(s, font, bx + box + 10, o->abs_y, o->w - box - 10, o->h,
                              o->data.text, to_rgb(o->style.text_color), OE_UI_TEXT_LEFT, &eff_clip);
            break;
        }

        case OE_UI_TYPE_DROPDOWN: {
            oe_ui_color_t bg = pressed ? dim_color(o->style.bg_color, 75) : o->style.bg_color;
            oe_ui_color_t bd = o->data.dd_open ? o->style.accent_color : o->style.border_color;
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              bg, bd, true, dither, &eff_clip);
            const char *sel = (o->data.dd_selected < o->data.dd_count)
                                  ? o->data.dd_options[o->data.dd_selected] : "SELECT...";
            draw_aligned_text(s, font, o->abs_x + 12, o->abs_y, o->w - 36, o->h,
                              sel, to_rgb(o->style.text_color), OE_UI_TEXT_LEFT, &eff_clip);
            // Crisp chevron arrow on right edge
            float cx = (float)(o->abs_x + o->w - 18);
            float cy = (float)(o->abs_y + o->h / 2);
            float dy = o->data.dd_open ? -3.5f : 3.5f;
            oe_rgb_t ac = to_rgb(o->style.accent_color);
            oe_gfx_draw_line_aa_clipped(s, cx - 5.0f, cy - dy, cx, cy + dy, 2.0f, ac, &eff_clip);
            oe_gfx_draw_line_aa_clipped(s, cx, cy + dy, cx + 5.0f, cy - dy, 2.0f, ac, &eff_clip);
            break;
        }

        case OE_UI_TYPE_TEXT_INPUT: {
            oe_ui_color_t bg = pressed ? dim_color(o->style.bg_color, 80) : o->style.bg_color;
            oe_ui_color_t bd = focused ? o->style.accent_color : o->style.border_color;
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              bg, bd, true, dither, &eff_clip);
            bool is_rtl = oe_ui_resolve_is_rtl(o, NULL);
            oe_text_dir_t eff_dir = is_rtl ? OE_TEXT_DIR_RTL : OE_TEXT_DIR_LTR;
            oe_ui_text_align_t align = is_rtl ? OE_UI_TEXT_RIGHT : OE_UI_TEXT_LEFT;
            char disp[OE_UI_TEXT_MAX];
            if (o->data.text[0]) {
                format_input_display(o, disp, sizeof(disp));
                oe_gfx_rect_t tclip = {
                    (int16_t)(o->abs_x + 10), o->abs_y,
                    (int16_t)(o->abs_x + o->w - 10), (int16_t)(o->abs_y + o->h - 1)
                };
                oe_gfx_rect_t eff_t;
                if (rect_intersect(&tclip, &eff_clip, &eff_t)) {
                    int pad_l = is_rtl ? 18 : 12;
                    draw_aligned_text_dir(s, font, o->abs_x + pad_l, o->abs_y, o->w - 30, o->h,
                                          disp, to_rgb(o->style.text_color), align, &eff_t, eff_dir);
                }
            } else {
                draw_aligned_text(s, font, o->abs_x + 12, o->abs_y, o->w - 28, o->h,
                                  o->data.placeholder, to_rgb(ctx->theme.text_muted),
                                  align, &eff_clip);
            }
            // Subtle edit caret indicator (left edge for RTL, right edge for LTR)
            int cx = is_rtl ? (o->abs_x + 12) : (o->abs_x + o->w - 14);
            uint16_t c_be = oe_rgb_to_be(to_rgb(focused ? o->style.accent_color : ctx->theme.text_muted));
            for (int cy = o->abs_y + 10; cy <= o->abs_y + o->h - 10; cy++) {
                fill_span_clipped(s, cx, cx + 1, cy, c_be, &eff_clip);
            }
            break;
        }

        case OE_UI_TYPE_SLIDER: {
            int pad = 12;
            int track_h = 10;
            int ty = o->abs_y + (o->h - track_h) / 2;
            int span = o->w - 2 * pad;
            if (span < 4) span = 4;
            float frac = range_frac((float)o->data.value, o->data.min_val, o->data.max_val);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            int fill_w = (int)roundf((float)span * frac);

            draw_rrect_styled(s, o->abs_x + pad, ty, span, track_h, track_h / 2,
                              o->style.track_color, o->style.track_color, false, dither, &eff_clip);
            if (fill_w > 4) {
                draw_rrect_styled(s, o->abs_x + pad, ty, fill_w, track_h, track_h / 2,
                                  o->style.accent_color, o->style.accent_color, false, dither, &eff_clip);
            }
            int kx = o->abs_x + pad + fill_w;
            int ky = o->abs_y + o->h / 2;
            draw_disc_clipped(s, kx, ky, pressed ? 13 : 11, oe_rgb_to_be(to_rgb(o->style.accent_color)), &eff_clip);
            draw_disc_clipped(s, kx, ky, pressed ? 8 : 6, oe_rgb565_be(255, 255, 255), &eff_clip);
            break;
        }

        case OE_UI_TYPE_ARC: {
            float cx = (float)o->abs_x + (float)o->w * 0.5f;
            float cy = (float)o->abs_y + (float)o->h * 0.5f;
            float r_mid = (float)(min_i(o->w, o->h) / 2) - (float)o->data.arc_thickness * 0.6f - 4.0f;
            float s_deg = (float)o->data.arc_start_deg;
            float e_deg = (float)o->data.arc_end_deg;
            float frac = range_frac((float)o->data.value, o->data.min_val, o->data.max_val);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            float cur_deg = s_deg + (e_deg - s_deg) * frac;

            oe_gfx_draw_arc_aa_clipped(s, cx, cy, r_mid, (float)o->data.arc_thickness,
                                       s_deg, e_deg, to_rgb(o->style.track_color),
                                       !(o->data.arc_flat & OE_UI_ARC_FLAT_MAIN), &eff_clip);
            if (cur_deg - s_deg > 1.0f) {
                oe_gfx_draw_arc_aa_clipped(s, cx, cy, r_mid, (float)o->data.arc_thickness,
                                           s_deg, cur_deg, to_rgb(o->style.accent_color),
                                           !(o->data.arc_flat & OE_UI_ARC_FLAT_IND), &eff_clip);
            }
            // Apply Bayer halftone over arc pixels BEFORE drawing crisp white tip + center number
            if (dither != OE_UI_DITHER_NONE) {
                apply_bayer_mask_region(s, o->abs_y, o->h, dither, &eff_clip);
            }
            float rad = cur_deg * 0.0174532925f;
            int kx = (int)roundf(cx + sinf(rad) * r_mid);
            int ky = (int)roundf(cy - cosf(rad) * r_mid);
            draw_disc_clipped(s, kx, ky, pressed ? 9 : 7, oe_rgb565_be(255, 255, 255), &eff_clip);

            char vstr[16];
            snprintf(vstr, sizeof(vstr), "%ld", (long)o->data.value);
            draw_aligned_text(s, o->style.font ? o->style.font : &oe_font_ui_26,
                              o->abs_x, o->abs_y, o->w, o->h,
                              vstr, to_rgb(o->style.text_color), OE_UI_TEXT_CENTER, &eff_clip);
            break;
        }

        case OE_UI_TYPE_BAR: {
            float frac = range_frac(o->data.anim_val, o->data.min_val, o->data.max_val);
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            int fill_w = (int)roundf((float)o->w * frac);
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              o->style.track_color, o->style.track_color, false, dither, &eff_clip);
            if (fill_w >= 4) {
                draw_rrect_styled(s, o->abs_x, o->abs_y, fill_w, o->h, o->style.radius,
                                  o->style.accent_color, o->style.accent_color, false, dither, &eff_clip);
            }
            break;
        }

        case OE_UI_TYPE_ROLLER: {
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              o->style.bg_color, o->style.border_color,
                              o->style.border_width > 0, dither, &eff_clip);
            const oe_bm_font_t *rf = o->style.font ? o->style.font : &oe_font_num_44;
            int tw = oe_gfx_text_width(rf, o->data.text);
            int tx = o->abs_x + (o->w - tw) / 2;
            int ty = o->abs_y + (o->h - (int)rf->line_height) / 2;
            oe_gfx_draw_rolling_digits_clipped(s, rf, tx, ty,
                                               o->data.prev_text, o->data.text, o->data.roll_progress,
                                               to_rgb(o->style.text_color), to_rgb(o->style.bg_color),
                                               true, &eff_clip);
            break;
        }

        case OE_UI_TYPE_CHART: {
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              o->style.bg_color, o->style.border_color,
                              o->style.border_width > 0, dither, &eff_clip);
            int pad = 10;
            int gx0 = o->abs_x + pad;
            int gy_base = o->abs_y + o->h - pad;
            int gw = o->w - 2 * pad;
            int gh = o->h - 2 * pad;
            // Gather all active series (0 = inline, 1..3 = PSRAM ext pool)
            struct {
                const float  *pts;
                uint8_t       count;
                uint8_t       head;
                oe_ui_color_t color;
                bool          is_s0;
            } ser[OE_UI_CHART_MAX_SERIES];
            int n_ser = 0;
            if (o->data.chart_count > 0) {
                ser[n_ser++] = { o->data.chart_pts, o->data.chart_count, o->data.chart_head,
                                 o->style.accent_color, true };
            }
            const oe_ui_chart_ext_t *cext = o->data.chart_ext;
            if (cext && cext->owner == o) {
                for (int k = 0; k < OE_UI_CHART_MAX_SERIES - 1; k++) {
                    const oe_ui_chart_series_t &cs = cext->extra[k];
                    if (cs.used && cs.count > 0) {
                        ser[n_ser++] = { cs.pts, cs.count, cs.head, cs.color, false };
                    }
                }
            }
            if (gw > 8 && gh > 8 && n_ser > 0) {
                float span = o->data.chart_max - o->data.chart_min;
                if (span < 1e-4f) span = 1.0f;
                if (o->data.chart_warn_val >= o->data.chart_min && o->data.chart_warn_val <= o->data.chart_max) {
                    int wy = gy_base - (int)((o->data.chart_warn_val - o->data.chart_min) / span * (float)gh);
                    fill_span_clipped(s, gx0, gx0 + gw - 1, wy, oe_rgb565_be(185, 28, 28), &eff_clip);
                }

                if (o->data.chart_type == OE_UI_CHART_LINE) {
                    // Multi-series anti-aliased line chart
                    for (int si = 0; si < n_ser; si++) {
                        int n = ser[si].count;
                        int start_idx = (ser[si].head - n + OE_UI_CHART_MAX_PTS) % OE_UI_CHART_MAX_PTS;
                        oe_rgb_t col = to_rgb(ser[si].color);
                        float prev_x = 0.0f, prev_y = 0.0f;
                        for (int i = 0; i < n; i++) {
                            float v = ser[si].pts[(start_idx + i) % OE_UI_CHART_MAX_PTS];
                            float frac = (v - o->data.chart_min) / span;
                            if (!(frac > 0.0f)) frac = 0.0f;
                            else if (frac > 1.0f) frac = 1.0f;
                            float px = (float)gx0 + (float)i * (float)(gw - 1) / (float)(OE_UI_CHART_MAX_PTS - 1);
                            float py = (float)gy_base - frac * (float)gh;
                            if (i > 0) {
                                oe_gfx_draw_line_aa_clipped(s, prev_x, prev_y, px, py, 2.0f, col, &eff_clip);
                            } else if (n == 1) {
                                oe_gfx_draw_line_aa_clipped(s, px, py, px + 1.0f, py, 2.0f, col, &eff_clip);
                            }
                            prev_x = px;
                            prev_y = py;
                        }
                    }
                } else {
                    // Bar chart (100% backwards-compatible for 1 series; grouped side-by-side for 2..4)
                    int slot_w = gw / OE_UI_CHART_MAX_PTS;
                    if (slot_w < 2) slot_w = 2;
                    int total_bar_w = (slot_w > 2) ? (slot_w - 2) : 1;
                    int sub_w = (n_ser > 1) ? max_i(1, total_bar_w / n_ser) : total_bar_w;
                    uint16_t warn_hi, warn_lo;
                    dither_pair_for(ctx->theme.danger, &warn_hi, &warn_lo);
                    uint16_t warn_be = oe_rgb_to_be(to_rgb(ctx->theme.danger));
                    bool use_d = (dither == OE_UI_DITHER_BAYER4 || dither == OE_UI_DITHER_BAYER4_GRAD);

                    for (int si = 0; si < n_ser; si++) {
                        int n = ser[si].count;
                        int start_idx = (ser[si].head - n + OE_UI_CHART_MAX_PTS) % OE_UI_CHART_MAX_PTS;
                        uint16_t ok_hi, ok_lo;
                        dither_pair_for(ser[si].color, &ok_hi, &ok_lo);
                        uint16_t ok_be = oe_rgb_to_be(to_rgb(ser[si].color));
                        int x_off = si * sub_w;

                        for (int i = 0; i < n; i++) {
                            float v = ser[si].pts[(start_idx + i) % OE_UI_CHART_MAX_PTS];
                            float frac = (v - o->data.chart_min) / span;
                            if (!(frac > 0.0f)) frac = 0.0f;
                            else if (frac > 1.0f) frac = 1.0f;
                            int bh = (int)(frac * (float)gh);
                            if (bh < 2) bh = 2;
                            int bx = gx0 + i * slot_w + x_off;
                            int bx1 = (n_ser > 1) ? min_i(bx + sub_w - 1, gx0 + gw - 1)
                                                  : min_i(bx + sub_w, gx0 + gw - 1);
                            if (bx > bx1) continue;
                            bool is_warn = (ser[si].is_s0 && v >= o->data.chart_warn_val);
                            int y_top = gy_base - bh;
                            for (int y = y_top; y <= gy_base; y++) {
                                if (use_d) {
                                    int thr = (dither == OE_UI_DITHER_BAYER4_GRAD)
                                                  ? (15 - ((y - y_top) * 12) / max_i(1, bh))
                                                  : 10;
                                    fill_span_bayer_clipped(s, bx, bx1, y,
                                                            is_warn ? warn_hi : ok_hi,
                                                            is_warn ? warn_lo : ok_lo,
                                                            thr, &eff_clip);
                                } else {
                                    fill_span_clipped(s, bx, bx1, y,
                                                      is_warn ? warn_be : ok_be, &eff_clip);
                                }
                            }
                        }
                    }
                }
            }
            break;
        }

        case OE_UI_TYPE_SCROLL:
            if (o->style.has_bg) {
                draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                                  o->style.bg_color, o->style.border_color,
                                  o->style.border_width > 0, dither, &eff_clip);
            }
            break;

        case OE_UI_TYPE_TOAST: {
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius,
                              o->style.bg_color, o->style.border_color, true, dither, &eff_clip);
            draw_aligned_text(s, font, o->abs_x + 12, o->abs_y, o->w - 24, o->h,
                              o->data.text, to_rgb(o->style.text_color), OE_UI_TEXT_CENTER, &eff_clip);
            break;
        }

        case OE_UI_TYPE_KEYBOARD:
            break;

        case OE_UI_TYPE_SPINNER: {
            // Geometry mirrors spinner_r_mid() in oe_ui_core.cpp
            float cx = (float)o->abs_x + (float)o->w * 0.5f;
            float cy = (float)o->abs_y + (float)o->h * 0.5f;
            float th = (float)o->data.spin_thickness;
            float rm = (float)min_i(o->w, o->h) * 0.5f - th * 0.5f - 1.0f;
            if (rm < 1.0f) break;
            ring_aa_clipped(s, cx, cy, rm, th, to_rgb(o->style.track_color), &eff_clip);
            oe_gfx_draw_arc_aa_clipped(s, cx, cy, rm, th, (float)o->data.spin_tail_deg,
                                       (float)o->data.spin_head_deg, to_rgb(o->style.accent_color),
                                       !(o->data.spin_flat & OE_UI_ARC_FLAT_IND), &eff_clip);
            break;
        }

        case OE_UI_TYPE_LED: {
            // Lit core plus a soft glow alpha-blended over whatever is underneath (solid, gradient
            // or image). The read-modify-write covers only the LED's own small box.
            int bright = o->data.value < 0 ? 0 : (o->data.value > 255 ? 255 : (int)o->data.value);
            float glow = (float)(bright - OE_UI_LED_BRIGHT_MIN) /
                         (float)(OE_UI_LED_BRIGHT_MAX - OE_UI_LED_BRIGHT_MIN);
            if (glow < 0.0f) glow = 0.0f;
            oe_ui_color_t black = { 0, 0, 0 };
            oe_ui_color_t core = lerp_uicol(black, o->style.accent_color, (float)bright / 255.0f);
            float cx = (float)o->abs_x + (float)o->w * 0.5f;
            float cy = (float)o->abs_y + (float)o->h * 0.5f;
            float R  = (float)min_i(o->w, o->h) * 0.5f - 1.0f;
            float rc = R * 0.62f;
            if (glow > 0.0f && R > rc + 1.0f) {
                // Alpha falls off with r^2 between the core and the edge (no sqrtf per pixel)
                const float rc2 = rc * rc, R2 = R * R, inv = 1.0f / (R2 - rc2);
                const float a0  = 170.0f * glow;
                int x0 = max_i(eff_clip.x0, (int)floorf(cx - R)), x1 = min_i(eff_clip.x1, (int)ceilf(cx + R));
                int y0 = max_i(eff_clip.y0, (int)floorf(cy - R)), y1 = min_i(eff_clip.y1, (int)ceilf(cy + R));
                y0 = max_i(y0, 0); y1 = min_i(y1, s->height - 1);
                x0 = max_i(x0, 0); x1 = min_i(x1, OE_DISP_W - 1);
                for (int y = y0; y <= y1; y++) {
                    float dy = (float)y + 0.5f - cy, dy2 = dy * dy;
                    uint16_t *row = &s->px[y * OE_DISP_W];
                    for (int x = x0; x <= x1; x++) {
                        float dx = (float)x + 0.5f - cx;
                        float r2 = dx * dx + dy2;
                        if (r2 >= R2 || r2 <= rc2) continue;
                        float f = 1.0f - (r2 - rc2) * inv;
                        int a = (int)(a0 * f * f);
                        if (a <= 0) continue;
                        uint16_t d = (uint16_t)((row[x] >> 8) | (row[x] << 8)); // BE -> native 565
                        int dr = (d >> 11) & 31, dg = (d >> 5) & 63, db = d & 31;
                        int sr = core.r >> 3, sg = core.g >> 2, sb = core.b >> 3;
                        dr += ((sr - dr) * a) >> 8;
                        dg += ((sg - dg) * a) >> 8;
                        db += ((sb - db) * a) >> 8;
                        uint16_t v = (uint16_t)((dr << 11) | (dg << 5) | db);
                        row[x] = (uint16_t)((v >> 8) | (v << 8));
                    }
                }
                oe_gfx_mark_dirty(s, x0, y0, x1, y1);
            }
            disc_aa_clipped(s, cx, cy, rc, to_rgb(core), &eff_clip);
            break;
        }

        case OE_UI_TYPE_PICKER:
            draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius, o->style.bg_color,
                              o->style.border_color, o->style.border_width > 0, dither, &eff_clip);
            if (oe_ui_picker_ops) oe_ui_picker_ops->paint(s, o, &eff_clip);
            break;

        case OE_UI_TYPE_SCALE:
            if (oe_ui_scale_paint_hook) oe_ui_scale_paint_hook(s, o, &eff_clip);
            break;

        case OE_UI_TYPE_BTNMATRIX:
        case OE_UI_TYPE_SPINBOX:
        case OE_UI_TYPE_TABLE:
            if (o->style.has_bg || o->style.border_width > 0)
                draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius, o->style.bg_color,
                                  o->style.border_color, o->style.border_width > 0, dither, &eff_clip);
            if (oe_ui_grid_ops) oe_ui_grid_ops->paint(s, o, &eff_clip);
            break;

        case OE_UI_TYPE_CALENDAR:
        case OE_UI_TYPE_QRCODE:
        case OE_UI_TYPE_SPANGROUP:
        case OE_UI_TYPE_GIF:
            if (o->style.has_bg || o->style.border_width > 0)
                draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius, o->style.bg_color,
                                  o->style.border_color, o->style.border_width > 0, dither, &eff_clip);
            if (oe_ui_p3_ops && oe_ui_p3_ops->paint) oe_ui_p3_ops->paint(s, o, &eff_clip);
            break;

        case OE_UI_TYPE_TILEVIEW: // A container: optional background, tiles paint themselves
            if (o->style.has_bg)
                draw_rrect_styled(s, o->abs_x, o->abs_y, o->w, o->h, o->style.radius, o->style.bg_color,
                                  o->style.border_color, o->style.border_width > 0, dither, &eff_clip);
            break;

        case OE_UI_TYPE_IMAGE:
        case OE_UI_TYPE_IMGBTN:
            if (oe_ui_img_ops) oe_ui_img_ops->paint(s, o, &eff_clip);
            break;

        case OE_UI_TYPE_LINE: {
            const oe_ui_point_t *p = o->data.line_pts;
            uint16_t n = o->data.line_count;
            if (!p || n == 0) break;
            float th = (float)o->data.line_width;
            oe_rgb_t col = to_rgb(o->style.accent_color);
            float ox = (float)o->abs_x, oy = (float)o->abs_y;
            float hmax = (float)(o->h - 1);
            auto py = [&](int32_t y) { return o->data.line_y_invert ? oy + hmax - (float)y : oy + (float)y; };
            if (n == 1) {
                oe_gfx_draw_line_aa_clipped(s, ox + (float)p[0].x, py(p[0].y), ox + (float)p[0].x,
                                            py(p[0].y), th, col, &eff_clip);
                break;
            }
            // Joints are always round (a continuous stroke); line_rounded only shapes the two ends
            const bool rnd = o->data.line_round;
            for (uint16_t i = 0; i + 1 < n; i++) {
                oe_gfx_draw_line_aa_caps(s, ox + (float)p[i].x, py(p[i].y), ox + (float)p[i + 1].x,
                                         py(p[i + 1].y), th, col, rnd || i > 0, rnd || i + 2 < n,
                                         &eff_clip);
            }
            break;
        }
    }

    // Paint children clipped to scroll viewport if OE_UI_FLAG_CLIP_CHILD is set
    oe_gfx_rect_t child_clip = *clip;
    if (o->flags & OE_UI_FLAG_CLIP_CHILD) {
        oe_gfx_rect_t inner = {
            o->abs_x, o->abs_y,
            (int16_t)(o->abs_x + o->w - 1),
            (int16_t)(o->abs_y + o->h - 1),
        };
        if (!rect_intersect(&inner, clip, &child_clip)) return;
    }

    for (uint8_t i = 0; i < o->child_count; i++) {
        const oe_ui_obj_t *ch = o->children[i];
        const oe_gfx_rect_t *cc = (ch->type == OE_UI_TYPE_MODAL || ch->type == OE_UI_TYPE_TOAST)
                                      ? clip : &child_clip;
        paint_widget(ctx, s, ch, cc);
    }

    // Scrollbar indicator pill on right edge of OE_UI_TYPE_SCROLL when scrollable
    if (o->type == OE_UI_TYPE_SCROLL && o->data.content_h > o->h) {
        float ratio = (float)o->h / (float)o->data.content_h;
        int thumb_h = max_i(22, (int)((float)(o->h - 16) * ratio));
        float max_s = (float)(o->data.content_h - o->h);
        float frac  = (max_s > 0.0f) ? (o->data.scroll_y / max_s) : 0.0f;
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        int thumb_y = o->abs_y + 8 + (int)((float)(o->h - 16 - thumb_h) * frac);
        draw_rrect_styled(s, o->abs_x + o->w - 6, thumb_y, 4, thumb_h, 2,
                          oe_ui_hex(0x475569), oe_ui_hex(0x475569), false,
                          OE_UI_DITHER_NONE, &eff_clip);
    }
}

// Screen background for `r`: solid bg colour, or the screen's gradient
static void paint_backdrop(const oe_ui_ctx_t *ctx, oe_gfx_surface_t *s, const oe_gfx_rect_t *r,
                           uint16_t bg_be) {
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
    const oe_ui_obj_t *scr = ctx->active_screen;
    oe_ui_grad_t tmp;
    const oe_ui_grad_t *g = obj_grad(scr, scr->style.bg_color, &tmp);
    if (g) {
        oe_ui_grad_fill_rrect(s, g, 0, 0, OE_DISP_W, s->height, 0, scr->style.bg_color, false, r);
        return;
    }
#else
    (void)ctx;
#endif
    for (int y = r->y0; y <= r->y1; y++) fill_span_clipped(s, r->x0, r->x1, y, bg_be, r);
}

// Paint one screen-space rectangle completely: background + widget tree (or keyboard overlay)
static void paint_region(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s, const oe_gfx_rect_t *r,
                         bool kb_open, bool dd_open, uint16_t bg_be) {
    if (kb_open) {
        paint_keyboard_overlay(ctx, s, ctx->active_keyboard, r);
    } else {
        paint_backdrop(ctx, s, r, bg_be);
        paint_widget(ctx, s, ctx->active_screen, r);
        if (dd_open) paint_dropdown_popup(ctx, s, ctx->active_dropdown, r);
    }
    oe_gfx_mark_dirty(s, r->x0, r->y0, r->x1, r->y1);
}

void oe_ui_paint_rect(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s, const oe_gfx_rect_t *r) {
    if (!ctx || !s || !s->px || !r || !ctx->active_screen) return;
    oe_ui_update_layout(ctx);
    bool kb_open = (ctx->active_keyboard && ctx->active_keyboard->in_use &&
                    (ctx->active_keyboard->flags & OE_UI_FLAG_VISIBLE) &&
                    !(ctx->active_keyboard->flags & OE_UI_FLAG_HIDDEN));
    bool dd_open = (ctx->active_dropdown && ctx->active_dropdown->data.dd_open);
    uint16_t bg_be = oe_rgb_to_be(to_rgb(ctx->active_screen->style.bg_color));
    paint_region(ctx, s, r, kb_open, dd_open, bg_be);
}

static void rect_union(oe_gfx_rect_t *a, const oe_gfx_rect_t &b) {
    if (b.x0 < a->x0) a->x0 = b.x0;
    if (b.y0 < a->y0) a->y0 = b.y0;
    if (b.x1 > a->x1) a->x1 = b.x1;
    if (b.y1 > a->y1) a->y1 = b.y1;
}

static void band_start(oe_ui_ctx_t *ctx, const oe_gfx_rect_t &r) {
    ctx->band_active = true;
    ctx->band_next_y = (int16_t)(r.y0 & ~1); // CO5300 2-px row alignment
    ctx->band_y_end  = r.y1;
    ctx->band_x0     = r.x0;
    ctx->band_x1     = r.x1;
}

// Queue `r` for banded painting. Rows the current cycle has not reached yet join it; rows it
// has already painted wait for the next cycle, so continuous invalidation never restarts the
// bands from the top (which would starve the bottom rows).
static void band_add(oe_ui_ctx_t *ctx, oe_gfx_rect_t r) {
    if (!ctx->band_active) {
        band_start(ctx, r);
        return;
    }
    if (r.y1 >= ctx->band_next_y) {
        if (r.x0 < ctx->band_x0) ctx->band_x0 = r.x0;
        if (r.x1 > ctx->band_x1) ctx->band_x1 = r.x1;
        if (r.y1 > ctx->band_y_end) ctx->band_y_end = r.y1;
    }
    if (r.y0 < ctx->band_next_y) {
        oe_gfx_rect_t above = r;
        if (above.y1 >= ctx->band_next_y) above.y1 = (int16_t)(ctx->band_next_y - 1);
        if (ctx->band_pend_valid) rect_union(&ctx->band_pend, above);
        else                      ctx->band_pend = above;
        ctx->band_pend_valid = true;
    }
}

// Extra paint cost, in plain-pixel equivalents, of the region (x0..x1, y0..y1): transformed images
// cost several plain pixels each, so a band holding one gets fewer rows (more, smaller bands)
static long band_extra_cost(const oe_ui_ctx_t *ctx, int x0, int y0, int x1, int y1) {
    long extra = 0;
    bool dimmed = false;
    for (int i = 0; i < OE_UI_MAX_OBJECTS; i++) {
        const oe_ui_obj_t *o = &ctx->pool[i];
        if (!o->in_use) continue;
        if (o->type == OE_UI_TYPE_MODAL && !dimmed && o->parent == ctx->active_screen &&
            (o->flags & OE_UI_FLAG_VISIBLE) && !(o->flags & OE_UI_FLAG_HIDDEN)) {
            // A visible modal dims everything behind it: a PSRAM read-modify-write of every
            // band pixel on top of painting it (BLACKMAGIC #32)
            dimmed = true;
            extra += (long)(x1 - x0 + 1) * (y1 - y0 + 1) * OE_UI_MODAL_DIM_COST;
        }
        int wgt = 0;
        if (o->type == OE_UI_TYPE_IMAGE) {
            wgt = oe_ui_img_ops ? oe_ui_img_ops->weight(o) - 1 : 0; // Surcharge over a band pixel
        }
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
        else if (o->style.grad && o->type != OE_UI_TYPE_SCREEN) {
            // A radial / conical gradient fill costs like the screen's (oe_ui_grad_extra_bands):
            // tiles and cards with one would otherwise blow the band (BLACKMAGIC #33)
            wgt = oe_ui_grad_extra_bands(o->style.grad);
        }
#endif
        if (wgt <= 0) continue;
        bool shown = true, on_screen = false;
        for (const oe_ui_obj_t *p = o; p; p = p->parent) {
            if (!(p->flags & OE_UI_FLAG_VISIBLE) || (p->flags & OE_UI_FLAG_HIDDEN)) { shown = false; break; }
            if (p == ctx->active_screen) { on_screen = true; break; }
        }
        if (!shown || !on_screen) continue;
        int e = oe_ui_obj_ext(o);
        int ox0 = max_i(x0, o->abs_x - e), ox1 = min_i(x1, o->abs_x + o->w - 1 + e);
        int oy0 = max_i(y0, o->abs_y - e), oy1 = min_i(y1, o->abs_y + o->h - 1 + e);
        if (ox0 > ox1 || oy0 > oy1) continue;
        extra += (long)(ox1 - ox0 + 1) * (oy1 - oy0 + 1) * wgt;
    }
    return extra;
}

static bool render_impl(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s, bool budgeted) {
    if (!ctx || !s || !s->px || !ctx->active_screen) return false;
    oe_ui_update_layout(ctx);

    oe_dirty_state_t st = oe_dirty_get_state(&ctx->dirty);
    if (st == OE_DIRTY_CLEAN && !ctx->band_active) {
        return false; // 0-frame idle law! Zero CPU paint, zero SPI push!
    }

    bool kb_open = (ctx->active_keyboard &&
                    ctx->active_keyboard->in_use &&
                    (ctx->active_keyboard->flags & OE_UI_FLAG_VISIBLE) &&
                    !(ctx->active_keyboard->flags & OE_UI_FLAG_HIDDEN));
    bool dd_open = (ctx->active_dropdown && ctx->active_dropdown->data.dd_open);

    oe_rgb_t bg = to_rgb(ctx->active_screen->style.bg_color);
    uint16_t bg_be = oe_rgb_to_be(bg);

    int bands = OE_UI_FULL_REPAINT_BANDS;
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
    if (budgeted) bands += oe_ui_grad_extra_bands(ctx->active_screen->style.grad); // M5
#endif
    const int band_rows = (((s->height + bands - 1) / bands) + 1) & ~1;
    const long band_px  = (long)OE_DISP_W * band_rows; // Per-frame paint budget

    if (st == OE_DIRTY_FULL && !budgeted) {
        oe_gfx_rect_t full = { 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(s->height - 1) };
        if (kb_open) {
            paint_keyboard_overlay(ctx, s, ctx->active_keyboard, &full);
        } else {
            paint_backdrop(ctx, s, &full, bg_be);
            paint_widget(ctx, s, ctx->active_screen, &full);
            if (dd_open) paint_dropdown_popup(ctx, s, ctx->active_dropdown, &full);
        }
        oe_gfx_mark_full(s);
        ctx->band_active     = false; // A complete repaint supersedes any banded one in progress
        ctx->band_pend_valid = false;
    } else {
        if (st == OE_DIRTY_FULL) {
            band_add(ctx, oe_gfx_rect_t{ 0, 0, (int16_t)(OE_DISP_W - 1), (int16_t)(s->height - 1) });
        } else if (st == OE_DIRTY_RECTS) {
            long px = 0;
            oe_gfx_rect_t box = ctx->dirty.rects[0];
            for (int i = 0; i < ctx->dirty.count; i++) {
                const oe_gfx_rect_t &r = ctx->dirty.rects[i];
                px += (long)(r.x1 - r.x0 + 1) * (r.y1 - r.y0 + 1);
                rect_union(&box, r);
            }
            long cost = px + (budgeted ? band_extra_cost(ctx, box.x0, box.y0, box.x1, box.y1) : 0);
            if (budgeted && cost > band_px) {
                band_add(ctx, box); // Too big for one frame (e.g. a moved list or transformed image): band it
            } else if (budgeted && ctx->band_active) {
                // A band cycle is running: painting these beside this frame's band would let the
                // flush merge both into one rect taller than the band (T76). Rows the cycle has
                // not reached join it; rows it already passed wait for the next cycle.
                for (int i = 0; i < ctx->dirty.count; i++) band_add(ctx, ctx->dirty.rects[i]);
            } else {
                // Paint ONLY each dirty rectangle (zero full-frame PSRAM clear!)
                for (int i = 0; i < ctx->dirty.count; i++) {
                    oe_gfx_rect_t dr = ctx->dirty.rects[i];
                    paint_region(ctx, s, &dr, kb_open, dd_open, bg_be);
                }
            }
        }
        while (ctx->band_active) {
            // Same pixel budget per band whatever the region's width
            int w    = ctx->band_x1 - ctx->band_x0 + 1;
            int rows = (w >= OE_DISP_W) ? band_rows : (int)((band_px / w + 1) & ~1);
            int y0   = ctx->band_next_y;
            if (budgeted) { // Costly content (transformed images): shrink the band until it fits
                while (rows > 8 && (long)w * rows + band_extra_cost(ctx, ctx->band_x0, y0, ctx->band_x1,
                                                                    y0 + rows - 1) > band_px) {
                    rows = ((rows * 3) / 4 + 1) & ~1;
                }
            }
            int y1   = y0 + rows - 1;
            if (!budgeted || y1 >= ctx->band_y_end) y1 = ctx->band_y_end; // Complete mode: the rest
            oe_gfx_rect_t band = { ctx->band_x0, (int16_t)y0, ctx->band_x1, (int16_t)y1 };
            paint_region(ctx, s, &band, kb_open, dd_open, bg_be);
            ctx->band_next_y = (int16_t)(y1 + 1);
            if (ctx->band_next_y > ctx->band_y_end) {
                ctx->band_active = false;
                if (ctx->band_pend_valid) { // Next cycle: what became dirty above the bands
                    ctx->band_pend_valid = false;
                    band_start(ctx, ctx->band_pend);
                }
            }
            if (budgeted) break; // One band per frame
        }
    }

    oe_dirty_clear(&ctx->dirty);
    return oe_gfx_is_dirty(s) || ctx->band_active;
}

// Install the text measurer used by layout for content-sized labels (any app that renders)
static const bool s_measure_installed = (oe_ui_text_width_fn = oe_gfx_text_width, true);

bool oe_ui_render(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s) {
    (void)s_measure_installed;
    return render_impl(ctx, s, false);
}

bool oe_ui_render_budgeted(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s) {
    return render_impl(ctx, s, true);
}

bool oe_ui_render_pending(const oe_ui_ctx_t *ctx) {
    return ctx && ctx->band_active;
}

void oe_ui_render_complete(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s) {
    if (!ctx || !s) return;
    render_impl(ctx, s, false);   // Paints pending dirty rects + all remaining band rows
}

bool oe_ui_step_and_render(oe_ui_ctx_t *ctx,
                           oe_gfx_surface_t *s,
                           const oe_touch_sample_t *tp,
                           int64_t now_us,
                           float dt_s) {
    if (!ctx || !s) return false;
    ctx->now_us = now_us;
    if (tp) oe_ui_process_input(ctx, tp, now_us);
    bool animating = oe_ui_tick_anims(ctx, now_us, dt_s);
    // LVGL Pro parity M1/M2: extension work (subject notifications, ...) runs once per frame after
    // input and anims, so a slider drag or an anim that sets a subject is delivered to every bound
    // widget and rendered in this same frame.
    bool hook_busy = ctx->on_frame ? ctx->on_frame(ctx, now_us, ctx->on_frame_ctx) : false;
    // SM-17: a tileview swipe composites from the front and back surfaces instead of rendering
    if (oe_ui_tile_ops && ctx->swipe.obj && oe_ui_tile_ops->frame(ctx, s)) return true;
    bool drew = oe_ui_render_budgeted(ctx, s);
    // Keep the caller's frame loop awake while anything is pending (e.g. an animation still in
    // its delay draws nothing yet). With nothing pending this returns false: 0-frame idle.
    return drew || animating || hook_busy;
}

void oe_ui_render_screen_full(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen, oe_gfx_surface_t *s) {
    if (!ctx || !screen || !s) return;
    oe_ui_obj_t *prev = ctx->active_screen;
    ctx->active_screen = screen;
    ctx->layout_dirty  = true;
    oe_ui_update_layout(ctx);
    oe_dirty_mark_full(&ctx->dirty);
    oe_ui_render(ctx, s);
    ctx->active_screen = prev;
}
