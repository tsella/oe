// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_lvgl_compat.h"

#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB

#include <string.h>

typedef struct {
    lv_event_cb_t   cb;
    lv_event_code_t filter;
    void           *user_data;
} multi_cb_slot_t;

typedef struct {
    multi_cb_slot_t slots[OE_LVGL_MAX_CBS_PER_OBJ];
    uint8_t         count;
} multi_cb_list_t;

EXT_RAM_BSS_ATTR static multi_cb_list_t s_multi_cbs[OE_UI_MAX_OBJECTS];

void oe_lvgl_multicb_reset(void) {
    memset(s_multi_cbs, 0, sizeof(s_multi_cbs));
}

void oe_lvgl_multicb_clear_idx(uint16_t pool_idx) {
    if (pool_idx < OE_UI_MAX_OBJECTS) memset(&s_multi_cbs[pool_idx], 0, sizeof(s_multi_cbs[0]));
}

void oe_lvgl_multicb_dispatch(const oe_ui_event_t *ev) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ev || !ev->target || !ctx) return;
    ptrdiff_t idx = ev->target - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    const multi_cb_list_t *list = &s_multi_cbs[idx];
    lv_event_code_t code = oe_lvgl_map_event(ev->code);

    for (uint8_t i = 0; i < list->count; i++) {
        const multi_cb_slot_t *s = &list->slots[i];
        if (!s->cb) continue;
        if (s->filter != LV_EVENT_ALL && s->filter != code) continue;
        lv_event_t lve = {};
        lve.code      = code;
        lve.target    = ev->target;
        lve.user_data = s->user_data;
        lve.value     = ev->value;
        uint32_t btn_id = (uint32_t)ev->value; // LVGL: a button matrix's param is the button id
        if (ev->target->type == OE_UI_TYPE_BTNMATRIX && code == LV_EVENT_VALUE_CHANGED) lve.param = &btn_id;
        s->cb(&lve);
    }
    oe_lvgl_run_internal_cb(ev->target, code); // Shim-built widgets (skipped if deleted)
}

bool oe_lvgl_multicb_send_from(lv_obj_t *obj, lv_obj_t *target, lv_event_code_t code, void *param) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return false;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return false;
    const multi_cb_list_t *list = &s_multi_cbs[idx];
    bool ran = false;
    for (uint8_t i = 0; i < list->count; i++) {
        const multi_cb_slot_t *s = &list->slots[i];
        if (!s->cb || (s->filter != LV_EVENT_ALL && s->filter != code)) continue;
        lv_event_t lve = {};
        lve.code      = code;
        lve.target    = target ? target : obj;
        lve.current_target = obj;
        lve.user_data = s->user_data;
        lve.param     = param;
        s->cb(&lve);
        ran = true;
    }
    return ran;
}

bool oe_lvgl_multicb_send(lv_obj_t *obj, lv_event_code_t code, void *param) {
    return oe_lvgl_multicb_send_from(obj, obj, code, param);
}

void oe_lvgl_multicb_add(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *user_data) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj || !cb) return;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return;

    multi_cb_list_t *list = &s_multi_cbs[idx];
    if (list->count < OE_LVGL_MAX_CBS_PER_OBJ) {
        list->slots[list->count].cb        = cb;
        list->slots[list->count].filter    = filter;
        list->slots[list->count].user_data = user_data;
        list->count++;
    }
    oe_ui_set_event_cb(obj, oe_lvgl_multicb_dispatch, user_data);
}

uint32_t lv_obj_remove_event_cb_with_user_data(lv_obj_t *obj, lv_event_cb_t cb, void *user_data) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return 0;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return 0;

    multi_cb_list_t *list = &s_multi_cbs[idx];
    uint32_t removed = 0;
    uint8_t out = 0;
    for (uint8_t i = 0; i < list->count; i++) {
        bool match_cb = (!cb || list->slots[i].cb == cb);
        bool match_ud = (list->slots[i].user_data == user_data);
        if (match_cb && match_ud) {
            removed++;
        } else {
            list->slots[out++] = list->slots[i];
        }
    }
    list->count = out;
    return removed;
}

uint32_t lv_obj_remove_event_cb(lv_obj_t *obj, lv_event_cb_t cb) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return 0;
    ptrdiff_t idx = obj - ctx->pool;
    if (idx < 0 || idx >= OE_UI_MAX_OBJECTS) return 0;

    multi_cb_list_t *list = &s_multi_cbs[idx];
    uint32_t removed = 0;
    uint8_t out = 0;
    for (uint8_t i = 0; i < list->count; i++) {
        if (!cb || list->slots[i].cb == cb) {
            removed++;
        } else {
            list->slots[out++] = list->slots[i];
        }
    }
    list->count = out;
    return removed;
}

#endif // OE_LVGL_EXT_MULTI_CB
