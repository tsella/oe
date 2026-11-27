// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL Pro parity Phase 2, M4: option picker (LVGL lv_roller).
//
// Rows of '\n'-separated options scroll past a selection band. Motion is the explicit SM-16:
//   IDLE  - at rest on the selected row
//   DRAG  - follows the finger (rubber band past the ends unless the options repeat)
//   FLING - released with speed: exponential deceleration
//   SNAP  - critically damped spring to a row (after a fling, a tap on a row, or an animated set)
// A touch-driven settle on a new row reports VALUE_CHANGED (programmatic sets do not, as in LVGL).
// Each moving frame repaints only the picker's own box.
//
// The core reaches this file through oe_ui_picker_ops (set by oe_ui_picker_create), so an app
// without pickers links none of it.
#include "oe_ui_props.h"
#include "oe_ui.h"
#include "oe_fonts.h"

#include <math.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

struct oe_ui_picker_opts_s {
    const oe_ui_obj_t *owner;
    char               text[OE_UI_PICKER_TEXT_BYTES]; // The options as given ('\n'-separated)
    uint16_t           off[OE_UI_PICKER_MAX_OPTIONS]; // Start of each option
    uint16_t           len[OE_UI_PICKER_MAX_OPTIONS];
    uint16_t           count;
};

namespace {

constexpr int POOL = 8;
EXT_RAM_BSS_ATTR oe_ui_picker_opts_s s_pool[POOL]; // Cold (PSRAM): touched on set and per paint

bool owns(const oe_ui_picker_opts_s *e) {
    const oe_ui_obj_t *o = e->owner;
    return o && o->in_use && o->type == OE_UI_TYPE_PICKER && o->data.pk_opts == e;
}

oe_ui_picker_opts_s *opts_of(const oe_ui_obj_t *o) {
    oe_ui_picker_opts_s *e = o->data.pk_opts;
    return (e && e->owner == o) ? e : NULL;
}

oe_ui_picker_opts_s *opts_get(oe_ui_obj_t *o) {
    if (oe_ui_picker_opts_s *e = opts_of(o)) return e;
    for (int i = 0; i < POOL; i++) {
        oe_ui_picker_opts_s *e = &s_pool[i];
        if (owns(e)) continue;
        memset(e, 0, sizeof(*e));
        e->owner = o;
        o->data.pk_opts = e;
        return e;
    }
    return NULL;
}

inline const oe_bm_font_t *font_of(const oe_ui_obj_t *o) {
    return o->style.font ? o->style.font : &oe_font_ui_15;
}

inline int count_of(const oe_ui_obj_t *o) {
    const oe_ui_picker_opts_s *e = opts_of(o);
    return e ? e->count : 0;
}

inline int wrap(int i, int n) { // Per row, not per pixel
    if (n <= 0) return 0;
    i %= n;
    return i < 0 ? i + n : i;
}

inline oe_rgb_t rgb(oe_ui_color_t c) { return oe_rgb(c.r, c.g, c.b); }

// Filled rounded rect limited to `clip` (spans per row; the corner inset is computed per row)
void fill_rrect(oe_gfx_surface_t *s, int x0, int y0, int x1, int y1, int r, uint16_t be, const oe_gfx_rect_t *clip) {
    const int cy0 = y0 > clip->y0 ? y0 : clip->y0, cy1 = y1 < clip->y1 ? y1 : clip->y1;
    for (int y = cy0; y <= cy1; y++) {
        int inset = 0;
        int dy = y < y0 + r ? (y0 + r - y) : (y > y1 - r ? (y - (y1 - r)) : 0);
        if (dy > 0) inset = r - (int)sqrtf((float)(r * r - dy * dy)); // Per row
        int a = x0 + inset, b = x1 - inset;
        if (a < clip->x0) a = clip->x0;
        if (b > clip->x1) b = clip->x1;
        uint16_t *row = s->px + (size_t)y * OE_DISP_W;
        for (int x = a; x <= b; x++) row[x] = be;
    }
}

void draw_row(oe_gfx_surface_t *s, const oe_ui_obj_t *o, const oe_ui_picker_opts_s *e, int idx, int y_center,
              oe_ui_color_t col, const oe_gfx_rect_t *clip) {
    char buf[96];
    int n = e->len[idx] < (int)sizeof(buf) - 1 ? e->len[idx] : (int)sizeof(buf) - 1;
    memcpy(buf, e->text + e->off[idx], (size_t)n);
    buf[n] = 0;
    const oe_bm_font_t *f = font_of(o);
    int tw = oe_gfx_text_width_dir(f, buf, OE_TEXT_DIR_AUTO);
    int x = o->abs_x + (o->w - tw) / 2;
    int y = y_center - f->line_height / 2;
    oe_gfx_draw_text_dir(s, f, x, y, buf, rgb(col), 255, clip, OE_TEXT_DIR_AUTO);
}

void paint(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip) {
    oe_gfx_surface_t *s = (oe_gfx_surface_t *)surface;
    const oe_ui_picker_opts_s *e = opts_of(o);
    if (!e || e->count == 0) return;
    oe_gfx_rect_t box = { o->abs_x, o->abs_y, (int16_t)(o->abs_x + o->w - 1), (int16_t)(o->abs_y + o->h - 1) }, c;
    c.x0 = clip->x0 > box.x0 ? clip->x0 : box.x0;
    c.y0 = clip->y0 > box.y0 ? clip->y0 : box.y0;
    c.x1 = clip->x1 < box.x1 ? clip->x1 : box.x1;
    c.y1 = clip->y1 < box.y1 ? clip->y1 : box.y1;
    if (c.x0 > c.x1 || c.y0 > c.y1) return;
    const int rh = oe_ui_picker_row_height(o);
    const float pos = o->data.anim_val;
    const int cy = o->abs_y + o->h / 2;
    const int half_rows = o->h / (2 * rh) + 2;
    const int base = (int)floorf(pos);
    const int n = e->count;
    // 1. Rows in the normal colour
    for (int i = base - half_rows; i <= base + half_rows + 1; i++) {
        if (!o->data.pk_infinite && (i < 0 || i >= n)) continue;
        int yc = cy + (int)lroundf(((float)i - pos) * (float)rh);
        draw_row(s, o, e, wrap(i, n), yc, o->style.text_color, &c);
    }
    // 2. Selection band, then the rows crossing it again in the selected colour, clipped to it
    oe_gfx_rect_t band = { (int16_t)(o->abs_x + 4), (int16_t)(cy - rh / 2), (int16_t)(o->abs_x + o->w - 5),
                           (int16_t)(cy - rh / 2 + rh - 1) }, bc;
    bc.x0 = c.x0 > band.x0 ? c.x0 : band.x0;
    bc.y0 = c.y0 > band.y0 ? c.y0 : band.y0;
    bc.x1 = c.x1 < band.x1 ? c.x1 : band.x1;
    bc.y1 = c.y1 < band.y1 ? c.y1 : band.y1;
    if (bc.x0 > bc.x1 || bc.y0 > bc.y1) return;
    fill_rrect(s, band.x0, band.y0, band.x1, band.y1, 8, oe_rgb_to_be(rgb(o->style.accent_color)), &bc);
    for (int i = base - 1; i <= base + 2; i++) {
        if (!o->data.pk_infinite && (i < 0 || i >= n)) continue;
        int yc = cy + (int)lroundf(((float)i - pos) * (float)rh);
        draw_row(s, o, e, wrap(i, n), yc, o->data.pk_sel_text, &bc);
    }
}

inline float max_pos(const oe_ui_obj_t *o) { int n = count_of(o); return (float)(n > 0 ? n - 1 : 0); }

void settle(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    const int n = count_of(o);
    int sel = wrap(o->data.pk_target, n);
    o->data.anim_val = (float)(o->data.pk_infinite ? sel : o->data.pk_target);
    if (o->data.pk_infinite) o->data.pk_target = sel;
    o->data.anim_vel = 0.0f;
    o->data.pk_state = OE_UI_PICKER_IDLE;
    const bool changed = sel != o->data.value;
    const bool user = o->data.pk_user;
    o->data.value = sel;
    o->data.pk_user = false;
    if (user && changed) oe_ui_emit_value_changed(ctx, o, sel);
}

void snap_to(oe_ui_obj_t *o, int target) {
    if (!o->data.pk_infinite) {
        int mx = (int)max_pos(o);
        target = target < 0 ? 0 : target > mx ? mx : target;
    }
    o->data.pk_target = target;
    o->data.pk_state = OE_UI_PICKER_SNAP;
}

bool tick(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, float dt) {
    oe_ui_data_t &d = o->data;
    const bool held = ctx->captured_obj == o && (ctx->ptr_state == OE_UI_PTR_PRESSED || ctx->ptr_state == OE_UI_PTR_DRAGGING);
    if (held || count_of(o) == 0) return false;
    if (d.pk_state == OE_UI_PICKER_IDLE) {
        if (fabsf(d.anim_val - (float)lroundf(d.anim_val)) < 0.001f) return false;
        snap_to(o, (int)lroundf(d.anim_val)); // Pressed and released without a drag or a tap
    }
    if (d.pk_state == OE_UI_PICKER_DRAG) { // Lost the finger without a release: settle
        snap_to(o, (int)lroundf(d.anim_val));
    }
    if (d.pk_state == OE_UI_PICKER_FLING) {
        d.anim_val += d.anim_vel * dt;
        d.anim_vel *= expf(-3.2f * dt);
        if (!d.pk_infinite && (d.anim_val < -0.4f || d.anim_val > max_pos(o) + 0.4f)) d.anim_vel *= 0.6f; // Ends
        if (fabsf(d.anim_vel) < 2.5f) snap_to(o, (int)lroundf(d.anim_val));
    }
    if (d.pk_state == OE_UI_PICKER_SNAP) {
        float diff = (float)d.pk_target - d.anim_val;
        float acc = 190.0f * diff - 27.0f * d.anim_vel; // Critically damped (2 * sqrt(190) ~ 27.6)
        d.anim_vel += acc * dt;
        d.anim_val += d.anim_vel * dt;
        if (fabsf((float)d.pk_target - d.anim_val) < 0.004f && fabsf(d.anim_vel) < 0.05f) {
            settle(ctx, o);
            if (!o->in_use || o->type != OE_UI_TYPE_PICKER) return false;
        }
    }
    oe_ui_invalidate(ctx, o);
    return d.pk_state != OE_UI_PICKER_IDLE;
}

void press(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    (void)ctx;
    o->data.anim_vel = 0.0f; // Catch a moving list
    o->data.pk_drag_pos = o->data.anim_val;
    o->data.pk_state = OE_UI_PICKER_IDLE;
}

void drag(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t dy) {
    oe_ui_data_t &d = o->data;
    float p = d.pk_drag_pos - (float)dy / (float)oe_ui_picker_row_height(o);
    if (!d.pk_infinite) { // Rubber band past the first and last option
        float mx = max_pos(o);
        if (p < 0.0f) p *= 0.35f;
        else if (p > mx) p = mx + (p - mx) * 0.35f;
    }
    d.anim_val = p;
    d.pk_state = OE_UI_PICKER_DRAG;
    d.pk_user = true;
    oe_ui_invalidate(ctx, o);
}

void release(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, float vy) {
    oe_ui_data_t &d = o->data;
    float v = -vy / (float)oe_ui_picker_row_height(o);
    d.anim_vel = v > 40.0f ? 40.0f : v < -40.0f ? -40.0f : v;
    d.pk_user = true;
    if (fabsf(d.anim_vel) > 2.5f) d.pk_state = OE_UI_PICKER_FLING;
    else snap_to(o, (int)lroundf(d.anim_val));
    oe_ui_invalidate(ctx, o);
}

void tap(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t y) {
    const int rh = oe_ui_picker_row_height(o);
    const int rel = (int)lroundf((float)(y - (o->abs_y + o->h / 2)) / (float)rh); // Per tap
    o->data.pk_user = true;
    snap_to(o, (int)lroundf(o->data.anim_val) + rel);
    oe_ui_invalidate(ctx, o);
}

const oe_ui_picker_ops_t k_ops = { paint, tick, press, drag, release, tap, oe_ui_picker_set_selected };

void fit(oe_ui_ctx_t *ctx, oe_ui_obj_t *o) {
    const int rh = oe_ui_picker_row_height(o);
    int h = rh * (o->data.pk_rows ? o->data.pk_rows : 3);
    int w = o->w;
    if (o->flags & OE_UI_FLAG_SIZE_CONTENT) { // Width follows the longest option (LVGL)
        const oe_ui_picker_opts_s *e = opts_of(o);
        int mw = 40;
        char buf[96];
        for (int i = 0; e && i < e->count; i++) {
            int n = e->len[i] < (int)sizeof(buf) - 1 ? e->len[i] : (int)sizeof(buf) - 1;
            memcpy(buf, e->text + e->off[i], (size_t)n);
            buf[n] = 0;
            int tw = oe_gfx_text_width_dir(font_of(o), buf, OE_TEXT_DIR_AUTO);
            if (tw > mw) mw = tw;
        }
        w = mw + 40;
    }
    if (w != o->w || h != o->h) {
        oe_ui_invalidate(ctx, o);
        o->w = (int16_t)w;
        o->h = (int16_t)h;
        ctx->layout_dirty = true;
        oe_ui_invalidate(ctx, o);
    }
}

} // namespace

