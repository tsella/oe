// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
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
// Run fn(obj) for every object deleted in any context (children first, before ctx->on_delete):
// for components that keep state keyed by an object. Up to 8; adding one twice is a no-op.
bool         oe_ui_add_delete_listener(void (*fn)(oe_ui_obj_t *obj));
void         oe_ui_screen_load(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen);
// Internal (oe_ui_screen.cpp): load `screen` without cancelling ctx->scr_trans
void         oe_ui_screen_load_raw(oe_ui_ctx_t *ctx, oe_ui_obj_t *screen);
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
// Image hooks: installed by the first oe_ui_image_create() / oe_ui_imgbtn_create(), so an app
// that never creates an image links none of the image code (pay only for what you use)
typedef struct {
    int  (*ext)(const oe_ui_obj_t *img);           // Transformed overflow past the box
    int  (*weight)(const oe_ui_obj_t *img);        // Paint cost weight (frame budgeting)
    void (*paint)(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip); // IMAGE and IMGBTN
} oe_ui_img_ops_t;
extern const oe_ui_img_ops_t *oe_ui_img_ops;
int oe_ui_image_ext(const oe_ui_obj_t *img);
static inline int oe_ui_obj_ext(const oe_ui_obj_t *o) {
    if (!o) return 0;
    if (o->type == OE_UI_TYPE_LINE)  return (o->data.line_width + 1) / 2 + 1;
    if (o->type == OE_UI_TYPE_IMAGE && oe_ui_img_ops) return oe_ui_img_ops->ext(o);
    // Linear scales: end labels are centred on the end ticks and overhang the box (3-4 digits)
    if (o->type == OE_UI_TYPE_SCALE && o->data.sc_labels && o->data.sc_mode < OE_UI_SCALE_ROUND_INNER) return 24;
    return 0;
}

// LVGL Pro parity Phase 2, M2: images (oe_ui_image.cpp). Descriptors are LVGL 8 / 9 image
// converter output; supported formats: RGB565 (LE, swapped/BE, v8 TRUE_COLOR), v8 TRUE_COLOR_ALPHA
// and CHROMA_KEYED, RGB565A8, ARGB8565, RGB888, ARGB8888, XRGB8888, L8, AL88, A1/A2/A4/A8,
// I1/I2/I4/I8. Others (compressed, RAW, files) draw nothing.
oe_ui_obj_t *oe_ui_image_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
void oe_ui_image_set_src(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, const oe_ui_img_dsc_t *src);
void oe_ui_image_set_scale(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, uint16_t scale_x, uint16_t scale_y);
void oe_ui_image_set_rotation(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, int16_t angle_0p1deg);
void oe_ui_image_set_pivot(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, int16_t x, int16_t y);
void oe_ui_image_set_offset(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, int16_t x, int16_t y);
void oe_ui_image_set_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, oe_ui_img_align_t align);
void oe_ui_image_set_antialias(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, bool en);
void oe_ui_image_set_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, uint8_t opa);
void oe_ui_image_set_recolor(oe_ui_ctx_t *ctx, oe_ui_obj_t *img, oe_ui_color_t c, uint8_t opa);
// Paint cost of one pixel of `img`'s drawn box relative to a plain band pixel, for frame budgeting:
// 0 when it blits untransformed (no extra cost), OE_UI_IMG_COST_NEAREST / _BILINEAR when scaled or
// rotated. Measured on the ESP32-S3 over the transformed bounding box: bilinear ~460 ns/px,
// nearest ~195 ns/px, against ~100 ns/px for a typical band.
#define OE_UI_IMG_COST_NEAREST  2
#define OE_UI_IMG_COST_BILINEAR 5
int oe_ui_image_px_weight(const oe_ui_obj_t *img);
// Extra paint cost per band pixel while a modal's dimmed backdrop is up (frame budgeting)
#define OE_UI_MODAL_DIM_COST 1
// True if the descriptor's format and size are supported (it will draw)
bool oe_ui_img_dsc_valid(const oe_ui_img_dsc_t *d);
// Draw `d` untransformed with its top-left at (x, y) into an RGB565-BE buffer (canvas helper)
void oe_ui_img_blit_buf(uint16_t *dst_be, int dst_w, int dst_h, int x, int y, const oe_ui_img_dsc_t *d);

