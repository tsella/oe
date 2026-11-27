// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 2, M3: scale (LVGL 9 lv_scale) with LVGL 8 lv_meter indicators.
//
// One widget draws round (inner / outer) and linear (top / bottom / left / right) scales: a main
// line or arc, minor and major ticks, labels, value sections with their own look, and meter
// indicators (arc bands, tick recolouring, needle lines). Geometry is per tick, never per pixel:
// the pixels come from the clipped AA arc / line / text primitives.
//
// The renderer reaches this file through oe_ui_scale_paint_hook, set by oe_ui_scale_create(), so
// an app without scales links none of it.
#include "oe_ui.h"
#include "oe_fonts.h"
#include "oe_ui_props.h"

#include <math.h>
#include <stdio.h>
#include <string.h>


namespace {


inline oe_rgb_t rgb(oe_ui_color_t c) { return oe_rgb(c.r, c.g, c.b); }

inline bool is_round(const oe_ui_obj_t *o) {
    return o->data.sc_mode == OE_UI_SCALE_ROUND_INNER || o->data.sc_mode == OE_UI_SCALE_ROUND_OUTER;
}

inline const oe_bm_font_t *font_of(const oe_ui_obj_t *o) {
    return o->style.font ? o->style.font : &oe_font_ui_15;
}

inline oe_ui_scale_ext_t *ext_of(const oe_ui_obj_t *o) { return oe_ui_scale_ext(o, false); }

// Fraction of the range for `v`, 0..1 (clamped)
inline float frac_of(const oe_ui_obj_t *o, int32_t v) {
    int32_t lo = o->data.min_val, hi = o->data.max_val;
    if (hi == lo) return 0.0f;
    float f = (float)((int64_t)v - (int64_t)lo) / (float)((int64_t)hi - (int64_t)lo);
    return f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
}

struct Geo {
    // Round
    float cx, cy, r_arc;      // Main arc centre line radius
    float r_tick0;            // Ticks run from r_tick0 by +len * dir
    int   dir;                // -1: inward (INNER), +1: outward (OUTER)
    float r_label;            // Label centres
    // Linear
    float ax0, ay0, ax1, ay1; // Main line from the min value to the max value
    float nx, ny;             // Unit normal toward the ticks and labels
};

Geo geo(const oe_ui_obj_t *o) {
    Geo g{};
    const oe_ui_data_t &d = o->data;
    const float fh = (float)font_of(o)->line_height;
    const float mw = (float)d.sc_main_w;
    if (is_round(o)) {
        g.cx = (float)o->abs_x + (float)o->w * 0.5f;
        g.cy = (float)o->abs_y + (float)o->h * 0.5f;
        float r_out = (float)(o->w < o->h ? o->w : o->h) * 0.5f - 1.0f;
        if (d.sc_mode == OE_UI_SCALE_ROUND_INNER) {
            g.r_arc   = r_out - mw * 0.5f;
            g.r_tick0 = r_out;
            g.dir     = -1;
            g.r_label = r_out - (float)d.sc_major_len - (float)d.sc_label_gap - fh * 0.5f - 1.0f;
        } else {
            g.r_label = r_out - fh * 0.5f;
            float tick_end = d.sc_labels ? g.r_label - fh * 0.5f - (float)d.sc_label_gap : r_out;
            g.r_tick0 = tick_end - (float)d.sc_major_len;
            g.r_arc   = g.r_tick0 - mw * 0.5f;
            g.dir     = +1;
        }
        return g;
    }
    const float pad = 1.0f + (float)(d.sc_major_w > d.sc_main_w ? d.sc_major_w : d.sc_main_w) * 0.5f;
    const float x0 = (float)o->abs_x, y0 = (float)o->abs_y;
    const float x1 = x0 + (float)o->w - 1.0f, y1 = y0 + (float)o->h - 1.0f;
    switch (d.sc_mode) {
        case OE_UI_SCALE_HORIZONTAL_TOP: // Line along the bottom, ticks up
            g.ax0 = x0 + pad; g.ax1 = x1 - pad; g.ay0 = g.ay1 = y1 - mw * 0.5f; g.nx = 0; g.ny = -1;
            break;
        case OE_UI_SCALE_VERTICAL_LEFT:  // Line along the right edge, ticks left, min at the bottom
            g.ax0 = g.ax1 = x1 - mw * 0.5f; g.ay0 = y1 - pad; g.ay1 = y0 + pad; g.nx = -1; g.ny = 0;
            break;
        case OE_UI_SCALE_VERTICAL_RIGHT: // Line along the left edge, ticks right
            g.ax0 = g.ax1 = x0 + mw * 0.5f; g.ay0 = y1 - pad; g.ay1 = y0 + pad; g.nx = 1; g.ny = 0;
            break;
        default:                         // HORIZONTAL_BOTTOM: line along the top, ticks down
            g.ax0 = x0 + pad; g.ax1 = x1 - pad; g.ay0 = g.ay1 = y0 + mw * 0.5f; g.nx = 0; g.ny = 1;
            break;
    }
    return g;
}

inline float angle_of(const oe_ui_obj_t *o, int32_t v) { // LVGL degrees (0 = 3 o'clock, clockwise)
    return (float)o->data.sc_rot + frac_of(o, v) * (float)o->data.sc_angle;
}

// Point at value v, `off` px along the tick direction from the main line / tick origin
void at(const oe_ui_obj_t *o, const Geo &g, int32_t v, float r_or_off, float *x, float *y) {
    if (is_round(o)) {
        float a = angle_of(o, v) * 0.0174532925f;
        *x = g.cx + cosf(a) * r_or_off;
        *y = g.cy + sinf(a) * r_or_off;
    } else {
        float f = frac_of(o, v);
        *x = g.ax0 + (g.ax1 - g.ax0) * f + g.nx * r_or_off;
        *y = g.ay0 + (g.ay1 - g.ay0) * f + g.ny * r_or_off;
    }
}

const oe_ui_scale_section_t *section_at(const oe_ui_scale_ext_t *e, int32_t v) {
    if (!e) return NULL;
    for (int i = 0; i < e->n_sec; i++)
        if (v >= e->sec[i].min && v <= e->sec[i].max) return &e->sec[i];
    return NULL;
}

oe_ui_color_t lerp_col(oe_ui_color_t a, oe_ui_color_t b, float t) {
    oe_ui_color_t c = { (uint8_t)(a.r + (b.r - a.r) * t), (uint8_t)(a.g + (b.g - a.g) * t),
                        (uint8_t)(a.b + (b.b - a.b) * t) };
    return c;
}

// Main line / arc over [v0, v1] with colour and width
void main_span(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const Geo &g, int32_t v0, int32_t v1,
               oe_ui_color_t col, int width, const oe_gfx_rect_t *clip) {
    if (width <= 0 || v1 < v0) return;
    if (is_round(o)) {
        float a0 = angle_of(o, v0) + 90.0f, a1 = angle_of(o, v1) + 90.0f; // Arc API: from 12 o'clock
        if (a1 - a0 < 0.05f) return;
        oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, g.r_arc, (float)width, a0, a1, rgb(col), false, clip);
    } else {
        float x0, y0, x1, y1;
        at(o, g, v0, 0, &x0, &y0);
        at(o, g, v1, 0, &x1, &y1);
        oe_gfx_draw_line_aa_caps(s, x0, y0, x1, y1, (float)width, rgb(col), false, false, clip);
    }
}

