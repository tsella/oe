// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "oe_pmic_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// TCA9554 I/O Expander pin indices (bare -1.75 board only; absent on -1.75C)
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

typedef struct {
    bool       has_tca9554;    // false = Waveshare -1.75C (cased), true = bare -1.75
    bool       has_pcf85063;
    gpio_num_t lcd_rst_gpio;   // GPIO 1 (-1.75C) or GPIO 39 (-1.75)
    gpio_num_t tp_rst_gpio;    // GPIO 2 (-1.75C) or GPIO 40 (-1.75)
    gpio_num_t i2s_mclk_gpio;  // GPIO 16 (-1.75C) or GPIO 42 (-1.75)
} oe_board_info_t;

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

// Idempotent initialization of I2C_NUM_0 (SDA=15, SCL=14 @ 400kHz), AXP2101 rails,
// board variant auto-detection, PCF85063 RTC restore, and BOOT/PWR buttons.
esp_err_t oe_i2c_bus_init(oe_board_info_t *out_info);

const oe_board_info_t *oe_board_get_info(void);
i2c_master_bus_handle_t oe_i2c_get_bus(void);

// Mandatory mutex around all shared I2C_NUM_0 bus transactions (INV-B3).
bool oe_i2c_lock(uint32_t timeout_ms);
void oe_i2c_unlock(void);
esp_err_t oe_i2c_bus_recover(void);

// PMIC & RTC helpers (internally acquire oe_i2c_lock).
void      oe_pmic_read_status(oe_pmic_status_t *out);
void      oe_pmic_read_telemetry(oe_pmic_telemetry_t *out);
esp_err_t oe_pmic_set_charge_current_ma(uint16_t ma);
esp_err_t oe_pmic_set_charge_voltage_mv(uint16_t mv);
esp_err_t oe_pmic_poll_irq(oe_pmic_irq_events_t *out);
esp_err_t oe_pmic_power_off(void);

void      oe_rtc_save_utc(time_t now_utc);
esp_err_t oe_rtc_set_alarm(int hour, int min, int sec);
esp_err_t oe_rtc_clear_alarm(void);
esp_err_t oe_rtc_set_timer(uint8_t seconds);
esp_err_t oe_rtc_poll_irq(bool *alarm_fired, bool *timer_fired);

// TCA9554 8-bit I/O Expander (0x20, bare -1.75 only; returns ESP_ERR_NOT_SUPPORTED on -1.75C).
esp_err_t oe_tca9554_set_dir(uint8_t pin, bool is_input);
esp_err_t oe_tca9554_write_pin(uint8_t pin, bool high);
esp_err_t oe_tca9554_read_pin(uint8_t pin, bool *out_high);
esp_err_t oe_tca9554_read_all(uint8_t *out_mask);

// Physical button edge detectors. Each press is reported exactly once (never on release). With
// the wake ISR enabled, presses come from the debounce FSM SM-15 (oe_btn_fsm.h): the press edge
// latches at once, the release is confirmed after 30 ms without edges. Call these every loop
// iteration (they also run the release half of the FSM); otherwise the pin level is polled.
bool oe_btn_boot_edge(void);
bool oe_btn_pwr_edge(void);
// True while a button is held or its release is still being confirmed: poll at least every
// ~10 ms then (the idle loop's 100 ms sleep would delay a quick second press).
bool oe_btn_settling(void);

// Attach the button edge ISRs to BOOT (GPIO 0) and, on -1.75C, PWR (GPIO 3). `on_press(ctx)` runs
// FROM ISR CONTEXT on each press and on each release-direction edge (place it in IRAM; e.g.
// vTaskNotifyGiveFromISR to wake an idle render loop at once). `on_press` may be NULL.
// (-1.75 bare board: PWR sits behind TCA9554 EXIO4 and is still polled.)
typedef void (*oe_btn_isr_cb_t)(void *ctx);
esp_err_t oe_btn_enable_wake_isr(oe_btn_isr_cb_t on_press, void *ctx);
// Re-arm the button edge interrupts (call after light sleep reconfigured GPIO wake levels).
void oe_btn_rearm_isr(void);

#ifdef __cplusplus
}
#endif
