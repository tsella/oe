// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES

#include <string.h>

typedef struct {
    const lv_style_t   *style;
    lv_style_selector_t sel;
} style_entry_t;

typedef struct {
    style_entry_t entries[OE_LVGL_MAX_STYLES_PER_OBJ];
    uint8_t       count;
    const lv_style_transition_dsc_t *local_tr; // lv_obj_set_style_transition
} obj_style_list_t;

EXT_RAM_BSS_ATTR static obj_style_list_t s_obj_styles[OE_UI_MAX_OBJECTS];

#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
// ----------------------------------------------------------------------------
// Style transitions (LVGL Pro parity M5)
// ----------------------------------------------------------------------------
enum { TP_RADIUS, TP_BG_COLOR, TP_BG_OPA, TP_BORDER_WIDTH, TP_BORDER_COLOR, TP_TEXT_COLOR, TP_COUNT };
static const lv_style_prop_t k_tp_id[TP_COUNT] = {
    LV_STYLE_RADIUS, LV_STYLE_BG_COLOR, LV_STYLE_BG_OPA,
    LV_STYLE_BORDER_WIDTH, LV_STYLE_BORDER_COLOR, LV_STYLE_TEXT_COLOR,
};

typedef struct {
    lv_obj_t *obj;  // NULL = free
    uint8_t   tp;
    uint32_t  from, to; // 0xRRGGBB for colours, plain value otherwise
} tr_slot_t;

EXT_RAM_BSS_ATTR static tr_slot_t s_tr[OE_LVGL_TRANSITION_MAX];

