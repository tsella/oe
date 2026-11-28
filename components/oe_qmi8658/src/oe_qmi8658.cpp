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
static constexpr uint8_t REG_CTRL8       = 0x09;
static constexpr uint8_t REG_CTRL9       = 0x0A;
static constexpr uint8_t REG_CAL1_L      = 0x0B;
static constexpr uint8_t REG_CAL1_H      = 0x0C;
static constexpr uint8_t REG_CAL2_L      = 0x0D;
static constexpr uint8_t REG_CAL2_H      = 0x0E;
static constexpr uint8_t REG_CAL3_L      = 0x0F;
static constexpr uint8_t REG_CAL3_H      = 0x10;
static constexpr uint8_t REG_CAL4_L      = 0x11;
static constexpr uint8_t REG_CAL4_H      = 0x12;
static constexpr uint8_t REG_FIFO_WTM_TH = 0x13;
static constexpr uint8_t REG_FIFO_CTRL   = 0x14;
static constexpr uint8_t REG_FIFO_SMPL   = 0x15;
static constexpr uint8_t REG_FIFO_STATUS = 0x16;
static constexpr uint8_t REG_FIFO_DATA   = 0x17;
static constexpr uint8_t REG_STATUSINT   = 0x2D;
static constexpr uint8_t REG_STATUS1     = 0x2F;
static constexpr uint8_t REG_TEMP_L      = 0x33;
static constexpr uint8_t REG_AX_L        = 0x35;
static constexpr uint8_t REG_COD_STATUS  = 0x46;
static constexpr uint8_t REG_TAP_STATUS  = 0x49;
static constexpr uint8_t REG_DVX_L       = 0x51;
static constexpr uint8_t REG_STEP_CNT_L  = 0x5A;
static constexpr uint8_t REG_RESET       = 0x60;

static constexpr uint8_t CTRL9_CMD_NOP          = 0x00;
static constexpr uint8_t CTRL9_CMD_RST_FIFO     = 0x04;
static constexpr uint8_t CTRL9_CMD_REQ_FIFO     = 0x05;
static constexpr uint8_t CTRL9_CMD_WOM          = 0x08;
static constexpr uint8_t CTRL9_CMD_CFG_TAP      = 0x0C;
static constexpr uint8_t CTRL9_CMD_CFG_PEDO     = 0x0D;
static constexpr uint8_t CTRL9_CMD_CFG_MOTION   = 0x0E;
static constexpr uint8_t CTRL9_CMD_RST_PEDO     = 0x0F;
static constexpr uint8_t CTRL9_CMD_ON_DEMAND_CAL = 0xA2;

static oe_imu_cfg_t s_cfg             = OE_IMU_CFG_DEFAULT();
static float        s_accel_scale_g   = 1.0f / 8192.0f;
static float        s_gyro_scale_rads = (3.14159265f / 180.0f) / 64.0f;
static uint8_t      s_ctrl8_shadow    = 0x80u; // bit 7: use STATUSINT for CTRL9 handshake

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
    if (err == ESP_OK) err = write_reg(REG_CTRL8, s_ctrl8_shadow); // Bit 7: STATUSINT CTRL9 handshake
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
    vTaskDelay(pdMS_TO_TICKS(6)); // Allow first accel/gyro/temp conversion before returning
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
                       (float)rax * s_accel_scale_g,
                       (float)ray * s_accel_scale_g,
                       (float)raz * s_accel_scale_g,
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
                       (float)rgx * s_gyro_scale_rads,
                       (float)rgy * s_gyro_scale_rads,
                       (float)rgz * s_gyro_scale_rads,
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

static esp_err_t apply_active_cfg_locked(const oe_imu_cfg_t *c, bool enable_sensors);

