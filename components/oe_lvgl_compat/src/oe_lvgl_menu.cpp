// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// lv_menu (LVGL 8 and 9) on oe_ui_compose (oe_ui_menu.cpp holds the widget). Page changes send
// LV_EVENT_VALUE_CHANGED to the menu; a back button click reaches the menu as LV_EVENT_CLICKED
// with the button as target (LVGL bubbles it), so lv_menu_back_button_is_root() works in a menu
// callback.
#include "oe_lvgl_compat.h"

lv_obj_t *lv_menu_create(lv_obj_t *parent) { return oe_ui_menu_create(oe_lvgl_get_ctx(), parent); }
lv_obj_t *lv_menu_page_create(lv_obj_t *menu, const char *title) { return oe_ui_menu_page_create(oe_lvgl_get_ctx(), menu, title); }
void      lv_menu_set_page_title(lv_obj_t *page, const char *title) { oe_ui_menu_set_page_title(oe_lvgl_get_ctx(), page, title); }
lv_obj_t *lv_menu_cont_create(lv_obj_t *parent) { return oe_ui_menu_cont_create(oe_lvgl_get_ctx(), parent); }
lv_obj_t *lv_menu_section_create(lv_obj_t *parent) { return oe_ui_menu_section_create(oe_lvgl_get_ctx(), parent); }
lv_obj_t *lv_menu_separator_create(lv_obj_t *parent) { return oe_ui_menu_separator_create(oe_lvgl_get_ctx(), parent); }
void      lv_menu_set_page(lv_obj_t *menu, lv_obj_t *page) { oe_ui_menu_set_page(oe_lvgl_get_ctx(), menu, page); }

void lv_menu_set_load_page_event(lv_obj_t *menu, lv_obj_t *obj, lv_obj_t *page) {
    (void)menu;
    oe_ui_menu_set_load_page(oe_lvgl_get_ctx(), obj, page);
}

// Round 466 px panel: there is no room for LVGL's side-by-side sidebar. The sidebar page becomes
// the root page of the stack instead (deviation, documented).
void lv_menu_set_sidebar_page(lv_obj_t *menu, lv_obj_t *page) { oe_ui_menu_set_root_page(oe_lvgl_get_ctx(), menu, page); }
void lv_menu_clear_history(lv_obj_t *menu) { oe_ui_menu_clear_history(oe_lvgl_get_ctx(), menu); }
void lv_menu_set_mode_root_back_button(lv_obj_t *menu, lv_menu_mode_root_back_button_t mode) {
    oe_ui_menu_set_root_back(oe_lvgl_get_ctx(), menu, mode == LV_MENU_ROOT_BACK_BUTTON_ENABLED);
}
void lv_menu_set_mode_header(lv_obj_t *menu, lv_menu_mode_header_t mode) { (void)menu; (void)mode; }

lv_obj_t *lv_menu_get_cur_main_page(lv_obj_t *menu)    { return oe_ui_menu_current(menu); }
lv_obj_t *lv_menu_get_cur_sidebar_page(lv_obj_t *menu) { (void)menu; return NULL; }
lv_obj_t *lv_menu_get_main_header(lv_obj_t *menu)      { return oe_ui_menu_header(menu); }
lv_obj_t *lv_menu_get_main_header_back_button(lv_obj_t *menu) { return oe_ui_menu_back_button(menu); }
lv_obj_t *lv_menu_get_sidebar_header(lv_obj_t *menu)   { (void)menu; return NULL; }
lv_obj_t *lv_menu_get_sidebar_header_back_button(lv_obj_t *menu) { (void)menu; return NULL; }
bool      lv_menu_back_button_is_root(lv_obj_t *menu, lv_obj_t *obj) { return oe_ui_menu_back_is_root(menu, obj); }
