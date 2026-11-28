// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

// Board-latched pin/variant info (populated by oe_board_init() via oe_board_set_info()).
typedef struct {
    bool       has_tca9554;
    bool       has_pcf85063;
    gpio_num_t lcd_rst_gpio;
    gpio_num_t tp_rst_gpio;
    gpio_num_t i2s_mclk_gpio;
    bool       latched;
} oe_board_info_t;

// Open shared I2C_NUM_0 master bus + create mutex (idempotent).
esp_err_t               oe_i2c_bus_open(gpio_num_t sda, gpio_num_t scl);
i2c_master_bus_handle_t oe_i2c_get_bus(void);

// Mandatory mutex around all shared I2C_NUM_0 bus transactions (INV-B3).
bool      oe_i2c_lock(uint32_t timeout_ms);
void      oe_i2c_unlock(void);
esp_err_t oe_i2c_bus_recover(void);

// Shared 8-bit register helpers (caller holds oe_i2c_lock()).
esp_err_t oe_i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val);
esp_err_t oe_i2c_read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len);

// Board-latched info accessors (set by boards/<id>/board.cpp).
void                   oe_board_set_info(const oe_board_info_t *info);
const oe_board_info_t *oe_board_get_info(void);

#ifdef __cplusplus
}
#endif
