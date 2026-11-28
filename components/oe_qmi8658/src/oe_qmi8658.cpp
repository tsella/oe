// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_qmi8658.h"
#include "oe_i2c_bus.h"

#include <atomic>
#include <math.h>
#include <string.h>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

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
static constexpr uint8_t REG_FIFO_DATA   = 0x17;
static constexpr uint8_t REG_STATUSINT   = 0x2D;
static constexpr uint8_t REG_STATUS0     = 0x2E; // bit0=aDA, bit1=gDA
static constexpr uint8_t REG_STATUS1     = 0x2F;
static constexpr uint8_t REG_TEMP_L      = 0x33;
static constexpr uint8_t REG_AX_L        = 0x35;
static constexpr uint8_t REG_COD_STATUS  = 0x46;
static constexpr uint8_t REG_DVX_L       = 0x51;
static constexpr uint8_t REG_TAP_STATUS  = 0x59; // QMI8658A datasheet: decimal 89 (0x59)
static constexpr uint8_t REG_STEP_CNT_L  = 0x5A;
static constexpr uint8_t REG_RESET       = 0x60;

// CRITICAL SILICON FACT (QST QMI8658A Reg 0x02 CTRL1):
// Hardware reset default is 0x20 (ADDR_AI=0, BE=1 Big-Endian!). Setting 0x60/0x68 leaves BE=1,
// swapping MSB/LSB of TEMP/ACCEL/GYRO! Clear bit 5 (BE=0 -> Little-Endian) and set bit 6 (ADDR_AI=1)
// + bit 3 (INT1_EN=1) -> 0x48u (and 0x08u when disabling ADDR_AI for FIFO_DATA bursts).
static uint8_t s_ctrl1_active = 0x48u;
static uint8_t s_ctrl1_no_ai  = 0x08u;

static constexpr uint8_t CTRL9_CMD_NOP           = 0x00;
static constexpr uint8_t CTRL9_CMD_RST_FIFO      = 0x04;
static constexpr uint8_t CTRL9_CMD_REQ_FIFO      = 0x05;
static constexpr uint8_t CTRL9_CMD_WOM           = 0x08;
static constexpr uint8_t CTRL9_CMD_CFG_TAP       = 0x0C;
static constexpr uint8_t CTRL9_CMD_CFG_PEDO      = 0x0D;
static constexpr uint8_t CTRL9_CMD_CFG_MOTION    = 0x0E;
static constexpr uint8_t CTRL9_CMD_RST_PEDO      = 0x0F;
static constexpr uint8_t CTRL9_CMD_ON_DEMAND_CAL = 0xA2;

static StaticSemaphore_t       s_qmi_mutex_buf;
static SemaphoreHandle_t       s_qmi_mutex       = NULL;
static portMUX_TYPE            s_qmi_spin        = portMUX_INITIALIZER_UNLOCKED;

static oe_imu_cfg_t            s_cfg             = OE_IMU_CFG_DEFAULT();
static float                   s_accel_scale_g   = 1.0f / 8192.0f;
static float                   s_gyro_scale_rads = (3.14159265f / 180.0f) / 64.0f;
// Bit 7 (0x80): STATUSINT CTRL9 handshake | Bit 6 (0x40): route motion interrupts to INT1
static uint8_t                 s_ctrl8_shadow    = 0xC0u;

static i2c_master_dev_handle_t s_dev             = NULL;
static oe_imu_mount_t          s_mount           = { true, false, false, false };

static std::atomic<bool>       s_present{false};
static std::atomic<bool>       s_active{true};
static bool                    s_wom_enabled     = false;
static float                   s_filt_ax         = 0.0f;
static float                   s_filt_ay         = 0.0f;
static float                   s_filt_az         = 1.0f;
static bool                    s_has_filt        = false;
static bool                    s_probed          = false;
static uint8_t                 s_rev_id          = 0;
static float                   s_cached_temp_c   = 25.0f;
static int64_t                 s_cached_temp_us  = 0;
static bool                    s_settled          = false;
static int64_t                 s_wake_ts_us       = 0;
static int64_t                 s_post_rail_ok_us  = 0; // 4*tau (~100 ms) of 6.65 Hz CTRL5 LPF after rail clears

static inline void mark_unsettled_locked(int64_t now_us) {
    s_settled         = false;
    s_wake_ts_us      = now_us;
    s_post_rail_ok_us = 0;
    s_has_filt        = false;
}

void oe_qmi8658_set_mount(const oe_imu_mount_t *mount) {
    if (!mount) return;
    portENTER_CRITICAL(&s_qmi_spin);
    s_mount = *mount;
    portEXIT_CRITICAL(&s_qmi_spin);
}

static esp_err_t write_reg(uint8_t reg, uint8_t val) {
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 15);
}

