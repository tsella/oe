// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe_ui property API (oe_ui_props.h): the LVGL-style property rules, shared by oe_lvgl_compat and
// by oe-studio's native output. Moved verbatim from the shim's inline setters (Phase 3 native
// target); behaviour is pinned by the host render suite and the oe-studio golden images.
#include "oe_ui_props.h"

#include <stdio.h>
#include <string.h>

static inline int16_t pct(int32_t v, int16_t ref) {
    return OE_UI_COORD_IS_PCT(v) ? (int16_t)((ref * (v - OE_UI_COORD_PCT_BASE)) / 100) : (int16_t)v;
}

void oe_ui_prop_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w, int32_t h) {
    if (!ctx || !o) return;
    int16_t pw = o->parent ? o->parent->w : ctx->dirty.width;
    int16_t ph = o->parent ? o->parent->h : ctx->dirty.height;
    oe_ui_set_size(ctx, o, pct(w, pw), pct(h, ph));
}
void oe_ui_prop_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w) { if (o) oe_ui_prop_size(ctx, o, w, o->h); }
void oe_ui_prop_height(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t h) { if (o) oe_ui_prop_size(ctx, o, o->w, h); }

void oe_ui_prop_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_anchor_t align, int32_t x_ofs, int32_t y_ofs) {
    if (!ctx || !o) return;
    int16_t pw = o->parent ? o->parent->w : ctx->dirty.width;
    int16_t ph = o->parent ? o->parent->h : ctx->dirty.height;
    int16_t x = 0, y = 0;
    switch (align) {
        case OE_UI_ANCHOR_TOP_LEFT:     x = 0;               y = 0;               break;
        case OE_UI_ANCHOR_TOP_MID:      x = (pw - o->w) / 2; y = 0;               break;
        case OE_UI_ANCHOR_TOP_RIGHT:    x = pw - o->w;       y = 0;               break;
        case OE_UI_ANCHOR_LEFT_MID:     x = 0;               y = (ph - o->h) / 2; break;
        case OE_UI_ANCHOR_CENTER:       x = (pw - o->w) / 2; y = (ph - o->h) / 2; break;
        case OE_UI_ANCHOR_RIGHT_MID:    x = pw - o->w;       y = (ph - o->h) / 2; break;
        case OE_UI_ANCHOR_BOTTOM_LEFT:  x = 0;               y = ph - o->h;       break;
        case OE_UI_ANCHOR_BOTTOM_MID:   x = (pw - o->w) / 2; y = ph - o->h;       break;
        case OE_UI_ANCHOR_BOTTOM_RIGHT: x = pw - o->w;       y = ph - o->h;       break;
        default:                        x = o->x;            y = o->y;            break;
    }
    oe_ui_set_pos(ctx, o, (int16_t)(x + x_ofs), (int16_t)(y + y_ofs));
}
void oe_ui_prop_x(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t x) { if (ctx && o) oe_ui_set_pos(ctx, o, (int16_t)x, o->y); }
void oe_ui_prop_y(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t y) { if (ctx && o) oe_ui_set_pos(ctx, o, o->x, (int16_t)y); }

void oe_ui_prop_flex_flow(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_layout_t flow) {
    if (ctx && o) oe_ui_set_layout(ctx, o, flow, o->align_main, o->align_cross, o->style.gap);
}
void oe_ui_prop_flex_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_align_t main_a, oe_ui_align_t cross_a) {
    if (ctx && o) oe_ui_set_layout(ctx, o, o->layout, main_a, cross_a, o->style.gap);
}

void oe_ui_prop_add_flags(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t flag) {
    if (!ctx || !o) return;
    if (flag & OE_UI_FLAG_HIDDEN) oe_ui_set_visible(ctx, o, false);
    else { o->flags |= flag; oe_ui_invalidate(ctx, o); }
}
void oe_ui_prop_remove_flags(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t flag) {
    if (!ctx || !o) return;
    if (flag & OE_UI_FLAG_HIDDEN) oe_ui_set_visible(ctx, o, true);
    else { o->flags &= (uint16_t)~flag; oe_ui_invalidate(ctx, o); }
}
void oe_ui_prop_add_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t state) {
    if (!ctx || !o) return;
    if ((state & OE_UI_STATE_CHECKED) && (o->type == OE_UI_TYPE_SWITCH || o->type == OE_UI_TYPE_CHECKBOX)) {
        oe_ui_switch_set_checked(ctx, o, true, false);
    }
    if (state & OE_UI_STATE_DISABLED) oe_ui_set_enabled(ctx, o, false);
    uint16_t before = o->state;
    o->state |= state;
    if (o->state != before) oe_ui_notify_state(ctx, o);
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_remove_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t state) {
    if (!ctx || !o) return;
    if ((state & OE_UI_STATE_CHECKED) && (o->type == OE_UI_TYPE_SWITCH || o->type == OE_UI_TYPE_CHECKBOX)) {
        oe_ui_switch_set_checked(ctx, o, false, false);
    }
    if (state & OE_UI_STATE_DISABLED) oe_ui_set_enabled(ctx, o, true);
    uint16_t before = o->state;
    o->state &= (uint16_t)~state;
    if (o->state != before) oe_ui_notify_state(ctx, o);
    oe_ui_invalidate(ctx, o);
}

