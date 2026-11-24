#pragma once

// ============================================================================
// oe_lvgl_ext.h — Opt-In Extensions for oe_lvgl_compat (Pay Only For What You Enable!)
//   1. OE_LVGL_EXT_STYLES   : lv_style_t shared CSS-like cascading style sheets
//   2. OE_LVGL_EXT_GRID     : LV_LAYOUT_GRID 2D track & span layout solver
//   3. OE_LVGL_EXT_MULTI_CB : Multiple simultaneous event callbacks per widget
//   4. OE_LVGL_EXT_MEDIA    : lv_canvas, lv_img, BMP decoder & SVG path rasterizer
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

#ifdef __cplusplus
}
#endif