static esp_err_t write_regs(uint8_t start_reg, const uint8_t *vals, size_t len) {
    if (!vals || len == 0) return ESP_ERR_INVALID_ARG;
    for (size_t i = 0; i < len; ++i) {
        esp_err_t err = write_reg((uint8_t)(start_reg + i), vals[i]);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

static esp_err_t read_regs(uint8_t reg, uint8_t *dst, size_t len) {
    return i2c_master_transmit_receive(s_dev, &reg, 1, dst, len, 25);
}

// Execute a QMI8658 CTRL9 host command with full CmdDone handshake (QMI8658A §8.2).
// Caller MUST hold s_qmi_mutex AND oe_i2c_lock(). Fast-polls after 200 us; if slow, releases
// oe_i2c_lock() across vTaskDelay(1) (Q-I2C-SHARED). After writing CTRL9_CMD_NOP, waits until
// STATUSINT.bit7 clears to 0 so back-to-back CTRL9 commands never observe a stale CmdDone!
static esp_err_t ctrl9_exec(uint8_t cmd) {
    esp_err_t err = write_reg(REG_CTRL9, cmd);
    if (err != ESP_OK) return err;

    uint8_t st = 0;
    bool done = false;
    for (int fast = 0; fast < 4; ++fast) {
        esp_rom_delay_us(250);
        err = read_regs(REG_STATUSINT, &st, 1);
        if (err != ESP_OK) return err;
        if (st & 0x80u) {
            done = true;
            break;
        }
    }

    for (int i = 0; !done && i < 60; ++i) {
        oe_i2c_unlock();
        vTaskDelay(1);
        if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
        err = read_regs(REG_STATUSINT, &st, 1);
        if (err != ESP_OK) return err;
        if (st & 0x80u) {
            done = true;
            break;
        }
    }

    esp_err_t nop_err = write_reg(REG_CTRL9, CTRL9_CMD_NOP);
    if (!done) {
        ESP_LOGW(TAG, "CTRL9 cmd 0x%02X timeout (STATUSINT=0x%02X)", (unsigned)cmd, (unsigned)st);
        return ESP_ERR_TIMEOUT;
    }
    if (nop_err != ESP_OK) return nop_err;

    // Wait for QMI8658 internal MCU to clear STATUSINT.bit7 before returning
    for (int fast = 0; fast < 4; ++fast) {
        if (read_regs(REG_STATUSINT, &st, 1) == ESP_OK && !(st & 0x80u)) {
            return ESP_OK;
        }
        esp_rom_delay_us(150);
    }
    for (int i = 0; i < 6; ++i) {
        oe_i2c_unlock();
        vTaskDelay(1);
        if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
        if (read_regs(REG_STATUSINT, &st, 1) == ESP_OK && !(st & 0x80u)) {
            return ESP_OK;
        }
    }
    return ESP_OK;
}

esp_err_t oe_qmi8658_init(bool *out_present) {
    if (s_probed) {
        if (out_present) *out_present = s_present.load(std::memory_order_acquire);
        return ESP_OK;
    }
    if (!s_qmi_mutex) {
        s_qmi_mutex = xSemaphoreCreateMutexStatic(&s_qmi_mutex_buf);
        if (!s_qmi_mutex) return ESP_ERR_NO_MEM;
    }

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
        s_present.store(false, std::memory_order_release);
        s_probed = true;
        detach();
        if (out_present) *out_present = false;
        return ESP_OK;
    }

    // Soft reset, then configure auto-increment + INT1_EN + ±4g @ 250 Hz + ±512 dps @ 250 Hz + LPF
    write_reg(REG_RESET, 0xB0);
    oe_i2c_unlock();
    vTaskDelay(pdMS_TO_TICKS(25));

    if (!oe_i2c_lock(50)) {
        detach();
        if (out_present) *out_present = false;
        return ESP_ERR_TIMEOUT;
    }
    uint8_t rst_c1 = 0x20u;
    (void)read_regs(0x01u, &s_rev_id, 1);
    (void)read_regs(REG_CTRL1, &rst_c1, 1);
    // Clear bit 5 (BE=0 Little-Endian) and bit 0 (SensorDisable=0); set ADDR_AI(0x40) | INT1_EN(0x08)
    s_ctrl1_active = (uint8_t)(((rst_c1 & ~0x21u) | 0x48u));
    s_ctrl1_no_ai  = (uint8_t)(s_ctrl1_active & ~0x40u);

    err = write_reg(REG_CTRL1, s_ctrl1_active);
    if (err == ESP_OK) err = write_reg(REG_CTRL8, s_ctrl8_shadow); // STATUSINT handshake + INT1 routing
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0x15u);          // Accel ±4g, 250 Hz
    if (err == ESP_OK) err = write_reg(REG_CTRL3, 0x55u);          // Gyro ±512 dps, 250 Hz
    if (err == ESP_OK) err = write_reg(REG_CTRL5, 0x11u);          // Accel + Gyro hardware LPF enabled
    if (err == ESP_OK) err = write_reg(REG_CTRL7, 0x03u);          // Enable Accel + Gyro
    oe_i2c_unlock();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658 config write failed: %s", esp_err_to_name(err));
        detach();
        if (out_present) *out_present = false;
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(20)); // Allow initial conversion
    s_probed      = true;
    s_wom_enabled = false;
    const int64_t init_done_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_qmi_spin);
    mark_unsettled_locked(init_done_us);
    portEXIT_CRITICAL(&s_qmi_spin);
    s_active.store(true, std::memory_order_release);
    s_present.store(true, std::memory_order_release);

    ESP_LOGI(TAG, "QMI8658 6-axis IMU ready @ 0x%02X (WHO=0x%02X rev=0x%02X CTRL1=0x%02X, ±4g / ±512dps @ 250Hz)",
             QMI8658_ADDR, who, (unsigned)s_rev_id, (unsigned)s_ctrl1_active);
    if (out_present) *out_present = true;
    return ESP_OK;
}

