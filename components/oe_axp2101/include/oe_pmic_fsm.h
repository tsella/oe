// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_pmic_fsm.h — Pure AXP2101 PMIC Encoders, IRQ Decoder & Battery Health FSM
// Standalone C/C++20 header (zero ESP-IDF dependencies, 100% host-testable).
// ============================================================================

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ----------------------------------------------------------------------------
// 1. AXP2101 Charge Current & Charge Voltage Register Encoders
// ----------------------------------------------------------------------------

// Encode target constant-current charge rate (100..1000 mA) to AXP2101 reg 0x62[4:0].
// Datasheet steps: 100..200 mA in 25 mA steps (0x04..0x08), 200..1000 mA in 100 mA steps
// (0x08..0x10). Clamps to [100, 1000] mA and rounds down to never exceed requested current.
static inline uint8_t oe_axp2101_ichg_ma_to_reg(uint16_t ma) {
    if (ma <= 100u)  return 0x04u;
    if (ma >= 1000u) return 0x10u;
    if (ma <= 200u)  return (uint8_t)(0x04u + (ma - 100u) / 25u);
    return (uint8_t)(0x08u + (ma - 200u) / 100u);
}

// Encode target CV charge voltage (4000 / 4100 / 4200 / 4350 / 4400 mV) to AXP2101 reg 0x64[2:0].
// Datasheet values: 0x01=4.0V, 0x02=4.1V, 0x03=4.2V, 0x04=4.35V, 0x05=4.4V.
// Rounds down to the nearest safe step so a cell is never over-volted.
static inline uint8_t oe_axp2101_vchg_mv_to_reg(uint16_t mv) {
    if (mv >= 4400u) return 0x05u;
    if (mv >= 4350u) return 0x04u;
    if (mv >= 4200u) return 0x03u;
    if (mv >= 4100u) return 0x02u;
    return 0x01u;
}

// VBUS Input Current Limit (reg 0x16[2:0]): 100/500/900/1000/1500/2000 mA (rounds down safely).
static inline uint8_t oe_axp2101_iinlim_ma_to_reg(uint16_t ma) {
    if (ma >= 2000u) return 0x05u;
    if (ma >= 1500u) return 0x04u;
    if (ma >= 1000u) return 0x03u;
    if (ma >= 900u)  return 0x02u;
    if (ma >= 500u)  return 0x01u;
    return 0x00u;
}

// Low-battery SOC warning thresholds (reg 0x1A): level1 in [5..20]% (bits 7:4), level2 in [0..15]% (bits 3:0).
static inline uint8_t oe_axp2101_low_batt_encode(uint8_t level1_pct, uint8_t level2_pct) {
    if (level1_pct < 5u)  level1_pct = 5u;
    if (level1_pct > 20u) level1_pct = 20u;
    if (level2_pct > 15u) level2_pct = 15u;
    return (uint8_t)(((level1_pct - 5u) << 4) | (level2_pct & 0x0Fu));
}

// ALDO1..4 / BLDO1..2 / DLDO1 voltage decoder (regs 0x92..0x99): 500 mV + (reg & 0x1F) * 100 mV.
static inline uint16_t oe_axp2101_ldo_reg_to_mv(uint8_t reg) {
    return (uint16_t)(500u + (uint16_t)(reg & 0x1Fu) * 100u);
}

// Watchdog timeout encoder (reg 0x19[2:0]): 1/2/4/8/16/32/64/128 s.
static inline uint8_t oe_axp2101_wdt_sec_to_reg(uint16_t sec) {
    if (sec <= 1u)  return 0x00u;
    if (sec <= 2u)  return 0x01u;
    if (sec <= 4u)  return 0x02u;
    if (sec <= 8u)  return 0x03u;
    if (sec <= 16u) return 0x04u;
    if (sec <= 32u) return 0x05u;
    if (sec <= 64u) return 0x06u;
    return 0x07u;
}

typedef enum {
    OE_PMIC_LED_OFF = 0,
    OE_PMIC_LED_BLINK_1HZ,
    OE_PMIC_LED_BLINK_4HZ,
    OE_PMIC_LED_ON,
    OE_PMIC_LED_AUTO_CHG,
} oe_pmic_led_mode_t;

typedef enum {
    OE_PMIC_WDT_IRQ_ONLY = 0,
    OE_PMIC_WDT_IRQ_AND_RESET = 1,
    OE_PMIC_WDT_IRQ_AND_POWER_CYCLE = 2,
} oe_pmic_wdt_action_t;

