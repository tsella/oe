// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_ui_core.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#if defined(ESP_PLATFORM)
#include "esp_attr.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

// PSRAM pool for multi-series chart extra series (series 1..3; 0 B internal DRAM)
static constexpr int kChartExtPool = 8;
static EXT_RAM_BSS_ATTR oe_ui_chart_ext_t s_chart_ext_pool[kChartExtPool];

static bool chart_ext_owned(const oe_ui_chart_ext_t *e) {
    const oe_ui_obj_t *ow = e->owner;
    return ow && ow->in_use && ow->type == OE_UI_TYPE_CHART && ow->data.chart_ext == e;
}

static void chart_ext_on_delete(oe_ui_obj_t *o) {
    if (!o || o->type != OE_UI_TYPE_CHART) return;
    if (o->data.chart_ext && o->data.chart_ext->owner == o) {
        o->data.chart_ext->owner = NULL;
        o->data.chart_ext = NULL;
    }
}

static oe_ui_chart_ext_t *chart_ext_get(oe_ui_obj_t *o, bool create) {
    if (!o || !o->in_use || o->type != OE_UI_TYPE_CHART) return NULL;
    oe_ui_chart_ext_t *e = o->data.chart_ext;
    if (e && e->owner == o) return e;
    if (!create) return NULL;
    oe_ui_add_delete_listener(chart_ext_on_delete);
    for (int i = 0; i < kChartExtPool; i++) {
        oe_ui_chart_ext_t *c = &s_chart_ext_pool[i];
        if (chart_ext_owned(c)) continue;
        memset(c, 0, sizeof(*c));
        c->owner = o;
        o->data.chart_ext = c;
        return c;
    }
    return NULL;
}

static void safe_copy(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t n = strlen(src);
    if (n >= dst_sz) {
        n = dst_sz - 1;
        while (n > 0 && ((uint8_t)src[n] & 0xC0) == 0x80) n--; // Never split a UTF-8 sequence
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

oe_ui_obj_t *oe_ui_screen_create(oe_ui_ctx_t *ctx) {
    oe_ui_obj_t *s = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SCREEN, NULL);
    if (!s) return NULL;
    s->w              = ctx->dirty.width;
    s->h              = ctx->dirty.height;
    s->style.has_bg   = true;
    s->style.bg_color = ctx->theme.bg_canvas;
    return s;
}

oe_ui_obj_t *oe_ui_card_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h) {
    oe_ui_obj_t *c = oe_ui_obj_alloc(ctx, OE_UI_TYPE_CARD, parent);
    if (!c) return NULL;
    c->w                  = w;
    c->h                  = h;
    c->style.has_bg       = true;
    c->style.bg_color     = ctx->theme.bg_card;
    c->style.border_color = ctx->theme.border;
    c->style.border_width = 1;
    c->style.radius       = 18;
    c->style.pad_x        = 12;
    c->style.pad_y        = 10;
    c->style.gap          = 8;
    return c;
}

oe_ui_obj_t *oe_ui_label_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *text) {
    oe_ui_obj_t *l = oe_ui_obj_alloc(ctx, OE_UI_TYPE_LABEL, parent);
    if (!l) return NULL;
    l->w                = 180;
    l->h                = 24;
    l->style.has_bg     = false;
    l->style.text_color = ctx->theme.text_primary;
    l->style.text_align = OE_UI_TEXT_CENTER;
    safe_copy(l->data.text, sizeof(l->data.text), text);
    return l;
}

oe_ui_obj_t *oe_ui_button_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *label, int16_t w, int16_t h) {
    oe_ui_obj_t *b = oe_ui_obj_alloc(ctx, OE_UI_TYPE_BUTTON, parent);
    if (!b) return NULL;
    b->w                  = w;
    b->h                  = h;
    b->flags             |= OE_UI_FLAG_CLICKABLE;
    b->style.has_bg       = true;
    b->style.bg_color     = ctx->theme.primary;
    b->style.border_color = ctx->theme.primary;
    b->style.border_width = 1;
    b->style.radius       = (uint8_t)(h / 2);
    b->style.text_color   = oe_ui_rgb(0, 0, 0);
    b->style.text_align   = OE_UI_TEXT_CENTER;
    safe_copy(b->data.text, sizeof(b->data.text), label);
    return b;
}

