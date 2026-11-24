#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool       has_tca9554;    // false = Waveshare -1.75C (cased), true = bare -1.75
    bool       has_pcf85063;
    gpio_num_t lcd_rst_gpio;   // GPIO 1 (-1.75C) or GPIO 39 (-1.75)
    gpio_num_t tp_rst_gpio;    // GPIO 2 (-1.75C) or GPIO 40 (-1.75)
    gpio_num_t i2s_mclk_gpio;  // GPIO 16 (-1.75C) or GPIO 42 (-1.75)
} ws_board_info_t;

typedef struct {
    int  batt_percent;
    int  batt_mv;
    bool usb_plugged;
    bool charging;
} ws_pmic_status_t;

// Idempotent initialization of I2C_NUM_0 (SDA=15, SCL=14 @ 400kHz), AXP2101 rails,
// board variant auto-detection, PCF85063 RTC restore, and BOOT/PWR buttons.
esp_err_t ws_i2c_bus_init(ws_board_info_t *out_info);

const ws_board_info_t *ws_board_get_info(void);
i2c_master_bus_handle_t ws_i2c_get_bus(void);

// Mandatory mutex around all shared I2C_NUM_0 bus transactions (INV-B3).
bool ws_i2c_lock(uint32_t timeout_ms);
void ws_i2c_unlock(void);

// PMIC & RTC helpers (internally acquire ws_i2c_lock).
void ws_pmic_read_status(ws_pmic_status_t *out);
void ws_rtc_save_utc(time_t now_utc);

// Physical button edge detectors.
bool ws_btn_boot_edge(void);
bool ws_btn_pwr_edge(void);

#ifdef __cplusplus
}
#endif
