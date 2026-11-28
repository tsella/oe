// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Compile-only CI probe board (410x502 rectangular AMOLED, no IMU/audio/PMIC)

#include "oe_board.h"

static const oe_disp_info_t s_disp_info = {
    .board_id           = OE_BOARD_ID_STR,
    .width              = OE_DISP_W,
    .height             = OE_DISP_H,
    .shape              = OE_DISP_SHAPE_ROUND ? OE_SHAPE_ROUND : OE_SHAPE_RECT,
    .pixfmt             = (oe_pixfmt_t)OE_DISP_PIXFMT,
    .align_px           = OE_DISP_ALIGN_PX,
    .col_offset         = OE_DISP_COL_OFFSET,
    .row_offset         = OE_DISP_ROW_OFFSET,
    .rotation           = OE_DISP_ROTATION,
    .frame_budget_us    = OE_BOARD_FRAME_BUDGET_US,
    .default_brightness = 215,
    .has_hw_brightness  = (OE_DISP_HAS_HW_BRIGHTNESS != 0),
    .has_aod_idle       = false,
};

static oe_board_t s_board = {
    .board_id     = OE_BOARD_ID_STR,
    .variant_id   = "default",
    .variant_name = "Default",
    .disp         = &s_disp_info,
    .bus_info     = {
        .has_tca9554   = false,
        .has_pcf85063  = false,
        .lcd_rst_gpio  = GPIO_NUM_NC,
        .tp_rst_gpio   = GPIO_NUM_NC,
        .i2s_mclk_gpio = GPIO_NUM_NC,
        .latched       = true,
    },
    .rf           = { .max_tx_power_qdbm = OE_BOARD_RF_MAX_TX_QDBM, .ht20 = (OE_BOARD_RF_HT20 != 0) },
    .imu_mount    = {},
    .caps         = OE_CAP_TOUCH | OE_CAP_BTN_BOOT,
    .state        = OE_BOARD_ST_READY,
};

const oe_disp_info_t *oe_disp_get_info(void) { return &s_disp_info; }
const oe_board_t *oe_board_get(void)         { return &s_board; }
const char *oe_board_variant(void)           { return s_board.variant_id; }

esp_err_t oe_board_init(oe_board_t *out, uint32_t init_mask) {
    (void)init_mask;
    if (out) *out = s_board;
    return ESP_OK;
}