oe_ui_obj_t *oe_ui_switch_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, bool checked) {
    oe_ui_obj_t *sw = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SWITCH, parent);
    if (!sw) return NULL;
    sw->w                  = 64;
    sw->h                  = 34;
    sw->flags             |= OE_UI_FLAG_CLICKABLE;
    sw->style.accent_color = ctx->theme.success;
    sw->style.track_color  = ctx->theme.track;
    sw->style.border_color = ctx->theme.border;
    sw->style.radius       = 17;
    if (checked) {
        sw->state        |= OE_UI_STATE_CHECKED;
        sw->data.value    = 1;
        sw->data.anim_val = 1.0f;
    }
    return sw;
}

oe_ui_obj_t *oe_ui_checkbox_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *label, bool checked) {
    oe_ui_obj_t *cb = oe_ui_obj_alloc(ctx, OE_UI_TYPE_CHECKBOX, parent);
    if (!cb) return NULL;
    cb->w                  = 180;
    cb->h                  = 32;
    cb->flags             |= OE_UI_FLAG_CLICKABLE;
    cb->style.accent_color = ctx->theme.primary;
    cb->style.track_color  = ctx->theme.bg_card_elevated;
    cb->style.border_color = ctx->theme.border;
    cb->style.text_color   = ctx->theme.text_primary;
    safe_copy(cb->data.text, sizeof(cb->data.text), label);
    if (checked) {
        cb->state     |= OE_UI_STATE_CHECKED;
        cb->data.value = 1;
    }
    return cb;
}

oe_ui_obj_t *oe_ui_slider_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w,
                                 int32_t min_v, int32_t max_v, int32_t val) {
    oe_ui_obj_t *sl = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SLIDER, parent);
    if (!sl) return NULL;
    sl->w                  = w;
    sl->h                  = 36;
    sl->flags             |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_DRAGGABLE;
    sl->style.accent_color = ctx->theme.primary;
    sl->style.track_color  = ctx->theme.track;
    sl->data.min_val       = min_v;
    sl->data.max_val       = (max_v > min_v) ? max_v : (min_v + 1);
    if (val < sl->data.min_val) val = sl->data.min_val;
    if (val > sl->data.max_val) val = sl->data.max_val;
    sl->data.value         = val;
    sl->data.anim_val      = (float)val;
    return sl;
}

oe_ui_obj_t *oe_ui_arc_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size,
                              int32_t min_v, int32_t max_v, int32_t val) {
    oe_ui_obj_t *a = oe_ui_obj_alloc(ctx, OE_UI_TYPE_ARC, parent);
    if (!a) return NULL;
    a->w                  = size;
    a->h                  = size;
    a->flags             |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_DRAGGABLE;
    a->style.accent_color = ctx->theme.warning;
    a->style.track_color  = ctx->theme.track;
    a->style.text_color   = ctx->theme.text_primary;
    a->data.min_val       = min_v;
    a->data.max_val       = (max_v > min_v) ? max_v : (min_v + 1);
    if (val < a->data.min_val) val = a->data.min_val;
    if (val > a->data.max_val) val = a->data.max_val;
    a->data.value         = val;
    a->data.anim_val      = (float)val;
    a->data.arc_start_deg = 225;
    a->data.arc_end_deg   = 495; // 270 deg sweep (7:30 -> 4:30 clockwise through 12:00)
    a->data.arc_thickness = 12;
    return a;
}

oe_ui_obj_t *oe_ui_bar_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h,
                              int32_t min_v, int32_t max_v, int32_t val) {
    oe_ui_obj_t *b = oe_ui_obj_alloc(ctx, OE_UI_TYPE_BAR, parent);
    if (!b) return NULL;
    b->w                  = w;
    b->h                  = h;
    b->style.accent_color = ctx->theme.secondary;
    b->style.track_color  = ctx->theme.track;
    b->style.radius       = (uint8_t)(h / 2);
    b->data.min_val       = min_v;
    b->data.max_val       = (max_v > min_v) ? max_v : (min_v + 1);
    if (val < b->data.min_val) val = b->data.min_val;
    if (val > b->data.max_val) val = b->data.max_val;
    b->data.value         = val;
    b->data.anim_val      = (float)val;
    return b;
}

oe_ui_obj_t *oe_ui_roller_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *initial_text) {
    oe_ui_obj_t *r = oe_ui_obj_alloc(ctx, OE_UI_TYPE_ROLLER, parent);
    if (!r) return NULL;
    r->w                  = 180;
    r->h                  = 56;
    r->style.has_bg       = true;
    r->style.bg_color     = ctx->theme.bg_card;
    r->style.border_color = ctx->theme.border;
    r->style.border_width = 1;
    r->style.radius       = 14;
    r->style.text_color   = ctx->theme.text_primary;
    safe_copy(r->data.text, sizeof(r->data.text), initial_text);
    safe_copy(r->data.prev_text, sizeof(r->data.prev_text), initial_text);
    r->data.roll_progress = 1.0f;
    return r;
}