bool oe_qmi8658_read(oe_imu_sample_t *out) {
    if (!out) return false;
    const bool pres = s_present.load(std::memory_order_acquire);
    const bool act  = s_active.load(std::memory_order_acquire);
    if (!pres || !s_dev || !act) {
        memset(out, 0, sizeof(*out));
        out->present = pres && act;
        out->az     = 1.0f;
        out->raw_az = 1.0f;
        return false;
    }

    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_qmi_spin);
    const bool settled_snap = s_settled;
    const bool elapsed_450  = (s_wake_ts_us > 0) && ((now_us - s_wake_ts_us) >= 450000LL);
    const bool refresh_temp = (s_cached_temp_us == 0) || ((now_us - s_cached_temp_us) > 250000LL);
    float temp_c            = s_cached_temp_c;
    portEXIT_CRITICAL(&s_qmi_spin);

    // Burst-read 12B AX_L..GZ_H (0x35..0x40) on 98%+ of 60-250 Hz frames (425 us), and fuse
    // TEMP_L..GZ_H (14B, 0x33..0x40) at 4 Hz (every 250 ms) so die temperature stays fresh for free!
    uint8_t buf[14];
    const uint8_t *raw = buf;
    if (!oe_i2c_lock(5)) {
        return false;
    }
    if (!settled_snap && !elapsed_450) {
        // During active post-wake warmup only (0 steady-state overhead), require STATUS0 aDA+gDA!
        uint8_t st0 = 0;
        if (read_regs(REG_STATUS0, &st0, 1) != ESP_OK || (st0 & 0x03u) != 0x03u) {
            oe_i2c_unlock();
            memset(out, 0, sizeof(*out));
            out->present = true;
            out->az      = 1.0f;
            out->raw_az  = 1.0f;
            out->temp_c  = temp_c;
            return false;
        }
    }
    esp_err_t err;
    if (refresh_temp) {
        err = read_regs(REG_TEMP_L, buf, 14);
        raw = buf + 2;
    } else {
        err = read_regs(REG_AX_L, buf, 12);
        raw = buf;
    }
    oe_i2c_unlock();
    if (err != ESP_OK) return false;

    int16_t rtemp = 0;
    if (refresh_temp) {
        rtemp = (int16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
        if (rtemp != INT16_MIN && rtemp != INT16_MAX) {
            temp_c = (float)rtemp * (1.0f / 256.0f);
        }
    }
    int16_t rax = (int16_t)((uint16_t)raw[0]  | ((uint16_t)raw[1]  << 8));
    int16_t ray = (int16_t)((uint16_t)raw[2]  | ((uint16_t)raw[3]  << 8));
    int16_t raz = (int16_t)((uint16_t)raw[4]  | ((uint16_t)raw[5]  << 8));
    int16_t rgx = (int16_t)((uint16_t)raw[6]  | ((uint16_t)raw[7]  << 8));
    int16_t rgy = (int16_t)((uint16_t)raw[8]  | ((uint16_t)raw[9]  << 8));
    int16_t rgz = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));

    // Guard post-wake / post-reset MEMS spin-up + 6.65 Hz hardware biquad LPF decay:
    // 1. While CTRL7=0x03 (Accel+Gyro) locks its Coriolis drive ring (~15-250 ms on QMI8658C),
    //    QMI8658 feeds 0x8000 (-4g) or 0x7FFF (+4g) into its CTRL5 (2.66%*250Hz = 6.65Hz, tau=24ms)
    //    biquad LPF!
    // 2. If >=450 ms already elapsed since CTRL7=0x03 write, both Coriolis lock and LPF decay are
    //    complete immediately on the first read; otherwise wait 100 ms (~4.2*tau) after rail clears!
    const bool all_rail =
        (rax == INT16_MIN && ray == INT16_MIN && raz == INT16_MIN) ||
        (rax == INT16_MAX && ray == INT16_MAX && raz == INT16_MAX);
    const bool any_rail =
        (rax == INT16_MIN || rax == INT16_MAX ||
         ray == INT16_MIN || ray == INT16_MAX ||
         raz == INT16_MIN || raz == INT16_MAX);

    portENTER_CRITICAL(&s_qmi_spin);
    const bool is_sentinel = all_rail || (!s_settled && (any_rail || (rax == 0 && ray == 0 && raz == 0)));
    bool settled_now = s_settled;
    if (!settled_now) {
        if (is_sentinel) {
            s_post_rail_ok_us = 0;
        } else if (elapsed_450) {
            s_settled   = true;
            settled_now = true;
        } else if (s_post_rail_ok_us == 0) {
            s_post_rail_ok_us = now_us + 100000LL;
        } else if (now_us >= s_post_rail_ok_us) {
            s_settled   = true;
            settled_now = true;
        }
    }
    const oe_imu_mount_t mount = s_mount;
    const float acc_scale      = s_accel_scale_g;
    const float gyr_scale      = s_gyro_scale_rads;
    if (refresh_temp && !is_sentinel && rtemp != INT16_MIN && rtemp != INT16_MAX) {
        s_cached_temp_c  = temp_c;
        s_cached_temp_us = now_us;
    }
    portEXIT_CRITICAL(&s_qmi_spin);

    if (is_sentinel || !settled_now) {
        memset(out, 0, sizeof(*out));
        out->present = true;
        out->az      = 1.0f;
        out->raw_az  = 1.0f;
        out->temp_c  = temp_c;
        return false;
    }

    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    oe_imu_apply_mount(&mount,
                       (float)rax * acc_scale,
                       (float)ray * acc_scale,
                       (float)raz * acc_scale,
                       &ax, &ay, &az);

    float fax, fay, faz;
    portENTER_CRITICAL(&s_qmi_spin);
    if (!s_has_filt) {
        s_filt_ax  = ax;
        s_filt_ay  = ay;
        s_filt_az  = az;
        s_has_filt = true;
    } else {
        s_filt_ax += (ax - s_filt_ax) * 0.28f;
        s_filt_ay += (ay - s_filt_ay) * 0.28f;
        s_filt_az += (az - s_filt_az) * 0.28f;
    }
    fax = s_filt_ax;
    fay = s_filt_ay;
    faz = s_filt_az;
    portEXIT_CRITICAL(&s_qmi_spin);

    float mag = sqrtf(ax * ax + ay * ay + az * az);
    float tx  = fax;
    float ty  = fay;
    if (tx < -1.0f) tx = -1.0f;
    if (tx >  1.0f) tx =  1.0f;
    if (ty < -1.0f) ty = -1.0f;
    if (ty >  1.0f) ty =  1.0f;

    float gx = 0.0f, gy = 0.0f, gz = 0.0f;
    oe_imu_apply_mount(&mount,
                       (float)rgx * gyr_scale,
                       (float)rgy * gyr_scale,
                       (float)rgz * gyr_scale,
                       &gx, &gy, &gz);
    const bool flip_handed = (mount.swap_xy ^ mount.invert_x ^ mount.invert_y ^ mount.invert_z);

    out->present = true;
    out->ax      = fax;
    out->ay      = fay;
    out->az      = faz;
    out->gx      = gx;
    out->gy      = gy;
    out->gz      = flip_handed ? -gz : gz;
    out->tilt_x  = tx;
    out->tilt_y  = ty;
    out->shake   = fabsf(mag - 1.0f);
    out->raw_ax  = ax;
    out->raw_ay  = ay;
    out->raw_az  = az;
    out->temp_c  = temp_c;
    return true;
}

