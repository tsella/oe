// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Waveshare 8-Pin 2.54mm Expansion Header pinout:
// VBUS, GND, 3V3, UART0_TX (GPIO 43), UART0_RX (GPIO 44), GPIO 16*, GPIO 17, GPIO 18
// *CRITICAL: GPIO 16 is I2S_MCLK on Waveshare -1.75C and is ONLY safe on bare -1.75!
#define OE_EXT_UART_PORT    UART_NUM_0
#define OE_EXT_UART_TX_GPIO GPIO_NUM_43
#define OE_EXT_UART_RX_GPIO GPIO_NUM_44

#define OE_EXT_GPIO_16      GPIO_NUM_16
#define OE_EXT_GPIO_17      GPIO_NUM_17
#define OE_EXT_GPIO_18      GPIO_NUM_18

#define OE_EXT_PWM_MAX_DUTY 1023u

// Variant-aware GPIO safety guard.
// Returns true ONLY for spare header GPIOs safe on the detected board variant:
//   - GPIO 17, GPIO 18 on all variants
//   - GPIO 16 ONLY on bare -1.75 (has_tca9554 == true); strictly FORBIDDEN on -1.75C
// All display, I2C, I2S, USB, flash/PSRAM, SD, and strapping pins return false.
bool oe_ext_gpio_is_safe(int gpio);

// --- 8-Pin Header UART0 (TX=GPIO 43, RX=GPIO 44) ---
esp_err_t oe_ext_uart_init(int baud_rate, int rx_buf_size, int tx_buf_size);
int       oe_ext_uart_write(const void *data, size_t len);
int       oe_ext_uart_read(void *dst, size_t max_len, uint32_t timeout_ms);
esp_err_t oe_ext_uart_deinit(void);
bool      oe_ext_uart_is_initialized(void);

// --- Safe Expansion Header GPIO ---
esp_err_t oe_ext_gpio_config_in(int gpio, bool pull_up, bool pull_down);
esp_err_t oe_ext_gpio_config_out(int gpio, int initial_level);
esp_err_t oe_ext_gpio_write(int gpio, int level);
// Returns 0 or 1, or -1 if gpio fails oe_ext_gpio_is_safe().
int       oe_ext_gpio_read(int gpio);

// --- Safe Expansion Header LEDC PWM (10-bit resolution, 0..1023) ---
esp_err_t oe_ext_pwm_init(int gpio, uint32_t freq_hz);
esp_err_t oe_ext_pwm_set_duty(int gpio, uint32_t duty_0_1023);
esp_err_t oe_ext_pwm_deinit(int gpio);

// --- Safe Expansion Header Analog Read (ESP32-S3 ADC2 on GPIO 16/17/18, 0..3300 mV) ---
// Note: ADC2 shares hardware with Wi-Fi on ESP32-S3; may return ESP_ERR_TIMEOUT during TX.
esp_err_t oe_ext_adc_read_mv(int gpio, int *out_mv);

#ifdef __cplusplus
}
#endif
