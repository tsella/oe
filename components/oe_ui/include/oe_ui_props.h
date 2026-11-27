// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// oe_ui property API: LVGL-style properties by part, with an explicit context.
//
// These are the rules that map an LVGL style property and part onto oe_ui's style and widget
// fields (a slider's background is its track, a roller's SELECTED part is its accent, ...).
// oe_lvgl_compat's lv_obj_set_style_* / lv_obj_align / flags / states call these, and code that
// oe-studio generates for the native target calls them directly, so both render the same pixels.
//
// Every function is safe with NULL ctx / obj, runs on the UI task, and invalidates what it changes.
#pragma once

#include "oe_ui_core.h"

#ifdef __cplusplus
extern "C" {
#endif

// Parts (values match LVGL's LV_PART_* so a selector's part bits can be passed through)
#define OE_UI_PART_MAIN      0x000000u
#define OE_UI_PART_INDICATOR 0x020000u
#define OE_UI_PART_KNOB      0x030000u
#define OE_UI_PART_SELECTED  0x040000u
#define OE_UI_PART_ITEMS     0x050000u
#define OE_UI_PART_MASK      0xFF0000u

// Alignment anchors (values match LVGL's LV_ALIGN_*)
typedef enum {
    OE_UI_ANCHOR_DEFAULT = 0, OE_UI_ANCHOR_TOP_LEFT, OE_UI_ANCHOR_TOP_MID, OE_UI_ANCHOR_TOP_RIGHT,
    OE_UI_ANCHOR_BOTTOM_LEFT, OE_UI_ANCHOR_BOTTOM_MID, OE_UI_ANCHOR_BOTTOM_RIGHT,
    OE_UI_ANCHOR_LEFT_MID, OE_UI_ANCHOR_RIGHT_MID, OE_UI_ANCHOR_CENTER,
} oe_ui_anchor_t;

// ---- Geometry --------------------------------------------------------------------------------
// Size with OE_UI_COORD_PCT() values resolved against the parent (the screen for a root object).
void oe_ui_prop_size(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w, int32_t h);
void oe_ui_prop_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w);
void oe_ui_prop_height(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t h);
// Position from an anchor in the parent plus an offset, computed now from the current sizes.
void oe_ui_prop_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_anchor_t align, int32_t x_ofs, int32_t y_ofs);
void oe_ui_prop_x(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t x);
void oe_ui_prop_y(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t y);
// Flex flow (OE_UI_LAYOUT_*) and alignment, keeping the other settings.
void oe_ui_prop_flex_flow(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_layout_t flow);
void oe_ui_prop_flex_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_align_t main_a, oe_ui_align_t cross_a);

// ---- Flags and states ------------------------------------------------------------------------
// OE_UI_FLAG_HIDDEN goes through oe_ui_set_visible; other flags are set as is.
void oe_ui_prop_add_flags(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t flags);
void oe_ui_prop_remove_flags(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t flags);
// CHECKED on a switch / checkbox moves its thumb; DISABLED disables input; state hooks run.
void oe_ui_prop_add_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t state);
void oe_ui_prop_remove_state(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint16_t state);

// ---- Labels ----------------------------------------------------------------------------------
// A label made the LVGL way: inside a button it fills the button, centred, in its text colour;
// inside a flex row it sizes to its text.
oe_ui_obj_t *oe_ui_prop_label_create(oe_ui_ctx_t *ctx, oe_ui_obj_t *parent);

// ---- Style properties (part = OE_UI_PART_*) ------------------------------------------------
void oe_ui_prop_bg_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, uint32_t state, oe_ui_color_t c);
void oe_ui_prop_bg_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t opa);
void oe_ui_prop_border_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_color_t c);
void oe_ui_prop_border_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w);
void oe_ui_prop_radius(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t r);
void oe_ui_prop_text_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, oe_ui_color_t c);
void oe_ui_prop_text_font(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const oe_bm_font_t *f);
void oe_ui_prop_text_align(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_text_align_t a);
void oe_ui_prop_pad_all(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t p);
void oe_ui_prop_pad_gap(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t g);
void oe_ui_prop_line_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, int32_t w);
void oe_ui_prop_line_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, oe_ui_color_t c);
void oe_ui_prop_line_rounded(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, bool en);
void oe_ui_prop_length(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, int32_t len);
void oe_ui_prop_arc_width(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t w);
void oe_ui_prop_arc_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, oe_ui_color_t c);
void oe_ui_prop_arc_rounded(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint32_t part, bool en);
void oe_ui_prop_image_recolor(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_color_t c);
void oe_ui_prop_image_recolor_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t opa);
void oe_ui_prop_image_opa(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, uint8_t opa);
void oe_ui_prop_text_line_space(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t space);

// ---- Widget settings the LVGL API sets as plain properties -------------------------------------
// Value range of a slider / arc / bar (the value is re-applied, so it clamps) or chart (y axis).
void oe_ui_prop_range(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, int32_t min_v, int32_t max_v);
// Dropdown options, '\n'-separated (selection resets to 0).
void oe_ui_prop_dropdown_options(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const char *opts);
// Text input placeholder.
void oe_ui_prop_placeholder(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, const char *txt);
// Accent colour of a widget that has one main colour: an LED's light, a chart's series.
void oe_ui_prop_accent_color(oe_ui_ctx_t *ctx, oe_ui_obj_t *o, oe_ui_color_t c);
// Point `line` (a child of the scale) at `value`: from the centre of a round scale (`len` 0 = to
// the ticks), or `len` px across a linear one.
void oe_ui_prop_scale_needle(oe_ui_ctx_t *ctx, oe_ui_obj_t *scale, oe_ui_obj_t *line, int32_t len, int32_t value);
static inline void oe_ui_prop_spinbox_rollover(oe_ui_obj_t *o, bool en) {
    if (o && o->type == OE_UI_TYPE_SPINBOX) o->data.sb_rollover = en;
}
static inline void oe_ui_prop_btnmatrix_one_checked(oe_ui_obj_t *o, bool en) {
    if (o && o->type == OE_UI_TYPE_BTNMATRIX) o->data.bm_one_check = en;
}

#ifdef __cplusplus
}
#endif