oe_ui_obj_t *oe_ui_chart_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h,
                                float min_v, float max_v) {
    oe_ui_obj_t *ch = oe_ui_obj_alloc(ctx, OE_UI_TYPE_CHART, parent);
    if (!ch) return NULL;
    ch->w                  = w;
    ch->h                  = h;
    ch->style.has_bg       = true;
    ch->style.bg_color     = ctx->theme.bg_card;
    ch->style.border_color = ctx->theme.border;
    ch->style.border_width = 1;
    ch->style.radius       = 14;
    ch->style.accent_color = ctx->theme.success;
    ch->data.chart_min      = min_v;
    ch->data.chart_max      = (max_v > min_v) ? max_v : (min_v + 1.0f);
    ch->data.chart_warn_val = ch->data.chart_max + 1.0f;
    ch->data.chart_type     = OE_UI_CHART_BAR;
    ch->data.chart_n_series = 0;
    ch->data.chart_ext      = NULL;
    return ch;
}

oe_ui_obj_t *oe_ui_scroll_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h) {
    oe_ui_obj_t *sc = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SCROLL, parent);
    if (!sc) return NULL;
    sc->w             = w;
    sc->h             = h;
    sc->flags        |= OE_UI_FLAG_CLICKABLE | OE_UI_FLAG_CLIP_CHILD;
    sc->layout        = OE_UI_LAYOUT_FLEX_COL;
    sc->align_main    = OE_UI_ALIGN_START;
    sc->align_cross   = OE_UI_ALIGN_CENTER;
    sc->style.gap     = 10;
    sc->style.pad_x   = 8;
    sc->style.pad_y   = 8;
    sc->data.content_h = h;
    return sc;
}

oe_ui_obj_t *oe_ui_toast_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_obj_t *t = oe_ui_obj_alloc(ctx, OE_UI_TYPE_TOAST, parent);
    if (!t) return NULL;
    t->w                  = 248;
    t->h                  = 38;
    t->x                  = (int16_t)((ctx->dirty.width - t->w) / 2);
    t->y                  = 352;
    t->flags              = OE_UI_FLAG_HIDDEN; // Hidden until oe_ui_toast_show()
    t->style.has_bg       = true;
    t->style.bg_color     = ctx->theme.bg_card_elevated;
    t->style.border_color = ctx->theme.primary;
    t->style.border_width = 1;
    t->style.radius       = 19;
    t->style.text_color   = ctx->theme.text_primary;
    t->style.text_align   = OE_UI_TEXT_CENTER;
    return t;
}

oe_ui_obj_t *oe_ui_modal_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *title, int16_t w, int16_t h) {
    oe_ui_obj_t *m = oe_ui_obj_alloc(ctx, OE_UI_TYPE_MODAL, parent);
    if (!m) return NULL;
    m->w                  = w;
    m->h                  = h;
    m->x                  = (int16_t)((ctx->dirty.width - w) / 2);
    m->y                  = (int16_t)((ctx->dirty.height - h) / 2);
    m->flags              = OE_UI_FLAG_HIDDEN | OE_UI_FLAG_MODAL_TRAP | OE_UI_FLAG_CLICKABLE;
    m->layout             = OE_UI_LAYOUT_FLEX_COL;
    m->align_main         = OE_UI_ALIGN_CENTER;
    m->align_cross        = OE_UI_ALIGN_CENTER;
    m->style.has_bg       = true;
    m->style.bg_color     = ctx->theme.bg_card_elevated;
    m->style.border_color = ctx->theme.primary;
    m->style.border_width = 2;
    m->style.radius       = 22;
    m->style.pad_x        = 16;
    m->style.pad_y        = 16;
    m->style.gap          = 12;
    safe_copy(m->data.text, sizeof(m->data.text), title);
    return m;
}