int oe_ui_picker_row_height(const oe_ui_obj_t *o) {
    int rh = font_of(o)->line_height + o->data.pk_line_space;
    return rh < 8 ? 8 : rh;
}

oe_ui_obj_t *oe_ui_picker_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_picker_ops = &k_ops;
    oe_ui_obj_t *o = oe_ui_obj_alloc(ctx, OE_UI_TYPE_PICKER, parent);
    if (!o) return NULL;
    o->flags |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_SIZE_CONTENT;
    o->style.has_bg = true;
    o->style.bg_color = ctx->theme.bg_card;
    o->style.border_color = ctx->theme.border;
    o->style.border_width = 1;
    o->style.radius = 12;
    o->style.text_color = ctx->theme.text_primary;
    o->style.accent_color = ctx->theme.primary;
    o->style.font = ctx->default_font;
    o->data.pk_sel_text = oe_ui_rgb(255, 255, 255);
    o->data.pk_rows = 3;
    o->data.pk_line_space = 12;
    o->w = 120;
    oe_ui_picker_set_options(ctx, o, "Option 1\nOption 2\nOption 3", false);
    return o;
}

bool oe_ui_picker_set_options(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const char *options, bool infinite) {
    if (!ctx || !o || o->type != OE_UI_TYPE_PICKER) return false;
    oe_ui_picker_opts_s *e = opts_get(o);
    if (!e) return false;
    size_t n = options ? strlen(options) : 0;
    bool fits = n < sizeof(e->text);
    if (!fits) n = sizeof(e->text) - 1;
    memcpy(e->text, options ? options : "", n); // Copied, as LVGL does
    e->text[n] = 0;
    e->count = 0;
    size_t start = 0;
    for (size_t i = 0; i <= n && e->count < OE_UI_PICKER_MAX_OPTIONS; i++) {
        if (i == n || e->text[i] == '\n') {
            e->off[e->count] = (uint16_t)start;
            e->len[e->count] = (uint16_t)(i - start);
            e->count++;
            start = i + 1;
        }
    }
    if (e->count == OE_UI_PICKER_MAX_OPTIONS && start <= n) fits = false; // Options left over
    if (n == 0) e->count = 0;
    o->data.pk_infinite = infinite;
    o->data.value = 0;
    o->data.anim_val = 0.0f;
    o->data.anim_vel = 0.0f;
    o->data.pk_state = OE_UI_PICKER_IDLE;
    o->data.pk_target = 0;
    fit(ctx, o);
    oe_ui_invalidate(ctx, o);
    return fits;
}

