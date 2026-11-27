// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_lvgl_ext.h — Opt-In Extensions for oe_lvgl_compat (Pay Only For What You Enable!)
//   1. OE_LVGL_EXT_STYLES   : lv_style_t shared CSS-like cascading style sheets
//   2. OE_LVGL_EXT_GRID     : LV_LAYOUT_GRID 2D track & span layout solver
//   3. OE_LVGL_EXT_MULTI_CB : Multiple simultaneous event callbacks per widget
//   4. OE_LVGL_EXT_MEDIA    : lv_canvas, lv_img, BMP decoder & SVG path rasterizer
//   5. OE_LVGL_EXT_SUBJECTS : lv_subject_t observers & widget data binding (LVGL 9 API)
//   6. OE_LVGL_EXT_ANIM     : lv_anim_t animations, bezier paths & lv_anim_timeline_t
//   7. OE_LVGL_EXT_TRANSLATION : lv_translation_* static packs, lv_tr() & tagged labels
//   (STYLES + ANIM: style transitions; STYLES + CONFIG_OE_UI_GRADIENTS: gradient style props)
// ============================================================================

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#if defined(__has_include)
#if __has_include("sdkconfig.h")
#include "sdkconfig.h"
#endif
#endif

#if defined(CONFIG_OE_LVGL_EXT_STYLES) && !defined(OE_LVGL_EXT_STYLES)
#define OE_LVGL_EXT_STYLES 1
#endif
#if defined(CONFIG_OE_LVGL_EXT_GRID) && !defined(OE_LVGL_EXT_GRID)
#define OE_LVGL_EXT_GRID 1
#endif
#if defined(CONFIG_OE_LVGL_EXT_MULTI_CB) && !defined(OE_LVGL_EXT_MULTI_CB)
#define OE_LVGL_EXT_MULTI_CB 1
#endif
#if defined(CONFIG_OE_LVGL_EXT_MEDIA) && !defined(OE_LVGL_EXT_MEDIA)
#define OE_LVGL_EXT_MEDIA 1
#endif

#if defined(CONFIG_OE_LVGL_EXT_SUBJECTS) && !defined(OE_LVGL_EXT_SUBJECTS)
#define OE_LVGL_EXT_SUBJECTS 1
#endif
#if defined(CONFIG_OE_LVGL_EXT_ANIM) && !defined(OE_LVGL_EXT_ANIM)
#define OE_LVGL_EXT_ANIM 1
#endif
#if defined(CONFIG_OE_LVGL_EXT_TRANSLATION) && !defined(OE_LVGL_EXT_TRANSLATION)
#define OE_LVGL_EXT_TRANSLATION 1
#endif

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Extension 1: Multi-Part Cascading Style Sheets (lv_style_t)
// ============================================================================
#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES

#define OE_LVGL_MAX_STYLES_PER_OBJ 4

enum {
    OE_STY_BG_COLOR     = (1u << 0),
    OE_STY_BG_OPA       = (1u << 1),
    OE_STY_BORDER_COLOR = (1u << 2),
    OE_STY_BORDER_WIDTH = (1u << 3),
    OE_STY_RADIUS       = (1u << 4),
    OE_STY_TEXT_COLOR   = (1u << 5),
    OE_STY_TEXT_FONT    = (1u << 6),
    OE_STY_TEXT_ALIGN   = (1u << 7),
    OE_STY_PAD_ALL      = (1u << 8),
    OE_STY_PAD_GAP      = (1u << 9),
    OE_STY_BG_GRAD_COLOR = (1u << 10), // Gradient props need CONFIG_OE_UI_GRADIENTS
    OE_STY_BG_GRAD_DIR  = (1u << 11),
    OE_STY_BG_MAIN_STOP = (1u << 12),
    OE_STY_BG_GRAD_STOP = (1u << 13),
    OE_STY_BG_GRAD      = (1u << 14),
    OE_STY_TRANSITION   = (1u << 15), // Needs OE_LVGL_EXT_ANIM
    OE_STY_LINE_COLOR   = (1u << 16), // Lines, scale ticks / main line (per part)
    OE_STY_LINE_WIDTH   = (1u << 17),
    OE_STY_LINE_ROUNDED = (1u << 18),
    OE_STY_ARC_COLOR    = (1u << 19), // Arcs, spinners, round scales
    OE_STY_ARC_WIDTH    = (1u << 20),
    OE_STY_ARC_ROUNDED  = (1u << 21),
    OE_STY_LENGTH       = (1u << 22), // Scale tick length
};

