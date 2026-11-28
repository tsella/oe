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
    float raw_ax, raw_ay, raw_az; // Unsmoothed mount-aligned accel in g (preserves sharp tap impulses)
    float temp_c;     // On-chip die temperature in C captured atomically in the 14B burst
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

// Configurable full-scale ranges, ODR, hardware LPF, and SyncSample mode.
typedef struct {
    oe_imu_acc_range_t acc_range;
    oe_imu_odr_t       acc_odr;
    oe_imu_gyr_range_t gyr_range;
    oe_imu_odr_t       gyr_odr;
    oe_imu_lpf_t       acc_lpf;
    oe_imu_lpf_t       gyr_lpf;
    bool               sync_sample;
} oe_imu_cfg_t;

#define OE_IMU_CFG_DEFAULT() \
    { OE_IMU_ACC_4G, OE_IMU_ODR_250HZ, OE_IMU_GYR_512DPS, OE_IMU_ODR_250HZ, \
      OE_IMU_LPF_2_66PCT, OE_IMU_LPF_2_66PCT, false }

esp_err_t oe_qmi8658_configure(const oe_imu_cfg_t *cfg);
void      oe_qmi8658_get_config(oe_imu_cfg_t *out);

// On-chip hardware Pedometer (24-bit step counter running inside QMI8658).
esp_err_t oe_qmi8658_pedometer_enable(void);
esp_err_t oe_qmi8658_pedometer_disable(void);
esp_err_t oe_qmi8658_pedometer_get_steps(uint32_t *out_steps);
esp_err_t oe_qmi8658_pedometer_reset(void);

// On-chip hardware Tap & Motion interrupt engine (STATUS1 / TAP_STATUS).
esp_err_t oe_qmi8658_enable_tap(bool enable);
esp_err_t oe_qmi8658_enable_motion(bool any_motion, bool no_motion, bool sig_motion);
esp_err_t oe_qmi8658_poll_motion_events(oe_imu_motion_events_t *out);

// Hardware Self-Test & On-Demand Calibration (COD, CTRL9 0xA2).
typedef struct {
    bool  accel_pass;
    bool  gyro_pass;
    float accel_delta_mg[3];
    float gyro_delta_dps[3];
} oe_imu_selftest_t;

esp_err_t oe_qmi8658_self_test(oe_imu_selftest_t *out);
esp_err_t oe_qmi8658_calibrate(uint8_t *out_cod_status);

#ifdef __cplusplus
}
#endif
