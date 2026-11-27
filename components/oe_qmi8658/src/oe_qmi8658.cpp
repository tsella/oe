// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_qmi8658.h"
#include "oe_i2c_bus.h"

#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>
#include <string.h>

static const char *TAG = "oe_qmi8658";

static constexpr uint8_t QMI8658_ADDR    = 0x6B;
static constexpr uint8_t REG_WHO_AM_I    = 0x00;
static constexpr uint8_t REG_CTRL1       = 0x02;
static constexpr uint8_t REG_CTRL2       = 0x03;
static constexpr uint8_t REG_CTRL3       = 0x04;
static constexpr uint8_t REG_CTRL5       = 0x06;
static constexpr uint8_t REG_CTRL7       = 0x08;
static constexpr uint8_t REG_CTRL9       = 0x0A;
static constexpr uint8_t REG_CAL1_L      = 0x0B;
static constexpr uint8_t REG_CAL1_H      = 0x0C;
static constexpr uint8_t REG_FIFO_WTM_TH = 0x13;
static constexpr uint8_t REG_FIFO_CTRL   = 0x14;
static constexpr uint8_t REG_FIFO_SMPL   = 0x15;
static constexpr uint8_t REG_FIFO_STATUS = 0x16;
static constexpr uint8_t REG_FIFO_DATA   = 0x17;
static constexpr uint8_t REG_STATUSINT   = 0x2D;
static constexpr uint8_t REG_TEMP_L      = 0x33;
static constexpr uint8_t REG_AX_L        = 0x35;
static constexpr uint8_t REG_RESET       = 0x60;

static constexpr uint8_t CTRL9_CMD_NOP      = 0x00;
static constexpr uint8_t CTRL9_CMD_RST_FIFO = 0x04;
static constexpr uint8_t CTRL9_CMD_REQ_FIFO = 0x05;
static constexpr uint8_t CTRL9_CMD_WOM      = 0x08;

// ±4g => 8192 LSB/g; ±512 dps => 64 LSB/dps => rad/s conversion
static constexpr float ACCEL_SCALE_G   = 1.0f / 8192.0f;
static constexpr float GYRO_SCALE_RADS = (3.14159265f / 180.0f) / 64.0f;

static i2c_master_dev_handle_t s_dev = NULL;
static oe_imu_mount_t s_mount = { true, false, false, false };

void oe_qmi8658_set_mount(const oe_imu_mount_t *mount) {
    if (mount) s_mount = *mount;
}
static bool  s_present     = false;
static bool  s_active      = true;
static bool  s_wom_enabled = false;
static float s_filt_ax     = 0.0f;
static float s_filt_ay     = 0.0f;
static float s_filt_az     = 1.0f;
static bool  s_has_filt    = false;
static bool  s_probed      = false; // Code Review P1-9: set only once a probe completed (present or absent)

static esp_err_t write_reg(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 15);
}

static esp_err_t read_regs(uint8_t reg, uint8_t *dst, size_t len) {
    return i2c_master_transmit_receive(s_dev, &reg, 1, dst, len, 15);
}

// Execute a QMI8658 CTRL9 host command with CmdDone handshake (caller MUST hold oe_i2c_lock).
static esp_err_t ctrl9_exec(uint8_t cmd) {
    esp_err_t err = write_reg(REG_CTRL9, cmd);
    if (err != ESP_OK) return err;
    uint8_t st = 0;
    bool done = false;
    for (int i = 0; i < 15; ++i) {
        vTaskDelay(1);
        err = read_regs(REG_STATUSINT, &st, 1);
        if (err != ESP_OK) return err;
        if (st & 0x80u) {
            done = true;
            break;
        }
    }
    if (!done) {
        (void)write_reg(REG_CTRL9, CTRL9_CMD_NOP);
        return ESP_ERR_TIMEOUT;
    }
    return write_reg(REG_CTRL9, CTRL9_CMD_NOP);
}

