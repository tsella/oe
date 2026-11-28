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
    int   ts_mv;     // Battery NTC thermistor pin ADC (0.5 mV/LSB)
    int   vbus_mv;
    int   vsys_mv;
    float die_temp_c;
    int   batt_percent;
    bool  usb_plugged;
    bool  charging;
    bool  valid;     // False only if no real AXP2101 telemetry sample has ever succeeded
} oe_pmic_telemetry_t;

typedef struct {
    uint8_t  dcdc_en_mask;  // Reg 0x80
    uint8_t  ldo_en0_mask;  // Reg 0x90 (ALDO1..4, BLDO1..2, CPUSLDO, DLDO1)
    uint8_t  ldo_en1_mask;  // Reg 0x91 (DLDO2)
    uint16_t aldo_mv[4];    // Decoded ALDO1..4 voltages in mV
} oe_pmic_rails_t;

// Initialize AXP2101 PMIC on shared I2C_NUM_0 (enables ALDO1/ALDO2 3.3V rails, ADCs, fuel gauge).
// Call after oe_i2c_bus_open() and before probing downstream I2C/display/touch/codec ICs (INV-B1).
esp_err_t oe_axp2101_init(uint8_t i2c_addr);
bool      oe_axp2101_is_present(void);

// PMIC telemetry & control (internally acquire oe_i2c_lock).
void      oe_pmic_read_status(oe_pmic_status_t *out);
void      oe_pmic_read_telemetry(oe_pmic_telemetry_t *out);
esp_err_t oe_pmic_read_rails(oe_pmic_rails_t *out);
esp_err_t oe_pmic_set_charge_current_ma(uint16_t ma);
esp_err_t oe_pmic_set_charge_voltage_mv(uint16_t mv);
esp_err_t oe_pmic_set_vbus_current_limit_ma(uint16_t ma);
esp_err_t oe_pmic_set_low_batt_thresholds(uint8_t level1_pct, uint8_t level2_pct);
esp_err_t oe_pmic_set_chgled(oe_pmic_led_mode_t mode);
esp_err_t oe_pmic_set_pwr_key_timing(uint8_t irq_long_ds, uint8_t off_hold_s);
esp_err_t oe_pmic_wdt_enable(uint16_t timeout_sec, oe_pmic_wdt_action_t action);
esp_err_t oe_pmic_wdt_feed(void);
esp_err_t oe_pmic_wdt_disable(void);
esp_err_t oe_pmic_poll_irq(oe_pmic_irq_events_t *out);
esp_err_t oe_pmic_power_off(void);

#ifdef __cplusplus
}
#endif
