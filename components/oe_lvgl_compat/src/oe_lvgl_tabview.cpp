// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// lv_tabview (LVGL 8 and 9) on oe_ui_compose (oe_ui_tabview.cpp holds the widget). LVGL's left /
// right bars fall back to top / bottom on the round panel.
#include "oe_lvgl_compat.h"

static bool bottom(lv_dir_t d) { return d == LV_DIR_BOTTOM || d == LV_DIR_RIGHT; }

lv_obj_t *oe_lv_tabview_create1(lv_obj_t *parent) { return oe_ui_tabview_create(oe_lvgl_get_ctx(), parent); }

lv_obj_t *oe_lv_tabview_create3(lv_obj_t *parent, lv_dir_t tab_pos, int32_t tab_size) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    lv_obj_t *tv = oe_ui_tabview_create(ctx, parent);
    if (!tv) return NULL;
    oe_ui_tabview_set_bar_bottom(ctx, tv, bottom(tab_pos));
    oe_ui_tabview_set_bar_size(ctx, tv, tab_size);
    return tv;
}

lv_obj_t *lv_tabview_add_tab(lv_obj_t *tv, const char *name) { return oe_ui_tabview_add_tab(oe_lvgl_get_ctx(), tv, name); }
void lv_tabview_rename_tab(lv_obj_t *tv, uint32_t idx, const char *new_name) { oe_ui_tabview_rename_tab(oe_lvgl_get_ctx(), tv, idx, new_name); }
void lv_tabview_set_active(lv_obj_t *tv, uint32_t idx, lv_anim_enable_t anim) { oe_ui_tabview_set_active(oe_lvgl_get_ctx(), tv, idx, anim == LV_ANIM_ON); }
uint32_t  lv_tabview_get_tab_active(lv_obj_t *tv) { return oe_ui_tabview_active(tv); }
uint32_t  lv_tabview_get_tab_count(lv_obj_t *tv)  { return oe_ui_tabview_count(tv); }
lv_obj_t *lv_tabview_get_content(lv_obj_t *tv)    { return oe_ui_tabview_content(tv); }
lv_obj_t *lv_tabview_get_tab_bar(lv_obj_t *tv)    { return oe_ui_tabview_bar(tv); }
void lv_tabview_set_tab_bar_position(lv_obj_t *tv, lv_dir_t dir) { oe_ui_tabview_set_bar_bottom(oe_lvgl_get_ctx(), tv, bottom(dir)); }
void lv_tabview_set_tab_bar_size(lv_obj_t *tv, int32_t size) { oe_ui_tabview_set_bar_size(oe_lvgl_get_ctx(), tv, size); }