esp_err_t oe_qmi8658_init(bool *out_present) {
    if (s_probed) {
        if (out_present) *out_present = s_present;
        return ESP_OK;
    }
    // Transient failures below detach the device again so a later call can retry cleanly
    auto detach = [&]() {
        if (s_dev) {
            i2c_master_bus_rm_device(s_dev);
            s_dev = NULL;
        }
    };

    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) {
        if (out_present) *out_present = false;
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address  = QMI8658_ADDR;
    cfg.scl_speed_hz    = 400000;
    esp_err_t err = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to attach QMI8658 @ 0x%02X: %s", QMI8658_ADDR, esp_err_to_name(err));
        if (out_present) *out_present = false;
        return err;
    }

    if (!oe_i2c_lock(50)) {
        detach();
        if (out_present) *out_present = false;
        return ESP_ERR_TIMEOUT;
    }

    uint8_t who = 0;
    err = read_regs(REG_WHO_AM_I, &who, 1);
    if (err != ESP_OK || who != 0x05) {
        oe_i2c_unlock();
        ESP_LOGW(TAG, "QMI8658 not detected (err=%d, WHO_AM_I=0x%02X)", (int)err, who);
        s_present = false;
        s_probed  = true;
        detach();
        if (out_present) *out_present = false;
        return ESP_OK;
    }

    // Soft reset, then configure auto-increment + ±4g @ 250 Hz + ±512 dps @ 250 Hz + LPF
    write_reg(REG_RESET, 0xB0);
    oe_i2c_unlock();
    vTaskDelay(pdMS_TO_TICKS(15));

    if (!oe_i2c_lock(50)) {
        detach();
        if (out_present) *out_present = false;
        return ESP_ERR_TIMEOUT;
    }
    err = write_reg(REG_CTRL1, 0x60);                  // ADDR_AI=1, little-endian
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0x15); // Accel ±4g, 250 Hz
    if (err == ESP_OK) err = write_reg(REG_CTRL3, 0x55); // Gyro ±512 dps, 250 Hz
    if (err == ESP_OK) err = write_reg(REG_CTRL5, 0x11); // Accel + Gyro hardware LPF enabled
    if (err == ESP_OK) err = write_reg(REG_CTRL7, 0x03); // Enable Accel + Gyro
    oe_i2c_unlock();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658 config write failed: %s", esp_err_to_name(err));
        detach();
        if (out_present) *out_present = false;
        return err;
    }
    s_probed      = true;
    s_active      = true;
    s_wom_enabled = false;

    s_present  = true;
    s_has_filt = false;
    ESP_LOGI(TAG, "QMI8658 6-axis IMU ready @ 0x%02X (WHO_AM_I=0x%02X, ±4g / ±512dps @ 250Hz)",
             QMI8658_ADDR, who);
    if (out_present) *out_present = true;
    return ESP_OK;
}

bool oe_qmi8658_read(oe_imu_sample_t *out) {
    if (!out) return false;
    if (!s_present || !s_dev || !s_active) {
        memset(out, 0, sizeof(*out));
        out->present = s_present && s_active;
        out->az = 1.0f;
        return false;
    }

    uint8_t raw[12];
    if (!oe_i2c_lock(5)) {
        return false;
    }
    esp_err_t err = read_regs(REG_AX_L, raw, sizeof(raw));
    oe_i2c_unlock();
    if (err != ESP_OK) return false;

    int16_t rax = (int16_t)((uint16_t)raw[0]  | ((uint16_t)raw[1]  << 8));
    int16_t ray = (int16_t)((uint16_t)raw[2]  | ((uint16_t)raw[3]  << 8));
    int16_t raz = (int16_t)((uint16_t)raw[4]  | ((uint16_t)raw[5]  << 8));
    int16_t rgx = (int16_t)((uint16_t)raw[6]  | ((uint16_t)raw[7]  << 8));
    int16_t rgy = (int16_t)((uint16_t)raw[8]  | ((uint16_t)raw[9]  << 8));
    int16_t rgz = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));

    // Board-supplied IMU axis mounting transform (configured via oe_qmi8658_set_mount from board.yaml)
    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    oe_imu_apply_mount(&s_mount,
                       (float)rax * ACCEL_SCALE_G,
                       (float)ray * ACCEL_SCALE_G,
                       (float)raz * ACCEL_SCALE_G,
                       &ax, &ay, &az);

    if (!s_has_filt) {
        s_filt_ax  = ax;
        s_filt_ay  = ay;
        s_filt_az  = az;
        s_has_filt = true;
    } else {
        // Responsive EMA low-pass (alpha = 0.28 @ 50 Hz => ~55 ms settle, zero jitter)
        s_filt_ax += (ax - s_filt_ax) * 0.28f;
        s_filt_ay += (ay - s_filt_ay) * 0.28f;
        s_filt_az += (az - s_filt_az) * 0.28f;
    }

    float mag = sqrtf(ax * ax + ay * ay + az * az);
    float tx = s_filt_ax;
    float ty = s_filt_ay;
    if (tx < -1.0f) tx = -1.0f;
    if (tx >  1.0f) tx =  1.0f;
    if (ty < -1.0f) ty = -1.0f;
    if (ty >  1.0f) ty =  1.0f;

    out->present = true;
    out->ax      = s_filt_ax;
    out->ay      = s_filt_ay;
    out->az      = s_filt_az;
    // Apply board-supplied axis mount to gyroscope (preserving full 3D handedness parity)
    float gx = 0.0f, gy = 0.0f, gz = 0.0f;
    oe_imu_apply_mount(&s_mount,
                       (float)rgx * GYRO_SCALE_RADS,
                       (float)rgy * GYRO_SCALE_RADS,
                       (float)rgz * GYRO_SCALE_RADS,
                       &gx, &gy, &gz);
    const bool flip_handed = (s_mount.swap_xy ^ s_mount.invert_x ^ s_mount.invert_y ^ s_mount.invert_z);
    out->gx      = gx;
    out->gy      = gy;
    out->gz      = flip_handed ? -gz : gz;
    out->tilt_x  = tx;
    out->tilt_y  = ty;
    out->shake   = fabsf(mag - 1.0f);
    return true;
}

