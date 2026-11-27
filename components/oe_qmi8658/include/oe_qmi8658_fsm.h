// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

// ============================================================================
// oe_qmi8658_fsm.h — Pure QMI8658 WoM Encoder & Zero-Heap IMU Gesture FSM
// Standalone C/C++20 header (zero ESP-IDF dependencies, 100% host-testable).
// ============================================================================

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// ----------------------------------------------------------------------------
// 1. QMI8658 Wake-on-Motion (WoM) Threshold Encoder
// ----------------------------------------------------------------------------

// 1 LSB = 1 mg in CAL1_L (0x0B), clamped to valid hardware range [1..255].
static inline uint8_t oe_qmi8658_wom_mg_to_reg(uint16_t mg) {
    if (mg < 1u)   return 1u;
    if (mg > 255u) return 255u;
    return (uint8_t)mg;
}

// ----------------------------------------------------------------------------
// 2. Zero-Heap IMU Gesture Detector (Raise-to-Wake, Single/Double Tap, Shake)
// ----------------------------------------------------------------------------

typedef enum {
    OE_IMU_GESTURE_NONE = 0,
    OE_IMU_GESTURE_RAISE_WAKE,
    OE_IMU_GESTURE_SINGLE_TAP,
    OE_IMU_GESTURE_DOUBLE_TAP,
    OE_IMU_GESTURE_SHAKE,
} oe_imu_gesture_t;

typedef enum {
    OE_IMU_RAISE_UNKNOWN = 0,
    OE_IMU_RAISE_REST,
    OE_IMU_RAISE_HOLDING,
    OE_IMU_RAISE_TRIGGERED,
} oe_imu_raise_state_t;

typedef enum {
    OE_IMU_TAP_IDLE = 0,
    OE_IMU_TAP_FIRST_PEAK,
    OE_IMU_TAP_FIRST_QUIET,
    OE_IMU_TAP_SECOND_PEAK,
} oe_imu_tap_state_t;

typedef struct {
    // Raise-to-wake state
    uint8_t  raise_state;         // oe_imu_raise_state_t
    uint32_t raise_hold_start_ms;

    // Tap / Double-tap state
    uint8_t  tap_state;           // oe_imu_tap_state_t
    bool     tap_cooldown_active;
    uint32_t tap_t0_ms;
    uint32_t tap_quiet_ms;
    uint32_t tap_t1_ms;
    uint32_t tap_cooldown_until_ms;

    // Shake detector state
    uint8_t  shake_hits;
    bool     shake_cooldown_active;
    uint32_t shake_window_start_ms;
    uint32_t shake_last_hit_ms;
    uint32_t shake_cooldown_until_ms;
} oe_imu_gesture_fsm_t;

static inline void oe_imu_gesture_fsm_init(oe_imu_gesture_fsm_t *f) {
    if (!f) return;
    f->raise_state             = OE_IMU_RAISE_UNKNOWN;
    f->raise_hold_start_ms     = 0u;
    f->tap_state               = OE_IMU_TAP_IDLE;
    f->tap_cooldown_active     = false;
    f->tap_t0_ms               = 0u;
    f->tap_quiet_ms            = 0u;
    f->tap_t1_ms               = 0u;
    f->tap_cooldown_until_ms   = 0u;
    f->shake_hits              = 0u;
    f->shake_cooldown_active   = false;
    f->shake_window_start_ms   = 0u;
    f->shake_last_hit_ms       = 0u;
    f->shake_cooldown_until_ms = 0u;
}