void oe_qmi8658_set_active(bool active) {
    if (!s_present || !s_dev) return;
    if (s_active == active && !s_wom_enabled) return;
    if (!oe_i2c_lock(50)) return;  // State unchanged -> oe_power_tick() retries next tick
    esp_err_t err = ESP_OK;
    if (s_wom_enabled) {
        // Clear WoM state and restore configured range/ODR/LPF before entering ACTIVE or STANDBY
        err = write_reg(REG_CTRL7, 0x00u);
        if (err == ESP_OK) err = write_reg(REG_CAL1_L, 0x00u);
        if (err == ESP_OK) err = write_reg(REG_CAL1_H, 0x00u);
        if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);
        if (err == ESP_OK) err = apply_active_cfg_locked(&s_cfg, active);
    } else {
        uint8_t c7 = (active ? 0x03u : 0x00u) | (s_cfg.sync_sample ? 0x80u : 0x00u);
        err = write_reg(REG_CTRL7, c7);
    }
    oe_i2c_unlock();
    if (err != ESP_OK) return;     // Code Review P1-9: only commit state once the chip accepted it
    s_wom_enabled = false;
    s_active = active;
    if (active) s_has_filt = false;
    ESP_LOGI(TAG, "QMI8658 IMU -> %s", active ? "ACTIVE" : "STANDBY (<15uA)");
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
    if (err == ESP_OK) err = apply_active_cfg_locked(&s_cfg, true);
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
                               (float)rax * s_accel_scale_g,
                               (float)ray * s_accel_scale_g,
                               (float)raz * s_accel_scale_g,
                               &dst[i].ax, &dst[i].ay, &dst[i].az);
            float fgx = 0.0f, fgy = 0.0f, fgz = 0.0f;
            oe_imu_apply_mount(&s_mount,
                               (float)rgx * s_gyro_scale_rads,
                               (float)rgy * s_gyro_scale_rads,
                               (float)rgz * s_gyro_scale_rads,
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

static esp_err_t apply_active_cfg_locked(const oe_imu_cfg_t *c, bool enable_sensors) {
    uint8_t c2 = oe_qmi8658_ctrl2_encode(c->acc_range, c->acc_odr);
    uint8_t c3 = oe_qmi8658_ctrl3_encode(c->gyr_range, c->gyr_odr);
    uint8_t c5 = oe_qmi8658_ctrl5_encode(c->acc_lpf, c->gyr_lpf);
    uint8_t c7 = (enable_sensors ? 0x03u : 0x00u) | (c->sync_sample ? 0x80u : 0x00u);
    esp_err_t err = write_reg(REG_CTRL2, c2);
    if (err == ESP_OK) err = write_reg(REG_CTRL3, c3);
    if (err == ESP_OK) err = write_reg(REG_CTRL5, c5);
    if (err == ESP_OK) err = write_reg(REG_CTRL7, c7);
    return err;
}

esp_err_t oe_qmi8658_configure(const oe_imu_cfg_t *cfg) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    esp_err_t err = apply_active_cfg_locked(cfg, s_active);
    oe_i2c_unlock();
    if (err == ESP_OK) {
        s_cfg             = *cfg;
        s_accel_scale_g   = oe_qmi8658_accel_scale_g(cfg->acc_range);
        s_gyro_scale_rads = oe_qmi8658_gyro_scale_rads(cfg->gyr_range);
        s_has_filt        = false;
    }
    return err;
}

void oe_qmi8658_get_config(oe_imu_cfg_t *out) {
    if (out) *out = s_cfg;
}