// LVGL 9.4 style property ids (lv_style_prop_t values) that oe_lvgl_compat understands. Style
// transitions animate RADIUS, BG_COLOR, BG_OPA, BORDER_WIDTH, BORDER_COLOR and TEXT_COLOR of
// LV_PART_MAIN; other ids in a transition's props[] are ignored.
typedef uint8_t lv_style_prop_t;
enum {
    LV_STYLE_PROP_INV      = 0,
    LV_STYLE_RADIUS        = 12,
    LV_STYLE_PAD_ROW       = 20,
    LV_STYLE_PAD_COLUMN    = 21,
    LV_STYLE_BG_COLOR      = 28,
    LV_STYLE_BG_OPA        = 29,
    LV_STYLE_BG_GRAD_DIR   = 32,
    LV_STYLE_BG_MAIN_STOP  = 33,
    LV_STYLE_BG_GRAD_STOP  = 34,
    LV_STYLE_BG_GRAD_COLOR = 35,
    LV_STYLE_BG_GRAD       = 38,
    LV_STYLE_BORDER_WIDTH  = 48,
    LV_STYLE_BORDER_COLOR  = 49,
    LV_STYLE_TEXT_COLOR    = 88,
    LV_STYLE_TRANSITION    = 104,
};

typedef struct lv_style_transition_dsc_t lv_style_transition_dsc_t;

typedef struct {
    uint32_t            mask;
    lv_color_t          bg_color;
    lv_opa_t            bg_opa;
    lv_color_t          border_color;
    uint8_t             border_width;
    uint8_t             radius;
    lv_color_t          text_color;
    const lv_font_t    *text_font;
    lv_text_align_t     text_align;
    int8_t              pad_all;
    int8_t              pad_gap;
    lv_color_t          bg_grad_color;
    uint8_t             bg_grad_dir;
    uint8_t             bg_main_stop;
    uint8_t             bg_grad_stop;
    const void         *bg_grad;      // const lv_grad_dsc_t *
    const lv_style_transition_dsc_t *transition;
    lv_color_t          line_color;
    lv_color_t          arc_color;
    uint8_t             line_width;
    uint8_t             arc_width;
    uint8_t             length;
    bool                line_rounded;
    bool                arc_rounded;
} lv_style_t;

void lv_style_init(lv_style_t *style);
void lv_style_reset(lv_style_t *style);
void lv_style_set_bg_color(lv_style_t *s, lv_color_t c);
void lv_style_set_bg_opa(lv_style_t *s, lv_opa_t opa);
void lv_style_set_border_color(lv_style_t *s, lv_color_t c);
void lv_style_set_border_width(lv_style_t *s, lv_coord_t w);
void lv_style_set_radius(lv_style_t *s, lv_coord_t r);
void lv_style_set_text_color(lv_style_t *s, lv_color_t c);
void lv_style_set_text_font(lv_style_t *s, const lv_font_t *f);
void lv_style_set_text_align(lv_style_t *s, lv_text_align_t a);
void lv_style_set_pad_all(lv_style_t *s, lv_coord_t p);
void lv_style_set_pad_row(lv_style_t *s, lv_coord_t g);
void lv_style_set_pad_column(lv_style_t *s, lv_coord_t g);

#if defined(OE_UI_GRADIENTS) && OE_UI_GRADIENTS
void lv_style_set_bg_grad_color(lv_style_t *s, lv_color_t c);
void lv_style_set_bg_grad_dir(lv_style_t *s, lv_grad_dir_t dir);
void lv_style_set_bg_main_stop(lv_style_t *s, int32_t frac);
void lv_style_set_bg_grad_stop(lv_style_t *s, int32_t frac);
void lv_style_set_bg_grad(lv_style_t *s, const lv_grad_dsc_t *g);
#endif

void lv_style_set_line_color(lv_style_t *s, lv_color_t c);
void lv_style_set_line_width(lv_style_t *s, int32_t w);
void lv_style_set_line_rounded(lv_style_t *s, bool en);
void lv_style_set_arc_color(lv_style_t *s, lv_color_t c);
void lv_style_set_arc_width(lv_style_t *s, int32_t w);
void lv_style_set_arc_rounded(lv_style_t *s, bool en);
void lv_style_set_length(lv_style_t *s, int32_t len);
// Scale sections (Phase 2 M3): LV_PART_MAIN = main line / arc (line_* or arc_*), LV_PART_INDICATOR
// = major ticks (line_*) + labels (text_color), LV_PART_ITEMS = minor ticks (line_*)
void lv_scale_section_set_style(lv_scale_section_t *section, lv_part_t part, const lv_style_t *style);
void lv_scale_set_section_style_main(lv_obj_t *scale, lv_scale_section_t *section, const lv_style_t *style);
void lv_scale_set_section_style_indicator(lv_obj_t *scale, lv_scale_section_t *section, const lv_style_t *style);
void lv_scale_set_section_style_items(lv_obj_t *scale, lv_scale_section_t *section, const lv_style_t *style);

void lv_obj_add_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel);
void lv_obj_remove_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel);
void lv_obj_refresh_style(lv_obj_t *obj);
void oe_lvgl_ext_styles_reset(void);
void oe_lvgl_ext_styles_clear_idx(uint16_t pool_idx);
void oe_lvgl_ext_styles_on_state(lv_obj_t *obj); // State hook: re-cascade with transitions

#endif // OE_LVGL_EXT_STYLES

// ============================================================================
// Extension 2: 2D Grid Layout Solver (LV_LAYOUT_GRID)
// ============================================================================
#if defined(OE_LVGL_EXT_GRID) && OE_LVGL_EXT_GRID

