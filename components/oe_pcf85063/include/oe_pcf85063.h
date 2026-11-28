// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "oe_pcf85063_fsm.h"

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

// Hardware quartz drift offset (reg 0x02, -64..+63 steps), 1-byte battery-backed RAM (reg 0x03),
// and programmable CLKOUT square-wave frequency (Control_2 reg 0x01 bits [2:0]).
esp_err_t oe_rtc_set_offset(int8_t steps, bool course_mode);
esp_err_t oe_rtc_get_offset(int8_t *out_steps, bool *out_course_mode);
esp_err_t oe_rtc_write_ram(uint8_t val);
esp_err_t oe_rtc_read_ram(uint8_t *out_val);
esp_err_t oe_rtc_set_clkout(oe_rtc_clkout_t freq);

#ifdef __cplusplus
}
#endif
