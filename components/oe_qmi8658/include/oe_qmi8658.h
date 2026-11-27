// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "oe_hal.h"
#include "oe_qmi8658_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// oe_qmi8658 — Ultra-Optimized Bare-Metal QMI8658 6-Axis IMU Driver (0x6B)
// Single 12-byte I2C burst read (< 350 us @ 400 kHz), zero SensorLib bloat.
// ============================================================================

typedef struct {
    bool  present;   // True if QMI8658 (WHO_AM_I == 0x05) responded on I2C 0x6B
    float ax, ay, az; // Linear acceleration in g (±4g range, LPF smoothed)
    float gx, gy, gz; // Angular velocity in rad/s (±512 dps range)
    float tilt_x;     // Clamped smoothed horizontal tilt in [-1.0 .. +1.0]
    float tilt_y;     // Clamped smoothed vertical tilt in [-1.0 .. +1.0]
    float shake;      // Instantaneous |accel - 1g| magnitude (for shake gestures)
} oe_imu_sample_t;

// Configure board-specific IMU axis mounting (from board.yaml). Default: Waveshare swap_xy.
void oe_qmi8658_set_mount(const oe_imu_mount_t *mount);

// Initialize QMI8658 at I2C 0x6B (returns ESP_OK even if absent; sets sample.present=false)
esp_err_t oe_qmi8658_init(bool *out_present);

// Single 12-byte burst read of Accel (0x35..0x3A) + Gyro (0x3B..0x40) with EMA smoothing.
// Thread-safe via oe_i2c_lock(). Always fills `out` cleanly (graceful fallback if absent).
bool oe_qmi8658_read(oe_imu_sample_t *out);

typedef struct {
    float ax, ay, az; // Linear acceleration in g (screen frame)
    float gx, gy, gz; // Angular velocity in rad/s (screen frame)
} oe_imu_raw_sample_t;

// Power-gate QMI8658 between active (CTRL7=0x03, ~650 uA) and standby (CTRL7=0x00, <15 uA).
// State only changes once the CTRL7 write succeeds (retry by calling again).
void oe_qmi8658_set_active(bool active);
// True if present and currently powered (CTRL7 acknowledged as active)
bool oe_qmi8658_is_active(void);

// Read on-chip temperature sensor (regs 0x33..0x34, raw / 256.0f).
esp_err_t oe_qmi8658_read_temp_c(float *out_c);

// Wake-on-Motion (WoM) low-power accel-only mode (CAL1_L/H + CTRL9 0x08).
esp_err_t oe_qmi8658_enable_wom(uint16_t threshold_mg, uint8_t blanking_samples);
esp_err_t oe_qmi8658_disable_wom(void);

// Hardware FIFO burst capture (Stream mode, up to 128 samples).
esp_err_t oe_qmi8658_fifo_enable(uint8_t watermark);
esp_err_t oe_qmi8658_fifo_read(oe_imu_raw_sample_t *dst, size_t max_samples, size_t *out_count);
esp_err_t oe_qmi8658_fifo_disable(void);

#ifdef __cplusplus
}
#endif