#define OE_LVGL_GRID_MAX_TRACKS 8
#define LV_GRID_TEMPLATE_LAST   ((lv_coord_t)0x7FFF)
#define LV_GRID_CONTENT         ((lv_coord_t)0x7FFE)
#define LV_GRID_FR(x)           ((lv_coord_t)(0x7000 + ((x) & 0x0FFF)))
#define OE_GRID_IS_FR(v)        ((v) >= (lv_coord_t)0x7000 && (v) < (lv_coord_t)0x7F00)
#define OE_GRID_FR_VAL(v)       ((int)((v) - (lv_coord_t)0x7000))

typedef enum {
    LV_GRID_ALIGN_START = 0,
    LV_GRID_ALIGN_CENTER,
    LV_GRID_ALIGN_END,
    LV_GRID_ALIGN_STRETCH,
} lv_grid_align_t;

void lv_obj_set_grid_dsc_array(lv_obj_t *cont, const lv_coord_t col_dsc[], const lv_coord_t row_dsc[]);
void lv_obj_set_grid_cell(lv_obj_t *obj,
                          lv_grid_align_t x_align, uint8_t col_pos, uint8_t col_span,
                          lv_grid_align_t y_align, uint8_t row_pos, uint8_t row_span);
void lv_obj_update_grid_layout(lv_obj_t *cont);
void oe_lvgl_ext_grid_reset(void);
void oe_lvgl_ext_grid_clear_idx(uint16_t pool_idx);

#endif // OE_LVGL_EXT_GRID

// ============================================================================
// Extension 3: Multiple Simultaneous Event Callbacks per Widget
// ============================================================================
#if defined(OE_LVGL_EXT_MULTI_CB) && OE_LVGL_EXT_MULTI_CB

#define OE_LVGL_MAX_CBS_PER_OBJ 4

void oe_lvgl_multicb_reset(void);
void oe_lvgl_multicb_clear_idx(uint16_t pool_idx);
void oe_lvgl_multicb_add(lv_obj_t *obj, lv_event_cb_t cb, lv_event_code_t filter, void *user_data);
uint32_t lv_obj_remove_event_cb(lv_obj_t *obj, lv_event_cb_t cb);
uint32_t lv_obj_remove_event_cb_with_user_data(lv_obj_t *obj, lv_event_cb_t cb, void *user_data);
void oe_lvgl_multicb_dispatch(const oe_ui_event_t *ev);
bool oe_lvgl_multicb_send(lv_obj_t *obj, lv_event_code_t code, void *param);
bool oe_lvgl_multicb_send_from(lv_obj_t *obj, lv_obj_t *target, lv_event_code_t code, void *param);

#endif // OE_LVGL_EXT_MULTI_CB

// ============================================================================
// Extension 4: Canvas, Image Descriptor, Built-In BMP Decoder & Compact SVG Paths
// ============================================================================
#if defined(OE_LVGL_EXT_MEDIA) && OE_LVGL_EXT_MEDIA

// lv_img_dsc_t / lv_image_dsc_t are the LVGL-shaped descriptors from oe_lvgl_compat.h (Phase 2 M2)

// Lightweight RGB565-BE offscreen canvas handle
typedef struct {
    lv_obj_t *obj;
    uint16_t *buf_be;
    int16_t   w;
    int16_t   h;
} oe_lv_canvas_t;

oe_lv_canvas_t *oe_lv_canvas_bind(lv_obj_t *parent, uint16_t *buf_rgb565_be, int16_t w, int16_t h);
void oe_lv_canvas_fill_bg(oe_lv_canvas_t *c, lv_color_t col);
void oe_lv_canvas_set_px(oe_lv_canvas_t *c, int16_t x, int16_t y, lv_color_t col);
void oe_lv_canvas_draw_rect(oe_lv_canvas_t *c, int16_t x, int16_t y, int16_t w, int16_t h, lv_color_t col);
void oe_lv_canvas_draw_line(oe_lv_canvas_t *c, int16_t x0, int16_t y0, int16_t x1, int16_t y1, lv_color_t col);

// Blit an LVGL 8 / 9 image descriptor (any supported format) onto an RGB565-BE buffer (stride = dst_w)
void oe_lv_img_blit_buf(uint16_t *dst_be, int16_t dst_w, int16_t dst_h,
                        int16_t x, int16_t y, const lv_img_dsc_t *img);

// Zero-dependency 24-bit / 32-bit uncompressed Windows BMP decoder -> RGB565-BE output buffer.
// Returns true on valid BMP; populates *out_w and *out_h.
bool oe_bmp_decode_rgb565_be(const uint8_t *bmp_bytes, size_t bmp_len,
                             uint16_t *out_rgb565_be, size_t max_pixels,
                             uint16_t *out_w, uint16_t *out_h);

// Compact SVG vector path rasterizer supporting absolute/relative M, L, H, V, Z commands.
// Draws crisp scaled paths directly into any RGB565-BE canvas buffer!
int oe_svg_draw_path_buf(uint16_t *dst_be, int16_t dst_w, int16_t dst_h,
                         const char *svg_d, float scale, float off_x, float off_y,
                         lv_color_t stroke_col);

