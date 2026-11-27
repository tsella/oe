// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe_ui_compose: composite widgets built from oe_ui parts — list, message box, menu, tab view.
//
// One implementation for both APIs: oe_lvgl_compat's lv_list / lv_msgbox / lv_menu / lv_tabview
// wrap these, and oe-studio's native output calls them directly, so both draw the same pixels.
// Each composite keeps a little state in a fixed pool keyed by its owner object (released when it
// is deleted). Composites report to the app on the owner's on_event:
//   tab view: OE_UI_EV_VALUE_CHANGED when a tap or swipe changes the tab (set_active does not);
//   menu:     OE_UI_EV_VALUE_CHANGED when the page changes; OE_UI_EV_CLICKED with the back button
//             as the event target when it is tapped;
//   message box (footer events on): OE_UI_EV_VALUE_CHANGED after a footer tap, with
//             oe_ui_msgbox_active_button() set.
// Internal parts (tab buttons, the tab content, the menu back button, the close button) carry the
// composite's own handlers: do not set event callbacks on them. Everything runs on the UI task.
#pragma once

#include "oe_ui_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Internal handler of a composite's part
typedef void (*oe_ui_compose_cb_t)(oe_ui_obj_t *obj, oe_ui_event_code_t code, void *arg);

// How a context hooks parts and reports events (ctx->compose_ops; NULL = through on_event).
typedef struct oe_ui_compose_ops_s {
    // Route the part's input events to cb(obj, code, arg)
    void (*set_cb)(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_compose_cb_t cb, void *arg);
    // Report code on the composite `owner`; `target` is the part it happened on (or owner)
    void (*emit)(oe_ui_ctx_t *ctx, oe_ui_obj_t *owner, oe_ui_obj_t *target, oe_ui_event_code_t code);
} oe_ui_compose_ops_t;

// ---- List: a scroll container of text rows and full-width button rows --------------------------
oe_ui_obj_t *oe_ui_list_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
oe_ui_obj_t *oe_ui_list_add_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *list, const char *txt);
// icon: an image descriptor drawn at the left (NULL = none)
oe_ui_obj_t *oe_ui_list_add_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *list, const oe_ui_img_dsc_t *icon, const char *txt);

// ---- Message box: modal over the active screen (parent NULL) or a card in parent ---------------
// Header (title, header buttons), content (wrapped text lines) and footer (buttons); it sizes
// itself to its parts and stays centred.
oe_ui_obj_t *oe_ui_msgbox_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
oe_ui_obj_t *oe_ui_msgbox_add_title(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *title);
oe_ui_obj_t *oe_ui_msgbox_add_header_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *txt);
oe_ui_obj_t *oe_ui_msgbox_add_close_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb); // Tapping it closes the box
oe_ui_obj_t *oe_ui_msgbox_add_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *text); // Returns the first line
oe_ui_obj_t *oe_ui_msgbox_add_footer_button(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, const char *text);
// Footer taps send OE_UI_EV_VALUE_CHANGED to the box (LVGL 8 behaviour); for buttons added later
void         oe_ui_msgbox_set_footer_events(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb, bool on);
oe_ui_obj_t *oe_ui_msgbox_header(oe_ui_obj_t *mb);
oe_ui_obj_t *oe_ui_msgbox_footer(oe_ui_obj_t *mb);
oe_ui_obj_t *oe_ui_msgbox_content(oe_ui_obj_t *mb);
oe_ui_obj_t *oe_ui_msgbox_title(oe_ui_obj_t *mb);
oe_ui_obj_t *oe_ui_msgbox_close_button(oe_ui_obj_t *mb);
uint16_t     oe_ui_msgbox_active_button(oe_ui_obj_t *mb); // 0xFFFF = none yet
void         oe_ui_msgbox_close(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb);
void         oe_ui_msgbox_close_async(oe_ui_ctx_t *ctx, oe_ui_obj_t *mb); // On the next frame (safe from its own handlers)

// ---- Menu: a header (back button, title) over one visible page at a time -----------------------
oe_ui_obj_t *oe_ui_menu_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
oe_ui_obj_t *oe_ui_menu_page_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, const char *title);
void         oe_ui_menu_set_page_title(oe_ui_ctx_t *ctx, oe_ui_obj_t *page, const char *title);
oe_ui_obj_t *oe_ui_menu_cont_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);      // A row in a page or section
oe_ui_obj_t *oe_ui_menu_section_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);   // A card that fits its rows
oe_ui_obj_t *oe_ui_menu_separator_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
// Show page (the current one goes on the back history; NULL clears it)
void         oe_ui_menu_set_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, oe_ui_obj_t *page);
// Show page as the root: history cleared
void         oe_ui_menu_set_root_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, oe_ui_obj_t *page);
// Show page in the menu that owns it (as a tap on a linked item would)
void         oe_ui_menu_load_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *page);
// Tapping obj shows page (obj becomes clickable; NULL removes the link)
void         oe_ui_menu_set_load_page(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_obj_t *page);
void         oe_ui_menu_clear_history(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu);
void         oe_ui_menu_set_root_back(oe_ui_ctx_t *ctx, oe_ui_obj_t *menu, bool en); // Back button on the root page too
oe_ui_obj_t *oe_ui_menu_current(oe_ui_obj_t *menu);
oe_ui_obj_t *oe_ui_menu_header(oe_ui_obj_t *menu);
oe_ui_obj_t *oe_ui_menu_back_button(oe_ui_obj_t *menu);
bool         oe_ui_menu_back_is_root(oe_ui_obj_t *menu, const oe_ui_obj_t *obj); // obj is the back button, no history

// ---- Tab view: a bar of buttons and swipeable pages (fills its parent) -------------------------
oe_ui_obj_t *oe_ui_tabview_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
oe_ui_obj_t *oe_ui_tabview_add_tab(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, const char *name); // Returns the page
void         oe_ui_tabview_rename_tab(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint32_t idx, const char *name);
void         oe_ui_tabview_set_active(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint32_t idx, bool animate);
uint32_t     oe_ui_tabview_active(oe_ui_obj_t *tv);
uint32_t     oe_ui_tabview_count(oe_ui_obj_t *tv);
oe_ui_obj_t *oe_ui_tabview_content(oe_ui_obj_t *tv);
oe_ui_obj_t *oe_ui_tabview_bar(oe_ui_obj_t *tv);
void         oe_ui_tabview_set_bar_bottom(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, bool bottom); // Default: top
void         oe_ui_tabview_set_bar_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, int32_t size);  // <= 0: 48 px

#ifdef __cplusplus
}
#endif