static inline bool tp_is_color(int tp) {
    return tp == TP_BG_COLOR || tp == TP_BORDER_COLOR || tp == TP_TEXT_COLOR;
}
static inline uint32_t pack_rgb(oe_ui_color_t c) { return ((uint32_t)c.r << 16) | ((uint32_t)c.g << 8) | c.b; }
static inline oe_ui_color_t unpack_rgb(uint32_t v) {
    return oe_ui_rgb((uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v);
}
// Same routing as lv_obj_set_style_bg_color(LV_PART_MAIN)
static inline bool bg_is_track(const lv_obj_t *o) {
    return o->type == OE_UI_TYPE_SLIDER || o->type == OE_UI_TYPE_BAR ||
           o->type == OE_UI_TYPE_ARC    || o->type == OE_UI_TYPE_SWITCH;
}

static uint32_t tp_get(const lv_obj_t *o, int tp) {
    switch (tp) {
        case TP_RADIUS:       return o->style.radius;
        case TP_BG_COLOR:     return pack_rgb(bg_is_track(o) ? o->style.track_color : o->style.bg_color);
        case TP_BG_OPA:       return o->style.has_bg ? o->style.opacity : 0;
        case TP_BORDER_WIDTH: return o->style.border_width;
        case TP_BORDER_COLOR: return pack_rgb(o->style.border_color);
        default:              return pack_rgb(o->style.text_color);
    }
}

static void tp_set(lv_obj_t *o, int tp, uint32_t v) {
    switch (tp) {
        case TP_RADIUS:       o->style.radius = (uint8_t)v; break;
        case TP_BG_COLOR:
            if (bg_is_track(o)) o->style.track_color = unpack_rgb(v);
            else                o->style.bg_color    = unpack_rgb(v);
            break;
        case TP_BG_OPA:       o->style.opacity      = (uint8_t)v; o->style.has_bg = v > 0; break;
        case TP_BORDER_WIDTH: o->style.border_width = (uint8_t)v; break;
        case TP_BORDER_COLOR: o->style.border_color = unpack_rgb(v); break;
        default:              o->style.text_color   = unpack_rgb(v); break;
    }
}

static inline int32_t mix_ch(int32_t a, int32_t b, int32_t v) {
    int32_t c = a + (((b - a) * v) >> 8); // v: Q8 progress, may overshoot
    return c < 0 ? 0 : (c > 255 ? 255 : c);
}

// One exec callback per prop: oe_ui replaces a running anim with the same (target, exec_cb, user),
// so each (object, prop) is its own animation and a state flip retargets it in place.
template <int TP>
static void tr_exec(oe_ui_obj_t *o, int32_t v, void *user) {
    const tr_slot_t *sl = (const tr_slot_t *)user;
    if (!o || !sl->obj) return;
    uint32_t out;
    if (tp_is_color(TP)) {
        out = ((uint32_t)mix_ch((int32_t)(sl->from >> 16) & 0xFF, (int32_t)(sl->to >> 16) & 0xFF, v) << 16) |
              ((uint32_t)mix_ch((int32_t)(sl->from >> 8) & 0xFF, (int32_t)(sl->to >> 8) & 0xFF, v) << 8) |
              (uint32_t)mix_ch((int32_t)sl->from & 0xFF, (int32_t)sl->to & 0xFF, v);
    } else {
        out = (uint32_t)mix_ch((int32_t)sl->from, (int32_t)sl->to, v);
    }
    tp_set(o, TP, out);
}

static const oe_ui_anim_exec_cb_t k_tr_exec[TP_COUNT] = {
    tr_exec<TP_RADIUS>, tr_exec<TP_BG_COLOR>, tr_exec<TP_BG_OPA>,
    tr_exec<TP_BORDER_WIDTH>, tr_exec<TP_BORDER_COLOR>, tr_exec<TP_TEXT_COLOR>,
};

static void tr_done(oe_ui_obj_t *, void *user) { ((tr_slot_t *)user)->obj = NULL; }

static tr_slot_t *tr_find(const lv_obj_t *o, int tp) {
    for (int i = 0; i < OE_LVGL_TRANSITION_MAX; i++) {
        if (s_tr[i].obj == o && s_tr[i].tp == tp) return &s_tr[i];
    }
    return NULL;
}

static void tr_stop_obj(oe_ui_ctx_t *ctx, const lv_obj_t *o) {
    for (int i = 0; i < OE_LVGL_TRANSITION_MAX; i++) {
        if (s_tr[i].obj != o) continue;
        if (ctx) oe_ui_anim_stop(ctx, s_tr[i].obj, k_tr_exec[s_tr[i].tp]);
        s_tr[i].obj = NULL;
    }
}

static bool tr_running(const lv_obj_t *o) {
    for (int i = 0; i < OE_LVGL_TRANSITION_MAX; i++) {
        if (s_tr[i].obj == o) return true;
    }
    return false;
}

static bool tr_lists(const lv_style_transition_dsc_t *tr, lv_style_prop_t id) {
    if (!tr || !tr->props) return false;
    for (const lv_style_prop_t *p = tr->props; *p != LV_STYLE_PROP_INV; p++) {
        if (*p == id) return true;
    }
    return false;
}

void lv_style_transition_dsc_init(lv_style_transition_dsc_t *tr, const lv_style_prop_t props[],
                                  lv_anim_path_cb_t path_cb, uint32_t time, uint32_t delay,
                                  void *user_data) {
    if (!tr) return;
    tr->props     = props;
    tr->path_xcb  = path_cb;
    tr->time      = time;
    tr->delay     = delay;
    tr->user_data = user_data;
}

void lv_style_set_transition(lv_style_t *s, const lv_style_transition_dsc_t *tr) {
    if (!s) return;
    s->transition = tr;
    s->mask |= OE_STY_TRANSITION;
}

void lv_obj_set_style_transition(lv_obj_t *obj, const lv_style_transition_dsc_t *tr, lv_style_selector_t sel) {
    (void)sel;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;
    s_obj_styles[idx].local_tr = tr;
}

uint32_t oe_lvgl_transition_count(void) {
    uint32_t n = 0;
    for (int i = 0; i < OE_LVGL_TRANSITION_MAX; i++) n += s_tr[i].obj ? 1u : 0u;
    return n;
}
#endif // OE_LVGL_EXT_ANIM

void oe_lvgl_ext_styles_reset(void) {
    memset(s_obj_styles, 0, sizeof(s_obj_styles));
#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
    memset(s_tr, 0, sizeof(s_tr));
#endif
}

void oe_lvgl_ext_styles_clear_idx(uint16_t pool_idx) {
    if (pool_idx >= OE_UI_MAX_OBJECTS) return;
    memset(&s_obj_styles[pool_idx], 0, sizeof(s_obj_styles[0]));
#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
    // oe_ui already cancelled the deleted object's anims; free their transition slots
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) {
        const lv_obj_t *o = &ctx->pool[pool_idx];
        for (int i = 0; i < OE_LVGL_TRANSITION_MAX; i++) {
            if (s_tr[i].obj == o) s_tr[i].obj = NULL;
        }
    }
#endif
}