void paint(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    oe_gfx_surface_t *s = (oe_gfx_surface_t *)surface;
    const oe_ui_data_t &d = o->data;
    const oe_ui_scale_ext_t *e = ext_of(o);
    const Geo g = geo(o);
    const bool round = is_round(o);
    const int32_t lo = d.min_val, hi = d.max_val;

    // 0. Round background (cards, LVGL 8 meters): filled disc + border, as two half rings
    if (round && o->style.has_bg) {
        float R = (float)(o->w < o->h ? o->w : o->h) * 0.5f;
        oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, R * 0.5f, R, 0.0f, 180.0f, rgb(o->style.bg_color), false, clip);
        oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, R * 0.5f, R, 180.0f, 360.0f, rgb(o->style.bg_color), false, clip);
        if (o->style.border_width) {
            float bw = (float)o->style.border_width, rm = R - bw * 0.5f;
            oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, rm, bw, 0.0f, 180.0f, rgb(o->style.border_color), false, clip);
            oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, rm, bw, 180.0f, 360.0f, rgb(o->style.border_color), false, clip);
        }
    }
    // 1. Main line / arc, then each section's span over it
    main_span(s, o, g, lo, hi, o->style.track_color, d.sc_main_w, clip);
    if (e)
        for (int i = 0; i < e->n_sec; i++) {
            const oe_ui_scale_section_t &sc = e->sec[i];
            int32_t a = sc.min > lo ? sc.min : lo, b = sc.max < hi ? sc.max : hi;
            if (sc.has_main_color || sc.main_width)
                main_span(s, o, g, a, b, sc.has_main_color ? sc.main_color : o->style.track_color,
                          sc.main_width ? sc.main_width : d.sc_main_w, clip);
        }
    // 2. Meter arc bands
    if (e && round)
        for (int i = 0; i < e->n_ind; i++) {
            const oe_ui_scale_ind_t &in = e->ind[i];
            if (in.type != OE_UI_SCALE_IND_ARC || in.width == 0) continue;
            int32_t a = in.start < in.end ? in.start : in.end, b = in.start < in.end ? in.end : in.start;
            float a0 = angle_of(o, a) + 90.0f, a1 = angle_of(o, b) + 90.0f;
            if (a1 - a0 < 0.05f) continue;
            // Outer edge on the main arc's outer edge, moved by r_mod (LVGL 8 meter arcs)
            float r = g.r_arc + (float)d.sc_main_w * 0.5f + (float)in.r_mod - (float)in.width * 0.5f;
            oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, r, (float)in.width, a0, a1, rgb(in.color), false, clip);
        }
    // 3. Ticks (per tick: section look, meter tick recolouring) and labels on the major ones
    const int n = d.sc_ticks < 2 ? 2 : d.sc_ticks;
    const oe_bm_font_t *f = font_of(o);
    int major_idx = 0;
    for (int k = 0; k < n; k++) {
        const int32_t v = (int32_t)((int64_t)lo + (((int64_t)hi - (int64_t)lo) * k) / (n - 1)); // Per tick
        const bool major = d.sc_major_every && (k % d.sc_major_every) == 0;
        const oe_ui_scale_section_t *sec = section_at(e, v);
        oe_ui_color_t col = major ? o->style.accent_color : d.sc_minor_col;
        int width = major ? d.sc_major_w : d.sc_minor_w;
        const int len = major ? d.sc_major_len : d.sc_minor_len;
        if (sec) {
            if (major && sec->has_major_color) col = sec->major_color;
            if (!major && sec->has_minor_color) col = sec->minor_color;
            if (major && sec->major_width) width = sec->major_width;
            if (!major && sec->minor_width) width = sec->minor_width;
        }
        if (e)
            for (int i = 0; i < e->n_ind; i++) {
                const oe_ui_scale_ind_t &in = e->ind[i];
                if (in.type != OE_UI_SCALE_IND_TICK_COLOR || v < in.start || v > in.end) continue;
                float t = in.local ? (in.end > in.start ? (float)((int64_t)v - (int64_t)in.start) / (float)((int64_t)in.end - (int64_t)in.start) : 0.0f)
                                   : frac_of(o, v);
                col = lerp_col(in.color, in.color_end, t);
                width += in.width;
            }
        if (width > 0 && len > 0) {
            float x0, y0, x1, y1;
            if (round) {
                at(o, g, v, g.r_tick0, &x0, &y0);
                at(o, g, v, g.r_tick0 + (float)(g.dir * len), &x1, &y1);
            } else {
                float base = (float)d.sc_main_w * 0.5f;
                at(o, g, v, base, &x0, &y0);
                at(o, g, v, base + (float)len, &x1, &y1);
            }
            oe_gfx_draw_line_aa_caps(s, x0, y0, x1, y1, (float)width, rgb(col), false, false, clip);
        }
        if (major && d.sc_labels) {
            char buf[16];
            const char *txt = buf;
            if (d.sc_text) {
                txt = NULL;
                for (int j = 0; j <= major_idx; j++) // Stop at the array's NULL terminator
                    if (!d.sc_text[j]) { txt = NULL; break; } else if (j == major_idx) txt = d.sc_text[j];
            } else {
                snprintf(buf, sizeof(buf), "%ld", (long)v);
            }
            if (txt && *txt) {
                const int tw = oe_gfx_text_width(f, txt), th = f->line_height;
                float lx, ly;
                if (round) {
                    at(o, g, v, g.r_label, &lx, &ly);
                } else {
                    // Past the major tick, plus half the label's extent along the tick direction
                    float half = g.nx != 0.0f ? (float)tw * 0.5f : (float)th * 0.5f;
                    at(o, g, v, (float)d.sc_main_w * 0.5f + (float)d.sc_major_len + (float)d.sc_label_gap + half, &lx, &ly);
                }
                oe_ui_color_t lc = (sec && sec->has_label_color) ? sec->label_color : o->style.text_color;
                oe_gfx_draw_text_clipped(s, f, (int)lroundf(lx - (float)tw * 0.5f), (int)lroundf(ly - (float)th * 0.5f),
                                         txt, rgb(lc), 255, clip);
            }
            major_idx++;
        } else if (major) {
            major_idx++;
        }
    }
    // 4. Meter needle lines (round), from the centre
    if (e && round)
        for (int i = 0; i < e->n_ind; i++) {
            const oe_ui_scale_ind_t &in = e->ind[i];
            if (in.type != OE_UI_SCALE_IND_NEEDLE_LINE) continue;
            float x, y;
            at(o, g, in.end, g.r_arc + (float)in.r_mod, &x, &y);
            oe_gfx_draw_line_aa_caps(s, g.cx, g.cy, x, y, (float)(in.width ? in.width : 1), rgb(in.color),
                                     true, true, clip);
        }
    if (round && d.sc_cap) { // Needle pivot cap
        oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, 3.0f, 6.0f, 0.0f, 180.0f, rgb(o->style.text_color), false, clip);
        oe_gfx_draw_arc_aa_clipped(s, g.cx, g.cy, 3.0f, 6.0f, 180.0f, 360.0f, rgb(o->style.text_color), false, clip);
    }
}