void oe_lvgl_ext_media_reset(void);
void oe_lvgl_ext_media_on_delete(const lv_obj_t *obj);

#endif // OE_LVGL_EXT_MEDIA

// ============================================================================
// Extension 5: Subjects, Observers & Data Binding (LVGL 9 lv_subject_* / lv_*_bind_*)
// ============================================================================
// * lv_subject_t is caller-allocated (static or in your own state struct); 0 B until used.
// * Observers come from a fixed pool (CONFIG_OE_LVGL_MAX_OBSERVERS) allocated once in PSRAM.
// * Notifications are COALESCED: lv_subject_set_*() stores the value and queues the subject;
//   observers run once per frame (oe_ui on_frame hook, after input/anims, before render) with
//   the final value. lv_subject_notify() delivers immediately.
// * lv_subject_get_previous_*() returns the value observers saw at the previous delivery.
// * Other FreeRTOS tasks must use lv_subject_set_*_async() (lock-free MPSC queue drained on
//   the UI task); never call lv_subject_set_*() or observers off the UI task (INV-S3).
// * Two-way binders (slider, arc, dropdown, checked) write the subject from user input via the
//   oe_ui on_value_change hook; they never steal the widget's lv_obj_add_event_cb slot.
#if defined(OE_LVGL_EXT_SUBJECTS) && OE_LVGL_EXT_SUBJECTS

#if defined(CONFIG_OE_LVGL_MAX_OBSERVERS)
#define OE_LVGL_MAX_OBSERVERS CONFIG_OE_LVGL_MAX_OBSERVERS
#elif !defined(OE_LVGL_MAX_OBSERVERS)
#define OE_LVGL_MAX_OBSERVERS 48
#endif
#define OE_LVGL_SUBJECT_PENDING_MAX 16  // Subjects queued per frame before an early flush
#define OE_LVGL_SUBJECT_ASYNC_DEPTH 16  // Cross-task set queue (power of two)

typedef enum {
    LV_SUBJECT_TYPE_INVALID = 0,
    LV_SUBJECT_TYPE_NONE,
    LV_SUBJECT_TYPE_INT,
    LV_SUBJECT_TYPE_FLOAT,
    LV_SUBJECT_TYPE_POINTER,
    LV_SUBJECT_TYPE_COLOR,
    LV_SUBJECT_TYPE_STRING,
} lv_subject_type_t;

typedef union {
    int32_t     num;
    float       float_v;
    const void *pointer;
    lv_color_t  color;
} lv_subject_value_t;

typedef struct lv_subject_t {
    lv_subject_value_t value;
    lv_subject_value_t prev_value;
    char              *str_buf;      // STRING: caller buffer holding the current text
    char              *prev_str_buf; // STRING: optional caller buffer for the previous text
    uint32_t           size;         // STRING: capacity of both buffers
    uint16_t           obs_head;     // First observer (pool index + 1, 0 = none)
    uint8_t            type;         // lv_subject_type_t
    uint8_t            pending;      // Queued for the next frame delivery
    uint8_t            notifying;    // Delivery in progress (re-entrancy guard, INV-S4)
} lv_subject_t;

typedef struct lv_observer_t lv_observer_t;
typedef void (*lv_observer_cb_t)(lv_observer_t *observer, lv_subject_t *subject);

// Subjects
void lv_subject_init_int(lv_subject_t *subject, int32_t value);
void lv_subject_init_float(lv_subject_t *subject, float value);
void lv_subject_init_pointer(lv_subject_t *subject, const void *value);
void lv_subject_init_color(lv_subject_t *subject, lv_color_t value);
void lv_subject_init_string(lv_subject_t *subject, char *buf, char *prev_buf, size_t size, const char *value);
void lv_subject_deinit(lv_subject_t *subject); // Removes every observer of the subject

void lv_subject_set_int(lv_subject_t *subject, int32_t value);
void lv_subject_set_float(lv_subject_t *subject, float value);
void lv_subject_set_pointer(lv_subject_t *subject, const void *value);
void lv_subject_set_color(lv_subject_t *subject, lv_color_t value);
void lv_subject_copy_string(lv_subject_t *subject, const char *value);

int32_t     lv_subject_get_int(const lv_subject_t *subject);
int32_t     lv_subject_get_previous_int(const lv_subject_t *subject);
float       lv_subject_get_float(const lv_subject_t *subject);
float       lv_subject_get_previous_float(const lv_subject_t *subject);
const void *lv_subject_get_pointer(const lv_subject_t *subject);
const void *lv_subject_get_previous_pointer(const lv_subject_t *subject);
lv_color_t  lv_subject_get_color(const lv_subject_t *subject);
lv_color_t  lv_subject_get_previous_color(const lv_subject_t *subject);
const char *lv_subject_get_string(const lv_subject_t *subject);
const char *lv_subject_get_previous_string(const lv_subject_t *subject);

// Deliver now (skips the frame coalescing); a no-op while this subject is already notifying.
void lv_subject_notify(lv_subject_t *subject);