void lv_style_init(lv_style_t *style) {
    if (!style) return;
    memset(style, 0, sizeof(*style));
}

void lv_style_reset(lv_style_t *style) {
    lv_style_init(style);
}

void lv_style_set_bg_color(lv_style_t *s, lv_color_t c)        { if (!s) return; s->bg_color = c; s->mask |= OE_STY_BG_COLOR; }
void lv_style_set_bg_opa(lv_style_t *s, lv_opa_t opa)          { if (!s) return; s->bg_opa = opa; s->mask |= OE_STY_BG_OPA; }
void lv_style_set_border_color(lv_style_t *s, lv_color_t c)    { if (!s) return; s->border_color = c; s->mask |= OE_STY_BORDER_COLOR; }
void lv_style_set_border_width(lv_style_t *s, lv_coord_t w)    { if (!s) return; s->border_width = (uint8_t)(w < 0 ? 0 : w); s->mask |= OE_STY_BORDER_WIDTH; }
void lv_style_set_radius(lv_style_t *s, lv_coord_t r)          { if (!s) return; s->radius = (uint8_t)(r < 0 ? 0 : (r > 255 ? 255 : r)); s->mask |= OE_STY_RADIUS; }
void lv_style_set_text_color(lv_style_t *s, lv_color_t c)      { if (!s) return; s->text_color = c; s->mask |= OE_STY_TEXT_COLOR; }
void lv_style_set_text_font(lv_style_t *s, const lv_font_t *f) { if (!s) return; s->text_font = f; s->mask |= OE_STY_TEXT_FONT; }
void lv_style_set_text_align(lv_style_t *s, lv_text_align_t a) { if (!s) return; s->text_align = a; s->mask |= OE_STY_TEXT_ALIGN; }
void lv_style_set_pad_all(lv_style_t *s, lv_coord_t p)         { if (!s) return; s->pad_all = (int8_t)p; s->mask |= OE_STY_PAD_ALL; }
void lv_style_set_pad_row(lv_style_t *s, lv_coord_t g)         { if (!s) return; s->pad_gap = (int8_t)g; s->mask |= OE_STY_PAD_GAP; }
void lv_style_set_pad_column(lv_style_t *s, lv_coord_t g)      { lv_style_set_pad_row(s, g); }
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
void lv_style_set_bg_grad_color(lv_style_t *s, lv_color_t c)   { if (!s) return; s->bg_grad_color = c; s->mask |= OE_STY_BG_GRAD_COLOR; }
void lv_style_set_bg_grad_dir(lv_style_t *s, lv_grad_dir_t d)  { if (!s) return; s->bg_grad_dir = (uint8_t)d; s->mask |= OE_STY_BG_GRAD_DIR; }
void lv_style_set_bg_main_stop(lv_style_t *s, int32_t f)       { if (!s) return; s->bg_main_stop = (uint8_t)(f < 0 ? 0 : (f > 255 ? 255 : f)); s->mask |= OE_STY_BG_MAIN_STOP; }
void lv_style_set_bg_grad_stop(lv_style_t *s, int32_t f)       { if (!s) return; s->bg_grad_stop = (uint8_t)(f < 0 ? 0 : (f > 255 ? 255 : f)); s->mask |= OE_STY_BG_GRAD_STOP; }
void lv_style_set_bg_grad(lv_style_t *s, const lv_grad_dsc_t *g) { if (!s) return; s->bg_grad = g; s->mask |= OE_STY_BG_GRAD; }
#endif