bool oe_qmi8658_is_active(void) {
    return s_present.load(std::memory_order_acquire) && s_active.load(std::memory_order_acquire);
}

static esp_err_t apply_active_cfg_locked(const oe_imu_cfg_t *c, bool enable_sensors) {
    const uint8_t c2 = oe_qmi8658_ctrl2_encode(c->acc_range, c->acc_odr);
    const uint8_t c3 = oe_qmi8658_ctrl3_encode(c->gyr_range, c->gyr_odr);
    const uint8_t c5 = oe_qmi8658_ctrl5_encode(c->acc_lpf, c->gyr_lpf);
    const uint8_t c7 = (enable_sensors ? 0x03u : 0x00u) | (c->sync_sample ? 0x80u : 0x00u);
    esp_err_t err = write_reg(REG_CTRL1, s_ctrl1_active);
    if (err == ESP_OK) err = write_reg(REG_CTRL2, c2);
    if (err == ESP_OK) err = write_reg(REG_CTRL3, c3);
    if (err == ESP_OK) err = write_reg(REG_CTRL5, c5);
    if (err == ESP_OK) err = write_reg(REG_CTRL8, s_ctrl8_shadow);
    if (err == ESP_OK) err = write_reg(REG_CTRL7, c7);
    return err;
}

void oe_qmi8658_set_active(bool active) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(50)) != pdTRUE) return;
    if (s_active.load(std::memory_order_relaxed) == active && !s_wom_enabled) {
        xSemaphoreGive(s_qmi_mutex);
        return;
    }
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return;
    }
    esp_err_t err = ESP_OK;
    if (s_wom_enabled) {
        const uint8_t z2[2] = { 0x00u, 0x00u };
        err = write_reg(REG_CTRL7, 0x00u);
        if (err == ESP_OK) err = write_regs(REG_CAL1_L, z2, sizeof(z2));
        if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);
        if (err == ESP_OK) err = apply_active_cfg_locked(&s_cfg, active);
    } else {
        uint8_t c7 = (active ? 0x03u : 0x00u) | (s_cfg.sync_sample ? 0x80u : 0x00u);
        err = write_reg(REG_CTRL7, c7);
    }
    oe_i2c_unlock();
    if (err == ESP_OK) {
        s_wom_enabled = false;
        s_active.store(active, std::memory_order_release);
        if (active) {
            const int64_t t_now = esp_timer_get_time();
            portENTER_CRITICAL(&s_qmi_spin);
            mark_unsettled_locked(t_now);
            portEXIT_CRITICAL(&s_qmi_spin);
        }
        ESP_LOGI(TAG, "QMI8658 IMU -> %s", active ? "ACTIVE" : "STANDBY (<15uA)");
    }
    xSemaphoreGive(s_qmi_mutex);
}

