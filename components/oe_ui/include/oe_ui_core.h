#pragma once

#include "oe_ui_types.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Portable Core API (100% host-testable without ESP-IDF!)
// ============================================================================

void oe_ui_ctx_init(oe_ui_ctx_t *ctx, int16_t width, int16_t height);
oe_ui_theme_t oe_ui_theme_amoled_dark(void);
oe_ui_theme_t oe_ui_theme_high_contrast(void);
void oe_ui_set_theme(oe_ui_ctx_t *ctx, const oe_ui_theme_t *theme);
void oe_ui_set_global_dither(oe_ui_ctx_t *ctx, oe_ui_dither_t mode);
void oe_ui_set_dither(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_dither_t mode);
oe_ui_dither_t oe_ui_resolve_dither(const oe_ui_ctx_t *ctx, const oe_ui_obj_t *obj);
void oe_ui_set_default_font(oe_ui_ctx_t *ctx, const oe_bm_font_t *font);

// Object pool & hierarchy management
oe_ui_obj_t *oe_ui_obj_alloc(oe_ui_ctx_t *ctx, oe_ui_type_t type, oe_ui_obj_t *parent);
void         oe_ui_obj_delete(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj);
void         oe_ui_screen_load(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen);
// Send an event code to obj's on_event callback (e.g. the M6 screen-load events)
void         oe_ui_send_event(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_event_code_t code);
// Internal (oe_ui_screen.cpp): drop `obj` from an in-flight screen transition before it is freed
void         oe_ui_screen_trans_forget(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj);

// Geometry, visibility, state & layout setters (all auto-invalidate dirty bounds!)
void oe_ui_set_pos(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int16_t x, int16_t y);
void oe_ui_set_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int16_t w, int16_t h);
void oe_ui_set_visible(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, bool visible);
void oe_ui_set_enabled(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, bool enabled);
void oe_ui_set_layout(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj,
                      oe_ui_layout_t layout, oe_ui_align_t main_align,
                      oe_ui_align_t cross_align, int8_t gap);
void oe_ui_set_padding(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int8_t pad_x, int8_t pad_y);
void oe_ui_set_event_cb(oe_ui_obj_t *obj, oe_ui_event_cb_t cb, void *user_data);

// Dirty-rect invalidation & layout resolution
void oe_ui_invalidate(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj);
void oe_ui_invalidate_all(oe_ui_ctx_t *ctx);
// Invalidate only the part of a SLIDER / BAR / ARC that changes between two values (the knob /
// fill-end strip, or the swept arc plus its centre number), like LVGL's partial widget redraws.
// Falls back to oe_ui_invalidate() when layout is stale, the object moved or has not been drawn.
void oe_ui_invalidate_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float old_v, float new_v);
void oe_ui_update_layout(oe_ui_ctx_t *ctx);

// Hit-testing (respects visibility, clip bounds, z-order, and modal trap INV-U5)
oe_ui_obj_t *oe_ui_hit_test(oe_ui_ctx_t *ctx, int16_t x, int16_t y);

// Pointer Capture & Gesture FSM + Animations + Scroll Inertia
// Returns true if any widget or animation caused visual dirty state (false => 0-frame idle!)
bool oe_ui_process_input(oe_ui_ctx_t *ctx, const oe_touch_sample_t *tp, int64_t now_us);
bool oe_ui_tick_anims(oe_ui_ctx_t *ctx, int64_t now_us, float dt_s);
// Integer-property animation with delay / repeat / playback / easing path (LVGL lv_anim_t
// semantics: starting a second anim with the same target + exec_cb replaces the first, and the
// start value is applied immediately). Returns the slot index, or -1 if all slots are busy
// (the end value is then applied immediately so UI state never gets stuck).
int  oe_ui_anim_start_ex(oe_ui_ctx_t *ctx, const oe_ui_anim_cfg_t *cfg, int64_t now_us);
// Stop animations on `obj` driven by `exec_cb` (NULL = all of obj's animations). No done_cb.
int  oe_ui_anim_stop(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_anim_exec_cb_t exec_cb);
// Number of active animation slots (including ones still in their delay).
int  oe_ui_anim_active_count(const oe_ui_ctx_t *ctx);
// Built-in Q15 easing paths
int32_t oe_ui_anim_path_linear(int32_t t);
int32_t oe_ui_anim_path_ease_in(int32_t t);
int32_t oe_ui_anim_path_ease_out(int32_t t);
int32_t oe_ui_anim_path_ease_in_out(int32_t t);
int32_t oe_ui_anim_path_overshoot(int32_t t);
int32_t oe_ui_anim_path_bounce(int32_t t);
int32_t oe_ui_anim_path_step(int32_t t);