void lv_style_set_line_color(lv_style_t *s, lv_color_t c)  { if (!s) return; s->line_color = c; s->mask |= OE_STY_LINE_COLOR; }
void lv_style_set_line_width(lv_style_t *s, int32_t w)     { if (!s) return; s->line_width = (uint8_t)(w < 0 ? 0 : (w > 255 ? 255 : w)); s->mask |= OE_STY_LINE_WIDTH; }
void lv_style_set_line_rounded(lv_style_t *s, bool en)     { if (!s) return; s->line_rounded = en; s->mask |= OE_STY_LINE_ROUNDED; }
void lv_style_set_arc_color(lv_style_t *s, lv_color_t c)   { if (!s) return; s->arc_color = c; s->mask |= OE_STY_ARC_COLOR; }
void lv_style_set_arc_width(lv_style_t *s, int32_t w)      { if (!s) return; s->arc_width = (uint8_t)(w < 0 ? 0 : (w > 255 ? 255 : w)); s->mask |= OE_STY_ARC_WIDTH; }
void lv_style_set_arc_rounded(lv_style_t *s, bool en)      { if (!s) return; s->arc_rounded = en; s->mask |= OE_STY_ARC_ROUNDED; }
void lv_style_set_length(lv_style_t *s, int32_t len)       { if (!s) return; s->length = (uint8_t)(len < 0 ? 0 : (len > 255 ? 255 : len)); s->mask |= OE_STY_LENGTH; }

void lv_scale_section_set_style(lv_scale_section_t *sec, lv_part_t part, const lv_style_t *st) {
    if (!sec || !st) return;
    const uint32_t p = (uint32_t)part & 0xFF0000u;
    if (p == LV_PART_INDICATOR) {
        if (st->mask & OE_STY_LINE_COLOR) { sec->major_color = st->line_color; sec->has_major_color = true; }
        if (st->mask & OE_STY_LINE_WIDTH) sec->major_width = st->line_width;
        if (st->mask & OE_STY_TEXT_COLOR) { sec->label_color = st->text_color; sec->has_label_color = true; }
    } else if (p == LV_PART_ITEMS) {
        if (st->mask & OE_STY_LINE_COLOR) { sec->minor_color = st->line_color; sec->has_minor_color = true; }
        if (st->mask & OE_STY_LINE_WIDTH) sec->minor_width = st->line_width;
    } else { // LV_PART_MAIN: the arc props (round scales) or the line props (linear)
        if (st->mask & OE_STY_ARC_COLOR)       { sec->main_color = st->arc_color;  sec->has_main_color = true; }
        else if (st->mask & OE_STY_LINE_COLOR) { sec->main_color = st->line_color; sec->has_main_color = true; }
        if (st->mask & OE_STY_ARC_WIDTH)       sec->main_width = st->arc_width;
        else if (st->mask & OE_STY_LINE_WIDTH) sec->main_width = st->line_width;
    }
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    lv_obj_t *owner = oe_ui_scale_owner_of(sec);
    if (ctx && owner) oe_ui_scale_refresh(ctx, owner);
}
void lv_scale_set_section_style_main(lv_obj_t *sc, lv_scale_section_t *sec, const lv_style_t *st) {
    (void)sc; lv_scale_section_set_style(sec, LV_PART_MAIN, st);
}
void lv_scale_set_section_style_indicator(lv_obj_t *sc, lv_scale_section_t *sec, const lv_style_t *st) {
    (void)sc; lv_scale_section_set_style(sec, LV_PART_INDICATOR, st);
}
void lv_scale_set_section_style_items(lv_obj_t *sc, lv_scale_section_t *sec, const lv_style_t *st) {
    (void)sc; lv_scale_section_set_style(sec, LV_PART_ITEMS, st);
}