// ============================================================================
// Typed Mutators
// ============================================================================
void oe_ui_label_set_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const char *text) {
    if (!ctx || !obj || !text) return;
    if (strcmp(obj->data.text, text) == 0) return;
    safe_copy(obj->data.text, sizeof(obj->data.text), text);
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_label_set_text_fmt(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const char *fmt, ...) {
    if (!ctx || !obj || !fmt) return;
    char buf[OE_UI_TEXT_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    oe_ui_label_set_text(ctx, obj, buf);
}

void oe_ui_switch_set_checked(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, bool checked, bool animate) {
    if (!ctx || !obj) return;
    bool cur = (obj->state & OE_UI_STATE_CHECKED) != 0;
    if (cur == checked && (!animate || obj->data.anim_val == (checked ? 1.0f : 0.0f))) return;
    if (checked) obj->state |= OE_UI_STATE_CHECKED;
    else obj->state &= (uint16_t)~OE_UI_STATE_CHECKED;
    if (cur != checked) oe_ui_notify_state(ctx, obj);
    obj->data.value = checked ? 1 : 0;
    if (!animate) {
        obj->data.anim_val = checked ? 1.0f : 0.0f;
        obj->data.anim_vel = 0.0f;
    }
    oe_ui_invalidate(ctx, obj);
}

bool oe_ui_switch_is_checked(const oe_ui_obj_t *obj) {
    return obj && ((obj->state & OE_UI_STATE_CHECKED) != 0);
}

void oe_ui_slider_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t val) {
    if (!ctx || !obj) return;
    if (val < obj->data.min_val) val = obj->data.min_val;
    if (val > obj->data.max_val) val = obj->data.max_val;
    if (obj->data.value == val) return;
    oe_ui_invalidate_value(ctx, obj, (float)obj->data.value, (float)val); // Knob / swept arc only
    obj->data.value    = val;
    obj->data.anim_val = (float)val;
}

void oe_ui_arc_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t val) {
    oe_ui_slider_set_value(ctx, obj, val);
}

void oe_ui_arc_set_angles(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int16_t start_deg, int16_t end_deg, uint8_t thickness) {
    if (!ctx || !obj || obj->type != OE_UI_TYPE_ARC) return; // P2-1: union payload is per-type
    obj->data.arc_start_deg = start_deg;
    obj->data.arc_end_deg   = end_deg;
    obj->data.arc_thickness = thickness;
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_bar_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t val, bool animate) {
    if (!ctx || !obj) return;
    if (val < obj->data.min_val) val = obj->data.min_val;
    if (val > obj->data.max_val) val = obj->data.max_val;
    if (obj->data.value == val && !animate) return;
    float prev_val = obj->data.anim_val;
    obj->data.value = val;
    if (!animate) {
        obj->data.anim_val = (float)val;
        obj->data.anim_vel = 0.0f;
        oe_ui_invalidate_value(ctx, obj, prev_val, (float)val); // Fill-end strip only
    } else {
        oe_ui_invalidate(ctx, obj); // The spring invalidates each step (oe_ui_tick_anims)
    }
}

void oe_ui_roller_set_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const char *text, int64_t now_us) {
    if (!ctx || !obj || !text || obj->type != OE_UI_TYPE_ROLLER) return;
    if (strcmp(obj->data.text, text) == 0) return;
    safe_copy(obj->data.prev_text, sizeof(obj->data.prev_text), obj->data.text);
    safe_copy(obj->data.text, sizeof(obj->data.text), text);
    oe_ui_anim_start(ctx, obj, &obj->data.roll_progress, 0.0f, 1.0f, now_us, 220000LL, OE_UI_ANIM_EASE_OUT);
}

void oe_ui_chart_push(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float val) {
    if (!ctx || !obj || obj->type != OE_UI_TYPE_CHART) return;
    obj->data.chart_pts[obj->data.chart_head] = val;
    obj->data.chart_head = (uint8_t)((obj->data.chart_head + 1) % OE_UI_CHART_MAX_PTS);
    if (obj->data.chart_count < OE_UI_CHART_MAX_PTS) obj->data.chart_count++;
    oe_ui_invalidate(ctx, obj);
}

int oe_ui_chart_add_series(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_color_t color) {
    if (!ctx || !obj || obj->type != OE_UI_TYPE_CHART) return -1;
    if (obj->data.chart_n_series == 0) {
        obj->style.accent_color = color;
        obj->data.chart_n_series = 1;
        oe_ui_invalidate(ctx, obj);
        return 0;
    }
    if (obj->data.chart_n_series >= OE_UI_CHART_MAX_SERIES) return -1;
    oe_ui_chart_ext_t *ext = chart_ext_get(obj, true);
    if (!ext) return -1;
    int idx = obj->data.chart_n_series;
    oe_ui_chart_series_t *s = &ext->extra[idx - 1];
    memset(s, 0, sizeof(*s));
    s->color = color;
    s->used  = true;
    obj->data.chart_n_series = (uint8_t)(idx + 1);
    oe_ui_invalidate(ctx, obj);
    return idx;
}

