// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL 9 Pro Phase 2b shims: multi-series chart + Calendar, QR Code, Spangroup, Animated GIF.
#include "lvgl.h"

// ---- Multi-series Chart ----

static const lv_chart_series_t s_chart_series_handles[OE_UI_CHART_MAX_SERIES] = { 0, 1, 2, 3 };

lv_chart_series_t *oe_lv_chart_add_series(lv_obj_t *o, lv_color_t color, lv_chart_axis_t axis) {
    (void)axis;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_CHART) return NULL;
    int idx = oe_ui_chart_add_series(ctx, o, color);
    if (idx < 0 || idx >= OE_UI_CHART_MAX_SERIES) return NULL;
    return const_cast<lv_chart_series_t *>(&s_chart_series_handles[idx]);
}

void oe_lv_chart_set_next_value(lv_obj_t *o, lv_chart_series_t *ser, int32_t v) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_CHART) return;
    int idx = ser ? *ser : 0;
    oe_ui_chart_push_series(ctx, o, idx, (float)v);
}

void lv_chart_set_type(lv_obj_t *o, lv_chart_type_t type) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !o || o->type != OE_UI_TYPE_CHART) return;
    oe_ui_chart_type_t t = (type == LV_CHART_TYPE_LINE) ? OE_UI_CHART_LINE : OE_UI_CHART_BAR;
    oe_ui_chart_set_type(ctx, o, t);
}

// ---- Calendar ----

lv_obj_t *lv_calendar_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_calendar_create(ctx, parent, 240, 220) : NULL;
}

void lv_calendar_set_today_date(lv_obj_t *obj, uint32_t year, uint32_t month, uint32_t day) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj) oe_ui_calendar_set_today(ctx, obj, (uint16_t)year, (uint8_t)month, (uint8_t)day);
}

void lv_calendar_set_month_shown(lv_obj_t *obj, uint32_t year, uint32_t month) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj) oe_ui_calendar_set_shown(ctx, obj, (uint16_t)year, (uint8_t)month);
}

void lv_calendar_set_highlighted_dates(lv_obj_t *obj, lv_calendar_date_t highlighted[], size_t date_num) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj) oe_ui_calendar_set_highlighted(ctx, obj, highlighted, (uint16_t)date_num);
}

lv_result_t lv_calendar_get_pressed_date(const lv_obj_t *calendar, lv_calendar_date_t *date) {
    return oe_ui_calendar_get_selected(calendar, date) ? LV_RESULT_OK : LV_RESULT_INVALID;
}

lv_obj_t *lv_calendar_header_arrow_create(lv_obj_t *parent) {
    // Header navigation arrows (< YYYY-MM >) are built directly into OE_UI_TYPE_CALENDAR
    return parent;
}

// ---- QR Code ----

lv_obj_t *lv_qrcode_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_qrcode_create(ctx, parent, 120, oe_ui_rgb(0, 0, 0), oe_ui_rgb(255, 255, 255)) : NULL;
}

void lv_qrcode_set_size(lv_obj_t *obj, int32_t size) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj && size > 0) oe_ui_qrcode_set_size(ctx, obj, (int16_t)size);
}

void lv_qrcode_set_dark_color(lv_obj_t *obj, lv_color_t color) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj) oe_ui_qrcode_set_dark_color(ctx, obj, color);
}

void lv_qrcode_set_light_color(lv_obj_t *obj, lv_color_t color) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx && obj) oe_ui_qrcode_set_light_color(ctx, obj, color);
}

lv_result_t lv_qrcode_update(lv_obj_t *obj, const void *data, uint32_t data_len) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj) return LV_RESULT_INVALID;
    return oe_ui_qrcode_update(ctx, obj, data, data_len) ? LV_RESULT_OK : LV_RESULT_INVALID;
}

// ---- Spangroup ----

lv_obj_t *lv_spangroup_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_spangroup_create(ctx, parent, 200, 80) : NULL;
}

lv_span_t *lv_spangroup_new_span(lv_obj_t *obj) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return (ctx && obj) ? oe_ui_spangroup_new_span(ctx, obj) : NULL;
}

void lv_span_set_text(lv_span_t *span, const char *text) {
    oe_ui_span_set_text(oe_lvgl_get_ctx(), span, text);
}

void lv_span_set_text_color(lv_span_t *span, lv_color_t color) {
    oe_ui_span_set_color(oe_lvgl_get_ctx(), span, color);
}

void lv_span_set_font(lv_span_t *span, const lv_font_t *font) {
    oe_ui_span_set_font(oe_lvgl_get_ctx(), span, font);
}

void lv_spangroup_refr_mode(lv_obj_t *obj) {
    oe_ui_spangroup_refr_mode(oe_lvgl_get_ctx(), obj);
}

// ---- Animated GIF ----

lv_obj_t *lv_gif_create(lv_obj_t *parent) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    return ctx ? oe_ui_gif_create(ctx, parent) : NULL;
}

void lv_gif_set_src(lv_obj_t *obj, const void *src) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !obj || !src) return;
    // LVGL passes a const lv_image_dsc_t * (oe_ui_img_dsc_t *) whose data/data_size hold raw GIF bytes
    const oe_ui_img_dsc_t *dsc = (const oe_ui_img_dsc_t *)src;
    if (dsc->data && dsc->data_size > 0) {
        oe_ui_gif_set_src(ctx, obj, dsc->data, dsc->data_size);
    }
}

void lv_gif_restart(lv_obj_t *obj) {
    oe_ui_gif_restart(oe_lvgl_get_ctx(), obj);
}

void lv_gif_pause(lv_obj_t *obj) {
    oe_ui_gif_pause(oe_lvgl_get_ctx(), obj);
}

void lv_gif_resume(lv_obj_t *obj) {
    oe_ui_gif_resume(oe_lvgl_get_ctx(), obj);
}