oe_ui_obj_t *oe_ui_prop_label_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    if (!ctx) return NULL;
    oe_ui_obj_t *lbl = oe_ui_label_create(ctx, parent, "");
    if (lbl && parent && parent->type == OE_UI_TYPE_BUTTON) {
        oe_ui_set_size(ctx, lbl, parent->w, parent->h);
        lbl->style.text_align = OE_UI_TEXT_CENTER;
        lbl->style.text_color = parent->style.text_color;
    } else if (lbl && parent && parent->layout == OE_UI_LAYOUT_FLEX_ROW) {
        // In a row (menu containers, toolbars) a label sizes to its text like LVGL's, so the
        // row packs from the start instead of centring text in a fixed 180 px box
        lbl->flags |= OE_UI_FLAG_SIZE_CONTENT;
        lbl->style.text_align = OE_UI_TEXT_AUTO;
        lbl->w = 2;
    }
    return lbl;
}

void oe_ui_prop_bg_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, uint32_t state, oe_ui_color_t c) {
    if (!ctx || !o) return;
    part &= OE_UI_PART_MASK;
    if (part == OE_UI_PART_ITEMS && (o->type == OE_UI_TYPE_BTNMATRIX || o->type == OE_UI_TYPE_TABLE)) { // Buttons / cells
        if (state & OE_UI_STATE_CHECKED) o->style.accent_color = c;
        else o->style.track_color = c;
    } else if (part == OE_UI_PART_INDICATOR || part == OE_UI_PART_KNOB || part == OE_UI_PART_SELECTED) { // Roller / dropdown selection
        o->style.accent_color = c;
    } else if (o->type == OE_UI_TYPE_SLIDER || o->type == OE_UI_TYPE_BAR ||
               o->type == OE_UI_TYPE_ARC    || o->type == OE_UI_TYPE_SWITCH) {
        o->style.track_color = c;
    } else {
        o->style.bg_color = c;
        o->style.has_bg   = true;
    }
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_bg_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t opa) {
    if (!ctx || !o) return;
    o->style.opacity = opa;
    o->style.has_bg  = (opa > 0);
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_border_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_color_t c) {
    if (!ctx || !o) return;
    o->style.border_color = c;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_border_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w) {
    if (!ctx || !o) return;
    o->style.border_width = (uint8_t)(w < 0 ? 0 : w);
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_radius(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t r) {
    if (!ctx || !o) return;
    o->style.radius = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r));
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_text_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, oe_ui_color_t c) {
    if (!ctx || !o) return;
    if ((part & OE_UI_PART_MASK) == OE_UI_PART_SELECTED && o->type == OE_UI_TYPE_PICKER) o->data.pk_sel_text = c;
    else o->style.text_color = c;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_text_font(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const oe_bm_font_t *f) {
    if (!ctx || !o) return;
    o->style.font = f;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_text_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_text_align_t a) {
    if (!ctx || !o) return;
    o->style.text_align = a;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_pad_all(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t p) {
    if (ctx && o) oe_ui_set_padding(ctx, o, (int8_t)p, (int8_t)p);
}
void oe_ui_prop_pad_gap(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t g) {
    if (!ctx || !o) return;
    o->style.gap = (int8_t)g;
    ctx->layout_dirty = true;
}

// Scales: MAIN = main line, INDICATOR = major ticks, ITEMS = minor ticks
void oe_ui_prop_line_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, int32_t w) {
    if (!ctx || !o) return;
    uint8_t v = (uint8_t)(w < 0 ? 0 : (w > 255 ? 255 : w));
    if (o->type == OE_UI_TYPE_LINE) {
        oe_ui_line_set_width(ctx, o, v ? v : 1, o->data.line_round);
    } else if (o->type == OE_UI_TYPE_SCALE) {
        part &= OE_UI_PART_MASK;
        if (part == OE_UI_PART_INDICATOR)  o->data.sc_major_w = v;
        else if (part == OE_UI_PART_ITEMS) o->data.sc_minor_w = v;
        else                               o->data.sc_main_w  = v;
        oe_ui_invalidate(ctx, o);
    }
}
void oe_ui_prop_length(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, int32_t len) {
    if (!ctx || !o || o->type != OE_UI_TYPE_SCALE) return;
    uint8_t v = (uint8_t)(len < 0 ? 0 : (len > 255 ? 255 : len));
    if ((part & OE_UI_PART_MASK) == OE_UI_PART_ITEMS) o->data.sc_minor_len = v;
    else                                              o->data.sc_major_len = v;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_line_rounded(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, bool en) {
    if (ctx && o && o->type == OE_UI_TYPE_LINE) oe_ui_line_set_width(ctx, o, o->data.line_width, en);
}
void oe_ui_prop_line_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, oe_ui_color_t c) {
    if (!ctx || !o) return;
    if (o->type == OE_UI_TYPE_SCALE) {
        part &= OE_UI_PART_MASK;
        if (part == OE_UI_PART_INDICATOR)  o->style.accent_color = c;
        else if (part == OE_UI_PART_ITEMS) o->data.sc_minor_col  = c;
        else                               o->style.track_color  = c;
    } else {
        o->style.accent_color = c;
    }
    oe_ui_invalidate(ctx, o);
}

// Arcs and spinners: MAIN is the track, INDICATOR the value / moving segment
void oe_ui_prop_arc_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w) {
    if (!ctx || !o) return;
    uint8_t t = (uint8_t)(w < 1 ? 1 : (w > 255 ? 255 : w));
    if (o->type == OE_UI_TYPE_ARC)          o->data.arc_thickness  = t;
    else if (o->type == OE_UI_TYPE_SPINNER) o->data.spin_thickness = t;
    else if (o->type == OE_UI_TYPE_SCALE)   o->data.sc_main_w      = t; // Round scale: main arc
    else return;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_arc_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, oe_ui_color_t c) {
    if (!ctx || !o) return;
    if ((part & OE_UI_PART_MASK) == OE_UI_PART_INDICATOR) o->style.accent_color = c;
    else                                                  o->style.track_color  = c;
    oe_ui_invalidate(ctx, o);
}
void oe_ui_prop_arc_rounded(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, bool en) {
    if (!ctx || !o) return;
    uint8_t bit = ((part & OE_UI_PART_MASK) == OE_UI_PART_INDICATOR) ? OE_UI_ARC_FLAT_IND : OE_UI_ARC_FLAT_MAIN;
    uint8_t *f  = (o->type == OE_UI_TYPE_ARC) ? &o->data.arc_flat
                : (o->type == OE_UI_TYPE_SPINNER) ? &o->data.spin_flat : NULL;
    if (!f) return;
    *f = en ? (uint8_t)(*f & ~bit) : (uint8_t)(*f | bit);
    oe_ui_invalidate(ctx, o);
}