static void apply_style_entry(lv_obj_t *o, const lv_style_t *s, lv_style_selector_t sel) {
    if (!o || !s) return;
    // Check state selector match (0 = LV_STATE_DEFAULT always applies; otherwise require state bit)
    uint16_t req_state = (uint16_t)(sel & 0xFFFFu);
    if (req_state != 0 && (o->state & req_state) != req_state) return;

    if (s->mask & OE_STY_BG_COLOR)     lv_obj_set_style_bg_color(o, s->bg_color, sel);
    if (s->mask & OE_STY_BG_OPA)       lv_obj_set_style_bg_opa(o, s->bg_opa, sel);
    if (s->mask & OE_STY_BORDER_COLOR) lv_obj_set_style_border_color(o, s->border_color, sel);
    if (s->mask & OE_STY_BORDER_WIDTH) lv_obj_set_style_border_width(o, s->border_width, sel);
    if (s->mask & OE_STY_RADIUS)       lv_obj_set_style_radius(o, s->radius, sel);
    if (s->mask & OE_STY_TEXT_COLOR)   lv_obj_set_style_text_color(o, s->text_color, sel);
    if (s->mask & OE_STY_TEXT_FONT)    lv_obj_set_style_text_font(o, s->text_font, sel);
    if (s->mask & OE_STY_TEXT_ALIGN)   lv_obj_set_style_text_align(o, s->text_align, sel);
    if (s->mask & OE_STY_PAD_ALL)      lv_obj_set_style_pad_all(o, s->pad_all, sel);
    if (s->mask & OE_STY_PAD_GAP)      lv_obj_set_style_pad_row(o, s->pad_gap, sel);
    if (s->mask & OE_STY_LINE_COLOR)   lv_obj_set_style_line_color(o, s->line_color, sel);
    if (s->mask & OE_STY_LINE_WIDTH)   lv_obj_set_style_line_width(o, s->line_width, sel);
    if (s->mask & OE_STY_LINE_ROUNDED) lv_obj_set_style_line_rounded(o, s->line_rounded, sel);
    if (s->mask & OE_STY_ARC_COLOR)    lv_obj_set_style_arc_color(o, s->arc_color, sel);
    if (s->mask & OE_STY_ARC_WIDTH)    lv_obj_set_style_arc_width(o, s->arc_width, sel);
    if (s->mask & OE_STY_ARC_ROUNDED)  lv_obj_set_style_arc_rounded(o, s->arc_rounded, sel);
    if (s->mask & OE_STY_LENGTH)       lv_obj_set_style_length(o, s->length, sel);
#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
    if (s->mask & OE_STY_BG_GRAD_COLOR) lv_obj_set_style_bg_grad_color(o, s->bg_grad_color, sel);
    if (s->mask & OE_STY_BG_GRAD_DIR)   lv_obj_set_style_bg_grad_dir(o, (lv_grad_dir_t)s->bg_grad_dir, sel);
    if (s->mask & OE_STY_BG_MAIN_STOP)  lv_obj_set_style_bg_main_stop(o, s->bg_main_stop, sel);
    if (s->mask & OE_STY_BG_GRAD_STOP)  lv_obj_set_style_bg_grad_stop(o, s->bg_grad_stop, sel);
    if (s->mask & OE_STY_BG_GRAD)       lv_obj_set_style_bg_grad(o, (const lv_grad_dsc_t *)s->bg_grad, sel);
#endif
}

static void cascade(lv_obj_t *obj, const obj_style_list_t *list) {
    for (uint8_t i = 0; i < list->count; i++) {
        apply_style_entry(obj, list->entries[i].style, list->entries[i].sel);
    }
}

#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
// Transition of the current state: the last matching style that has one, a local one overrides
static const lv_style_transition_dsc_t *active_transition(const lv_obj_t *o, const obj_style_list_t *list) {
    if (list->local_tr) return list->local_tr;
    const lv_style_transition_dsc_t *tr = NULL;
    for (uint8_t i = 0; i < list->count; i++) {
        const lv_style_t *s = list->entries[i].style;
        uint16_t req = (uint16_t)(list->entries[i].sel & 0xFFFFu);
        if (req != 0 && (o->state & req) != req) continue;
        if (s && (s->mask & OE_STY_TRANSITION)) tr = s->transition;
    }
    return tr;
}

