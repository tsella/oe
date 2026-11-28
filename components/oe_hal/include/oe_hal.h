// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Board-supplied IMU axis mounting transform (separates PCB orientation from chip driver)
typedef struct {
    bool swap_xy;
    bool invert_x;
    bool invert_y;
    bool invert_z;
} oe_imu_mount_t;

static inline void oe_imu_apply_mount(const oe_imu_mount_t *m,
                                      float raw_x, float raw_y, float raw_z,
                                      float *out_x, float *out_y, float *out_z) {
    float x = (m && m->swap_xy) ? raw_y : raw_x;
    float y = (m && m->swap_xy) ? raw_x : raw_y;
    float z = raw_z;
    if (m) {
        if (m->invert_x) x = -x;
        if (m->invert_y) y = -y;
        if (m->invert_z) z = -z;
    }
    if (out_x) *out_x = x;
    if (out_y) *out_y = y;
    if (out_z) *out_z = z;
}

// Board-supplied radio RF limits (separate from generic router compatibility fixes in oe_wifi)
typedef struct {
    int8_t max_tx_power_qdbm; // units of 0.25 dBm (e.g. 52 = 13 dBm)
    bool   ht20;              // true = 20 MHz channel bandwidth
} oe_radio_rf_cfg_t;

#ifdef __cplusplus
}
#endif