bool oe_ui_anim_start(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float *field_ptr,
                      float from_val, float to_val, int64_t now_us, int64_t dur_us,
                      oe_ui_anim_ease_t ease);

// ============================================================================
// 12 LVGL-Comparable Widget Constructors & Controls (Portable!)
// ============================================================================
oe_ui_obj_t *oe_ui_screen_create(oe_ui_ctx_t *ctx);
oe_ui_obj_t *oe_ui_card_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h);
// Bind a caller-owned RGB565-BE pixel buffer (img_w x img_h) blitted inside a CARD (clipped).
// Fire ctx->on_state_change (if set) after mutating obj->state directly
void oe_ui_notify_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj);
void oe_ui_card_set_image(oe_ui_ctx_t *ctx, oe_ui_obj_t *card, const uint16_t *buf_be, int16_t img_w, int16_t img_h);
oe_ui_obj_t *oe_ui_label_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *text);
oe_ui_obj_t *oe_ui_button_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *label, int16_t w, int16_t h);
oe_ui_obj_t *oe_ui_switch_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, bool checked);
oe_ui_obj_t *oe_ui_checkbox_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *label, bool checked);
oe_ui_obj_t *oe_ui_slider_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int32_t min_v, int32_t max_v, int32_t val);
oe_ui_obj_t *oe_ui_arc_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size, int32_t min_v, int32_t max_v, int32_t val);
oe_ui_obj_t *oe_ui_bar_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h, int32_t min_v, int32_t max_v, int32_t val);
oe_ui_obj_t *oe_ui_roller_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *initial_text);
oe_ui_obj_t *oe_ui_chart_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h, float min_v, float max_v);
oe_ui_obj_t *oe_ui_scroll_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h);
oe_ui_obj_t *oe_ui_toast_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
oe_ui_obj_t *oe_ui_modal_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, const char *title, int16_t w, int16_t h);
oe_ui_obj_t *oe_ui_dropdown_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h, const char *newline_options);
oe_ui_obj_t *oe_ui_text_input_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h, const char *placeholder);
oe_ui_obj_t *oe_ui_keyboard_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);

// LVGL Pro parity Phase 2, M1. A spinner animates while it is visible on the active screen
// (it keeps the frame loop awake then); hidden, it costs 0 frames.
oe_ui_obj_t *oe_ui_spinner_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size);
void oe_ui_spinner_set_anim_params(oe_ui_ctx_t *ctx, oe_ui_obj_t *sp, uint32_t period_ms, uint32_t arc_deg);
// Segment at time t (ms since its phase origin): tail and head in degrees clockwise from 12:00,
// head >= tail. Host-testable; used by the tick.
void oe_ui_spinner_angles(uint32_t period_ms, uint32_t arc_deg, uint32_t t_ms, int16_t *tail, int16_t *head);
// LED: style.accent_color is the lit colour; brightness 0..255 (LVGL: off = 80, on = 255)
#define OE_UI_LED_BRIGHT_MIN 80
#define OE_UI_LED_BRIGHT_MAX 255
oe_ui_obj_t *oe_ui_led_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size);
void    oe_ui_led_set_brightness(oe_ui_ctx_t *ctx, oe_ui_obj_t *led, uint8_t bright);
uint8_t oe_ui_led_get_brightness(const oe_ui_obj_t *led);
// Line: style.accent_color is the stroke colour. `pts` is not copied.
oe_ui_obj_t *oe_ui_line_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
void oe_ui_line_set_points(oe_ui_ctx_t *ctx, oe_ui_obj_t *line, const oe_ui_point_t *pts, uint16_t count);
void oe_ui_line_set_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *line, uint8_t width, bool round_caps);
void oe_ui_line_set_y_invert(oe_ui_ctx_t *ctx, oe_ui_obj_t *line, bool invert);
// Pixels an object may draw outside its box (thick lines); invalidation and culling include it
static inline int oe_ui_obj_ext(const oe_ui_obj_t *o) {
    return (o && o->type == OE_UI_TYPE_LINE) ? (o->data.line_width + 1) / 2 + 1 : 0;
}

