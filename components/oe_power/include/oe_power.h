// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include "oe_power_fsm.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Board-supplied peripheral callbacks & wake GPIOs (keeps oe_power chip-agnostic)
typedef struct {
    void (*set_imu_active)(bool active);
    bool (*is_imu_active)(void);
    void (*rearm_btn_isr)(void);
    void (*prepare_deep_sleep)(void); // Optional: stop audio/BLE/radios before deep sleep
    int  wake_tp_int_gpio;            // -1 if board has no touch INT wake pin
    int  wake_boot_gpio;              // -1 if board has no BOOT wake pin
    int  wake_pwr_gpio;               // -1 if PWR button has no direct RTC GPIO
    bool wake_pwr_active_high;        // true = EXT0 high, false = EXT0 low
    esp_err_t (*enable_imu_wom)(uint16_t threshold_mg); // Optional: arm low-power IMU WoM before deep sleep
} oe_power_ops_t;

// Register board callbacks & wake GPIOs (call from board.cpp before/after oe_power_init)
void oe_power_set_ops(const oe_power_ops_t *ops);
// Register an additional deep-sleep pre-hook (e.g. BLE radio sleep) without coupling oe_power (up to 4)
bool oe_power_add_sleep_hook(void (*fn)(void));

// Initialize oe_power manager from Kconfig project flags (CONFIG_OE_POWER_*)
esp_err_t oe_power_init(void);

// Runtime profile & user brightness override controls
void             oe_power_set_profile(oe_pwr_profile_t profile);
oe_pwr_profile_t oe_power_get_profile(void);
oe_pwr_state_t   oe_power_get_state(void);
void             oe_power_set_user_brightness(uint8_t level); // Slider override in ACTIVE state
void             oe_power_notify_activity(void);              // Touch / button / serial wake
void             oe_power_sleep_now(void);                    // Manual screen-off sleep trigger

// Step power FSM each frame; executes CO5300 brightness/sleep, QMI8658 standby gating,
// and safe ESP32-S3 Light Sleep on battery (returns true if system just woke from sleep).
bool oe_power_tick(bool usb_plugged, bool demo_needs_imu, uint32_t *out_frame_budget_us);

bool oe_power_is_sleeping(void);
bool oe_power_is_imu_enabled(void);
bool oe_power_wants_wifi_sleep(void);

// Roadmap 2.1: Explicit DFS CPU boost lock (true = 240 MHz turbo for active frames;
// false = release to 80 MHz eco clock during 0-frame idle or display sleep).
void oe_power_set_cpu_boost(bool high_240mhz);

// ESP32-S3 Deep Sleep wake reason & entry configuration
typedef enum {
    OE_WAKE_COLD_BOOT = 0,
    OE_WAKE_BUTTON,
    OE_WAKE_TOUCH,
    OE_WAKE_TIMER,
    OE_WAKE_OTHER,
} oe_wake_reason_t;

typedef struct {
    bool     wake_on_boot;     // GPIO 0 (Active Low via EXT1)
    bool     wake_on_touch;    // GPIO 11 TP_INT (Active Low via EXT1)
    bool     wake_on_pwr;      // GPIO 3 PWR on -1.75C (Active High via EXT0)
    bool     enable_imu_wom;   // Put QMI8658 into low-power WoM instead of standby
    uint16_t wom_threshold_mg; // WoM threshold in mg (1..255, default 120 if 0)
    uint32_t timer_wake_s;     // RTC timer wake in seconds (0 = disabled)
} oe_deep_sleep_cfg_t;

oe_wake_reason_t oe_power_get_wake_reason(void);
void             oe_power_enter_deep_sleep(const oe_deep_sleep_cfg_t *cfg);

#ifdef __cplusplus
}
#endif