// LVGL Pro parity Phase 2, M3: scale (lv_scale, lv_meter). Values map onto the arc (round) or the
// main line (linear); angles are degrees clockwise from 3 o'clock, as in LVGL.
oe_ui_obj_t *oe_ui_scale_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
void oe_ui_scale_set_mode(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, oe_ui_scale_mode_t mode);
void oe_ui_scale_set_range(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, int32_t min, int32_t max);
void oe_ui_scale_set_ticks(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, uint16_t total, uint16_t major_every);
void oe_ui_scale_set_angles(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, uint16_t angle_range, int16_t rotation);
void oe_ui_scale_set_labels(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, bool show, const char *const *text_src);
void oe_ui_scale_set_tick_style(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, uint8_t major_len, uint8_t major_w,
                                uint8_t minor_len, uint8_t minor_w);
// Sections and meter indicators live in a small pool (8 scales). NULL when it is full.
oe_ui_scale_section_t *oe_ui_scale_add_section(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc);
oe_ui_scale_ind_t *oe_ui_scale_add_indicator(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, oe_ui_scale_ind_type_t type);
// Call after changing a section's or indicator's fields (repaints only what it covers)
void oe_ui_scale_refresh(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc);
void oe_ui_scale_set_indicator_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *sc, oe_ui_scale_ind_t *ind,
                                     int32_t start, int32_t end);
// Geometry for needles: centre, main radius, and the point `r` px from the centre at `value`
// (round), or the point on the main line (linear); angle in degrees clockwise from 3 o'clock.
void oe_ui_scale_value_point(const oe_ui_obj_t *sc, int32_t value, int r, int *x, int *y, int *angle);
void oe_ui_scale_center(const oe_ui_obj_t *sc, int *cx, int *cy, int *radius);
// The scale a section / indicator pointer belongs to (NULL if none): LVGL's section setters take
// no scale argument
oe_ui_obj_t *oe_ui_scale_owner_of(const void *section_or_indicator);
// The scale's sections / indicators storage (pool entry); `create` takes a free entry if needed
oe_ui_scale_ext_t *oe_ui_scale_ext(const oe_ui_obj_t *sc, bool create);
extern void (*oe_ui_scale_paint_hook)(void *surface, const oe_ui_obj_t *sc, const oe_gfx_rect_t *clip);

// LVGL Pro parity Phase 2, M4: option picker (lv_roller). Options are '\n'-separated and copied
// (LVGL semantics) into a pool (8 pickers, 512 B / 64 options each).
oe_ui_obj_t *oe_ui_picker_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
bool        oe_ui_picker_set_options(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, const char *options, bool infinite);
void        oe_ui_picker_set_selected(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, uint32_t index, bool animate);
void        oe_ui_picker_set_visible_rows(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, uint8_t rows);
uint32_t    oe_ui_picker_get_selected(const oe_ui_obj_t *pk);
uint32_t    oe_ui_picker_get_count(const oe_ui_obj_t *pk);
const char *oe_ui_picker_get_options(const oe_ui_obj_t *pk);
// Copies option `index` into buf (NUL-terminated); returns its length
uint32_t    oe_ui_picker_get_option_str(const oe_ui_obj_t *pk, uint32_t index, char *buf, uint32_t size);
int         oe_ui_picker_row_height(const oe_ui_obj_t *pk);
typedef struct {
    void (*paint)(void *surface, const oe_ui_obj_t *pk, const oe_gfx_rect_t *clip);
    bool (*tick)(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, float dt_s); // true while moving
    void (*press)(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk);
    void (*drag)(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, int16_t dy_from_press);
    void (*release)(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, float vy_px_s);
    void (*tap)(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, int16_t y);
    void (*set_selected)(oe_ui_ctx_t *ctx, oe_ui_obj_t *pk, uint32_t index, bool animate);
} oe_ui_picker_ops_t;
extern const oe_ui_picker_ops_t *oe_ui_picker_ops; // Set by oe_ui_picker_create()
// Text measurer for content-sized labels (OE_UI_FLAG_SIZE_CONTENT): installed by the renderer
// (oe_ui_render.cpp), so layout-only builds (host FSM suite) link no glyph code
extern int (*oe_ui_text_width_fn)(const oe_bm_font_t *font, const char *str);
// Send a user-driven OE_UI_EV_VALUE_CHANGED (fires ctx->on_value_change first, like the built-ins)
void oe_ui_emit_value_changed(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int32_t value);

