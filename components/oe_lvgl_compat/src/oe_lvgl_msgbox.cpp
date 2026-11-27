// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// lv_msgbox (LVGL 9 builder API and the LVGL 8 one-call form) on oe_ui_compose
// (oe_ui_msgbox.cpp holds the widget). LVGL 8 footer clicks send LV_EVENT_VALUE_CHANGED to the
// msgbox with lv_msgbox_get_active_btn() set.
#include "oe_lvgl_compat.h"

lv_obj_t *oe_lv_msgbox_create1(lv_obj_t *parent) { return oe_ui_msgbox_create(oe_lvgl_get_ctx(), parent); }
lv_obj_t *lv_msgbox_add_title(lv_obj_t *mb, const char *title) { return oe_ui_msgbox_add_title(oe_lvgl_get_ctx(), mb, title); }

lv_obj_t *lv_msgbox_add_header_button(lv_obj_t *mb, const void *icon) {
    // Text icons draw as text; LV_SYMBOL_* (UTF-8 private use) and images need E3 support
    const char *s = (const char *)icon;
    const char *txt = (s && (uint8_t)s[0] >= 0x20 && (uint8_t)s[0] < 0x80) ? s : "";
    return oe_ui_msgbox_add_header_button(oe_lvgl_get_ctx(), mb, txt);
}

lv_obj_t *lv_msgbox_add_close_button(lv_obj_t *mb) { return oe_ui_msgbox_add_close_button(oe_lvgl_get_ctx(), mb); }
lv_obj_t *lv_msgbox_add_text(lv_obj_t *mb, const char *text) { return oe_ui_msgbox_add_text(oe_lvgl_get_ctx(), mb, text); }
lv_obj_t *lv_msgbox_add_footer_button(lv_obj_t *mb, const char *text) { return oe_ui_msgbox_add_footer_button(oe_lvgl_get_ctx(), mb, text); }

lv_obj_t *lv_msgbox_get_header(lv_obj_t *mb)    { return oe_ui_msgbox_header(mb); }
lv_obj_t *lv_msgbox_get_footer(lv_obj_t *mb)    { return oe_ui_msgbox_footer(mb); }
lv_obj_t *lv_msgbox_get_content(lv_obj_t *mb)   { return oe_ui_msgbox_content(mb); }
lv_obj_t *lv_msgbox_get_title(lv_obj_t *mb)     { return oe_ui_msgbox_title(mb); }
lv_obj_t *lv_msgbox_get_close_btn(lv_obj_t *mb) { return oe_ui_msgbox_close_button(mb); }
lv_obj_t *lv_msgbox_get_text(lv_obj_t *mb) {
    lv_obj_t *c = oe_ui_msgbox_content(mb);
    return (c && c->child_count) ? c->children[0] : NULL;
}

uint16_t lv_msgbox_get_active_btn(lv_obj_t *mb) { return oe_ui_msgbox_active_button(mb); }
const char *lv_msgbox_get_active_btn_text(lv_obj_t *mb) {
    lv_obj_t *f = oe_ui_msgbox_footer(mb);
    uint16_t a = oe_ui_msgbox_active_button(mb);
    return (f && a < f->child_count) ? f->children[a]->data.text : NULL;
}

void lv_msgbox_close(lv_obj_t *mb) { oe_ui_msgbox_close(oe_lvgl_get_ctx(), mb); }
void lv_msgbox_close_async(lv_obj_t *mb) { oe_ui_msgbox_close_async(oe_lvgl_get_ctx(), mb); }

// LVGL 8: lv_msgbox_create(parent, title, txt, btn_txts, add_close_btn). btn_txts ends with ""
// (LVGL 8) or NULL.
lv_obj_t *oe_lv_msgbox_create5(lv_obj_t *parent, const char *title, const char *txt,
                               const char *btn_txts[], bool add_close_btn) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    lv_obj_t *mb = oe_ui_msgbox_create(ctx, parent);
    if (!mb) return NULL;
    oe_ui_msgbox_set_footer_events(ctx, mb, true);
    if (title && title[0]) oe_ui_msgbox_add_title(ctx, mb, title);
    if (add_close_btn) oe_ui_msgbox_add_close_button(ctx, mb);
    if (txt && txt[0]) oe_ui_msgbox_add_text(ctx, mb, txt);
    for (int i = 0; btn_txts && btn_txts[i] && btn_txts[i][0]; i++) oe_ui_msgbox_add_footer_button(ctx, mb, btn_txts[i]);
    return mb;
}
