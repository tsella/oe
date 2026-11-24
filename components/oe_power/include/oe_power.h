#pragma once

#include "oe_power_fsm.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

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

#ifdef __cplusplus
}
#endif