// LVGL Pro parity Phase 2, M6: tileview (lv_tileview; lv_tabview's content). Tiles are the
// tileview's size, placed on a col x row grid; `dirs` (OE_UI_DIR_*) are the directions a tile can
// be left in. Swipes follow the finger and snap; with a back surface (oe_ui_set_back_surface)
// and the drivers' composite pushes, a frame costs one composite push however busy the tiles are.
oe_ui_obj_t *oe_ui_tileview_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h);
// scrollable: the tile is a scroll container (vertical content scrolling, as LVGL tab pages)
oe_ui_obj_t *oe_ui_tileview_add_tile(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint8_t col, uint8_t row,
                                     uint8_t dirs, bool scrollable);
// Show tile (col, row); animated: slides there (adjacent tiles; others jump). Reports nothing.
bool         oe_ui_tileview_set_tile(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, uint8_t col, uint8_t row, bool animate);
oe_ui_obj_t *oe_ui_tileview_get_tile(const oe_ui_obj_t *tv, uint8_t col, uint8_t row);
oe_ui_obj_t *oe_ui_tileview_get_active(const oe_ui_obj_t *tv);
void         oe_ui_set_back_surface(oe_ui_ctx_t *ctx, oe_gfx_surface_t *back);
typedef struct {
    bool (*tick)(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, float dt_s);   // true while moving
    void (*press)(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv);              // Catch / start a drag
    void (*drag)(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, int16_t dx, int16_t dy); // From the press point
    void (*release)(oe_ui_ctx_t *ctx, oe_ui_obj_t *tv, float vx, float vy);
    bool (*can_leave)(const oe_ui_obj_t *tv, int16_t dx, int16_t dy); // A drag this way may move it
    // Runs in oe_ui_step_and_render before the normal render; true = the swipe owned the frame
    bool (*frame)(oe_ui_ctx_t *ctx, oe_gfx_surface_t *front);
    void (*cancel)(oe_ui_ctx_t *ctx); // Drop a swipe in progress (screen load, delete)
} oe_ui_tile_ops_t;
extern const oe_ui_tile_ops_t *oe_ui_tile_ops; // Set by oe_ui_tileview_create()
// Paint `r` of the active screen into `s` (no dirty bookkeeping; marks `s` dirty over r)
void oe_ui_paint_rect(oe_ui_ctx_t *ctx, oe_gfx_surface_t *s, const oe_gfx_rect_t *r);