// Map oe_pmic_wdt_action_t to AXP2101 reg 0x19[5:4] wdt_rst_cfg bits:
// 00b = IRQ only, 01b = IRQ + reset, 11b = IRQ + reset + DCDC/LDO power cycle.
static inline uint8_t oe_axp2101_wdt_action_bits(oe_pmic_wdt_action_t a) {
    switch (a) {
        case OE_PMIC_WDT_IRQ_ONLY:            return 0x00u;
        case OE_PMIC_WDT_IRQ_AND_RESET:       return 0x01u;
        case OE_PMIC_WDT_IRQ_AND_POWER_CYCLE: return 0x03u;
        default:                              return 0x00u;
    }
}

// ----------------------------------------------------------------------------
// 2. AXP2101 IRQ Status Decoder (regs 0x48, 0x49, 0x4A)
// ----------------------------------------------------------------------------

typedef struct {
    bool vbus_insert; // IRQSTAT1 bit 7 (0x80)
    bool vbus_remove; // IRQSTAT1 bit 6 (0x40)
    bool pwr_short;   // IRQSTAT1 bit 3 (0x08)
    bool pwr_long;    // IRQSTAT1 bit 2 (0x04)
    bool chg_done;    // IRQSTAT2 bit 4 (0x10)
    bool batt_low;    // IRQSTAT0 bits 7:6 (SOC warning level 1 or 2)
    bool over_temp;   // IRQSTAT2 bit 2 (die OT L1) or IRQSTAT0 bits 3,1 (batt OT chg/work)
} oe_pmic_irq_events_t;

static inline oe_pmic_irq_events_t oe_axp2101_decode_irq(uint8_t s0, uint8_t s1, uint8_t s2) {
    oe_pmic_irq_events_t ev = {};
    ev.vbus_insert = (s1 & 0x80u) != 0u;
    ev.vbus_remove = (s1 & 0x40u) != 0u;
    ev.pwr_short   = (s1 & 0x08u) != 0u;
    ev.pwr_long    = (s1 & 0x04u) != 0u;
    ev.chg_done    = (s2 & 0x10u) != 0u;
    ev.batt_low    = (s0 & 0xC0u) != 0u;
    ev.over_temp   = ((s2 & 0x04u) != 0u) || ((s0 & 0x0Au) != 0u);
    return ev;
}

// ----------------------------------------------------------------------------
// 3. Battery Health & Thermal Warning FSM (with independent hysteresis latches)
// ----------------------------------------------------------------------------

typedef enum {
    OE_BATT_OK = 0,
    OE_BATT_LOW,
    OE_BATT_CRITICAL,
    OE_BATT_THERMAL_THROTTLE,
} oe_batt_health_t;

typedef struct {
    oe_batt_health_t state;
    bool             thermal_active;
    bool             critical_active;
    bool             low_active;
} oe_batt_health_fsm_t;

static inline void oe_batt_health_fsm_init(oe_batt_health_fsm_t *f) {
    if (!f) return;
    f->state           = OE_BATT_OK;
    f->thermal_active  = false;
    f->critical_active = false;
    f->low_active      = false;
}

// Hysteresis thresholds:
//   THERMAL_THROTTLE: asserts >= 65.0 C, clears <= 58.0 C
//   CRITICAL:         asserts <= 5%,     clears >= 8%
//   LOW:              asserts <= 15%,    clears >= 20%
// Priority: THERMAL_THROTTLE > CRITICAL > LOW > OK.
static inline oe_batt_health_t oe_batt_health_fsm_step(oe_batt_health_fsm_t *f,
                                                       int batt_percent,
                                                       float die_temp_c,
                                                       bool valid) {
    if (!f) return OE_BATT_OK;
    if (!valid) return f->state;

    if (die_temp_c >= 65.0f)      f->thermal_active = true;
    else if (die_temp_c <= 58.0f) f->thermal_active = false;

    if (batt_percent <= 5)        f->critical_active = true;
    else if (batt_percent >= 8)   f->critical_active = false;

    if (batt_percent <= 15)       f->low_active = true;
    else if (batt_percent >= 20)  f->low_active = false;

    if (f->thermal_active)        f->state = OE_BATT_THERMAL_THROTTLE;
    else if (f->critical_active)  f->state = OE_BATT_CRITICAL;
    else if (f->low_active)       f->state = OE_BATT_LOW;
    else                          f->state = OE_BATT_OK;

    return f->state;
}

static inline const char *oe_batt_health_name(oe_batt_health_t s) {
    switch (s) {
        case OE_BATT_OK:               return "OK";
        case OE_BATT_LOW:              return "LOW";
        case OE_BATT_CRITICAL:         return "CRITICAL";
        case OE_BATT_THERMAL_THROTTLE: return "THERMAL_THROTTLE";
        default:                       return "UNKNOWN";
    }
}

#ifdef __cplusplus
}
#endif
