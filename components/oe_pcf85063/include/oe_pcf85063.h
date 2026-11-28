// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Probe and attach PCF85063 RTC on shared I2C_NUM_0; restores UTC system clock if valid.
esp_err_t oe_pcf85063_init(uint8_t i2c_addr);
bool      oe_pcf85063_is_present(void);

void      oe_rtc_save_utc(time_t now_utc);
esp_err_t oe_rtc_set_alarm(int hour, int min, int sec);
esp_err_t oe_rtc_clear_alarm(void);
esp_err_t oe_rtc_set_timer(uint8_t seconds);
esp_err_t oe_rtc_poll_irq(bool *alarm_fired, bool *timer_fired);

#ifdef __cplusplus
}
#endif