// Typed widget mutators (all auto-invalidate only affected bounds)
void oe_ui_label_set_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const char *text);
void oe_ui_label_set_text_fmt(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const char *fmt, ...);
void oe_ui_switch_set_checked(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, bool checked, bool animate);
bool oe_ui_switch_is_checked(const oe_ui_obj_t *obj);
void oe_ui_slider_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t val);
void oe_ui_arc_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t val);
void oe_ui_arc_set_angles(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int16_t start_deg, int16_t end_deg, uint8_t thickness);
void oe_ui_bar_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t val, bool animate);
void oe_ui_roller_set_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, const char *text, int64_t now_us);
void oe_ui_chart_push(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float val);
void oe_ui_chart_set_warn(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float warn_val);
void oe_ui_toast_show(oe_ui_ctx_t *ctx, oe_ui_obj_t *toast, const char *msg, int64_t now_us, int64_t dur_ms);
void oe_ui_modal_show(oe_ui_ctx_t *ctx, oe_ui_obj_t *modal, bool show);
void oe_ui_dropdown_set_selected(oe_ui_ctx_t *ctx, oe_ui_obj_t *dd, uint8_t index);
uint8_t oe_ui_dropdown_get_selected(const oe_ui_obj_t *dd);
const char *oe_ui_dropdown_get_selected_str(const oe_ui_obj_t *dd);
void oe_ui_text_input_set_text(oe_ui_ctx_t *ctx, oe_ui_obj_t *inp, const char *text);
const char *oe_ui_text_input_get_text(const oe_ui_obj_t *inp);
void oe_ui_text_input_set_password(oe_ui_ctx_t *ctx, oe_ui_obj_t *inp, bool is_password);
void oe_ui_set_text_dir(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_text_dir_t dir);
bool oe_ui_resolve_is_rtl(const oe_ui_obj_t *obj, const oe_ui_obj_t *kb);

// Multi-language & RTL keyboard controls
void oe_ui_keyboard_open(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, oe_ui_obj_t *target_input);
void oe_ui_keyboard_close(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb);
void oe_ui_keyboard_set_lang(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, oe_ui_kb_lang_t lang);
oe_ui_kb_lang_t oe_ui_keyboard_get_lang(const oe_ui_obj_t *kb);
void oe_ui_keyboard_cycle_lang(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb);
void oe_ui_keyboard_set_lang_mask(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, uint8_t mask);
void oe_ui_keyboard_set_custom_layout(oe_ui_ctx_t *ctx, oe_ui_obj_t *kb, const oe_ui_kb_layout_t *layout);
const oe_ui_kb_layout_t *oe_ui_kb_get_layout(oe_ui_kb_lang_t lang, const oe_ui_kb_layout_t *custom);

// Shared multi-language keyboard layout helpers (used by both input hit-test and renderer)
int  oe_ui_kb_row_len_ex(oe_ui_kb_lang_t lang, const oe_ui_kb_layout_t *custom, bool symbols, int row);
void oe_ui_kb_get_key_rect_ex(oe_ui_kb_lang_t lang, const oe_ui_kb_layout_t *custom, bool symbols,
                              int row, int col, int *x, int *y, int *w, int *h, const char **out_lbl);
// Backwards-compatible EN wrappers
void oe_ui_kb_get_key_rect(int row, int col, bool symbols, int *x, int *y, int *w, int *h, const char **out_lbl);
int  oe_ui_kb_row_len(int row);

#ifdef __cplusplus
}
#endif
