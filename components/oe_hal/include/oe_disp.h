// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef OE_DISP_W
#define OE_DISP_W 466
#endif
#ifndef OE_DISP_H
#define OE_DISP_H 466
#endif
#ifndef OE_DISP_X_GAP
#define OE_DISP_X_GAP 6
#endif
#ifndef OE_DISP_COL_OFFSET
#define OE_DISP_COL_OFFSET OE_DISP_X_GAP
#endif
#ifndef OE_DISP_ROW_OFFSET
#define OE_DISP_ROW_OFFSET 0
#endif

typedef enum {
    OE_SHAPE_RECT  = 0,
    OE_SHAPE_ROUND = 1,
} oe_disp_shape_t;

#define OE_PIXFMT_RGB565_BE_ID 0
#define OE_PIXFMT_RGB565_LE_ID 1
#define OE_PIXFMT_RGB666_ID    2
#define OE_PIXFMT_RGB888_ID    3

typedef enum {
    OE_PIXFMT_RGB565_BE = OE_PIXFMT_RGB565_BE_ID,
    OE_PIXFMT_RGB565_LE = OE_PIXFMT_RGB565_LE_ID,
    OE_PIXFMT_RGB666    = OE_PIXFMT_RGB666_ID,
    OE_PIXFMT_RGB888    = OE_PIXFMT_RGB888_ID,
} oe_pixfmt_t;

#ifndef OE_DISP_PIXFMT
#define OE_DISP_PIXFMT OE_PIXFMT_RGB565_BE_ID
#endif

#if (OE_DISP_PIXFMT == OE_PIXFMT_RGB565_BE_ID) || (OE_DISP_PIXFMT == OE_PIXFMT_RGB565_LE_ID)
typedef uint16_t oe_px_t;
#else
typedef uint32_t oe_px_t;
#endif

typedef struct {
    const char     *board_id;
    uint16_t        width;
    uint16_t        height;
    oe_disp_shape_t shape;
    oe_pixfmt_t     pixfmt;
    uint8_t         align_px;
    int16_t         col_offset;
    int16_t         row_offset;
    uint16_t        rotation;
    uint32_t        frame_budget_us;
    uint8_t         default_brightness;
    bool            has_hw_brightness;
    bool            has_aod_idle;
} oe_disp_info_t;

// Board-provided .rodata display descriptor (0 B internal DRAM)
const oe_disp_info_t *oe_disp_get_info(void);

// ============================================================================
// Link-Time Display HAL Dispatch (0 B DRAM, 0 runtime vtable overhead)
// Implemented by the active board's display driver (e.g. oe_co5300).
// ============================================================================
typedef struct {
    const uint16_t *bot; // NULL = black
    int16_t         bdx, bdy;
    const uint16_t *top; // NULL = nothing on top
    int16_t         tdx, tdy;
} oe_disp_layers_t;
typedef oe_disp_layers_t oe_co5300_layers_t; // Backwards-compatible alias

typedef void (*oe_disp_stream_cb_t)(uint16_t *dst_be, int x0, int y0, int w, int h, void *user_ctx);

#define OE_DISP_BANDS_ALL  0xFFFFu
#define OE_DISP_BANDS_EVEN 0x5555u
#define OE_DISP_BANDS_ODD  0xAAAAu

void     oe_disp_set_brightness(uint8_t level);
void     oe_disp_set_sleep(bool sleep);
void     oe_disp_set_idle_mode(bool enabled);
void     oe_disp_set_partial_rows(int y0, int y1);
void     oe_disp_set_normal_mode(void);

uint32_t oe_disp_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1);
uint32_t oe_disp_push_frame_full(const uint16_t *fb_be);
uint32_t oe_disp_push_frame_stream(oe_disp_stream_cb_t cb, void *user_ctx);
uint32_t oe_disp_push_rect_stream(int x0, int y0, int x1, int y1, oe_disp_stream_cb_t cb, void *user_ctx);
uint32_t oe_disp_push_frame_swipe(const uint16_t *screen_l_be, const uint16_t *screen_r_be,
                                  int scroll_px, int bottom_bar_y, const uint16_t *overlay_bar_be);
uint32_t oe_disp_push_frame_vslide(const uint16_t *top_be, const uint16_t *bot_be, int slide_y);
uint32_t oe_disp_push_frame_compose(const oe_disp_layers_t *layers);
uint32_t oe_disp_push_frame_crossfade(const uint16_t *a_be, const uint16_t *b_be,
                                      uint32_t alpha, uint32_t band_mask);

// Composed touch coordinate transform for panel rotation (0/90/180/270) + glass rotate_180
static inline void oe_touch_map_rotation(int raw_x, int raw_y, int panel_w, int panel_h,
                                         uint16_t rotation_deg, bool glass_rot180,
                                         int *out_x, int *out_y) {
    if (panel_w <= 0 || panel_h <= 0) {
        if (out_x) *out_x = 0;
        if (out_y) *out_y = 0;
        return;
    }
    int x = glass_rot180 ? (panel_w - 1 - raw_x) : raw_x;
    int y = glass_rot180 ? (panel_h - 1 - raw_y) : raw_y;
    if (x < 0) {
        x = 0;
    } else if (x >= panel_w) {
        x = panel_w - 1;
    }
    if (y < 0) {
        y = 0;
    } else if (y >= panel_h) {
        y = panel_h - 1;
    }
    uint16_t rot = (rotation_deg < 360u) ? rotation_deg : (uint16_t)(rotation_deg % 360u);
    int rx = x;
    int ry = y;
    switch (rot) {
        case 90:
            rx = panel_h - 1 - y;
            ry = x;
            break;
        case 180:
            rx = panel_w - 1 - x;
            ry = panel_h - 1 - y;
            break;
        case 270:
            rx = y;
            ry = panel_w - 1 - x;
            break;
        default:
            break;
    }
    if (out_x) *out_x = rx;
    if (out_y) *out_y = ry;
}

#ifdef __cplusplus
}
#endif