void oe_ui_picker_set_selected(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t index, bool animate) {
    if (!ctx || !o || o->type != OE_UI_TYPE_PICKER) return;
    const int n = count_of(o);
    if (n == 0) return;
    int sel = (int)(index >= (uint32_t)n ? (uint32_t)n - 1 : index);
    o->data.value = sel;
    o->data.pk_user = false;
    if (!animate) {
        o->data.anim_val = (float)sel;
        o->data.anim_vel = 0.0f;
        o->data.pk_target = sel;
        o->data.pk_state = OE_UI_PICKER_IDLE;
    } else {
        int target = sel;
        if (o->data.pk_infinite) { // The nearest copy of the row
            int k = (int)lroundf((o->data.anim_val - (float)sel) / (float)n);
            target = sel + k * n;
        }
        snap_to(o, target);
    }
    oe_ui_invalidate(ctx, o);
}

void oe_ui_picker_set_visible_rows(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t rows) {
    if (!ctx || !o || o->type != OE_UI_TYPE_PICKER) return;
    o->data.pk_rows = rows ? rows : 1;
    fit(ctx, o);
}

uint32_t oe_ui_picker_get_selected(const oe_ui_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_PICKER) ? (uint32_t)o->data.value : 0;
}

uint32_t oe_ui_picker_get_count(const oe_ui_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_PICKER) ? (uint32_t)count_of(o) : 0;
}