esp_err_t oe_qmi8658_pedometer_enable(void) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;

    // Step 1: Pedometer parameters (window=50 samples @ 250Hz, peak2peak=200mg, peak=100mg, time_up=200)
    esp_err_t err = write_reg(REG_CAL1_L, 50u);
    if (err == ESP_OK) err = write_reg(REG_CAL1_H, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL2_L, 200u);
    if (err == ESP_OK) err = write_reg(REG_CAL2_H, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL3_L, 100u);
    if (err == ESP_OK) err = write_reg(REG_CAL3_H, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL4_L, 200u);
    if (err == ESP_OK) err = write_reg(REG_CAL4_H, 0x01u); // param set 1
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_CFG_PEDO);

    // Step 2: Timing & debounce (time_low=20, time_cnt_entry=8, precision=0, sig_count=4)
    if (err == ESP_OK) err = write_reg(REG_CAL1_L, 20u);
    if (err == ESP_OK) err = write_reg(REG_CAL1_H, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL2_L, 8u);
    if (err == ESP_OK) err = write_reg(REG_CAL2_H, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL3_L, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL3_H, 4u);
    if (err == ESP_OK) err = write_reg(REG_CAL4_L, 0u);
    if (err == ESP_OK) err = write_reg(REG_CAL4_H, 0x02u); // param set 2
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_CFG_PEDO);

    if (err == ESP_OK) {
        uint8_t next = (uint8_t)(s_ctrl8_shadow | 0x10u); // bit 4: Pedometer enable
        err = write_reg(REG_CTRL8, next);
        if (err == ESP_OK) s_ctrl8_shadow = next;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_pedometer_disable(void) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t next = (uint8_t)(s_ctrl8_shadow & ~0x10u);
    esp_err_t err = write_reg(REG_CTRL8, next);
    if (err == ESP_OK) s_ctrl8_shadow = next;
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_pedometer_get_steps(uint32_t *out_steps) {
    if (!out_steps) return ESP_ERR_INVALID_ARG;
    *out_steps = 0;
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(15)) return ESP_ERR_TIMEOUT;
    uint8_t buf[3] = {0};
    esp_err_t err = read_regs(REG_STEP_CNT_L, buf, sizeof(buf));
    oe_i2c_unlock();
    if (err == ESP_OK) {
        *out_steps = oe_qmi8658_decode_steps_u24(buf[0], buf[1], buf[2]);
    }
    return err;
}

esp_err_t oe_qmi8658_pedometer_reset(void) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = ctrl9_exec(CTRL9_CMD_RST_PEDO);
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_enable_tap(bool enable) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = ESP_OK;
    if (enable) {
        // Default single/double tap parameters (PeakWindow=20, Priority=Z, TapWindow=50, DTapWindow=250)
        err = write_reg(REG_CAL1_L, 20u);
        if (err == ESP_OK) err = write_reg(REG_CAL1_H, 0x02u);
        if (err == ESP_OK) err = write_reg(REG_CAL2_L, 50u);
        if (err == ESP_OK) err = write_reg(REG_CAL2_H, 0xFAu);
        if (err == ESP_OK) err = write_reg(REG_CAL3_L, 12u);
        if (err == ESP_OK) err = write_reg(REG_CAL3_H, 60u);
        if (err == ESP_OK) err = write_reg(REG_CAL4_L, 30u);
        if (err == ESP_OK) err = write_reg(REG_CAL4_H, 0x01u);
        if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_CFG_TAP);
        if (err == ESP_OK) {
            uint8_t next = (uint8_t)(s_ctrl8_shadow | 0x01u);
            err = write_reg(REG_CTRL8, next);
            if (err == ESP_OK) s_ctrl8_shadow = next;
        }
    } else {
        uint8_t next = (uint8_t)(s_ctrl8_shadow & ~0x01u);
        err = write_reg(REG_CTRL8, next);
        if (err == ESP_OK) s_ctrl8_shadow = next;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_enable_motion(bool any_motion, bool no_motion, bool sig_motion) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = ESP_OK;
    if (any_motion || no_motion || sig_motion) {
        // Moderate thresholds (~100 mg any-motion, ~50 mg no-motion, X/Y/Z enabled)
        err = write_reg(REG_CAL1_L, 3u);
        if (err == ESP_OK) err = write_reg(REG_CAL1_H, 3u);
        if (err == ESP_OK) err = write_reg(REG_CAL2_L, 3u);
        if (err == ESP_OK) err = write_reg(REG_CAL2_H, 2u);
        if (err == ESP_OK) err = write_reg(REG_CAL3_L, 2u);
        if (err == ESP_OK) err = write_reg(REG_CAL3_H, 2u);
        if (err == ESP_OK) err = write_reg(REG_CAL4_L, 0x77u);
        if (err == ESP_OK) err = write_reg(REG_CAL4_H, 0x01u);
        if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_CFG_MOTION);
    }
    if (err == ESP_OK) {
        uint8_t next = (uint8_t)(s_ctrl8_shadow & ~0x0Eu);
        if (any_motion) next |= 0x02u;
        if (no_motion)  next |= 0x04u;
        if (sig_motion) next |= 0x08u;
        err = write_reg(REG_CTRL8, next);
        if (err == ESP_OK) s_ctrl8_shadow = next;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_qmi8658_poll_motion_events(oe_imu_motion_events_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(15)) return ESP_ERR_TIMEOUT;
    uint8_t st1 = 0, tap = 0;
    esp_err_t err = read_regs(REG_STATUS1, &st1, 1);
    if (err == ESP_OK && (st1 & 0x02u)) {
        err = read_regs(REG_TAP_STATUS, &tap, 1);
    }
    oe_i2c_unlock();
    if (err == ESP_OK) {
        oe_qmi8658_decode_motion_status(st1, tap, out);
    }
    return err;
}

