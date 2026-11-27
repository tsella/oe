// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_lvgl_compat.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static oe_ui_ctx_t *s_lv_ctx = NULL;
static const oe_ui_compose_ops_t *lv_compose_ops(void);

#if !defined(OE_LVGL_EXT_MULTI_CB) || !OE_LVGL_EXT_MULTI_CB
typedef struct {
    lv_event_cb_t   cb;
    lv_event_code_t filter;
    void           *user_data;
} lv_cb_slot_t;

EXT_RAM_BSS_ATTR static lv_cb_slot_t s_lv_cbs[OE_UI_MAX_OBJECTS];
#endif

typedef struct {
    oe_lvgl_internal_cb_t cb;
    oe_ui_compose_cb_t    ccb; // Composite part handler (oe_ui_compose), gets OE_UI_EV_* codes
    void                 *arg;
} lv_internal_slot_t;
EXT_RAM_BSS_ATTR static lv_internal_slot_t s_lv_internal[OE_UI_MAX_OBJECTS];
static void (*s_del_listeners[6])(lv_obj_t *obj);

bool oe_lvgl_add_delete_listener(void (*fn)(lv_obj_t *obj)) {
    if (!fn) return false;
    for (auto &l : s_del_listeners) {
        if (l == fn) return true;
        if (!l) { l = fn; return true; }
    }
    return false;
}

// Code Review P1-2: zero every pool-index side table when oe_ui recycles a slot so the next
// widget allocated into pool[idx] never inherits stale callbacks / styles / grid placement.
static void lv_on_obj_delete(oe_ui_obj_t *obj, uint16_t idx, void *hook_ctx) {
    (void)hook_ctx;
    (void)obj;
    if (idx >= OE_UI_MAX_OBJECTS) return;
    for (auto l : s_del_listeners) if (l) l(obj);
    s_lv_internal[idx].cb  = NULL;
    s_lv_internal[idx].ccb = NULL;
    s_lv_internal[idx].arg = NULL;
#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB
    oe_lvgl_multicb_clear_idx(idx);
#else
    memset(&s_lv_cbs[idx], 0, sizeof(s_lv_cbs[0]));
#endif
#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES
    oe_lvgl_ext_styles_clear_idx(idx);
#endif
#if defined(OE_LVGL_EXT_GRID) && OE_LVGL_EXT_GRID
    oe_lvgl_ext_grid_clear_idx(idx);
#endif
#if defined(OE_LVGL_EXT_MEDIA) && OE_LVGL_EXT_MEDIA
    oe_lvgl_ext_media_on_delete(obj);
#endif
#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS
    oe_lvgl_subjects_on_delete(obj); // INV-S2
#endif
#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
    oe_lvgl_anim_on_delete(obj);     // Timelines stop driving the deleted object
#endif
#if defined(OE_LVGL_EXT_TRANSLATION) && OE_LVGL_EXT_TRANSLATION
    oe_lvgl_translation_on_delete(obj); // Recycled slot is no longer a tagged label
#endif
}

#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS
static void lv_on_value_change(oe_ui_obj_t *obj, int32_t value, void *hook_ctx) {
    (void)hook_ctx;
    oe_lvgl_subjects_on_value(obj, value); // Two-way binders: widget input -> subject
}
#endif

#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES
static void lv_on_obj_state_change(oe_ui_obj_t *obj, void *hook_ctx) {
    (void)hook_ctx;
    oe_lvgl_ext_styles_on_state(obj); // Re-cascade; style transitions animate the change (M5)
}
#endif

// LVGL Pro parity M1: one per-frame entry point that fans out to every enabled runtime
// extension (subjects, timelines, transitions, translations as they land). Each extension
// returns immediately when it has nothing queued, so an idle UI costs ~0 cycles here.
static bool lv_on_frame(oe_ui_ctx_t *ctx, int64_t now_us, void *hook_ctx) {
    (void)ctx;
    (void)now_us;
    (void)hook_ctx;
    bool busy = false;
#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS
    busy |= oe_lvgl_subjects_on_frame(now_us);
#endif
    return busy;
}