const char *oe_ui_picker_get_options(const oe_ui_obj_t *o) {
    const oe_ui_picker_opts_s *e = (o && o->type == OE_UI_TYPE_PICKER) ? opts_of(o) : NULL;
    return e ? e->text : "";
}

uint32_t oe_ui_picker_get_option_str(const oe_ui_obj_t *o, uint32_t index, char *buf, uint32_t size) {
    if (!buf || size == 0) return 0;
    buf[0] = 0;
    const oe_ui_picker_opts_s *e = (o && o->type == OE_UI_TYPE_PICKER) ? opts_of(o) : NULL;
    if (!e || index >= e->count) return 0;
    uint32_t n = e->len[index] < size - 1 ? e->len[index] : size - 1;
    memcpy(buf, e->text + e->off[index], n);
    buf[n] = 0;
    return n;
}

// oe_ui_props.h: roller properties live here so they link only with the roller widget
void oe_ui_prop_text_line_space(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t space) {
    if (!ctx || !o || o->type != OE_UI_TYPE_PICKER) return;
    o->data.pk_line_space = (int8_t)(space < 0 ? 0 : (space > 100 ? 100 : space));
    oe_ui_picker_set_visible_rows(ctx, o, o->data.pk_rows); // Refit the height
    oe_ui_invalidate(ctx, o);
}
