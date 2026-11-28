// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Portable PCF85063A register encoders/decoders (zero ESP-IDF dependencies; host-testable).

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// PCF85063A CLKOUT frequency selector (Control_2 reg 0x01 bits [2:0])
typedef enum {
    OE_RTC_CLKOUT_32768HZ = 0,
    OE_RTC_CLKOUT_16384HZ = 1,
    OE_RTC_CLKOUT_8192HZ  = 2,
    OE_RTC_CLKOUT_4096HZ  = 3,
    OE_RTC_CLKOUT_2048HZ  = 4,
    OE_RTC_CLKOUT_1024HZ  = 5,
    OE_RTC_CLKOUT_1HZ     = 6,
    OE_RTC_CLKOUT_OFF     = 7,
} oe_rtc_clkout_t;

// Encode PCF85063A Offset register (0x02):
//   bit 7     = MODE (0 = normal 4.34 ppm/step, 1 = course 4.069 ppm/step)
//   bits[6:0] = 7-bit signed two's complement (-64..+63)
static inline uint8_t oe_pcf85063_offset_encode(int8_t steps, bool course_mode) {
    if (steps < -64) steps = -64;
    if (steps > 63)  steps = 63;
    return (uint8_t)((course_mode ? 0x80u : 0x00u) | ((uint8_t)steps & 0x7Fu));
}

// Decode PCF85063A Offset register (0x02) back into signed steps (-64..+63) and mode.
static inline int8_t oe_pcf85063_offset_decode(uint8_t reg, bool *out_course_mode) {
    if (out_course_mode) *out_course_mode = (reg & 0x80u) != 0u;
    uint8_t v = (uint8_t)(reg & 0x7Fu);
    return (v & 0x40u) ? (int8_t)(v | 0x80u) : (int8_t)v;
}

// Patch Control_2 (0x01) COF[2:0] without clearing AF (bit 6) or TF (bit 3) — writing 1
// to AF/TF leaves them untouched on PCF85063A.
static inline uint8_t oe_pcf85063_ctrl2_with_clkout(uint8_t ctrl2, oe_rtc_clkout_t clkout) {
    return (uint8_t)((ctrl2 & ~0x07u) | 0x48u | ((uint8_t)clkout & 0x07u));
}

#ifdef __cplusplus
}
#endif
