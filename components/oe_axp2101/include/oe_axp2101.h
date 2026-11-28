// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "oe_pmic_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int  batt_percent;
    int  batt_mv;
    bool usb_plugged;
    bool charging;
    bool valid;      // False only if no real AXP2101 sample has ever succeeded
} oe_pmic_status_t;

typedef struct {
    int   batt_mv;
    int   vbus_mv;
    int   vsys_mv;
    float die_temp_c;
    int   batt_percent;
    bool  usb_plugged;
    bool  charging;
    bool  valid;     // False only if no real AXP2101 telemetry sample has ever succeeded
} oe_pmic_telemetry_t;

// Initialize AXP2101 PMIC on shared I2C_NUM_0 (enables ALDO1/ALDO2 3.3V rails, ADCs, fuel gauge).
// Call after oe_i2c_bus_open() and before probing downstream I2C/display/touch/codec ICs (INV-B1).
esp_err_t oe_axp2101_init(uint8_t i2c_addr);
bool      oe_axp2101_is_present(void);

// PMIC telemetry & control (internally acquire oe_i2c_lock).
void      oe_pmic_read_status(oe_pmic_status_t *out);
void      oe_pmic_read_telemetry(oe_pmic_telemetry_t *out);
esp_err_t oe_pmic_set_charge_current_ma(uint16_t ma);
esp_err_t oe_pmic_set_charge_voltage_mv(uint16_t mv);
esp_err_t oe_pmic_poll_irq(oe_pmic_irq_events_t *out);
esp_err_t oe_pmic_power_off(void);

#ifdef __cplusplus
}
#endif