void oe_lvgl_bind_ctx(oe_ui_ctx_t *ctx) {
    s_lv_ctx = ctx;
    if (ctx) {
        ctx->on_delete     = lv_on_obj_delete;
        ctx->on_delete_ctx = NULL;
        ctx->on_frame      = lv_on_frame;
        ctx->on_frame_ctx  = NULL;
        ctx->compose_ops   = lv_compose_ops();
#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS
        ctx->on_value_change     = lv_on_value_change;
        ctx->on_value_change_ctx = NULL;
#endif
#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES
        // Code Review P1-9: re-cascade LV_STATE_PRESSED/CHECKED/FOCUSED styles on state change
        ctx->on_state_change     = lv_on_obj_state_change;
        ctx->on_state_change_ctx = NULL;
#endif
    }
#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB
    oe_lvgl_multicb_reset();
#else
    memset(s_lv_cbs, 0, sizeof(s_lv_cbs));
#endif
#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES
    oe_lvgl_ext_styles_reset();
#endif
#if defined(OE_LVGL_EXT_GRID) && OE_LVGL_EXT_GRID
    oe_lvgl_ext_grid_reset();
#endif
#if defined(OE_LVGL_EXT_MEDIA) && OE_LVGL_EXT_MEDIA
    oe_lvgl_ext_media_reset();
#endif
#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS
    oe_lvgl_subjects_reset();
#endif
#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM
    oe_lvgl_anim_reset();
#endif
#if defined(OE_LVGL_EXT_TRANSLATION) && OE_LVGL_EXT_TRANSLATION
    oe_lvgl_translation_reset(); // Packs and the language survive a rebind; tagged labels don't
#endif
}

oe_ui_ctx_t *oe_lvgl_get_ctx(void) {
    return s_lv_ctx;
}

void lv_init(void) {
    if (s_lv_ctx) {
        oe_lvgl_bind_ctx(s_lv_ctx);
    }
}

#if !defined(OE_LVGL_EXT_MULTI_CB) || !OE_LVGL_EXT_MULTI_CB
static void lv_event_trampoline(const oe_ui_event_t *ev) {
    if (!ev || !ev->target || !s_lv_ctx) return;
    ptrdiff_t idx = ev->target - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    const lv_cb_slot_t *slot = &s_lv_cbs[idx];
    lv_event_code_t code = oe_lvgl_map_event(ev->code);
    lv_obj_t *target = ev->target;
    if (slot->cb && (slot->filter == LV_EVENT_ALL || slot->filter == code)) {
        lv_event_t lve = {};
        lve.code      = code;
        lve.target    = target;
        lve.user_data = slot->user_data;
        lve.value     = ev->value;
        uint32_t btn_id = (uint32_t)ev->value; // LVGL: a button matrix's param is the button id
        if (target->type == OE_UI_TYPE_BTNMATRIX && code == LV_EVENT_VALUE_CHANGED) lve.param = &btn_id;
        slot->cb(&lve);
    }
    oe_lvgl_run_internal_cb(target, code); // Skipped if the app's callback deleted the object
}
#endif

static void set_internal(lv_obj_t *obj, oe_lvgl_internal_cb_t cb, oe_ui_compose_cb_t ccb, void *arg) {
    if (!obj || !s_lv_ctx) return;
    ptrdiff_t idx = obj - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;
    s_lv_internal[idx].cb  = cb;
    s_lv_internal[idx].ccb = ccb;
    s_lv_internal[idx].arg = arg;
    if ((cb || ccb) && !obj->on_event) { // Route this object's events through the dispatcher
#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB
        oe_ui_set_event_cb(obj, oe_lvgl_multicb_dispatch, NULL);
#else
        oe_ui_set_event_cb(obj, lv_event_trampoline, NULL);
#endif
    }
}

void oe_lvgl_set_internal_cb(lv_obj_t *obj, oe_lvgl_internal_cb_t cb, void *arg) { set_internal(obj, cb, NULL, arg); }