// oe extension: cross-task setters. Return false (value dropped) when the queue is full.
bool lv_subject_set_int_async(lv_subject_t *subject, int32_t value);
bool lv_subject_set_float_async(lv_subject_t *subject, float value);
bool lv_subject_set_pointer_async(lv_subject_t *subject, const void *value);
bool lv_subject_set_color_async(lv_subject_t *subject, lv_color_t value);

// Observers (the callback runs once immediately on add, as in LVGL 9)
lv_observer_t *lv_subject_add_observer(lv_subject_t *subject, lv_observer_cb_t cb, void *user_data);
lv_observer_t *lv_subject_add_observer_obj(lv_subject_t *subject, lv_observer_cb_t cb, lv_obj_t *obj, void *user_data);
void           lv_observer_remove(lv_observer_t *observer);
void           lv_obj_remove_from_subject(lv_obj_t *obj, lv_subject_t *subject); // NULL subject = all
lv_obj_t      *lv_observer_get_target_obj(lv_observer_t *observer);
void          *lv_observer_get_user_data(const lv_observer_t *observer);
static inline lv_obj_t *lv_observer_get_target(lv_observer_t *observer) { return lv_observer_get_target_obj(observer); }

// Binders. `fmt` (printf, may be NULL for STRING/POINTER subjects) formats INT (%d) / FLOAT (%f).
// A ROLLER target rolls its digits instead of redrawing as a plain label.
lv_observer_t *lv_label_bind_text(lv_obj_t *obj, lv_subject_t *subject, const char *fmt);
lv_observer_t *lv_slider_bind_value(lv_obj_t *obj, lv_subject_t *subject);    // two-way
lv_observer_t *lv_arc_bind_value(lv_obj_t *obj, lv_subject_t *subject);       // two-way
lv_observer_t *lv_bar_bind_value(lv_obj_t *obj, lv_subject_t *subject);       // one-way
lv_observer_t *lv_dropdown_bind_value(lv_obj_t *obj, lv_subject_t *subject);  // two-way
lv_observer_t *lv_roller_bind_value(lv_obj_t *obj, lv_subject_t *subject);    // two-way (LVGL 9.1+)
lv_observer_t *lv_obj_bind_checked(lv_obj_t *obj, lv_subject_t *subject);     // two-way, switch/checkbox

lv_observer_t *lv_obj_bind_flag_if_eq(lv_obj_t *obj, lv_subject_t *subject, uint16_t flag, int32_t ref_value);
lv_observer_t *lv_obj_bind_flag_if_not_eq(lv_obj_t *obj, lv_subject_t *subject, uint16_t flag, int32_t ref_value);
lv_observer_t *lv_obj_bind_flag_if_gt(lv_obj_t *obj, lv_subject_t *subject, uint16_t flag, int32_t ref_value);
lv_observer_t *lv_obj_bind_flag_if_ge(lv_obj_t *obj, lv_subject_t *subject, uint16_t flag, int32_t ref_value);
lv_observer_t *lv_obj_bind_flag_if_lt(lv_obj_t *obj, lv_subject_t *subject, uint16_t flag, int32_t ref_value);
lv_observer_t *lv_obj_bind_flag_if_le(lv_obj_t *obj, lv_subject_t *subject, uint16_t flag, int32_t ref_value);
lv_observer_t *lv_obj_bind_state_if_eq(lv_obj_t *obj, lv_subject_t *subject, uint16_t state, int32_t ref_value);
lv_observer_t *lv_obj_bind_state_if_not_eq(lv_obj_t *obj, lv_subject_t *subject, uint16_t state, int32_t ref_value);
lv_observer_t *lv_obj_bind_state_if_gt(lv_obj_t *obj, lv_subject_t *subject, uint16_t state, int32_t ref_value);
lv_observer_t *lv_obj_bind_state_if_ge(lv_obj_t *obj, lv_subject_t *subject, uint16_t state, int32_t ref_value);
lv_observer_t *lv_obj_bind_state_if_lt(lv_obj_t *obj, lv_subject_t *subject, uint16_t state, int32_t ref_value);
lv_observer_t *lv_obj_bind_state_if_le(lv_obj_t *obj, lv_subject_t *subject, uint16_t state, int32_t ref_value);

// Diagnostics
uint32_t oe_lvgl_observer_count(void);       // Live observers in the pool
uint32_t oe_lvgl_subject_async_dropped(void); // Async sets lost to a full queue since bind

// Internal: fan-out from oe_lvgl_compat.cpp
void oe_lvgl_subjects_reset(void);
bool oe_lvgl_subjects_on_frame(int64_t now_us);
void oe_lvgl_subjects_on_delete(const lv_obj_t *obj);
void oe_lvgl_subjects_on_value(lv_obj_t *obj, int32_t value);

#endif // OE_LVGL_EXT_SUBJECTS