void grow(oe_gfx_rect_t *r, float x, float y) {
    int ix0 = (int)floorf(x), iy0 = (int)floorf(y), ix1 = (int)ceilf(x), iy1 = (int)ceilf(y);
    if (ix0 < r->x0) r->x0 = (int16_t)ix0;
    if (iy0 < r->y0) r->y0 = (int16_t)iy0;
    if (ix1 > r->x1) r->x1 = (int16_t)ix1;
    if (iy1 > r->y1) r->y1 = (int16_t)iy1;
}

// Screen box of the ring band r_in..r_out between angles a0..a1 (LVGL degrees)
void arc_box(oe_gfx_rect_t *r, const Geo &g, float a0, float a1, float r_in, float r_out) {
    auto pt = [&](float a, float rr) {
        float t = a * 0.0174532925f;
        grow(r, g.cx + cosf(t) * rr, g.cy + sinf(t) * rr);
    };
    if (a1 < a0) { float t = a0; a0 = a1; a1 = t; }
    pt(a0, r_in); pt(a0, r_out); pt(a1, r_in); pt(a1, r_out);
    for (float c = ceilf(a0 / 90.0f) * 90.0f; c < a1; c += 90.0f) pt(c, r_out); // Extremes in between
}

} // namespace

void (*oe_ui_scale_paint_hook)(void *surface, const oe_ui_obj_t *sc, const oe_gfx_rect_t *clip) = NULL;

