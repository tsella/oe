#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// ws_qmi8658 — Ultra-Optimized Bare-Metal QMI8658 6-Axis IMU Driver (0x6B)
// Single 12-byte I2C burst read (< 350 us @ 400 kHz), zero SensorLib bloat.
// ============================================================================

typedef struct {
    bool  present;   // True if QMI8658 (WHO_AM_I == 0x05) responded on I2C 0x6B
    float ax, ay, az; // Linear acceleration in g (±4g range, LPF smoothed)
    float gx, gy, gz; // Angular velocity in rad/s (±512 dps range)
    float tilt_x;     // Clamped smoothed horizontal tilt in [-1.0 .. +1.0]
    float tilt_y;     // Clamped smoothed vertical tilt in [-1.0 .. +1.0]
    float shake;      // Instantaneous |accel - 1g| magnitude (for shake gestures)
} ws_imu_sample_t;

// Initialize QMI8658 at I2C 0x6B (returns ESP_OK even if absent; sets sample.present=false)
esp_err_t ws_qmi8658_init(bool *out_present);

// Single 12-byte burst read of Accel (0x35..0x3A) + Gyro (0x3B..0x40) with EMA smoothing.
// Thread-safe via ws_i2c_lock(). Always fills `out` cleanly (graceful fallback if absent).
bool ws_qmi8658_read(ws_imu_sample_t *out);

#ifdef __cplusplus
}
#endif