// Feed an accelerometer sample (ax, ay, az in g, screen frame) with monotonic timestamp (ms).
// Returns the highest-priority gesture triggered on this step (or OE_IMU_GESTURE_NONE).
static inline oe_imu_gesture_t oe_imu_gesture_fsm_step(oe_imu_gesture_fsm_t *f,
                                                       float ax, float ay, float az,
                                                       uint32_t now_ms) {
    if (!f) return OE_IMU_GESTURE_NONE;

    const float mag = sqrtf(ax * ax + ay * ay + az * az);
    const float dyn = fabsf(mag - 1.0f);

    // ---- A. Shake Detector (3+ high-G impulses within 600 ms, >= 50 ms apart) ----
    bool shake_fired = false;
    if (f->shake_cooldown_active && (int32_t)(now_ms - f->shake_cooldown_until_ms) >= 0) {
        f->shake_cooldown_active = false;
    }
    if (!f->shake_cooldown_active) {
        if (f->shake_hits > 0u && (uint32_t)(now_ms - f->shake_window_start_ms) > 600u) {
            f->shake_hits = 0u;
        }
        if (dyn > 0.85f) {
            if (f->shake_hits == 0u) {
                f->shake_hits            = 1u;
                f->shake_window_start_ms = now_ms;
                f->shake_last_hit_ms     = now_ms;
            } else if ((uint32_t)(now_ms - f->shake_last_hit_ms) >= 50u) {
                f->shake_hits++;
                f->shake_last_hit_ms = now_ms;
                if (f->shake_hits >= 3u) {
                    f->shake_hits              = 0u;
                    f->shake_cooldown_until_ms = now_ms + 500u;
                    f->shake_cooldown_active   = true;
                    // Suppress stray tap events caused by shaking
                    f->tap_state               = OE_IMU_TAP_IDLE;
                    f->tap_cooldown_until_ms   = now_ms + 300u;
                    f->tap_cooldown_active     = true;
                    shake_fired                = true;
                }
            }
        }
    }

    // ---- B. Single / Double Tap Detector (peak > 1.8g, quiet window, 2nd tap <= 350 ms) ----
    oe_imu_gesture_t tap_ev = OE_IMU_GESTURE_NONE;
    if (f->tap_cooldown_active && (int32_t)(now_ms - f->tap_cooldown_until_ms) >= 0) {
        f->tap_cooldown_active = false;
    }
    if (!shake_fired && !f->tap_cooldown_active) {
        switch (f->tap_state) {
            case OE_IMU_TAP_IDLE:
                if (mag > 1.8f) {
                    f->tap_t0_ms = now_ms;
                    f->tap_state = OE_IMU_TAP_FIRST_PEAK;
                }
                break;

            case OE_IMU_TAP_FIRST_PEAK:
                if ((uint32_t)(now_ms - f->tap_t0_ms) > 120u) {
                    // Sustained acceleration, not a sharp tap impulse
                    f->tap_state = OE_IMU_TAP_IDLE;
                } else if (mag < 1.35f) {
                    f->tap_quiet_ms = now_ms;
                    f->tap_state    = OE_IMU_TAP_FIRST_QUIET;
                }
                break;

            case OE_IMU_TAP_FIRST_QUIET:
                if ((uint32_t)(now_ms - f->tap_t0_ms) > 350u) {
                    tap_ev                   = OE_IMU_GESTURE_SINGLE_TAP;
                    f->tap_state             = OE_IMU_TAP_IDLE;
                    f->tap_cooldown_until_ms = now_ms + 150u;
                    f->tap_cooldown_active   = true;
                } else if ((uint32_t)(now_ms - f->tap_quiet_ms) >= 40u && mag > 1.8f) {
                    f->tap_t1_ms = now_ms;
                    f->tap_state = OE_IMU_TAP_SECOND_PEAK;
                }
                break;

            case OE_IMU_TAP_SECOND_PEAK:
                if ((uint32_t)(now_ms - f->tap_t1_ms) > 120u) {
                    f->tap_state = OE_IMU_TAP_IDLE;
                } else if (mag < 1.35f) {
                    tap_ev                   = OE_IMU_GESTURE_DOUBLE_TAP;
                    f->tap_state             = OE_IMU_TAP_IDLE;
                    f->tap_cooldown_until_ms = now_ms + 250u;
                    f->tap_cooldown_active   = true;
                }
                break;

            default:
                f->tap_state = OE_IMU_TAP_IDLE;
                break;
        }
    }

    // ---- C. Raise-to-Wake Detector (rest -> viewing angle held >= 120 ms) ----
    bool raise_fired = false;
    const bool is_rest = (az < 0.45f);
    const bool is_view = (az >= 0.65f) && (fabsf(ax) <= 0.55f) && (fabsf(ay) <= 0.75f);
    const bool lost_view = (az < 0.55f) || (fabsf(ax) > 0.65f) || (fabsf(ay) > 0.85f);

    switch (f->raise_state) {
        case OE_IMU_RAISE_UNKNOWN:
            if (is_rest) f->raise_state = OE_IMU_RAISE_REST;
            break;

        case OE_IMU_RAISE_REST:
            if (is_view) {
                f->raise_hold_start_ms = now_ms;
                f->raise_state         = OE_IMU_RAISE_HOLDING;
            }
            break;

        case OE_IMU_RAISE_HOLDING:
            if (lost_view) {
                f->raise_state = is_rest ? OE_IMU_RAISE_REST : OE_IMU_RAISE_UNKNOWN;
            } else if ((uint32_t)(now_ms - f->raise_hold_start_ms) >= 120u) {
                f->raise_state = OE_IMU_RAISE_TRIGGERED;
                raise_fired    = true;
            }
            break;

        case OE_IMU_RAISE_TRIGGERED:
            if (is_rest) f->raise_state = OE_IMU_RAISE_REST;
            break;

        default:
            f->raise_state = OE_IMU_RAISE_UNKNOWN;
            break;
    }

    if (shake_fired)                 return OE_IMU_GESTURE_SHAKE;
    if (tap_ev != OE_IMU_GESTURE_NONE) return tap_ev;
    if (raise_fired)                 return OE_IMU_GESTURE_RAISE_WAKE;
    return OE_IMU_GESTURE_NONE;
}

static inline const char *oe_imu_gesture_name(oe_imu_gesture_t g) {
    switch (g) {
        case OE_IMU_GESTURE_NONE:       return "NONE";
        case OE_IMU_GESTURE_RAISE_WAKE: return "RAISE_WAKE";
        case OE_IMU_GESTURE_SINGLE_TAP: return "SINGLE_TAP";
        case OE_IMU_GESTURE_DOUBLE_TAP: return "DOUBLE_TAP";
        case OE_IMU_GESTURE_SHAKE:      return "SHAKE";
        default:                        return "UNKNOWN";
    }
}

#ifdef __cplusplus
}
#endif