bool oe_qmi8658_is_active(void) {
    return s_present && s_active;
}

void oe_qmi8658_set_active(bool active) {
    if (!s_present || !s_dev) return;
    if (s_active == active && !s_wom_enabled) return;
    if (!oe_i2c_lock(50)) return;  // State unchanged -> oe_power_tick() retries next tick
    esp_err_t err = ESP_OK;
    if (s_wom_enabled) {
        // Clear WoM state and restore ±4g @ 250 Hz before entering ACTIVE or full STANDBY
        err = write_reg(REG_CTRL7, 0x00u);
        if (err == ESP_OK) err = write_reg(REG_CAL1_L, 0x00u);
        if (err == ESP_OK) err = write_reg(REG_CAL1_H, 0x00u);
        if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);
        if (err == ESP_OK) err = write_reg(REG_CTRL2, 0x15u);
        if (err == ESP_OK && active) err = write_reg(REG_CTRL7, 0x03u);
    } else {
        err = write_reg(REG_CTRL7, active ? 0x03 : 0x00);
    }
    oe_i2c_unlock();
    if (err != ESP_OK) return;     // Code Review P1-9: only commit state once the chip accepted it
    s_wom_enabled = false;
    s_active = active;
    if (active) s_has_filt = false;
    ESP_LOGI(TAG, "QMI8658 IMU -> %s", active ? "ACTIVE (250Hz)" : "STANDBY (<15uA)");
}

esp_err_t oe_qmi8658_read_temp_c(float *out_c) {
    if (!out_c) return ESP_ERR_INVALID_ARG;
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(15)) return ESP_ERR_TIMEOUT;

    uint8_t buf[2] = {0};
    esp_err_t err = read_regs(REG_TEMP_L, buf, sizeof(buf));
    oe_i2c_unlock();
    if (err != ESP_OK) return err;

    int16_t raw = (int16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
    *out_c = (float)raw / 256.0f;
    return ESP_OK;
}

esp_err_t oe_qmi8658_enable_wom(uint16_t threshold_mg, uint8_t blanking_samples) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    uint8_t thr = oe_qmi8658_wom_mg_to_reg(threshold_mg);
    uint8_t cal1_h = (uint8_t)(blanking_samples & 0x3Fu); // INT1, initial low, blanking samples

    esp_err_t err = write_reg(REG_CTRL7, 0x00u);              // Disable sensors during config
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0x1Du);     // Accel ±4g @ 21 Hz low-power
    if (err == ESP_OK) err = write_reg(REG_CAL1_L, thr);      // WoM threshold (1 mg/LSB)
    if (err == ESP_OK) err = write_reg(REG_CAL1_H, cal1_h);   // INT1 + blanking
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);       // Latch WoM settings (0x08)
    if (err == ESP_OK) err = write_reg(REG_CTRL7, 0x01u);     // Accel-only low-power mode
    oe_i2c_unlock();

    if (err == ESP_OK) {
        s_active      = false;
        s_wom_enabled = true;
        ESP_LOGI(TAG, "QMI8658 WoM enabled (thr=%u mg, blank=%u)", thr, (unsigned)(blanking_samples & 0x3Fu));
    }
    return err;
}