esp_err_t oe_qmi8658_read_temp_c(float *out_c) {
    if (!out_c) return ESP_ERR_INVALID_ARG;
    if (!s_present.load(std::memory_order_acquire) || !s_dev) return ESP_ERR_INVALID_STATE;

    // Fast path: return coherent cached die temperature within 250 ms with 0 I2C bus traffic!
    const int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_qmi_spin);
    const int64_t age_us = now_us - s_cached_temp_us;
    const float   cached = s_cached_temp_c;
    const int64_t ts     = s_cached_temp_us;
    portEXIT_CRITICAL(&s_qmi_spin);
    if (ts > 0 && age_us >= 0 && age_us <= 250000LL && s_active.load(std::memory_order_relaxed)) {
        *out_c = cached;
        return ESP_OK;
    }

    int16_t raw = INT16_MIN;
    esp_err_t err = ESP_OK;
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (!oe_i2c_lock(15)) return ESP_ERR_TIMEOUT;
        uint8_t buf[2] = {0};
        err = read_regs(REG_TEMP_L, buf, sizeof(buf));
        oe_i2c_unlock();
        if (err != ESP_OK) return err;
        raw = (int16_t)((uint16_t)buf[0] | ((uint16_t)buf[1] << 8));
        if (raw != INT16_MIN) break;
        if (ts > 0) {
            *out_c = cached;
            return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    if (raw == INT16_MIN) return ESP_ERR_INVALID_RESPONSE;

    float tc = (float)raw * (1.0f / 256.0f);
    portENTER_CRITICAL(&s_qmi_spin);
    s_cached_temp_c  = tc;
    s_cached_temp_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_qmi_spin);
    *out_c = tc;
    return ESP_OK;
}

