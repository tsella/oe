// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// lv_list (LVGL 8 and 9) on oe_ui_compose (oe_ui_list.cpp holds the widget).
#include "oe_lvgl_compat.h"

lv_obj_t *lv_list_create(lv_obj_t *parent) { return oe_ui_list_create(oe_lvgl_get_ctx(), parent); }

lv_obj_t *lv_list_add_text(lv_obj_t *list, const char *txt) { return oe_ui_list_add_text(oe_lvgl_get_ctx(), list, txt); }

lv_obj_t *lv_list_add_button(lv_obj_t *list, const void *icon, const char *txt) {
    const oe_ui_img_dsc_t *dsc = oe_lv_img_src_dsc(icon);
    if (!dsc && icon) {
        const char *sym = (const char *)icon;
        if ((uint8_t)sym[0] >= 0x20u) {
            char buf[64];
            if (txt && txt[0]) snprintf(buf, sizeof(buf), "%s %s", sym, txt);
            else snprintf(buf, sizeof(buf), "%s", sym);
            return oe_ui_list_add_button(oe_lvgl_get_ctx(), list, NULL, buf);
        }
    }
    return oe_ui_list_add_button(oe_lvgl_get_ctx(), list, dsc, txt);
}

const char *lv_list_get_button_text(lv_obj_t *list, lv_obj_t *btn) {
    (void)list;
    return (btn && btn->in_use) ? btn->data.text : "";
}

void lv_list_set_button_text(lv_obj_t *list, lv_obj_t *btn, const char *txt) {
    (void)list;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && btn && txt) oe_ui_label_set_text(ctx, btn, txt);
}