void oe_ui_chart_push_series(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int series_idx, float val) {
    if (!ctx || !obj || obj->type != OE_UI_TYPE_CHART) return;
    if (series_idx == 0) {
        oe_ui_chart_push(ctx, obj, val);
        return;
    }
    if (series_idx < 1 || series_idx >= OE_UI_CHART_MAX_SERIES) return;
    oe_ui_chart_ext_t *ext = chart_ext_get(obj, false);
    if (!ext) return;
    oe_ui_chart_series_t *s = &ext->extra[series_idx - 1];
    if (!s->used) return;
    s->pts[s->head] = val;
    s->head = (uint8_t)((s->head + 1) % OE_UI_CHART_MAX_PTS);
    if (s->count < OE_UI_CHART_MAX_PTS) s->count++;
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_chart_set_type(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_chart_type_t type) {
    if (!ctx || !obj || obj->type != OE_UI_TYPE_CHART) return;
    uint8_t t = (type == OE_UI_CHART_LINE) ? (uint8_t)OE_UI_CHART_LINE : (uint8_t)OE_UI_CHART_BAR;
    if (obj->data.chart_type == t) return;
    obj->data.chart_type = t;
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_chart_set_warn(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float warn_val) {
    if (!ctx || !obj || obj->type != OE_UI_TYPE_CHART) return;
    obj->data.chart_warn_val = warn_val;
    oe_ui_invalidate(ctx, obj);
}

void oe_ui_toast_show(oe_ui_ctx_t *ctx, oe_ui_obj_t *toast, const char *msg, int64_t now_us, int64_t dur_ms) {
    if (!ctx || !toast) return;
    safe_copy(toast->data.text, sizeof(toast->data.text), msg);
    toast->data.expire_us = (dur_ms > 0) ? (now_us + dur_ms * 1000LL) : 0;
    oe_ui_set_visible(ctx, toast, true);
    oe_ui_invalidate(ctx, toast);
}

void oe_ui_modal_show(oe_ui_ctx_t *ctx, oe_ui_obj_t *modal, bool show) {
    if (!ctx || !modal) return;
    oe_ui_set_visible(ctx, modal, show);
    oe_ui_invalidate_all(ctx); // Modal adds/removes dimmed backdrop cleanly
}

oe_ui_obj_t *oe_ui_dropdown_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h,
                                   const char *newline_options) {
    oe_ui_obj_t *dd = oe_ui_obj_alloc(ctx, OE_UI_TYPE_DROPDOWN, parent);
    if (!dd) return NULL;
    dd->w                  = w;
    dd->h                  = h;
    dd->flags             |= OE_UI_FLAG_CLICKABLE;
    dd->style.has_bg       = true;
    dd->style.bg_color     = ctx->theme.bg_card_elevated;
    dd->style.border_color = ctx->theme.primary;
    dd->style.border_width = 1;
    dd->style.radius       = 12;
    dd->style.text_color   = ctx->theme.text_primary;
    dd->style.accent_color = ctx->theme.primary;

    if (newline_options) {
        const char *p = newline_options;
        while (*p && dd->data.dd_count < OE_UI_DROPDOWN_MAX_OPT) {
            const char *nl = strchr(p, '\n');
            size_t len = nl ? (size_t)(nl - p) : strlen(p);
            if (len >= OE_UI_DROPDOWN_OPT_LEN) len = OE_UI_DROPDOWN_OPT_LEN - 1;
            memcpy(dd->data.dd_options[dd->data.dd_count], p, len);
            dd->data.dd_options[dd->data.dd_count][len] = '\0';
            dd->data.dd_count++;
            if (!nl) break;
            p = nl + 1;
        }
    }
    dd->data.dd_selected = 0;
    dd->data.value       = 0;
    return dd;
}

void oe_ui_dropdown_set_selected(oe_ui_ctx_t *ctx, oe_ui_obj_t *dd, uint8_t index) {
    if (!ctx || !dd || dd->type != OE_UI_TYPE_DROPDOWN || dd->data.dd_count == 0) return;
    if (index >= dd->data.dd_count) index = (uint8_t)(dd->data.dd_count - 1);
    if (dd->data.dd_selected == index) return;
    dd->data.dd_selected = index;
    dd->data.value       = index;
    oe_ui_invalidate(ctx, dd);
}

uint8_t oe_ui_dropdown_get_selected(const oe_ui_obj_t *dd) {
    return (dd && dd->type == OE_UI_TYPE_DROPDOWN) ? dd->data.dd_selected : 0;
}

const char *oe_ui_dropdown_get_selected_str(const oe_ui_obj_t *dd) {
    if (!dd || dd->type != OE_UI_TYPE_DROPDOWN || dd->data.dd_count == 0) return "";
    return dd->data.dd_options[dd->data.dd_selected];
}

oe_ui_obj_t *oe_ui_text_input_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h,
                                     const char *placeholder) {
    oe_ui_obj_t *inp = oe_ui_obj_alloc(ctx, OE_UI_TYPE_TEXT_INPUT, parent);
    if (!inp) return NULL;
    inp->w                  = w;
    inp->h                  = h;
    inp->flags             |= OE_UI_FLAG_CLICKABLE;
    inp->style.has_bg       = true;
    inp->style.bg_color     = ctx->theme.bg_card_elevated;
    inp->style.border_color = ctx->theme.border;
    inp->style.border_width = 1;
    inp->style.radius       = 12;
    inp->style.text_color   = ctx->theme.text_primary;
    inp->style.accent_color = ctx->theme.primary;
    safe_copy(inp->data.placeholder, sizeof(inp->data.placeholder), placeholder);
    return inp;
}