esp_err_t oe_qmi8658_enable_wom(uint16_t threshold_mg, uint8_t blanking_samples) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    uint8_t thr    = oe_qmi8658_wom_mg_to_reg(threshold_mg);
    uint8_t cal1_h = (uint8_t)(blanking_samples & 0x3Fu);
    const uint8_t cal[2] = { thr, cal1_h };

    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CTRL1, s_ctrl1_active);
    if (err == ESP_OK) err = write_reg(REG_CTRL8, s_ctrl8_shadow);
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0x1Du);     // Accel ±4g @ 21 Hz low-power
    if (err == ESP_OK) err = write_regs(REG_CAL1_L, cal, sizeof(cal));
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);
    if (err == ESP_OK) err = write_reg(REG_CTRL7, 0x01u);     // Accel-only low-power mode
    oe_i2c_unlock();

    if (err == ESP_OK) {
        s_active.store(false, std::memory_order_release);
        s_wom_enabled = true;
        ESP_LOGI(TAG, "QMI8658 WoM enabled (thr=%u mg, blank=%u)", thr, (unsigned)cal1_h);
    }
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_disable_wom(void) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    const uint8_t z2[2] = { 0x00u, 0x00u };
    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_regs(REG_CAL1_L, z2, sizeof(z2));
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_WOM);
    if (err == ESP_OK) err = apply_active_cfg_locked(&s_cfg, true);
    oe_i2c_unlock();

    if (err == ESP_OK) {
        s_wom_enabled = false;
        const int64_t t_now = esp_timer_get_time();
        portENTER_CRITICAL(&s_qmi_spin);
        mark_unsettled_locked(t_now);
        portEXIT_CRITICAL(&s_qmi_spin);
        s_active.store(true, std::memory_order_release);
        ESP_LOGI(TAG, "QMI8658 WoM disabled -> ACTIVE");
    }
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_fifo_enable(uint8_t watermark) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    const uint8_t fcfg[2] = { watermark, 0x0Eu }; // FIFO_WTM_TH + FIFO_CTRL (128 samples, Stream)
    esp_err_t err = write_regs(REG_FIFO_WTM_TH, fcfg, sizeof(fcfg));
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_RST_FIFO);
    oe_i2c_unlock();
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_fifo_read(oe_imu_raw_sample_t *dst, size_t max_samples, size_t *out_count) {
    if (!dst || !out_count) return ESP_ERR_INVALID_ARG;
    *out_count = 0;
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (!s_active.load(std::memory_order_acquire)) return ESP_ERR_INVALID_STATE;
    if (max_samples == 0) return ESP_OK;

    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (s_cfg.acc_odr != s_cfg.gyr_odr) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_INVALID_STATE;
    }
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    // Datasheet §16.1: latch FIFO_RD_MODE via REQ_FIFO FIRST so FIFO_SMPL cannot tear mid-read!
    esp_err_t err = ctrl9_exec(CTRL9_CMD_REQ_FIFO);
    if (err != ESP_OK) {
        oe_i2c_unlock();
        xSemaphoreGive(s_qmi_mutex);
        return err;
    }

    uint8_t meta[2] = {0};
    err = read_regs(REG_FIFO_SMPL, meta, sizeof(meta));
    if (err != ESP_OK) {
        (void)write_reg(REG_FIFO_CTRL, 0x0Eu);
        oe_i2c_unlock();
        xSemaphoreGive(s_qmi_mutex);
        return err;
    }

    uint16_t fifo_words   = (uint16_t)meta[0] | (uint16_t)(((uint16_t)(meta[1] & 0x03u)) << 8);
    size_t   avail_frames = ((size_t)fifo_words * 2u) / 12u;
    size_t   to_read      = avail_frames < max_samples ? avail_frames : max_samples;

    if (to_read > 0) {
        // CRITICAL (QMI8658A §16.1): disable CTRL1.ADDR_AI before multi-byte burst reads from
        // REG_FIFO_DATA (0x17), otherwise the address pointer walks into 0x18..0x22!
        err = write_reg(REG_CTRL1, s_ctrl1_no_ai);
        portENTER_CRITICAL(&s_qmi_spin);
        const oe_imu_mount_t mount = s_mount;
        const float acc_scale      = s_accel_scale_g;
        const float gyr_scale      = s_gyro_scale_rads;
        portEXIT_CRITICAL(&s_qmi_spin);
        const bool flip_handed = (mount.swap_xy ^ mount.invert_x ^ mount.invert_y ^ mount.invert_z);

        uint8_t chunk_buf[16 * 12];
        size_t read_ok = 0;
        while (err == ESP_OK && read_ok < to_read) {
            size_t batch = to_read - read_ok;
            if (batch > 16u) batch = 16u;
            err = read_regs(REG_FIFO_DATA, chunk_buf, batch * 12u);
            if (err != ESP_OK) break;

            for (size_t k = 0; k < batch; ++k) {
                const uint8_t *raw = chunk_buf + k * 12u;
                int16_t rax = (int16_t)((uint16_t)raw[0]  | ((uint16_t)raw[1]  << 8));
                int16_t ray = (int16_t)((uint16_t)raw[2]  | ((uint16_t)raw[3]  << 8));
                int16_t raz = (int16_t)((uint16_t)raw[4]  | ((uint16_t)raw[5]  << 8));
                int16_t rgx = (int16_t)((uint16_t)raw[6]  | ((uint16_t)raw[7]  << 8));
                int16_t rgy = (int16_t)((uint16_t)raw[8]  | ((uint16_t)raw[9]  << 8));
                int16_t rgz = (int16_t)((uint16_t)raw[10] | ((uint16_t)raw[11] << 8));

                size_t idx = read_ok + k;
                oe_imu_apply_mount(&mount,
                                   (float)rax * acc_scale,
                                   (float)ray * acc_scale,
                                   (float)raz * acc_scale,
                                   &dst[idx].ax, &dst[idx].ay, &dst[idx].az);
                float fgx = 0.0f, fgy = 0.0f, fgz = 0.0f;
                oe_imu_apply_mount(&mount,
                                   (float)rgx * gyr_scale,
                                   (float)rgy * gyr_scale,
                                   (float)rgz * gyr_scale,
                                   &fgx, &fgy, &fgz);
                dst[idx].gx = fgx;
                dst[idx].gy = fgy;
                dst[idx].gz = flip_handed ? -fgz : fgz;
            }
            read_ok += batch;
        }
        *out_count = read_ok;
        // Guaranteed restore of ADDR_AI=1
        (void)write_reg(REG_CTRL1, s_ctrl1_active);
    }

    // Exit FIFO_RD_MODE; if unread frames remained in FIFO, reset FIFO pointers cleanly
    (void)write_reg(REG_FIFO_CTRL, 0x0Eu);
    if (avail_frames > to_read) {
        (void)ctrl9_exec(CTRL9_CMD_RST_FIFO);
    }
    oe_i2c_unlock();
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_fifo_disable(void) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = write_reg(REG_FIFO_CTRL, 0x00u); // Bypass mode
    oe_i2c_unlock();
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_configure(const oe_imu_cfg_t *cfg) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = apply_active_cfg_locked(cfg, s_active.load(std::memory_order_relaxed));
    oe_i2c_unlock();
    if (err == ESP_OK) {
        s_cfg = *cfg;
        portENTER_CRITICAL(&s_qmi_spin);
        s_accel_scale_g   = oe_qmi8658_accel_scale_g(cfg->acc_range);
        s_gyro_scale_rads = oe_qmi8658_gyro_scale_rads(cfg->gyr_range);
        s_has_filt        = false;
        portEXIT_CRITICAL(&s_qmi_spin);
    }
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

void oe_qmi8658_get_config(oe_imu_cfg_t *out) {
    if (!out) return;
    if (s_qmi_mutex && xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
        *out = s_cfg;
        xSemaphoreGive(s_qmi_mutex);
    } else {
        *out = s_cfg;
    }
}