// LVGL Pro parity Phase 2, M7: grid widgets (oe_ui_grid.cpp, linked only when one is created).
// Button matrix: `map` is a "" or NULL terminated array of labels, "\n" starts a new row; it is
// not copied (LVGL semantics). VALUE_CHANGED (value = button index) on press, or on release for
// OE_UI_BM_CTRL_CLICK_TRIG buttons.
oe_ui_obj_t *oe_ui_btnmatrix_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
bool        oe_ui_btnmatrix_set_map(oe_ui_ctx_t *ctx, oe_ui_obj_t *bm, const char *const *map);
void        oe_ui_btnmatrix_set_ctrl(oe_ui_ctx_t *ctx, oe_ui_obj_t *bm, uint16_t idx, uint16_t ctrl, bool on);
void        oe_ui_btnmatrix_set_ctrl_all(oe_ui_ctx_t *ctx, oe_ui_obj_t *bm, uint16_t ctrl, bool on);
uint16_t    oe_ui_btnmatrix_get_ctrl(const oe_ui_obj_t *bm, uint16_t idx);
void        oe_ui_btnmatrix_set_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *bm, uint16_t idx, uint8_t width);
uint16_t    oe_ui_btnmatrix_count(const oe_ui_obj_t *bm);
const char *oe_ui_btnmatrix_text(const oe_ui_obj_t *bm, uint16_t idx);
// Button rect (screen coordinates) or false if out of range / hidden
bool        oe_ui_btnmatrix_rect(const oe_ui_obj_t *bm, uint16_t idx, oe_gfx_rect_t *r);
// Spinbox: digits, optional decimal point after `sep` digits; the cursor is a digit weight (step)
oe_ui_obj_t *oe_ui_spinbox_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
void    oe_ui_spinbox_set_format(oe_ui_ctx_t *ctx, oe_ui_obj_t *sb, uint8_t digits, uint8_t sep);
void    oe_ui_spinbox_set_range(oe_ui_ctx_t *ctx, oe_ui_obj_t *sb, int32_t min, int32_t max);
void    oe_ui_spinbox_set_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *sb, int32_t v);
void    oe_ui_spinbox_set_step(oe_ui_ctx_t *ctx, oe_ui_obj_t *sb, int32_t step);
// +1 / -1 step (rollover aware); `user` sends VALUE_CHANGED when the value changed
void    oe_ui_spinbox_step_value(oe_ui_ctx_t *ctx, oe_ui_obj_t *sb, int dir, bool user);
void    oe_ui_spinbox_move_cursor(oe_ui_ctx_t *ctx, oe_ui_obj_t *sb, int dir); // -1 = left (bigger digit)
// Text as shown ("-0123.45"); returns its length
int     oe_ui_spinbox_text(const oe_ui_obj_t *sb, char *buf, int size);
// Table: fixed-row-height text cells; the table sizes itself to its cells (LVGL content size)
oe_ui_obj_t *oe_ui_table_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
bool        oe_ui_table_set_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *t, uint16_t rows, uint16_t cols);
void        oe_ui_table_set_col_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *t, uint16_t col, int16_t w);
bool        oe_ui_table_set_cell(oe_ui_ctx_t *ctx, oe_ui_obj_t *t, uint16_t row, uint16_t col, const char *txt);
const char *oe_ui_table_get_cell(const oe_ui_obj_t *t, uint16_t row, uint16_t col);
void        oe_ui_table_set_cell_ctrl(oe_ui_ctx_t *ctx, oe_ui_obj_t *t, uint16_t row, uint16_t col, uint8_t ctrl, bool on);
uint8_t     oe_ui_table_get_cell_ctrl(const oe_ui_obj_t *t, uint16_t row, uint16_t col);
uint16_t    oe_ui_table_rows(const oe_ui_obj_t *t);
uint16_t    oe_ui_table_cols(const oe_ui_obj_t *t);
int16_t     oe_ui_table_col_width(const oe_ui_obj_t *t, uint16_t col);
void        oe_ui_table_selected(const oe_ui_obj_t *t, uint16_t *row, uint16_t *col);
int         oe_ui_table_row_height(const oe_ui_obj_t *t);
typedef struct {
    void (*paint)(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip);
    void (*press)(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y);
    void (*move)(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y);
    void (*release)(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y, bool click);
} oe_ui_grid_ops_t;
extern const oe_ui_grid_ops_t *oe_ui_grid_ops; // Set by the first grid widget's create

oe_ui_obj_t *oe_ui_imgbtn_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
// Any of left/mid/right may be NULL; mid is tiled between left and right. A state without
// images falls back to CHECKED_RELEASED (checked states) and then RELEASED, as in LVGL.
void oe_ui_imgbtn_set_src(oe_ui_ctx_t *ctx, oe_ui_obj_t *btn, oe_ui_imgbtn_state_t state,
                          const oe_ui_img_dsc_t *left, const oe_ui_img_dsc_t *mid,
                          const oe_ui_img_dsc_t *right);
void oe_ui_imgbtn_set_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *btn, oe_ui_imgbtn_state_t state);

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
int  oe_ui_chart_add_series(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_color_t color);
void oe_ui_chart_push_series(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, int series_idx, float val);
void oe_ui_chart_set_type(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, oe_ui_chart_type_t type);
void oe_ui_chart_set_warn(oe_ui_ctx_t *ctx, oe_ui_obj_t *obj, float warn_val);