oe_ui_obj_t *oe_ui_scale_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_scale_paint_hook = paint;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SCALE, parent);
    if (!o) return NULL;
    oe_ui_data_t &d = o->data;
    o->w = 200;
    o->h = 40;
    d.min_val = 0;          // LVGL 9 defaults
    d.max_val = 100;
    d.sc_ticks = 11;
    d.sc_major_every = 5;
    d.sc_angle = 270;
    d.sc_rot = 135;
    d.sc_mode = OE_UI_SCALE_HORIZONTAL_BOTTOM;
    d.sc_major_len = 10;
    d.sc_minor_len = 5;
    d.sc_major_w = 2;
    d.sc_minor_w = 1;
    d.sc_main_w = 2;
    d.sc_label_gap = 4;
    d.sc_labels = false;
    o->style.track_color  = ctx->theme.text_muted;   // Main line
    o->style.accent_color = ctx->theme.text_primary; // Major ticks
    d.sc_minor_col        = ctx->theme.text_muted;
    o->style.text_color   = ctx->theme.text_primary;
    o->style.has_bg       = false;
    o->style.bg_color     = ctx->theme.bg_card;
    return o;
}

#define SC_GUARD(o) if (!ctx || !(o) || (o)->type != OE_UI_TYPE_SCALE) return