esp_err_t oe_qmi8658_self_test(oe_imu_selftest_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;

    // 1. Accel self-test: CTRL7=0, CTRL2=aST(0x80)|±8g|1000Hz (0xA3)
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0xA3u);
    oe_i2c_unlock();

    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(25)); // Release shared I2C bus during self-test settle
        if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
        uint8_t raw[6] = {0};
        err = read_regs(REG_DVX_L, raw, sizeof(raw));
        if (err == ESP_OK) {
            bool ok = true;
            for (int i = 0; i < 3; i++) {
                int16_t dv = (int16_t)((uint16_t)raw[i * 2] | ((uint16_t)raw[i * 2 + 1] << 8));
                float mg = (float)dv * 0.5f; // dV in 0.5 mg/LSB per QMI8658 datasheet
                out->accel_delta_mg[i] = mg;
                if (fabsf(mg) < 200.0f) ok = false;
            }
            out->accel_pass = ok;
        }
        (void)write_reg(REG_CTRL2, 0x00u);
        if (err == ESP_OK) err = write_reg(REG_CTRL3, 0xE3u); // Gyro self-test: gST|±1024dps|1000Hz
        oe_i2c_unlock();
    }

    // 2. Gyro self-test readback
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(25)); // Release shared I2C bus during self-test settle
        if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
        uint8_t raw[6] = {0};
        err = read_regs(REG_DVX_L, raw, sizeof(raw));
        if (err == ESP_OK) {
            bool ok = true;
            for (int i = 0; i < 3; i++) {
                int16_t dv = (int16_t)((uint16_t)raw[i * 2] | ((uint16_t)raw[i * 2 + 1] << 8));
                float dps = (float)dv * 0.0625f; // dV in 1/16 dps/LSB per datasheet
                out->gyro_delta_dps[i] = dps;
                if (fabsf(dps) < 300.0f) ok = false;
            }
            out->gyro_pass = ok;
        }
        (void)write_reg(REG_CTRL3, 0x00u);
        (void)apply_active_cfg_locked(&s_cfg, s_active);
        oe_i2c_unlock();
    } else if (oe_i2c_lock(50)) {
        (void)apply_active_cfg_locked(&s_cfg, s_active);
        oe_i2c_unlock();
    }
    return err;
}

esp_err_t oe_qmi8658_calibrate(uint8_t *out_cod_status) {
    if (!s_present || !s_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;

    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CTRL9, CTRL9_CMD_ON_DEMAND_CAL);
    oe_i2c_unlock();
    if (err != ESP_OK) return err;

    // On-Demand Calibration takes ~1.5s; poll STATUSINT bit 7 without starving I2C
    bool done = false;
    for (int i = 0; i < 40; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (!oe_i2c_lock(50)) continue;
        uint8_t st = 0;
        err = read_regs(REG_STATUSINT, &st, 1);
        oe_i2c_unlock();
        if (err == ESP_OK && (st & 0x80u)) {
            done = true;
            break;
        }
    }

    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;
    uint8_t cod = 0xFFu;
    (void)write_reg(REG_CTRL9, CTRL9_CMD_NOP);
    if (done) err = read_regs(REG_COD_STATUS, &cod, 1);
    (void)apply_active_cfg_locked(&s_cfg, s_active);
    oe_i2c_unlock();

    if (out_cod_status) *out_cod_status = cod;
    if (!done) return ESP_ERR_TIMEOUT;
    return (err == ESP_OK && cod == 0x00u) ? ESP_OK : ESP_FAIL;
}
