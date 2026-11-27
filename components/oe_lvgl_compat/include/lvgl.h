#pragma once
// Drop-in forwarding header so existing LVGL projects can keep `#include "lvgl.h"`
// with zero source edits when linking against `oe_lvgl_compat` + `oe_ui`.
#include "oe_lvgl_compat.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// LVGL 9 Pro Phase 2b: Multi-Series Chart + Priority-3 Widgets
// (Calendar, QR Code, Spangroup, Animated GIF — implemented in oe_lvgl_p3.cpp)
// ============================================================================

#ifndef LV_RESULT_OK
typedef enum {
    LV_RESULT_INVALID = 0,
    LV_RESULT_OK      = 1,
} lv_result_t;
#endif

// Multi-series chart (up to OE_UI_CHART_MAX_SERIES = 4 series, BAR / LINE)
typedef enum {
    LV_CHART_TYPE_NONE    = 0,
    LV_CHART_TYPE_LINE    = 1,
    LV_CHART_TYPE_BAR     = 2,
    LV_CHART_TYPE_SCATTER = 3,
} lv_chart_type_t;

lv_chart_series_t *oe_lv_chart_add_series(lv_obj_t *o, lv_color_t color, lv_chart_axis_t axis);
void               oe_lv_chart_set_next_value(lv_obj_t *o, lv_chart_series_t *ser, int32_t v);
void               lv_chart_set_type(lv_obj_t *o, lv_chart_type_t type);

#define lv_chart_add_series     oe_lv_chart_add_series
#define lv_chart_set_next_value oe_lv_chart_set_next_value

// Calendar (lv_calendar)
typedef oe_ui_cal_date_t lv_calendar_date_t;

lv_obj_t   *lv_calendar_create(lv_obj_t *parent);
void        lv_calendar_set_today_date(lv_obj_t *obj, uint32_t year, uint32_t month, uint32_t day);
void        lv_calendar_set_month_shown(lv_obj_t *obj, uint32_t year, uint32_t month);
void        lv_calendar_set_highlighted_dates(lv_obj_t *obj, lv_calendar_date_t highlighted[], size_t date_num);
lv_result_t lv_calendar_get_pressed_date(const lv_obj_t *calendar, lv_calendar_date_t *date);
lv_obj_t   *lv_calendar_header_arrow_create(lv_obj_t *parent);

// QR Code (lv_qrcode)
lv_obj_t   *lv_qrcode_create(lv_obj_t *parent);
void        lv_qrcode_set_size(lv_obj_t *obj, int32_t size);
void        lv_qrcode_set_dark_color(lv_obj_t *obj, lv_color_t color);
void        lv_qrcode_set_light_color(lv_obj_t *obj, lv_color_t color);
lv_result_t lv_qrcode_update(lv_obj_t *obj, const void *data, uint32_t data_len);

// Spangroup (lv_spangroup)
typedef oe_ui_span_t lv_span_t;

lv_obj_t  *lv_spangroup_create(lv_obj_t *parent);
lv_span_t *lv_spangroup_new_span(lv_obj_t *obj);
void       lv_span_set_text(lv_span_t *span, const char *text);
void       lv_span_set_text_color(lv_span_t *span, lv_color_t color);
void       lv_span_set_font(lv_span_t *span, const lv_font_t *font);
void       lv_spangroup_refr_mode(lv_obj_t *obj);

// Animated GIF (lv_gif)
lv_obj_t *lv_gif_create(lv_obj_t *parent);
void      lv_gif_set_src(lv_obj_t *obj, const void *src);
void      lv_gif_restart(lv_obj_t *obj);
void      lv_gif_pause(lv_obj_t *obj);
void      lv_gif_resume(lv_obj_t *obj);

#ifdef __cplusplus
}
#endif