// ---- Widget settings ---------------------------------------------------------------------------
void oe_ui_prop_range(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t min_v, int32_t max_v) {
    if (!ctx || !o || max_v <= min_v) return;
    switch (o->type) {
        case OE_UI_TYPE_SLIDER:
            o->data.min_val = min_v; o->data.max_val = max_v;
            oe_ui_slider_set_value(ctx, o, o->data.value);
            break;
        case OE_UI_TYPE_ARC:
            o->data.min_val = min_v; o->data.max_val = max_v;
            oe_ui_arc_set_value(ctx, o, o->data.value);
            break;
        case OE_UI_TYPE_BAR:
            o->data.min_val = min_v; o->data.max_val = max_v;
            oe_ui_bar_set_value(ctx, o, o->data.value, false);
            break;
        case OE_UI_TYPE_CHART:
            o->data.chart_min = (float)min_v; o->data.chart_max = (float)max_v;
            oe_ui_invalidate(ctx, o);
            break;
        default: break;
    }
}

void oe_ui_prop_dropdown_options(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const char *opts) {
    if (!ctx || !o || o->type != OE_UI_TYPE_DROPDOWN) return;
    o->data.dd_count    = 0;
    o->data.dd_selected = 0;
    if (opts) {
        const char *p = opts;
        while (*p && o->data.dd_count < OE_UI_DROPDOWN_MAX_OPT) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (len >= OE_UI_DROPDOWN_OPT_LEN) len = OE_UI_DROPDOWN_OPT_LEN - 1;
            memcpy(o->data.dd_options[o->data.dd_count], p, len);
            o->data.dd_options[o->data.dd_count][len] = '\0';
            o->data.dd_count++;
            if (!nl) break;
            p = nl + 1;
        }
    }
    oe_ui_invalidate(ctx, o);
}

void oe_ui_prop_placeholder(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const char *txt) {
    if (!ctx || !o || o->type != OE_UI_TYPE_TEXT_INPUT) return;
    snprintf(o->data.placeholder, sizeof(o->data.placeholder), "%s", txt ? txt : "");
    oe_ui_invalidate(ctx, o);
}

void oe_ui_prop_accent_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_color_t c) {
    if (!ctx || !o) return;
    o->style.accent_color = c;
    oe_ui_invalidate(ctx, o);
}