void oe_ui_text_input_set_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *inp, const char *text) {
    if (!ctx || !inp || !text) return;
    if (strcmp(inp->data.text, text) == 0) return;
    safe_copy(inp->data.text, sizeof(inp->data.text), text);
    oe_ui_invalidate(ctx, inp);
}

const char *oe_ui_text_input_get_text(const oe_ui_obj_t *inp) {
    return inp ? inp->data.text : "";
}

void oe_ui_text_input_set_password(oe_ui_ctx_t *ctx, oe_ui_obj_t *inp, bool is_password) {
    if (!ctx || !inp || inp->type != OE_UI_TYPE_TEXT_INPUT) return;
    inp->data.is_password = is_password;
    oe_ui_invalidate(ctx, inp);
}

void oe_ui_card_set_image(oe_ui_ctx_t *ctx, oe_ui_obj_t *card, const uint16_t *buf_be, int16_t img_w, int16_t img_h) {
    if (!ctx || !card || (card->type != OE_UI_TYPE_CARD && card->type != OE_UI_TYPE_MODAL)) return;
    card->data.img_be = buf_be;
    card->data.img_w  = (buf_be && img_w > 0) ? img_w : 0;
    card->data.img_h  = (buf_be && img_h > 0) ? img_h : 0;
    oe_ui_invalidate(ctx, card);
}

void oe_ui_set_text_dir(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_text_dir_t dir) {
    if (!ctx || !obj) return;
    if (obj->style.text_dir == dir) return;
    obj->style.text_dir = dir;
    oe_ui_invalidate(ctx, obj);
}

oe_ui_obj_t *oe_ui_keyboard_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_obj_t *kb = oe_ui_obj_alloc(ctx, OE_UI_TYPE_KEYBOARD, parent);
    if (!kb) return NULL;
    kb->x                  = 0;
    kb->y                  = 0;
    kb->w                  = ctx->dirty.width;
    kb->h                  = ctx->dirty.height;
    kb->flags              = OE_UI_FLAG_HIDDEN | OE_UI_FLAG_MODAL_TRAP | OE_UI_FLAG_CLICKABLE;
    kb->style.has_bg       = true;
    kb->style.bg_color     = ctx->theme.bg_card;
    kb->style.border_color = ctx->theme.primary;
    kb->style.accent_color = ctx->theme.primary;
    kb->data.kb_lang       = OE_UI_KB_EN;
    kb->data.kb_lang_mask  = OE_UI_KB_LANG_MASK_ALL;
    kb->data.kb_custom     = NULL;
    return kb;
}

void oe_ui_keyboard_set_lang(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, oe_ui_kb_lang_t lang) {
    if (!ctx || !kb || kb->type != OE_UI_TYPE_KEYBOARD) return;
    if ((int)lang < 0 || lang >= OE_UI_KB_LANG_COUNT) lang = OE_UI_KB_EN;
    kb->data.kb_custom  = NULL;
    kb->data.kb_lang    = lang;
    kb->data.kb_symbols = false;
    oe_ui_invalidate_all(ctx);
}

oe_ui_kb_lang_t oe_ui_keyboard_get_lang(const oe_ui_obj_t *kb) {
    return (kb && kb->type == OE_UI_TYPE_KEYBOARD) ? kb->data.kb_lang : OE_UI_KB_EN;
}

void oe_ui_keyboard_set_lang_mask(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, uint8_t mask) {
    if (!ctx || !kb || kb->type != OE_UI_TYPE_KEYBOARD) return;
    mask &= OE_UI_KB_LANG_MASK_ALL;
    if (mask == 0) mask = (uint8_t)(1u << OE_UI_KB_EN);
    kb->data.kb_lang_mask = mask;
    if (!(mask & (1u << kb->data.kb_lang))) {
        for (int i = 0; i < OE_UI_KB_LANG_COUNT; i++) {
            if (mask & (1u << i)) {
                kb->data.kb_lang = (oe_ui_kb_lang_t)i;
                break;
            }
        }
    }
    oe_ui_invalidate_all(ctx);
}