// ============================================================================
// Extension 6: Animations, Bezier Paths & Timelines (LVGL 9 lv_anim_* / lv_anim_timeline_*)
// ============================================================================
// * lv_anim_start() copies the descriptor into an oe_ui anim slot (Q15 paths, no per-frame
//   divide); starting an anim on the same var + exec_cb replaces the running one.
// * An lv_obj_t var is tracked by oe_ui: deleting the object cancels its anims (no
//   completed_cb) and removes it from every timeline.
// * Cubic bezier paths use a 65-entry Q15 LUT built once at start (lookup + lerp per frame).
// * A timeline is driven by one master anim over its progress (0..65535), so start, pause,
//   reverse and set_progress() scrubbing all evaluate children at t = progress x playtime.
// * Limits: early_apply is always on; a child anim's own delay/repeat/playback is ignored
//   inside a timeline (as in LVGL); a custom path_cb is called with a synthetic 0..32768 range.
#if defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM

#if defined(CONFIG_OE_LVGL_TIMELINE_MAX)
#define OE_LVGL_TIMELINE_MAX CONFIG_OE_LVGL_TIMELINE_MAX
#elif !defined(OE_LVGL_TIMELINE_MAX)
#define OE_LVGL_TIMELINE_MAX 4
#endif
#if defined(CONFIG_OE_LVGL_TIMELINE_MAX_ANIMS)
#define OE_LVGL_TIMELINE_MAX_ANIMS CONFIG_OE_LVGL_TIMELINE_MAX_ANIMS
#elif !defined(OE_LVGL_TIMELINE_MAX_ANIMS)
#define OE_LVGL_TIMELINE_MAX_ANIMS 8
#endif

#define LV_ANIM_REPEAT_INFINITE          0xFFFFu
#define LV_ANIM_PLAYTIME_INFINITE        0xFFFFFFFFu
#define LV_ANIM_TIMELINE_PROGRESS_MAX    0xFFFFu
#define LV_BEZIER_VAL_MAX                1024
#define LV_BEZIER_VAL_FLOAT(f)           ((int16_t)((f) * LV_BEZIER_VAL_MAX))

typedef struct lv_anim_t lv_anim_t;
typedef void (*lv_anim_exec_xcb_t)(void *var, int32_t value);
typedef int32_t (*lv_anim_path_cb_t)(const lv_anim_t *a);
typedef void (*lv_anim_completed_cb_t)(lv_anim_t *a);

struct lv_anim_t {
    void                  *var;
    lv_anim_exec_xcb_t     exec_cb;
    lv_anim_path_cb_t      path_cb;
    lv_anim_completed_cb_t completed_cb;
    void                  *user_data;
    int32_t                start_value;
    int32_t                current_value;
    int32_t                end_value;
    int32_t                duration;          // ms
    int32_t                act_time;          // ms; negative = remaining delay
    uint32_t               playback_delay;    // ms
    uint32_t               playback_duration; // ms; 0 = no playback
    uint32_t               repeat_delay;      // ms
    uint16_t               repeat_cnt;        // Total runs (LV_ANIM_REPEAT_INFINITE = forever)
    uint8_t                early_apply;
    struct {
        struct { int16_t x1, y1, x2, y2; } bezier3; // 0..LV_BEZIER_VAL_MAX
    } parameter;
};

typedef struct lv_anim_timeline_t lv_anim_timeline_t;

void lv_anim_init(lv_anim_t *a);
static inline void lv_anim_set_var(lv_anim_t *a, void *var)                       { a->var = var; }
static inline void lv_anim_set_exec_cb(lv_anim_t *a, lv_anim_exec_xcb_t cb)       { a->exec_cb = cb; }
static inline void lv_anim_set_values(lv_anim_t *a, int32_t start, int32_t end)   { a->start_value = start; a->current_value = start; a->end_value = end; }
static inline void lv_anim_set_duration(lv_anim_t *a, uint32_t ms)                { a->duration = (int32_t)ms; }
static inline void lv_anim_set_time(lv_anim_t *a, uint32_t ms)                    { a->duration = (int32_t)ms; } // v8 name
static inline void lv_anim_set_delay(lv_anim_t *a, uint32_t ms)                   { a->act_time = -(int32_t)ms; }
static inline void lv_anim_set_repeat_count(lv_anim_t *a, uint16_t cnt)           { a->repeat_cnt = cnt; }
static inline void lv_anim_set_repeat_delay(lv_anim_t *a, uint32_t ms)            { a->repeat_delay = ms; }
static inline void lv_anim_set_playback_duration(lv_anim_t *a, uint32_t ms)       { a->playback_duration = ms; }
static inline void lv_anim_set_playback_time(lv_anim_t *a, uint32_t ms)           { a->playback_duration = ms; } // v8 name
static inline void lv_anim_set_playback_delay(lv_anim_t *a, uint32_t ms)          { a->playback_delay = ms; }
static inline void lv_anim_set_path_cb(lv_anim_t *a, lv_anim_path_cb_t cb)        { a->path_cb = cb; }
static inline void lv_anim_set_completed_cb(lv_anim_t *a, lv_anim_completed_cb_t cb) { a->completed_cb = cb; }
static inline void lv_anim_set_ready_cb(lv_anim_t *a, lv_anim_completed_cb_t cb)  { a->completed_cb = cb; } // v8 name
static inline void lv_anim_set_user_data(lv_anim_t *a, void *ud)                  { a->user_data = ud; }
static inline void lv_anim_set_early_apply(lv_anim_t *a, bool en)                 { a->early_apply = en ? 1 : 0; }
static inline void lv_anim_set_bezier3_param(lv_anim_t *a, int16_t x1, int16_t y1, int16_t x2, int16_t y2) {
    a->parameter.bezier3.x1 = x1; a->parameter.bezier3.y1 = y1;
    a->parameter.bezier3.x2 = x2; a->parameter.bezier3.y2 = y2;
}
static inline void    *lv_anim_get_user_data(const lv_anim_t *a) { return a ? a->user_data : NULL; }
static inline uint32_t lv_anim_get_delay(const lv_anim_t *a)     { return (a && a->act_time < 0) ? (uint32_t)(-a->act_time) : 0; }

