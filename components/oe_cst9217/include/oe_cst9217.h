// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "oe_cst9217_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint16_t chip_type;
    uint16_t project_id;
    uint16_t res_x;
    uint16_t res_y;
} oe_cst9217_info_t;

// Code Review P2-2: touch wiring & orientation as data.
typedef struct {
    gpio_num_t int_gpio;   // Active-low TP_INT
    gpio_num_t rst_gpio;   // GPIO_NUM_NC if not wired
    int16_t    max_x;      // Panel coordinate range (inclusive), e.g. 465
    int16_t    max_y;
    bool       rotate_180; // Glass mounted 180 deg relative to the display
} oe_cst9217_cfg_t;

// Waveshare 1.75 / 1.75C: INT = GPIO 11, glass rotated 180 deg vs CO5300, 466x466
#define OE_CST9217_CFG_WAVESHARE_AMOLED_175(rst) { GPIO_NUM_11, (rst), 465, 465, true }

// Idempotent init of CST9217 @ 0x5A on shared I2C_NUM_0 (requires oe_i2c_bus_init first).
esp_err_t oe_cst9217_init_cfg(const oe_cst9217_cfg_t *cfg, oe_cst9217_info_t *out_info);
// Waveshare 1.75/1.75C convenience wrapper.
esp_err_t oe_cst9217_init(gpio_num_t rst_gpio, oe_cst9217_info_t *out_info);

// Returns true if an IRQ edge arrived or TP_INT (GPIO 11) is currently asserted LOW.
bool oe_cst9217_has_pending_irq(void);

// Roadmap 2.2: Register a FreeRTOS TaskHandle_t to wake via vTaskNotifyGiveFromISR()
// on TP_INT (GPIO 11) falling edge (eliminates 8 ms idle polling loops).
void oe_cst9217_set_notify_task(void *freertos_task_handle);

// Poll touch state (0 I2C traffic when idle and TP_INT is HIGH).
void oe_cst9217_poll(oe_touch_sample_t *out);

oe_touch_state_enum_t oe_cst9217_get_state(void);
uint32_t oe_cst9217_get_recovery_count(void);

// Latest 2-finger multi-touch, pinch distance/delta, and palm-cover snapshot (updated by poll()).
void oe_cst9217_get_multitouch(oe_touch_mt_t *out);

// Deep sleep (0xD105) / wake (TP_RST + 0xD109) and low-power gesture/double-tap wake (0xD106).
esp_err_t oe_cst9217_set_sleep(bool sleep);
bool      oe_cst9217_is_sleeping(void);
esp_err_t oe_cst9217_set_lp_gesture_mode(bool enable);

#ifdef __cplusplus
}
#endif