void oe_ui_keyboard_cycle_lang(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb) {
    if (!ctx || !kb || kb->type != OE_UI_TYPE_KEYBOARD) return;
    uint8_t mask = kb->data.kb_lang_mask & OE_UI_KB_LANG_MASK_ALL;
    if (mask == 0) mask = OE_UI_KB_LANG_MASK_ALL;
    kb->data.kb_custom  = NULL;
    kb->data.kb_symbols = false;
    for (int step = 1; step <= OE_UI_KB_LANG_COUNT; step++) {
        int cand = ((int)kb->data.kb_lang + step) % OE_UI_KB_LANG_COUNT;
        if (mask & (1u << cand)) {
            kb->data.kb_lang = (oe_ui_kb_lang_t)cand;
            break;
        }
    }
    oe_dirty_mark(&ctx->dirty, 30, 48, 436, 366);
}

void oe_ui_keyboard_set_custom_layout(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, const oe_ui_kb_layout_t *layout) {
    if (!ctx || !kb || kb->type != OE_UI_TYPE_KEYBOARD) return;
    kb->data.kb_custom  = layout;
    kb->data.kb_symbols = false;
    oe_ui_invalidate_all(ctx);
}

void oe_ui_keyboard_open(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, oe_ui_obj_t *target_input) {
    if (!ctx || !kb || !target_input || kb->type != OE_UI_TYPE_KEYBOARD ||
        target_input->type != OE_UI_TYPE_TEXT_INPUT) return;
    kb->data.kb_target  = target_input;
    kb->data.kb_symbols = false;
    target_input->state |= OE_UI_STATE_FOCUSED;
    oe_ui_notify_state(ctx, target_input);
    ctx->active_keyboard = kb;
    oe_ui_set_visible(ctx, kb, true);
    oe_ui_invalidate_all(ctx);
}

void oe_ui_keyboard_close(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb) {
    if (!ctx || !kb || kb->type != OE_UI_TYPE_KEYBOARD) return;
    if (kb->data.kb_target) {
        kb->data.kb_target->state &= (uint16_t)~OE_UI_STATE_FOCUSED;
        oe_ui_notify_state(ctx, kb->data.kb_target);
        kb->data.kb_target = NULL;
    }
    if (ctx->active_keyboard == kb) ctx->active_keyboard = NULL;
    oe_ui_set_visible(ctx, kb, false);
    oe_ui_invalidate_all(ctx);
}

// ---------------------------------------------------------------------------
// LVGL Pro parity Phase 2, M1: spinner, LED, line
// ---------------------------------------------------------------------------
oe_ui_obj_t *oe_ui_spinner_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size) {
    oe_ui_obj_t *sp = oe_ui_obj_alloc(ctx, OE_UI_TYPE_SPINNER, parent);
    if (!sp) return NULL;
    sp->w                   = size;
    sp->h                   = size;
    sp->style.accent_color  = ctx->theme.primary;
    sp->style.track_color   = ctx->theme.track;
    sp->data.spin_period_ms = 1000; // LVGL 9 defaults
    sp->data.spin_arc_deg   = 200;
    sp->data.spin_thickness = (uint8_t)(size >= 60 ? 8 : (size >= 30 ? 5 : 3));
    oe_ui_spinner_angles(sp->data.spin_period_ms, sp->data.spin_arc_deg, 0,
                         &sp->data.spin_tail_deg, &sp->data.spin_head_deg);
    return sp;
}

void oe_ui_spinner_set_anim_params(oe_ui_ctx_t *ctx, oe_ui_obj_t *sp, uint32_t period_ms, uint32_t arc_deg) {
    if (!ctx || !sp || sp->type != OE_UI_TYPE_SPINNER) return;
    if (period_ms < 100) period_ms = 100;
    if (period_ms > 60000) period_ms = 60000;
    if (arc_deg < 10) arc_deg = 10;
    if (arc_deg > 350) arc_deg = 350;
    sp->data.spin_period_ms = (uint16_t)period_ms;
    sp->data.spin_arc_deg   = (uint16_t)arc_deg;
    sp->data.spin_t0_us     = 0; // Restart the phase on the next tick
    oe_ui_spinner_angles(period_ms, arc_deg, 0, &sp->data.spin_tail_deg, &sp->data.spin_head_deg);
    oe_ui_invalidate(ctx, sp);
}