lv_anim_t *lv_anim_start(const lv_anim_t *a);           // Returns the running copy (or NULL)
bool       lv_anim_delete(void *var, lv_anim_exec_xcb_t exec_cb); // NULL exec_cb = every anim of var
void       lv_anim_delete_all(void);
lv_anim_t *lv_anim_get(void *var, lv_anim_exec_xcb_t exec_cb);
uint16_t   lv_anim_count_running(void);
static inline bool lv_anim_del(void *var, lv_anim_exec_xcb_t cb) { return lv_anim_delete(var, cb); } // v8 name

// Paths (LVGL semantics when called directly; mapped to Q15 paths when used by lv_anim_start)
int32_t lv_anim_path_linear(const lv_anim_t *a);
int32_t lv_anim_path_ease_in(const lv_anim_t *a);
int32_t lv_anim_path_ease_out(const lv_anim_t *a);
int32_t lv_anim_path_ease_in_out(const lv_anim_t *a);
int32_t lv_anim_path_overshoot(const lv_anim_t *a);
int32_t lv_anim_path_bounce(const lv_anim_t *a);
int32_t lv_anim_path_step(const lv_anim_t *a);
int32_t lv_anim_path_custom_bezier3(const lv_anim_t *a);

// Timelines
lv_anim_timeline_t *lv_anim_timeline_create(void);
void     lv_anim_timeline_delete(lv_anim_timeline_t *at);
void     lv_anim_timeline_add(lv_anim_timeline_t *at, uint32_t start_time, const lv_anim_t *a);
uint32_t lv_anim_timeline_start(lv_anim_timeline_t *at);   // Plays from the current progress; returns playtime
void     lv_anim_timeline_pause(lv_anim_timeline_t *at);
void     lv_anim_timeline_set_reverse(lv_anim_timeline_t *at, bool reverse);
bool     lv_anim_timeline_get_reverse(lv_anim_timeline_t *at);
void     lv_anim_timeline_set_progress(lv_anim_timeline_t *at, uint16_t progress);
uint16_t lv_anim_timeline_get_progress(lv_anim_timeline_t *at);
uint32_t lv_anim_timeline_get_playtime(lv_anim_timeline_t *at);
bool     lv_anim_timeline_is_running(lv_anim_timeline_t *at); // oe extension

// oe extension: evaluate a cubic bezier (control points in 0..LV_BEZIER_VAL_MAX) at Q15 x
int32_t oe_lvgl_bezier3_q15(int32_t x_q15, int16_t x1, int16_t y1, int16_t x2, int16_t y2);

// Internal: fan-out from oe_lvgl_compat.cpp
void oe_lvgl_anim_reset(void);
void oe_lvgl_anim_on_delete(const lv_obj_t *obj);

#endif // OE_LVGL_EXT_ANIM

// ============================================================================
// Extension 6b: Style transitions (OE_LVGL_EXT_STYLES + OE_LVGL_EXT_ANIM, LVGL Pro parity M5)
// ============================================================================
// When a PRESSED/CHECKED/FOCUSED/DISABLED change re-cascades styles, the props listed in the
// transition of the new state's styles animate from their current rendered value instead of
// snapping. Colours interpolate in RGB888 (quantised to RGB565 only when drawn); a state flip
// mid-flight retargets from the current value. Paths: the built-in lv_anim_path_* (others run
// linear). One pool slot per animating (object, prop).
#if defined(OE_LVGL_EXT_STYLES) && OE_LVGL_EXT_STYLES && defined(OE_LVGL_EXT_ANIM) && OE_LVGL_EXT_ANIM

#ifndef OE_LVGL_TRANSITION_MAX
#ifdef CONFIG_OE_LVGL_TRANSITION_MAX
#define OE_LVGL_TRANSITION_MAX CONFIG_OE_LVGL_TRANSITION_MAX
#else
#define OE_LVGL_TRANSITION_MAX 16
#endif
#endif

struct lv_style_transition_dsc_t {
    const lv_style_prop_t *props;     // LV_STYLE_PROP_INV-terminated
    void                  *user_data;
    lv_anim_path_cb_t      path_xcb;  // NULL = linear
    uint32_t               time;      // ms
    uint32_t               delay;     // ms
};

void lv_style_transition_dsc_init(lv_style_transition_dsc_t *tr, const lv_style_prop_t props[],
                                  lv_anim_path_cb_t path_cb, uint32_t time, uint32_t delay,
                                  void *user_data);