void oe_ui_scale_set_mode(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, oe_ui_scale_mode_t mode) {
    SC_GUARD(sc);
    sc->data.sc_mode = (uint8_t)mode;
    oe_ui_invalidate(ctx, sc);
}

void oe_ui_scale_set_range(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, int32_t min, int32_t max) {
    SC_GUARD(sc);
    sc->data.min_val = min;
    sc->data.max_val = max;
    oe_ui_invalidate(ctx, sc);
}

void oe_ui_scale_set_ticks(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, uint16_t total, uint16_t major_every) {
    SC_GUARD(sc);
    sc->data.sc_ticks = total;
    sc->data.sc_major_every = major_every;
    oe_ui_invalidate(ctx, sc);
}

void oe_ui_scale_set_angles(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, uint16_t angle_range, int16_t rotation) {
    SC_GUARD(sc);
    sc->data.sc_angle = angle_range > 360 ? 360 : angle_range;
    sc->data.sc_rot = rotation;
    oe_ui_invalidate(ctx, sc);
}

void oe_ui_scale_set_labels(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, bool show, const char *const *text_src) {
    SC_GUARD(sc);
    sc->data.sc_labels = show;
    sc->data.sc_text = text_src;
    oe_ui_invalidate(ctx, sc);
}

void oe_ui_scale_set_tick_style(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, uint8_t major_len, uint8_t major_w,
                                uint8_t minor_len, uint8_t minor_w) {
    SC_GUARD(sc);
    sc->data.sc_major_len = major_len;
    sc->data.sc_major_w = major_w;
    sc->data.sc_minor_len = minor_len;
    sc->data.sc_minor_w = minor_w;
    oe_ui_invalidate(ctx, sc);
}

oe_ui_scale_section_t *oe_ui_scale_add_section(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc) {
    if (!ctx || !sc || sc->type != OE_UI_TYPE_SCALE) return NULL;
    oe_ui_scale_ext_t *e = oe_ui_scale_ext(sc, true);
    if (!e || e->n_sec >= OE_UI_SCALE_MAX_SECTIONS) return NULL;
    oe_ui_scale_section_t *s = &e->sec[e->n_sec++];
    memset(s, 0, sizeof(*s));
    s->min = INT32_MAX; // Empty until a range is set (LVGL)
    s->max = INT32_MIN;
    return s;
}

oe_ui_scale_ind_t *oe_ui_scale_add_indicator(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, oe_ui_scale_ind_type_t type) {
    if (!ctx || !sc || sc->type != OE_UI_TYPE_SCALE) return NULL;
    oe_ui_scale_ext_t *e = oe_ui_scale_ext(sc, true);
    if (!e || e->n_ind >= OE_UI_SCALE_MAX_INDICATORS) return NULL;
    oe_ui_scale_ind_t *in = &e->ind[e->n_ind++];
    memset(in, 0, sizeof(*in));
    in->type = (uint8_t)type;
    in->start = sc->data.min_val;
    in->end = sc->data.min_val;
    in->width = 2;
    return in;
}