// Re-cascade with transitions: snapshot the rendered values, cascade to the new targets, then
// animate every listed prop that moved from the snapshot (a running one retargets from there).
static void cascade_animated(oe_ui_ctx_t *ctx, lv_obj_t *obj, const obj_style_list_t *list) {
    const lv_style_transition_dsc_t *tr = active_transition(obj, list);
    if ((!tr || tr->time == 0) && !tr_running(obj)) {
        cascade(obj, list);
        return;
    }
    uint32_t snap[TP_COUNT];
    for (int tp = 0; tp < TP_COUNT; tp++) snap[tp] = tp_get(obj, tp);
    cascade(obj, list);
    oe_ui_anim_path_cb_t path = tr ? oe_lvgl_anim_path_q15(tr->path_xcb) : NULL;
    for (int tp = 0; tp < TP_COUNT; tp++) {
        tr_slot_t *sl = tr_find(obj, tp);
        uint32_t target = tp_get(obj, tp);
        bool listed = tr && tr->time > 0 && tr_lists(tr, k_tp_id[tp]);
        if (!listed || target == snap[tp]) {
            if (sl) { // Not animated in this state (or already there): stop at the target
                oe_ui_anim_stop(ctx, obj, k_tr_exec[tp]);
                sl->obj = NULL;
            }
            continue;
        }
        if (!sl) {
            for (int i = 0; i < OE_LVGL_TRANSITION_MAX && !sl; i++) {
                if (!s_tr[i].obj) sl = &s_tr[i];
            }
            if (!sl) continue; // Pool full: this prop snaps to its target
        }
        sl->obj  = obj;
        sl->tp   = (uint8_t)tp;
        sl->from = snap[tp];
        sl->to   = target;
        oe_ui_anim_cfg_t c = {};
        c.target      = obj;
        c.exec_cb     = k_tr_exec[tp];
        c.user        = sl;
        c.start       = 0;
        c.end         = 256;
        c.duration_us = (int64_t)tr->time * 1000;
        c.delay_us    = (int64_t)tr->delay * 1000;
        c.path        = path; // NULL = linear
        c.done_cb     = tr_done;
        if (oe_ui_anim_start_ex(ctx, &c, ctx->now_us) < 0) { // No anim slot: snapped to `end`
            sl->obj = NULL;
        }
    }
}
#endif

static void refresh_impl(lv_obj_t *obj, bool animate) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;
    const obj_style_list_t *list = &s_obj_styles[idx];
#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
    if (animate) {
        cascade_animated(ctx, obj, list);
        return;
    }
    tr_stop_obj(ctx, obj); // Style list changed: snap to the new cascade
#else
    (void)animate;
#endif
    cascade(obj, list);
}

void lv_obj_refresh_style(lv_obj_t *obj) { refresh_impl(obj, false); }

void oe_lvgl_ext_styles_on_state(lv_obj_t *obj) { refresh_impl(obj, true); }

void lv_obj_add_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj || !style) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    obj_style_list_t *list = &s_obj_styles[idx];
    // Update selector if already attached, else append
    for (uint8_t i = 0; i < list->count; i++) {
        if (list->entries[i].style == style && list->entries[i].sel == sel) {
            lv_obj_refresh_style(obj);
            return;
        }
    }
    if (list->count < OE_LVGL_MAX_STYLES_PER_OBJ) {
        list->entries[list->count].style = style;
        list->entries[list->count].sel   = sel;
        list->count++;
    }
    lv_obj_refresh_style(obj);
}

void lv_obj_remove_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    obj_style_list_t *list = &s_obj_styles[idx];
    uint8_t out = 0;
    for (uint8_t i = 0; i < list->count; i++) {
        bool match_s   = (!style || list->entries[i].style == style);
        bool match_sel = (sel == 0xFFFFFFFFu || list->entries[i].sel == sel);
        if (!(match_s && match_sel)) {
            list->entries[out++] = list->entries[i];
        }
    }
    list->count = out;
    lv_obj_refresh_style(obj);
}

#endif // OE_LVGL_EXT_STYLES
