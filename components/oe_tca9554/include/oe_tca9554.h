// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// TCA9554 8-bit I/O Expander pin indices
#define OE_TCA_EXIO0     0u
#define OE_TCA_EXIO1     1u
#define OE_TCA_EXIO2     2u
#define OE_TCA_EXIO3     3u
#define OE_TCA_EXIO4     4u
#define OE_TCA_EXIO5     5u
#define OE_TCA_EXIO6     6u
#define OE_TCA_EXIO7     7u

#define OE_TCA_RTC_INT   OE_TCA_EXIO3
#define OE_TCA_PWR_BTN   OE_TCA_EXIO4
#define OE_TCA_AXP_IRQ   OE_TCA_EXIO5
#define OE_TCA_QMI_INT1  OE_TCA_EXIO6
#define OE_TCA_GPS_RST   OE_TCA_EXIO7

// Probe and attach TCA9554 on shared I2C_NUM_0; preserves `inputs_mask` bits as inputs.
esp_err_t oe_tca9554_init(uint8_t i2c_addr, uint8_t inputs_mask);
bool      oe_tca9554_is_present(void);

esp_err_t oe_tca9554_set_dir(uint8_t pin, bool is_input);
esp_err_t oe_tca9554_write_pin(uint8_t pin, bool high);
esp_err_t oe_tca9554_read_pin(uint8_t pin, bool *out_high);
esp_err_t oe_tca9554_read_all(uint8_t *out_mask);

#ifdef __cplusplus
}
#endif