esp_err_t oe_qmi8658_pedometer_enable(void) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    // Burst 8 contiguous CAL1_L..CAL4_H bytes per param set (2 bursts instead of 16 writes!)
    static const uint8_t k_pedo_p1[8] = { 50u, 0u, 200u, 0u, 100u, 0u, 200u, 0x01u };
    static const uint8_t k_pedo_p2[8] = { 20u, 0u,   8u, 0u,   0u, 4u,   0u, 0x02u };
    esp_err_t err = write_regs(REG_CAL1_L, k_pedo_p1, sizeof(k_pedo_p1));
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_CFG_PEDO);
    if (err == ESP_OK) err = write_regs(REG_CAL1_L, k_pedo_p2, sizeof(k_pedo_p2));
    if (err == ESP_OK) err = ctrl9_exec(CTRL9_CMD_CFG_PEDO);
    if (err == ESP_OK) {
        uint8_t next = (uint8_t)(s_ctrl8_shadow | 0x10u);
        err = write_reg(REG_CTRL8, next);
        if (err == ESP_OK) s_ctrl8_shadow = next;
    }
    oe_i2c_unlock();
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_pedometer_disable(void) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }
    uint8_t next = (uint8_t)(s_ctrl8_shadow & ~0x10u);
    esp_err_t err = write_reg(REG_CTRL8, next);
    if (err == ESP_OK) s_ctrl8_shadow = next;
    oe_i2c_unlock();
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_pedometer_get_steps(uint32_t *out_steps) {
    if (!out_steps) return ESP_ERR_INVALID_ARG;
    *out_steps = 0;
    if (!s_present.load(std::memory_order_acquire) || !s_dev) return ESP_ERR_INVALID_STATE;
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
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = ctrl9_exec(CTRL9_CMD_RST_PEDO);
    oe_i2c_unlock();
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_enable_tap(bool enable) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = ESP_OK;
    if (enable) {
        static const uint8_t k_tap_cal[8] = { 20u, 0x02u, 50u, 0xFAu, 12u, 60u, 30u, 0x01u };
        err = write_regs(REG_CAL1_L, k_tap_cal, sizeof(k_tap_cal));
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
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_enable_motion(bool any_motion, bool no_motion, bool sig_motion) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(50)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = ESP_OK;
    if (any_motion || no_motion || sig_motion) {
        static const uint8_t k_mot_cal[8] = { 3u, 3u, 3u, 2u, 2u, 2u, 0x77u, 0x01u };
        err = write_regs(REG_CAL1_L, k_mot_cal, sizeof(k_mot_cal));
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
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_poll_motion_events(oe_imu_motion_events_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_present.load(std::memory_order_acquire) || !s_dev) return ESP_ERR_INVALID_STATE;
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

// Wait for STATUSINT bit 0 (Avail == want_one) without holding oe_i2c_lock across vTaskDelay
static esp_err_t wait_st_avail(bool want_one, int max_ms) {
    int elapsed = 0;
    while (elapsed < max_ms) {
        if (oe_i2c_lock(50)) {
            uint8_t st = 0;
            esp_err_t err = read_regs(REG_STATUSINT, &st, 1);
            oe_i2c_unlock();
            if (err != ESP_OK) return err;
            bool avail = (st & 0x01u) != 0u;
            if (avail == want_one) return ESP_OK;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
        elapsed += 10;
    }
    return ESP_ERR_TIMEOUT;
}

esp_err_t oe_qmi8658_self_test(oe_imu_selftest_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return ESP_ERR_TIMEOUT;

    const bool was_active = s_active.load(std::memory_order_relaxed);

    // 1. Accel self-test per QMI8658A datasheet §12:
    //    CTRL7=0x00 -> CTRL2=aST(0x80)|±8g|1000Hz (0xA3) -> wait STATUSINT.bit0==1 ->
    //    CTRL2=0x00 -> wait STATUSINT.bit0==0 -> read dVX_L..dVZ_H (0x51..0x56, Q5.11 = 0.5mg/LSB)
    if (!oe_i2c_lock(100)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CTRL2, 0xA3u);
    oe_i2c_unlock();

    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(15));
        (void)wait_st_avail(true, 100);
        if (oe_i2c_lock(100)) {
            err = write_reg(REG_CTRL2, 0x00u);
            oe_i2c_unlock();
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }
    if (err == ESP_OK) {
        (void)wait_st_avail(false, 50);
        if (oe_i2c_lock(100)) {
            uint8_t raw[6] = {0};
            err = read_regs(REG_DVX_L, raw, sizeof(raw));
            oe_i2c_unlock();
            if (err == ESP_OK) {
                bool ok = true;
                for (int i = 0; i < 3; i++) {
                    int16_t dv = (int16_t)((uint16_t)raw[i * 2] | ((uint16_t)raw[i * 2 + 1] << 8));
                    float mg = (float)dv * 0.5f;
                    out->accel_delta_mg[i] = mg;
                    if (fabsf(mg) < 200.0f) ok = false;
                }
                out->accel_pass = ok;
            }
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }

    // 2. Gyro self-test per QMI8658A datasheet §12:
    //    MEMS Coriolis drive ring needs ~150-300 ms from cold power-down until STATUSINT.bit0==1!
    //    CTRL3 = gST(0x80) (0x80..0xE3) -> wait STATUSINT.bit0==1 -> CTRL3=0x00 ->
    //    wait STATUSINT.bit0==0 -> read dVX_L..dVZ_H (0x51..0x56, Q12.4 = 1/16 dps/LSB, >300 dps)
    if (err == ESP_OK) {
        if (oe_i2c_lock(100)) {
            err = write_reg(REG_CTRL3, 0x80u);
            oe_i2c_unlock();
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }
    if (err == ESP_OK) {
        vTaskDelay(pdMS_TO_TICKS(150));
        (void)wait_st_avail(true, 300);
        if (oe_i2c_lock(100)) {
            err = write_reg(REG_CTRL3, 0x00u);
            oe_i2c_unlock();
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }
    if (err == ESP_OK) {
        (void)wait_st_avail(false, 50);
        if (oe_i2c_lock(100)) {
            uint8_t raw[6] = {0};
            err = read_regs(REG_DVX_L, raw, sizeof(raw));
            oe_i2c_unlock();
            if (err == ESP_OK) {
                bool ok = true;
                for (int i = 0; i < 3; i++) {
                    int16_t dv = (int16_t)((uint16_t)raw[i * 2] | ((uint16_t)raw[i * 2 + 1] << 8));
                    float dps = (float)dv * 0.0625f;
                    out->gyro_delta_dps[i] = dps;
                    if (fabsf(dps) < 300.0f) ok = false;
                }
                out->gyro_pass = ok;
                if (!ok) {
                    ESP_LOGW(TAG, "Gyro ST delta below 300 dps: [%.1f, %.1f, %.1f]",
                             (double)out->gyro_delta_dps[0],
                             (double)out->gyro_delta_dps[1],
                             (double)out->gyro_delta_dps[2]);
                }
            }
        } else {
            err = ESP_ERR_TIMEOUT;
        }
    }

    // Guaranteed hardware state restoration: soft-reset QMI8658 after aST/gST so internal
    // self-test bias/ASIC state never lingers into subsequent WoM, CTRL9, or sensor reads!
    // CRITICAL: QMI8658C (rev >= 0x7B) requires t0 = 150 ms after REG_RESET=0xB0 before accepting
    // CTRL register writes; QMI8658A requires 25 ms.
    if (oe_i2c_lock(500)) {
        (void)write_reg(REG_RESET, 0xB0u);
        oe_i2c_unlock();
        vTaskDelay(pdMS_TO_TICKS((s_rev_id >= 0x7Bu) ? 150 : 25));
    }
    if (oe_i2c_lock(500)) {
        if (apply_active_cfg_locked(&s_cfg, was_active) == ESP_OK) {
            s_wom_enabled = false;
            const int64_t t_now = esp_timer_get_time();
            portENTER_CRITICAL(&s_qmi_spin);
            mark_unsettled_locked(t_now);
            portEXIT_CRITICAL(&s_qmi_spin);
        } else {
            s_active.store(false, std::memory_order_release);
        }
        oe_i2c_unlock();
    } else {
        s_active.store(false, std::memory_order_release);
    }
    if (was_active) {
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    xSemaphoreGive(s_qmi_mutex);
    return err;
}

esp_err_t oe_qmi8658_calibrate(uint8_t *out_cod_status) {
    if (!s_present.load(std::memory_order_acquire) || !s_dev || !s_qmi_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_qmi_mutex, pdMS_TO_TICKS(200)) != pdTRUE) return ESP_ERR_TIMEOUT;

    const bool was_active = s_active.load(std::memory_order_relaxed);
    if (!oe_i2c_lock(100)) {
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t err = write_reg(REG_CTRL7, 0x00u);
    if (err == ESP_OK) err = write_reg(REG_CTRL9, CTRL9_CMD_ON_DEMAND_CAL);
    oe_i2c_unlock();
    if (err != ESP_OK) {
        if (oe_i2c_lock(200)) {
            (void)apply_active_cfg_locked(&s_cfg, was_active);
            oe_i2c_unlock();
        }
        xSemaphoreGive(s_qmi_mutex);
        return err;
    }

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

    uint8_t cod = 0xFFu;
    if (oe_i2c_lock(500)) {
        (void)write_reg(REG_CTRL9, CTRL9_CMD_NOP);
        if (done) err = read_regs(REG_COD_STATUS, &cod, 1);
        if (apply_active_cfg_locked(&s_cfg, was_active) == ESP_OK) {
            s_wom_enabled = false;
            const int64_t t_now = esp_timer_get_time();
            portENTER_CRITICAL(&s_qmi_spin);
            mark_unsettled_locked(t_now);
            portEXIT_CRITICAL(&s_qmi_spin);
        } else {
            s_active.store(false, std::memory_order_release);
        }
        oe_i2c_unlock();
    } else {
        s_active.store(false, std::memory_order_release);
        xSemaphoreGive(s_qmi_mutex);
        return ESP_ERR_TIMEOUT;
    }

    xSemaphoreGive(s_qmi_mutex);
    if (out_cod_status) *out_cod_status = cod;
    if (!done) return ESP_ERR_TIMEOUT;
    return (err == ESP_OK && cod == 0x00u) ? ESP_OK : ESP_FAIL;
}
