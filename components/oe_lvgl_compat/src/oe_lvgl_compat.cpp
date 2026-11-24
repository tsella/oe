#include "oe_lvgl_compat.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static oe_ui_ctx_t *s_lv_ctx = NULL;

typedef struct {
    lv_event_cb_t   cb;
    lv_event_code_t filter;
    void           *user_data;
} lv_cb_slot_t;

static lv_cb_slot_t s_lv_cbs[OE_UI_MAX_OBJECTS];

void oe_lvgl_bind_ctx(oe_ui_ctx_t *ctx) {
    s_lv_ctx = ctx;
    memset(s_lv_cbs, 0, sizeof(s_lv_cbs));
}

oe_ui_ctx_t *oe_lvgl_get_ctx(void) {
    return s_lv_ctx;
}

void lv_init(void) {
    if (s_lv_ctx) {
        memset(s_lv_cbs, 0, sizeof(s_lv_cbs));
    }
}

static lv_event_code_t map_oe_ev(oe_ui_event_code_t c) {
    switch (c) {
        case OE_UI_EV_PRESSED:       return LV_EVENT_PRESSED;
        case OE_UI_EV_RELEASED:      return LV_EVENT_RELEASED;
        case OE_UI_EV_CLICKED:       return LV_EVENT_CLICKED;
        case OE_UI_EV_LONG_PRESSED:  return LV_EVENT_LONG_PRESSED;
        case OE_UI_EV_VALUE_CHANGED: return LV_EVENT_VALUE_CHANGED;
        case OE_UI_EV_SCROLL:        return LV_EVENT_SCROLL;
        default:                     return LV_EVENT_ALL;
    }
}

static void lv_event_trampoline(const oe_ui_event_t *ev) {
    if (!ev || !ev->target || !s_lv_ctx) return;
    ptrdiff_t idx = ev->target - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    const lv_cb_slot_t *slot = &s_lv_cbs[idx];
    if (!slot->cb) return;

    lv_event_code_t code = map_oe_ev(ev->code);
    if (slot->filter != LV_EVENT_ALL && slot->filter != code) return;

    lv_event_t lve = {};
    lve.code      = code;
    lve.target    = ev->target;
    lve.user_data = slot->user_data;
    lve.value     = ev->value;
    slot->cb(&lve);
}

void lv_obj_add_event_cb(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *user_data) {
    if (!obj || !cb || !s_lv_ctx) return;
    ptrdiff_t idx = obj - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    s_lv_cbs[idx].cb        = cb;
    s_lv_cbs[idx].filter    = filter;
    s_lv_cbs[idx].user_data = user_data;
    oe_ui_set_event_cb(obj, lv_event_trampoline, user_data);
}

void lv_obj_align(lv_obj_t *o, lv_align_t align, lv_coord_t x_ofs, lv_coord_t y_ofs) {
    if (!o || !s_lv_ctx) return;
    int16_t pw = o->parent ? o->parent->w : s_lv_ctx->dirty.width;
    int16_t ph = o->parent ? o->parent->h : s_lv_ctx->dirty.height;
    int16_t x = 0, y = 0;

    switch (align) {
        case LV_ALIGN_TOP_LEFT:     x = 0;                y = 0;                break;
        case LV_ALIGN_TOP_MID:      x = (pw - o->w) / 2;  y = 0;                break;
        case LV_ALIGN_TOP_RIGHT:    x = pw - o->w;        y = 0;                break;
        case LV_ALIGN_LEFT_MID:     x = 0;                y = (ph - o->h) / 2;  break;
        case LV_ALIGN_CENTER:       x = (pw - o->w) / 2;  y = (ph - o->h) / 2;  break;
        case LV_ALIGN_RIGHT_MID:    x = pw - o->w;        y = (ph - o->h) / 2;  break;
        case LV_ALIGN_BOTTOM_LEFT:  x = 0;                y = ph - o->h;        break;
        case LV_ALIGN_BOTTOM_MID:   x = (pw - o->w) / 2;  y = ph - o->h;        break;
        case LV_ALIGN_BOTTOM_RIGHT: x = pw - o->w;        y = ph - o->h;        break;
        default:                    x = o->x;             y = o->y;             break;
    }
    oe_ui_set_pos(s_lv_ctx, o, (int16_t)(x + x_ofs), (int16_t)(y + y_ofs));
}

// Idiomatic LVGL pattern: `btn = lv_btn_create(scr); lbl = lv_label_create(btn); lv_obj_center(lbl);`
// Creates a non-clickable centered label child so `lv_obj_center(lbl)` never moves `btn`,
// styling `lbl` never mutates `btn`, and pointer hits pass cleanly through to `btn`.
lv_obj_t *lv_label_create(lv_obj_t *parent) {
    if (!s_lv_ctx) return NULL;
    oe_ui_obj_t *lbl = oe_ui_label_create(s_lv_ctx, parent, "");
    if (lbl && parent && parent->type == OE_UI_TYPE_BUTTON) {
        oe_ui_set_size(s_lv_ctx, lbl, parent->w, parent->h);
        lbl->style.text_align = OE_UI_TEXT_CENTER;
        lbl->style.text_color = parent->style.text_color;
    }
    return lbl;
}

void lv_label_set_text(lv_obj_t *o, const char *text) {
    if (!s_lv_ctx || !o) return;
    oe_ui_label_set_text(s_lv_ctx, o, text ? text : "");
}

void lv_label_set_text_fmt(lv_obj_t *o, const char *fmt, ...) {
    if (!s_lv_ctx || !o || !fmt) return;
    char buf[OE_UI_TEXT_MAX];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    oe_ui_label_set_text(s_lv_ctx, o, buf);
}

void lv_dropdown_set_options(lv_obj_t *o, const char *newline_opts) {
    if (!s_lv_ctx || !o || o->type != OE_UI_TYPE_DROPDOWN) return;
    o->data.dd_count    = 0;
    o->data.dd_selected = 0;
    if (newline_opts) {
        const char *p = newline_opts;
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
    oe_ui_invalidate(s_lv_ctx, o);
}
