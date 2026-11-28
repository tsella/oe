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
// 1. QMI8658 Register Encoders & Decoders (Range, ODR, LPF, WoM, Steps, Tap)
// ----------------------------------------------------------------------------

typedef enum {
    OE_IMU_ACC_2G  = 0,
    OE_IMU_ACC_4G  = 1,
    OE_IMU_ACC_8G  = 2,
    OE_IMU_ACC_16G = 3,
} oe_imu_acc_range_t;

typedef enum {
    OE_IMU_GYR_16DPS   = 0,
    OE_IMU_GYR_32DPS   = 1,
    OE_IMU_GYR_64DPS   = 2,
    OE_IMU_GYR_128DPS  = 3,
    OE_IMU_GYR_256DPS  = 4,
    OE_IMU_GYR_512DPS  = 5,
    OE_IMU_GYR_1024DPS = 6,
    OE_IMU_GYR_2048DPS = 7,
} oe_imu_gyr_range_t;

typedef enum {
    OE_IMU_ODR_8000HZ = 0x0,
    OE_IMU_ODR_4000HZ = 0x1,
    OE_IMU_ODR_2000HZ = 0x2,
    OE_IMU_ODR_1000HZ = 0x3,
    OE_IMU_ODR_500HZ  = 0x4,
    OE_IMU_ODR_250HZ  = 0x5,
    OE_IMU_ODR_125HZ  = 0x6,
    OE_IMU_ODR_62_5HZ = 0x7,
    OE_IMU_ODR_31_25HZ = 0x8,
} oe_imu_odr_t;

typedef enum {
    OE_IMU_LPF_OFF     = 0,
    OE_IMU_LPF_2_66PCT = 1, // mode 00 (2.66% of ODR)
    OE_IMU_LPF_3_63PCT = 2, // mode 01 (3.63% of ODR)
    OE_IMU_LPF_5_39PCT = 3, // mode 10 (5.39% of ODR)
    OE_IMU_LPF_13_37PCT = 4, // mode 11 (13.37% of ODR)
} oe_imu_lpf_t;

typedef struct {
    bool    single_tap;
    bool    double_tap;
    uint8_t tap_axis;     // 0=X, 1=Y, 2=Z
    bool    any_motion;
    bool    no_motion;
    bool    sig_motion;
    bool    pedometer_step;
} oe_imu_motion_events_t;

static inline uint8_t oe_qmi8658_ctrl2_encode(oe_imu_acc_range_t range, oe_imu_odr_t odr) {
    return (uint8_t)((((uint8_t)range & 0x03u) << 4) | ((uint8_t)odr & 0x0Fu));
}

static inline uint8_t oe_qmi8658_ctrl3_encode(oe_imu_gyr_range_t range, oe_imu_odr_t odr) {
    return (uint8_t)((((uint8_t)range & 0x07u) << 4) | ((uint8_t)odr & 0x0Fu));
}

static inline uint8_t oe_qmi8658_ctrl5_encode(oe_imu_lpf_t acc_lpf, oe_imu_lpf_t gyr_lpf) {
    uint8_t v = 0u;
    if (acc_lpf != OE_IMU_LPF_OFF) {
        v |= (uint8_t)(0x01u | ((((uint8_t)acc_lpf - 1u) & 0x03u) << 1));
    }
    if (gyr_lpf != OE_IMU_LPF_OFF) {
        v |= (uint8_t)(0x10u | ((((uint8_t)gyr_lpf - 1u) & 0x03u) << 5));
    }
    return v;
}

static inline float oe_qmi8658_accel_scale_g(oe_imu_acc_range_t range) {
    switch (range) {
        case OE_IMU_ACC_2G:  return 1.0f / 16384.0f;
        case OE_IMU_ACC_4G:  return 1.0f / 8192.0f;
        case OE_IMU_ACC_8G:  return 1.0f / 4096.0f;
        case OE_IMU_ACC_16G: return 1.0f / 2048.0f;
        default:             return 1.0f / 8192.0f;
    }
}

static inline float oe_qmi8658_gyro_scale_rads(oe_imu_gyr_range_t range) {
    static const float k_lsb_per_dps[8] = {
        2048.0f, 1024.0f, 512.0f, 256.0f, 128.0f, 64.0f, 32.0f, 16.0f
    };
    uint8_t idx = (uint8_t)range & 0x07u;
    return (3.14159265f / 180.0f) / k_lsb_per_dps[idx];
}

static inline uint32_t oe_qmi8658_decode_steps_u24(uint8_t lo, uint8_t mid, uint8_t hi) {
    return (uint32_t)lo | ((uint32_t)mid << 8) | ((uint32_t)hi << 16);
}

static inline void oe_qmi8658_decode_motion_status(uint8_t status1, uint8_t tap_status,
                                                   oe_imu_motion_events_t *out) {
    if (!out) return;
    // QMI8658A TAP_STATUS (0x59): bits[1:0] = TAP_NUM (1=single, 2=double), bits[5:4] = TAP_AXIS (1=X, 2=Y, 3=Z)
    const bool    tap_ev = (status1 & 0x02u) != 0u;
    const uint8_t tnum   = tap_status & 0x03u;
    const uint8_t taxis  = (tap_status >> 4) & 0x03u;
    out->single_tap     = tap_ev && (tnum == 1u);
    out->double_tap     = tap_ev && (tnum == 2u);
    out->tap_axis       = (taxis >= 1u && taxis <= 3u) ? (uint8_t)(taxis - 1u) : 0u;
    out->pedometer_step = (status1 & 0x10u) != 0u;
    out->any_motion     = (status1 & 0x20u) != 0u;
    out->no_motion      = (status1 & 0x40u) != 0u;
    out->sig_motion     = (status1 & 0x80u) != 0u;
}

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