void lv_style_set_transition(lv_style_t *s, const lv_style_transition_dsc_t *tr);
// Local transition (all states; the selector is ignored)
void lv_obj_set_style_transition(lv_obj_t *obj, const lv_style_transition_dsc_t *tr, lv_style_selector_t sel);
// oe extension: number of (object, prop) transitions running
uint32_t oe_lvgl_transition_count(void);
// Internal: built-in LVGL path -> Q15 path (NULL for custom paths)
oe_ui_anim_path_cb_t oe_lvgl_anim_path_q15(lv_anim_path_cb_t cb);

#endif // STYLES && ANIM

// ============================================================================
// Extension 7: Translations (LVGL 9.4 lv_translation_* / lv_tr / lv_label_set_translation_tag)
// ============================================================================
// * Packs are the app's own `static const` arrays (flash); registering one copies only 4
//   pointers + a sorted tag index (CONFIG_OE_LVGL_TRANSLATION_MAX_TAGS uint16 slots, PSRAM).
// * languages[] and tags[] are NULL-terminated; translations[] is row-major by tag:
//   translations[tag_idx * lang_count + lang_idx] (a NULL entry = untranslated).
// * Lookup: the first pack that has the tag wins. A missing translation, unknown language or
//   unknown tag returns the tag itself (LVGL semantics). lv_tr() never returns NULL.
// * lv_translation_set_language() re-resolves only the tagged labels (a per-pool-slot bitset),
//   switches every keyboard whose layout list contains the language ("en", "he", "ar", "es",
//   "ru", or a "he-IL"-style variant), and sends LV_EVENT_TRANSLATION_LANGUAGE_CHANGED
//   (param = language name) to every widget with a matching callback. All of it happens
//   synchronously on the UI task, so the next frame shows the new language.
// * RTL: Hebrew/Arabic text resolves through OE_TEXT_DIR_AUTO; labels set to
//   LV_TEXT_ALIGN_AUTO also right-align. Label text is capped at OE_UI_TEXT_MAX - 1 bytes
//   (tools/check_translations.py flags longer strings and glyphs missing from the fonts).
// * Differences from LVGL: lv_translation_add_dynamic() and friends are not provided (no heap
//   per string); a tag that is not in any pack must outlive the label (it is not copied).
#if defined(OE_LVGL_EXT_TRANSLATION) && OE_LVGL_EXT_TRANSLATION

#if defined(CONFIG_OE_LVGL_TRANSLATION_MAX_PACKS)
#define OE_LVGL_TRANSLATION_MAX_PACKS CONFIG_OE_LVGL_TRANSLATION_MAX_PACKS
#elif !defined(OE_LVGL_TRANSLATION_MAX_PACKS)
#define OE_LVGL_TRANSLATION_MAX_PACKS 4
#endif
#if defined(CONFIG_OE_LVGL_TRANSLATION_MAX_TAGS)
#define OE_LVGL_TRANSLATION_MAX_TAGS CONFIG_OE_LVGL_TRANSLATION_MAX_TAGS
#elif !defined(OE_LVGL_TRANSLATION_MAX_TAGS)
#define OE_LVGL_TRANSLATION_MAX_TAGS 256
#endif

typedef struct lv_translation_pack_t {
    const char *const *languages;
    const char *const *tags;
    const char *const *translations;
    uint16_t           lang_count;
    uint16_t           tag_count;
    uint16_t           index_base;   // First slot in the shared sorted-tag index
    uint16_t           indexed;      // Tags covered by the index (== tag_count unless the pool ran out)
    int16_t            cur_lang;     // Index of the active language in this pack, -1 if absent
} lv_translation_pack_t;

void                   lv_translation_init(void);   // No-op: the module is ready after lv_init()
void                   lv_translation_deinit(void); // Forget every pack and tag; language -> none
lv_translation_pack_t *lv_translation_add_static(const char *languages[], const char *tags[],
                                                 const char *translations[]);
void                   lv_translation_set_language(const char *lang);
const char            *lv_translation_get_language(void); // "" before the first set_language
const char            *lv_translation_get(const char *tag);
static inline const char *lv_tr(const char *tag) { return lv_translation_get(tag); }
int32_t                lv_translation_get_language_index(lv_translation_pack_t *pack, const char *lang_name);

// Label shim: show lv_tr(tag) now and on every language change. NULL clears the tag.
void lv_label_set_translation_tag(lv_obj_t *label, const char *tag);

// oe extensions
bool        oe_lvgl_translation_is_rtl(void);                  // Active language is he/ar/fa/ur
const char *oe_lvgl_label_get_translation_tag(const lv_obj_t *label); // NULL if untagged
uint32_t    oe_lvgl_translation_tagged_count(void);

// Internal: fan-out from oe_lvgl_compat.cpp
void oe_lvgl_translation_reset(void);
void oe_lvgl_translation_on_delete(const lv_obj_t *obj);

#endif // OE_LVGL_EXT_TRANSLATION

#ifdef __cplusplus
}
#endif
