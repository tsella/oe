// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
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

// Composed touch coordinate transform for panel rotation (0/90/180/270) + glass rotate_180
static inline void oe_touch_map_rotation(int raw_x, int raw_y, int panel_w, int panel_h,
                                         uint16_t rotation_deg, bool glass_rot180,
                                         int *out_x, int *out_y) {
    int x = glass_rot180 ? (panel_w - 1 - raw_x) : raw_x;
    int y = glass_rot180 ? (panel_h - 1 - raw_y) : raw_y;
    if (x < 0) x = 0; else if (x >= panel_w) x = panel_w - 1;
    if (y < 0) y = 0; else if (y >= panel_h) y = panel_h - 1;
    switch (rotation_deg % 360) {
        case 90:
            *out_x = panel_h - 1 - y;
            *out_y = x;
            break;
        case 180:
            *out_x = panel_w - 1 - x;
            *out_y = panel_h - 1 - y;
            break;
        case 270:
            *out_x = y;
            *out_y = panel_w - 1 - x;
            break;
        default:
            *out_x = x;
            *out_y = y;
            break;
    }
}

#ifdef __cplusplus
}
#endif
