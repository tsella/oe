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
} oe_board_info_t;

typedef struct {
    int  batt_percent;
    int  batt_mv;
    bool usb_plugged;
    bool charging;
    bool valid;      // False only if no real AXP2101 sample has ever succeeded
} oe_pmic_status_t;

// Idempotent initialization of I2C_NUM_0 (SDA=15, SCL=14 @ 400kHz), AXP2101 rails,
// board variant auto-detection, PCF85063 RTC restore, and BOOT/PWR buttons.
esp_err_t oe_i2c_bus_init(oe_board_info_t *out_info);

const oe_board_info_t *oe_board_get_info(void);
i2c_master_bus_handle_t oe_i2c_get_bus(void);

// Mandatory mutex around all shared I2C_NUM_0 bus transactions (INV-B3).
bool oe_i2c_lock(uint32_t timeout_ms);
void oe_i2c_unlock(void);

// PMIC & RTC helpers (internally acquire oe_i2c_lock).
void oe_pmic_read_status(oe_pmic_status_t *out);
void oe_rtc_save_utc(time_t now_utc);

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
