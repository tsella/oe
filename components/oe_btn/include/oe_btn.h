// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "oe_btn_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Board-supplied button wiring (direct GPIOs or expander callback for PWR)
typedef struct {
    int  boot_gpio;           // -1 if absent (e.g. 0 on ESP32-S3)
    bool boot_active_high;    // false for standard active-low BOOT
    int  pwr_gpio;            // -1 if absent or behind an I/O expander
    bool pwr_active_high;     // true on Waveshare -1.75C (GPIO 3)
    bool (*pwr_ext_read)(bool *out_down); // Optional poller when PWR sits behind an I/O expander (true = valid read)
} oe_btn_cfg_t;

esp_err_t oe_btn_init(const oe_btn_cfg_t *cfg);

bool oe_btn_boot_edge(void);
bool oe_btn_pwr_edge(void);
bool oe_btn_boot_is_down(void);
bool oe_btn_pwr_is_down(void);
oe_btn_event_t oe_btn_boot_poll_event(uint32_t *out_hold_ms);
oe_btn_event_t oe_btn_pwr_poll_event(uint32_t *out_hold_ms);
bool oe_btn_settling(void);

typedef void (*oe_btn_isr_cb_t)(void *ctx);
esp_err_t oe_btn_enable_wake_isr(oe_btn_isr_cb_t on_press, void *ctx);
void      oe_btn_rearm_isr(void);

#ifdef __cplusplus
}
#endif
