#pragma once

#include "ws_ui_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Portable Core API (100% host-testable without ESP-IDF!)
// ============================================================================

void ws_ui_ctx_init(ws_ui_ctx_t *ctx, int16_t width, int16_t height);
ws_ui_theme_t ws_ui_theme_amoled_dark(void);
ws_ui_theme_t ws_ui_theme_high_contrast(void);
void ws_ui_set_theme(ws_ui_ctx_t *ctx, const ws_ui_theme_t *theme);
void ws_ui_set_global_dither(ws_ui_ctx_t *ctx, ws_ui_dither_t mode);
void ws_ui_set_dither(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, ws_ui_dither_t mode);
ws_ui_dither_t ws_ui_resolve_dither(const ws_ui_ctx_t *ctx, const ws_ui_obj_t *obj);
void ws_ui_set_default_font(ws_ui_ctx_t *ctx, const ws_bm_font_t *font);

// Object pool & hierarchy management
ws_ui_obj_t *ws_ui_obj_alloc(ws_ui_ctx_t *ctx, ws_ui_type_t type, ws_ui_obj_t *parent);
void         ws_ui_obj_delete(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj);
void         ws_ui_screen_load(ws_ui_ctx_t *ctx, ws_ui_obj_t *screen);

// Geometry, visibility, state & layout setters (all auto-invalidate dirty bounds!)
void ws_ui_set_pos(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int16_t x, int16_t y);
void ws_ui_set_size(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int16_t w, int16_t h);
void ws_ui_set_visible(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, bool visible);
void ws_ui_set_enabled(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, bool enabled);
void ws_ui_set_layout(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj,
                      ws_ui_layout_t layout, ws_ui_align_t main_align,
                      ws_ui_align_t cross_align, int8_t gap);
void ws_ui_set_padding(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int8_t pad_x, int8_t pad_y);
void ws_ui_set_event_cb(ws_ui_obj_t *obj, ws_ui_event_cb_t cb, void *user_data);

// Dirty-rect invalidation & layout resolution
void ws_ui_invalidate(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj);
void ws_ui_invalidate_all(ws_ui_ctx_t *ctx);
void ws_ui_update_layout(ws_ui_ctx_t *ctx);

// Hit-testing (respects visibility, clip bounds, z-order, and modal trap INV-U5)
ws_ui_obj_t *ws_ui_hit_test(ws_ui_ctx_t *ctx, int16_t x, int16_t y);

// Pointer Capture & Gesture FSM + Animations + Scroll Inertia
// Returns true if any widget or animation caused visual dirty state (false => 0-frame idle!)
bool ws_ui_process_input(ws_ui_ctx_t *ctx, const ws_touch_sample_t *tp, int64_t now_us);
bool ws_ui_tick_anims(ws_ui_ctx_t *ctx, int64_t now_us, float dt_s);
bool ws_ui_anim_start(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, float *field_ptr,
                      float from_val, float to_val, int64_t now_us, int64_t dur_us,
                      ws_ui_anim_ease_t ease);

// ============================================================================
// 12 LVGL-Comparable Widget Constructors & Controls (Portable!)
// ============================================================================
ws_ui_obj_t *ws_ui_screen_create(ws_ui_ctx_t *ctx);
ws_ui_obj_t *ws_ui_card_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int16_t h);
ws_ui_obj_t *ws_ui_label_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, const char *text);
ws_ui_obj_t *ws_ui_button_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, const char *label, int16_t w, int16_t h);
ws_ui_obj_t *ws_ui_switch_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, bool checked);
ws_ui_obj_t *ws_ui_checkbox_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, const char *label, bool checked);
ws_ui_obj_t *ws_ui_slider_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int32_t min_v, int32_t max_v, int32_t val);
ws_ui_obj_t *ws_ui_arc_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t size, int32_t min_v, int32_t max_v, int32_t val);
ws_ui_obj_t *ws_ui_bar_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int16_t h, int32_t min_v, int32_t max_v, int32_t val);
ws_ui_obj_t *ws_ui_roller_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, const char *initial_text);
ws_ui_obj_t *ws_ui_chart_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int16_t h, float min_v, float max_v);
ws_ui_obj_t *ws_ui_scroll_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int16_t h);
ws_ui_obj_t *ws_ui_toast_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent);
ws_ui_obj_t *ws_ui_modal_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, const char *title, int16_t w, int16_t h);
ws_ui_obj_t *ws_ui_dropdown_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int16_t h, const char *newline_options);
ws_ui_obj_t *ws_ui_text_input_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent, int16_t w, int16_t h, const char *placeholder);
ws_ui_obj_t *ws_ui_keyboard_create(ws_ui_ctx_t *ctx, ws_ui_obj_t *parent);

// Typed widget mutators (all auto-invalidate only affected bounds)
void ws_ui_label_set_text(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, const char *text);
void ws_ui_label_set_text_fmt(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, const char *fmt, ...);
void ws_ui_switch_set_checked(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, bool checked, bool animate);
bool ws_ui_switch_is_checked(const ws_ui_obj_t *obj);
void ws_ui_slider_set_value(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int32_t val);
void ws_ui_arc_set_value(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int32_t val);
void ws_ui_arc_set_angles(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int16_t start_deg, int16_t end_deg, uint8_t thickness);
void ws_ui_bar_set_value(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, int32_t val, bool animate);
void ws_ui_roller_set_text(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, const char *text, int64_t now_us);
void ws_ui_chart_push(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, float val);
void ws_ui_chart_set_warn(ws_ui_ctx_t *ctx, ws_ui_obj_t *obj, float warn_val);
void ws_ui_toast_show(ws_ui_ctx_t *ctx, ws_ui_obj_t *toast, const char *msg, int64_t now_us, int64_t dur_ms);
void ws_ui_modal_show(ws_ui_ctx_t *ctx, ws_ui_obj_t *modal, bool show);
void ws_ui_dropdown_set_selected(ws_ui_ctx_t *ctx, ws_ui_obj_t *dd, uint8_t index);
uint8_t ws_ui_dropdown_get_selected(const ws_ui_obj_t *dd);
const char *ws_ui_dropdown_get_selected_str(const ws_ui_obj_t *dd);
void ws_ui_text_input_set_text(ws_ui_ctx_t *ctx, ws_ui_obj_t *inp, const char *text);
const char *ws_ui_text_input_get_text(const ws_ui_obj_t *inp);
void ws_ui_text_input_set_password(ws_ui_ctx_t *ctx, ws_ui_obj_t *inp, bool is_password);
void ws_ui_keyboard_open(ws_ui_ctx_t *ctx, ws_ui_obj_t *kb, ws_ui_obj_t *target_input);
void ws_ui_keyboard_close(ws_ui_ctx_t *ctx, ws_ui_obj_t *kb);
// Shared keyboard layout helper used by both input hit-test and renderer
void ws_ui_kb_get_key_rect(int row, int col, bool symbols, int *x, int *y, int *w, int *h, const char **out_lbl);
int  ws_ui_kb_row_len(int row);

#ifdef __cplusplus
}
#endif
