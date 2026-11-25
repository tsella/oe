#pragma once

// ============================================================================
// oe_lvgl_ext.h — Opt-In Extensions for oe_lvgl_compat (Pay Only For What You Enable!)
//   1. OE_LVGL_EXT_STYLES   : lv_style_t shared CSS-like cascading style sheets
//   2. OE_LVGL_EXT_GRID     : LV_LAYOUT_GRID 2D track & span layout solver
//   3. OE_LVGL_EXT_MULTI_CB : Multiple simultaneous event callbacks per widget
//   4. OE_LVGL_EXT_MEDIA    : lv_canvas, lv_img, BMP decoder & SVG path rasterizer
//   5. OE_LVGL_EXT_SUBJECTS : lv_subject_t observers & widget data binding (LVGL 9 API)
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
};

typedef struct {
    uint16_t            mask;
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

void lv_obj_add_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel);
void lv_obj_remove_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t sel);
void lv_obj_refresh_style(lv_obj_t *obj);
void oe_lvgl_ext_styles_reset(void);
void oe_lvgl_ext_styles_clear_idx(uint16_t pool_idx);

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

#endif // OE_LVGL_EXT_MULTI_CB

// ============================================================================
// Extension 4: Canvas, Image Descriptor, Built-In BMP Decoder & Compact SVG Paths
// ============================================================================
#if defined(OE_LVGL_EXT_MEDIA) && OE_LVGL_EXT_MEDIA

// Compact RGB565-BE image descriptor (compatible with LVGL static image tables)
typedef struct {
    uint16_t        w;
    uint16_t        h;
    const uint16_t *data_rgb565_be; // Big-endian RGB565 pixels (0x0000 optionally keyed)
    bool            color_key_black;
} lv_img_dsc_t;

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

// Blit an RGB565-BE image descriptor onto a destination RGB565-BE buffer (stride = dst_w)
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

#ifdef __cplusplus
}
#endif