void oe_ui_spinner_angles(uint32_t period_ms, uint32_t arc_deg, uint32_t t_ms, int16_t *tail, int16_t *head) {
    if (period_ms == 0) period_ms = 1000;
    uint32_t ph = t_ms % period_ms;
    // Q15 phase without a per-pixel divide (once per frame per spinner)
    int32_t p = (int32_t)(((uint64_t)ph << 15) / period_ms);
    // Tail eases in and out over one turn; the segment grows to arc_deg mid-turn and shrinks back,
    // so the head leads early and the tail catches up late.
    int32_t tail_q = oe_ui_anim_path_ease_in_out(p);
    int32_t min_len = (int32_t)arc_deg / 6;
    if (min_len < 8) min_len = 8;
    int32_t tri = (p < 16384) ? (p * 2) : ((32768 - p) * 2); // 0 -> 1 -> 0 (Q15)
    int32_t bump = oe_ui_anim_path_ease_in_out(tri);
    int32_t t_deg = (int32_t)((360 * (int64_t)tail_q) >> 15);
    int32_t len = min_len + (int32_t)(((int64_t)((int32_t)arc_deg - min_len) * bump) >> 15);
    if (t_deg >= 360) t_deg -= 360;
    if (tail) *tail = (int16_t)t_deg;
    if (head) *head = (int16_t)(t_deg + len);
}

oe_ui_obj_t *oe_ui_led_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size) {
    oe_ui_obj_t *l = oe_ui_obj_alloc(ctx, OE_UI_TYPE_LED, parent);
    if (!l) return NULL;
    l->w                  = size;
    l->h                  = size;
    l->style.accent_color = ctx->theme.primary;
    l->data.value         = OE_UI_LED_BRIGHT_MAX;
    return l;
}

void oe_ui_led_set_brightness(oe_ui_ctx_t *ctx, oe_ui_obj_t *led, uint8_t bright) {
    if (!ctx || !led || led->type != OE_UI_TYPE_LED || led->data.value == (int32_t)bright) return;
    led->data.value = bright;
    oe_ui_invalidate(ctx, led);
}

uint8_t oe_ui_led_get_brightness(const oe_ui_obj_t *led) {
    return (led && led->type == OE_UI_TYPE_LED) ? (uint8_t)led->data.value : 0;
}

oe_ui_obj_t *oe_ui_line_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent) {
    oe_ui_obj_t *l = oe_ui_obj_alloc(ctx, OE_UI_TYPE_LINE, parent);
    if (!l) return NULL;
    l->style.accent_color = ctx->theme.text_primary;
    l->data.line_width     = 2;
    l->data.line_round     = true;
    l->flags              |= OE_UI_FLAG_SIZE_CONTENT;
    return l;
}

static void line_fit(oe_ui_obj_t *l) {
    if (!(l->flags & OE_UI_FLAG_SIZE_CONTENT)) return;
    int32_t mx = 0, my = 0;
    for (uint16_t i = 0; i < l->data.line_count; i++) {
        if (l->data.line_pts[i].x > mx) mx = l->data.line_pts[i].x;
        if (l->data.line_pts[i].y > my) my = l->data.line_pts[i].y;
    }
    l->w = (int16_t)(mx + 1 > INT16_MAX ? INT16_MAX : mx + 1);
    l->h = (int16_t)(my + 1 > INT16_MAX ? INT16_MAX : my + 1);
}

void oe_ui_line_set_points(oe_ui_ctx_t *ctx, oe_ui_obj_t *line, const oe_ui_point_t *pts, uint16_t count) {
    if (!ctx || !line || line->type != OE_UI_TYPE_LINE) return;
    oe_ui_invalidate(ctx, line); // Old extent
    line->data.line_pts   = pts;
    line->data.line_count = pts ? count : 0;
    line_fit(line);
    ctx->layout_dirty = true;
    oe_ui_invalidate(ctx, line);
}

void oe_ui_line_set_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *line, uint8_t width, bool round_caps) {
    if (!ctx || !line || line->type != OE_UI_TYPE_LINE) return;
    oe_ui_invalidate(ctx, line);
    line->data.line_width = width ? width : 1;
    line->data.line_round = round_caps;
    oe_ui_invalidate(ctx, line);
}

void oe_ui_line_set_y_invert(oe_ui_ctx_t *ctx, oe_ui_obj_t *line, bool invert) {
    if (!ctx || !line || line->type != OE_UI_TYPE_LINE || line->data.line_y_invert == invert) return;
    line->data.line_y_invert = invert;
    oe_ui_invalidate(ctx, line);
}
