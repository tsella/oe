// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "oe_board_config.h"
#include "oe_board_fsm.h"
#include "oe_disp.h"
#include "oe_hal.h"
#include "oe_i2c_bus.h"

#ifdef __cplusplus
extern "C" {
#endif

// Selective bring-up mask for oe_board_init()
enum {
    OE_BOARD_INIT_DISPLAY = 1u << 0,
    OE_BOARD_INIT_TOUCH   = 1u << 1,
    OE_BOARD_INIT_IMU     = 1u << 2,
    OE_BOARD_INIT_AUDIO   = 1u << 3,
    OE_BOARD_INIT_POWER   = 1u << 4,
    OE_BOARD_INIT_ALL     = 0xFFFFFFFFu,
};

typedef struct {
    const char           *board_id;
    const char           *variant_id;
    const char           *variant_name;
    const oe_disp_info_t *disp;
    oe_board_info_t       bus_info;   // latched bus/variant pin info
    oe_radio_rf_cfg_t     rf;
    oe_imu_mount_t        imu_mount;
    uint32_t              caps;       // runtime capabilities (INV-BD4)
    oe_board_state_t      state;
} oe_board_t;

// Idempotent board bring-up following SM-17 (INV-BD1..INV-BD5).
esp_err_t oe_board_init(oe_board_t *out, uint32_t init_mask);

// Returns the latched board descriptor after oe_board_init().
const oe_board_t *oe_board_get(void);

// Returns the latched variant identifier (e.g. "1.75C" or "1.75").
const char *oe_board_variant(void);

#ifdef __cplusplus
}
#endif