// oe_ui_compose (lv_list / lv_msgbox / lv_menu / lv_tabview) on the shim's context: part handlers
// are internal callbacks (app callbacks on the same object still run), and reports are LVGL
// events with lv_event_get_target() = the part
static void lv_compose_set_cb(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_compose_cb_t cb, void *arg) {
    (void)ctx;
    set_internal(obj, NULL, cb, arg);
}
static void lv_compose_emit(oe_ui_ctx_t *ctx, oe_ui_obj_t *owner, oe_ui_obj_t *target, oe_ui_event_code_t code) {
    (void)ctx;
    oe_lvgl_send_event_from(owner, target, oe_lvgl_map_event(code), NULL);
}
static const oe_ui_compose_ops_t *lv_compose_ops(void) {
    static const oe_ui_compose_ops_t ops = { lv_compose_set_cb, lv_compose_emit };
    return &ops;
}

void oe_lvgl_run_internal_cb(lv_obj_t *obj, lv_event_code_t code) {
    if (!obj || !s_lv_ctx || !obj->in_use) return;
    ptrdiff_t idx = obj - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;
    lv_internal_slot_t sl = s_lv_internal[idx];
    if (sl.cb) sl.cb(obj, code, sl.arg);
    else if (sl.ccb) sl.ccb(obj, oe_lvgl_unmap_event(code), sl.arg);
}

void lv_obj_add_event_cb(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *user_data) {
#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB
    oe_lvgl_multicb_add(obj, cb, filter, user_data);
#else
    if (!obj || !cb || !s_lv_ctx) return;
    ptrdiff_t idx = obj - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    s_lv_cbs[idx].cb        = cb;
    s_lv_cbs[idx].filter    = filter;
    s_lv_cbs[idx].user_data = user_data;
    oe_ui_set_event_cb(obj, lv_event_trampoline, user_data);
#endif
}

bool lv_obj_send_event(lv_obj_t *obj, lv_event_code_t code, void *param) {
    return oe_lvgl_send_event_from(obj, obj, code, param);
}

bool oe_lvgl_send_event_from(lv_obj_t *obj, lv_obj_t *target, lv_event_code_t code, void *param) {
#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB
    return oe_lvgl_multicb_send_from(obj, target, code, param);
#else
    if (!obj || !s_lv_ctx) return false;
    ptrdiff_t idx = obj - s_lv_ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return false;
    const lv_cb_slot_t *slot = &s_lv_cbs[idx];
    if (!slot->cb || (slot->filter != LV_EVENT_ALL && slot->filter != code)) return false;
    lv_event_t lve = {};
    lve.code      = code;
    lve.target    = target ? target : obj;
    lve.current_target = obj;
    lve.user_data = slot->user_data;
    lve.param     = param;
    slot->cb(&lve);
    return true;
#endif
}

void lv_obj_align(lv_obj_t *o, lv_align_t align, lv_coord_t x_ofs, lv_coord_t y_ofs) {
    oe_ui_prop_align(s_lv_ctx, o, (oe_ui_anchor_t)align, x_ofs, y_ofs);
}

void lv_obj_set_x(lv_obj_t *o, int32_t x) { oe_ui_prop_x(s_lv_ctx, o, x); }

void lv_obj_set_y(lv_obj_t *o, int32_t y) { oe_ui_prop_y(s_lv_ctx, o, y); }

// Idiomatic LVGL pattern: `btn = lv_btn_create(scr); lbl = lv_label_create(btn); lv_obj_center(lbl);`
// Creates a non-clickable centered label child so `lv_obj_center(lbl)` never moves `btn`,
// styling `lbl` never mutates `btn`, and pointer hits pass cleanly through to `btn`.
lv_obj_t *lv_label_create(lv_obj_t *parent) { return oe_ui_prop_label_create(s_lv_ctx, parent); }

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

void lv_dropdown_set_options(lv_obj_t *o, const char *newline_opts) { oe_ui_prop_dropdown_options(s_lv_ctx, o, newline_opts); }