// LVGL Pro parity Phase 2b: P3 widgets (oe_ui_p3.cpp, dead-code strippable via oe_ui_p3_ops)
typedef struct {
    void (*paint)(void *surface, const oe_ui_obj_t *o, const oe_gfx_rect_t *clip);
    void (*tap)(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int16_t x, int16_t y);
    bool (*tick)(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int64_t now_us);
} oe_ui_p3_ops_t;
extern const oe_ui_p3_ops_t *oe_ui_p3_ops; // Set by oe_ui_p3.cpp on first P3 create

// Calendar (lv_calendar)
oe_ui_obj_t *oe_ui_calendar_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h);
void oe_ui_calendar_set_today(oe_ui_ctx_t *ctx, oe_ui_obj_t *cal, uint16_t year, uint8_t month, uint8_t day);
void oe_ui_calendar_set_shown(oe_ui_ctx_t *ctx, oe_ui_obj_t *cal, uint16_t year, uint8_t month);
void oe_ui_calendar_set_highlighted(oe_ui_ctx_t *ctx, oe_ui_obj_t *cal, const oe_ui_cal_date_t *dates, uint16_t count);
bool oe_ui_calendar_get_selected(const oe_ui_obj_t *cal, oe_ui_cal_date_t *out);
void oe_ui_calendar_get_shown(const oe_ui_obj_t *cal, uint16_t *year, uint8_t *month);

// QR Code (lv_qrcode) — Version 1-4 Byte-Mode ECC-L (up to 78 bytes)
oe_ui_obj_t *oe_ui_qrcode_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t size,
                                 oe_ui_color_t dark, oe_ui_color_t light);
void oe_ui_qrcode_set_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, int16_t size);
void oe_ui_qrcode_set_colors(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, oe_ui_color_t dark, oe_ui_color_t light);
void oe_ui_qrcode_set_dark_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, oe_ui_color_t dark);
void oe_ui_qrcode_set_light_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, oe_ui_color_t light);
bool oe_ui_qrcode_update(oe_ui_ctx_t *ctx, oe_ui_obj_t *qr, const void *data, uint32_t len);
int  oe_ui_qrcode_get_module_count(const oe_ui_obj_t *qr);
bool oe_ui_qrcode_get_module(const oe_ui_obj_t *qr, int x, int y);

// Spangroup (lv_spangroup)
oe_ui_obj_t  *oe_ui_spangroup_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent, int16_t w, int16_t h);
oe_ui_span_t *oe_ui_spangroup_new_span(oe_ui_ctx_t *ctx, oe_ui_obj_t *sg);
void          oe_ui_span_set_text(oe_ui_ctx_t *ctx, oe_ui_span_t *span, const char *text);
void          oe_ui_span_set_color(oe_ui_ctx_t *ctx, oe_ui_span_t *span, oe_ui_color_t color);
void          oe_ui_span_set_font(oe_ui_ctx_t *ctx, oe_ui_span_t *span, const oe_bm_font_t *font);
void          oe_ui_span_set_decor(oe_ui_ctx_t *ctx, oe_ui_span_t *span, bool underline, bool strikethrough);
void          oe_ui_spangroup_refr_mode(oe_ui_ctx_t *ctx, oe_ui_obj_t *sg);
oe_ui_obj_t  *oe_ui_spangroup_owner_of(const oe_ui_span_t *span);

// Animated GIF (lv_gif) — GIF87a / GIF89a up to 128x128 in PSRAM
oe_ui_obj_t *oe_ui_gif_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);
bool         oe_ui_gif_set_src(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif, const void *data, uint32_t len);
void         oe_ui_gif_restart(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif);
void         oe_ui_gif_pause(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif);
void         oe_ui_gif_resume(oe_ui_ctx_t *ctx, oe_ui_obj_t *gif);
uint32_t     oe_ui_gif_get_frame_count(const oe_ui_obj_t *gif);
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