esp_err_t oe_qmi8658_disable_wom(void) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CAL1_L, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CAL1_H, 0x00u);
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0x15u);     // Restore ±4g @ 250 Hz
    if (err == ESP_OK) err = write_reg(REG_CTRL7, 0x03u);     // Restore Accel + Gyro
    oe_i2c_unlock();

    if (err == ESP_OK) {
        s_active      = true;
        s_wom_enabled = false;
        s_has_filt    = false;
        ESP_LOGI(TAG, "QMI8658 WoM disabled -> ACTIVE (250Hz)");
    }
    return err;
}

esp_err_t oe_qmi8658_fifo_enable(uint8_t watermark) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    esp_err_t err = write_reg(REG_FIFO_WTM_TH, watermark);
    // FIFO_SIZE=11 (128 samples -> 0x0C) | FIFO_MODE=10 (Stream -> 0x02) = 0x0E
    if (err == ESP_OK) err = write_reg(REG_FIFO_CTRL, 0x0Eu);
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_RST_FIFO);
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_fifo_read(oe_imu_raw_sample_t *dst, size_t max_samples, size_t *out_count) {
    if (!dst || !out_count) return ESP_ERR_INVALID_ARG;
    *out_count = 0;
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (max_samples == 0) return ESP_OK;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    uint8_t meta[2] = {0};
    esp_err_t err = read_regs(REG_FIFO_SMPL, meta, sizeof(meta));
    if (err != ESP_OK) {
        oe_i2c_unlock();
        return err;
    }

    // 10-bit word count * 2 = bytes in FIFO; 1 Accel+Gyro sample = 12 bytes
    uint16_t fifo_words   = (uint16_t)meta[0] | (uint16_t)(((uint16_t)(meta[1] & 0x03u)) << 8);
    size_t   avail_frames = ((size_t)fifo_words * 2u) / 12u;
    size_t   to_read      = avail_frames < max_samples ? avail_frames : max_samples;

    if (to_read == 0) {
        oe_i2c_unlock();
        return ESP_OK;
    }

    err = ctrl9_exec(CTRL9_CMD_REQ_FIFO);
    if (err == ESP_OK) {
        size_t read_ok = 0;
        for (size_t i = 0; i < to_read; ++i) {
            uint8_t raw[12];
            err = read_regs(REG_FIFO_DATA, raw, sizeof(raw));
            if (err != ESP_OK) break;

            int16_t rax = (int16_t)((uint16_t)raw[0]  | ((uint16_t)raw[1]  << 8));
            int16_t ray = (int16_t)((uint16_t)raw[2]  | ((uint16_t)raw[3]  << 8));
            int16_t raz = (int16_t)((uint16_t)raw[4]  | ((uint16_t)raw[5]  << 8));
            int16_t rgx = (int16_t)((uint16_t)raw[6]  | ((uint16_t)raw[7]  << 8));
            int16_t rgy = (int16_t)((uint16_t)raw[8]  | ((uint16_t)raw[9]  << 8));
            int16_t rgz = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));

            // Apply board-supplied axis mount (matching oe_qmi8658_read())
            oe_imu_apply_mount(&s_mount,
                               (float)rax * ACCEL_SCALE_G,
                               (float)ray * ACCEL_SCALE_G,
                               (float)raz * ACCEL_SCALE_G,
                               &dst[i].ax, &dst[i].ay, &dst[i].az);
            float fgx = 0.0f, fgy = 0.0f, fgz = 0.0f;
            oe_imu_apply_mount(&s_mount,
                               (float)rgx * GYRO_SCALE_RADS,
                               (float)rgy * GYRO_SCALE_RADS,
                               (float)rgz * GYRO_SCALE_RADS,
                               &fgx, &fgy, &fgz);
            const bool flip_handed = (s_mount.swap_xy ^ s_mount.invert_x ^ s_mount.invert_y ^ s_mount.invert_z);
            dst[i].gx = fgx;
            dst[i].gy = fgy;
            dst[i].gz = flip_handed ? -fgz : fgz;
            read_ok++;
        }
        *out_count = read_ok;

        // Clear FIFO_RD_MODE (bit 7 of FIFO_CTRL) so normal streaming resumes
        uint8_t fctrl = 0x0Eu;
        if (read_regs(REG_FIFO_CTRL, &fctrl, 1) == ESP_OK) {
            write_reg(REG_FIFO_CTRL, (uint8_t)(fctrl & ~0x80u));
        }
    }

    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_fifo_disable(void) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = write_reg(REG_FIFO_CTRL, 0x00u); // Bypass mode
    oe_i2c_unlock();
    return err;
}