void oe_ui_scale_set_indicator_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, oe_ui_scale_ind_t *in,
                                     int32_t start, int32_t end) {
    SC_GUARD(sc);
    if (!in || (in->start == start && in->end == end)) return;
    // Needles and arc bands repaint only the part of the ring they swept (LVGL invalidates the
    // same way); a moved scale, tick recolouring or an image needle repaint the whole scale
    const bool partial = !ctx->layout_dirty && is_round(sc) &&
                         (in->type == OE_UI_SCALE_IND_NEEDLE_LINE || in->type == OE_UI_SCALE_IND_ARC);
    if (!partial) {
        in->start = start;
        in->end = end;
        oe_ui_invalidate(ctx, sc);
        return;
    }
    const Geo g = geo(sc);
    oe_gfx_rect_t r = { INT16_MAX, INT16_MAX, INT16_MIN, INT16_MIN };
    const float m = (float)in->width * 0.5f + 3.0f;
    if (in->type == OE_UI_SCALE_IND_NEEDLE_LINE) {
        const float tip = g.r_arc + (float)in->r_mod;
        grow(&r, g.cx, g.cy);
        float x, y;
        at(sc, g, in->end, tip, &x, &y);
        grow(&r, x, y);
        at(sc, g, end, tip, &x, &y);
        grow(&r, x, y);
        // A needle sweeping a wide angle passes the cardinal points in between
        arc_box(&r, g, angle_of(sc, in->end), angle_of(sc, end), 0.0f, tip);
    } else {
        const float rr = g.r_arc + (float)in->r_mod + (float)sc->data.sc_main_w * 0.5f;
        // The band changes between the old and new start, and between the old and new end
        arc_box(&r, g, angle_of(sc, in->start), angle_of(sc, start), rr - (float)in->width, rr);
        arc_box(&r, g, angle_of(sc, in->end), angle_of(sc, end), rr - (float)in->width, rr);
    }
    in->start = start;
    in->end = end;
    oe_gfx_rect_t box = { sc->abs_x, sc->abs_y, (int16_t)(sc->abs_x + sc->w - 1), (int16_t)(sc->abs_y + sc->h - 1) };
    r.x0 = (int16_t)(r.x0 - m); r.y0 = (int16_t)(r.y0 - m); r.x1 = (int16_t)(r.x1 + m); r.y1 = (int16_t)(r.y1 + m);
    if (r.x0 < box.x0) r.x0 = box.x0;
    if (r.y0 < box.y0) r.y0 = box.y0;
    if (r.x1 > box.x1) r.x1 = box.x1;
    if (r.y1 > box.y1) r.y1 = box.y1;
    if (r.x0 <= r.x1 && r.y0 <= r.y1) {
        sc->dirty = true;
        oe_dirty_mark(&ctx->dirty, r.x0, r.y0, r.x1, r.y1);
    }
}

void oe_ui_scale_value_point(const oe_ui_obj_t *sc, int32_t value, int r, int *x, int *y, int *angle) {
    if (!sc || sc->type != OE_UI_TYPE_SCALE) return;
    const Geo g = geo(sc);
    float fx, fy;
    at(sc, g, value, (float)r, &fx, &fy);
    if (x) *x = (int)lroundf(fx);
    if (y) *y = (int)lroundf(fy);
    if (angle) *angle = (int)lroundf(is_round(sc) ? angle_of(sc, value) : 0.0f);
}

void oe_ui_scale_center(const oe_ui_obj_t *sc, int *cx, int *cy, int *radius) {
    if (!sc || sc->type != OE_UI_TYPE_SCALE) return;
    const Geo g = geo(sc);
    if (cx) *cx = (int)lroundf(g.cx);
    if (cy) *cy = (int)lroundf(g.cy);
    if (radius) *radius = (int)lroundf(g.r_arc);
}

void oe_ui_prop_scale_needle(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_obj_t *line, int32_t needle_length, int32_t value) {
    if (!ctx || !o || !line || o->type != OE_UI_TYPE_SCALE || line->type != OE_UI_TYPE_LINE) return;
    int cx, cy, r, x0, y0, x1, y1;
    oe_ui_scale_center(o, &cx, &cy, &r);
    if (o->data.sc_mode == OE_UI_SCALE_ROUND_INNER || o->data.sc_mode == OE_UI_SCALE_ROUND_OUTER) {
        int len = needle_length > 0 && needle_length < r ? (int)needle_length : r;
        x0 = cx; y0 = cy;
        oe_ui_scale_value_point(o, value, len, &x1, &y1, NULL);
    } else {
        oe_ui_scale_value_point(o, value, 0, &x0, &y0, NULL);
        oe_ui_scale_value_point(o, value, (int)needle_length, &x1, &y1, NULL);
    }
    oe_ui_set_pos(ctx, line, 0, 0);
    line->data.line_own[0].x = (int16_t)(x0 - o->abs_x); line->data.line_own[0].y = (int16_t)(y0 - o->abs_y);
    line->data.line_own[1].x = (int16_t)(x1 - o->abs_x); line->data.line_own[1].y = (int16_t)(y1 - o->abs_y);
    oe_ui_line_set_points(ctx, line, line->data.line_own, 2);
}
