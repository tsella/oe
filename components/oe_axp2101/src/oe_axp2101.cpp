// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_axp2101.h"
#include "oe_i2c_bus.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "oe_axp2101";

static i2c_master_dev_handle_t s_axp_dev        = NULL;
static bool                    s_present        = false;
static oe_pmic_status_t        s_last_pmic      = { 0, 0, false, false, false };
static oe_pmic_telemetry_t     s_last_telemetry = { 0, 0, 0, 0.0f, 0, false, false, false };

esp_err_t oe_axp2101_init(uint8_t i2c_addr) {
    if (s_present) return ESP_OK;
    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(500)) return ESP_ERR_TIMEOUT;

    i2c_device_config_t axp_cfg = {};
    axp_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    axp_cfg.device_address  = i2c_addr;
    axp_cfg.scl_speed_hz    = 400000;
    esp_err_t err = i2c_master_bus_add_device(bus, &axp_cfg, &s_axp_dev);
    if (err != ESP_OK) {
        oe_i2c_unlock();
        return err;
    }

    uint8_t ldo_en = 0;
    err = oe_i2c_read_regs(s_axp_dev, 0x90, &ldo_en, 1);
    if (err != ESP_OK) {
        i2c_master_bus_rm_device(s_axp_dev);
        s_axp_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    // INV-B1: Power 3.3V peripheral rails (ALDO1/ALDO2) + ADCs + fuel gauge before downstream probes
    oe_i2c_write_reg(s_axp_dev, 0x92, 0x1C); // ALDO1 = 3.3V
    oe_i2c_write_reg(s_axp_dev, 0x93, 0x1C); // ALDO2 = 3.3V
    oe_i2c_write_reg(s_axp_dev, 0x90, (uint8_t)(ldo_en | 0x0F));
    oe_i2c_write_reg(s_axp_dev, 0x30, 0x3F); // ADC channels on
    oe_i2c_write_reg(s_axp_dev, 0x68, 0x01); // Fuel gauge / batt detect
    oe_i2c_unlock();

    vTaskDelay(pdMS_TO_TICKS(25));
    s_present = true;
    ESP_LOGI(TAG, "AXP2101 ready @ 0x%02X (LDO0=0x%02X -> 0x%02X)", i2c_addr, ldo_en, ldo_en | 0x0F);
    return ESP_OK;
}

bool oe_axp2101_is_present(void) { return s_present; }

void oe_pmic_read_status(oe_pmic_status_t *out) {
    if (!out) return;
    if (!oe_i2c_lock(30)) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = s_last_pmic;
    if (!s_axp_dev) {
        oe_i2c_unlock();
        return;
    }
    uint8_t st0 = 0, st1 = 0, soc = 0;
    if (oe_i2c_read_regs(s_axp_dev, 0x00, &st0, 1) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0x01, &st1, 1) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0xA4, &soc, 1) == ESP_OK) {
        oe_pmic_status_t cur = s_last_pmic;
        cur.usb_plugged = ((st0 & 0x20) != 0) || ((st0 & 0x01) != 0);
        cur.charging    = (((st1 >> 5) & 0x03) == 1);
        uint8_t vbuf[2] = {0};
        if (oe_i2c_read_regs(s_axp_dev, 0x34, vbuf, 2) == ESP_OK) {
            cur.batt_mv = ((vbuf[0] & 0x3F) << 8) | vbuf[1];
        }
        if (soc <= 100 && (st0 & 0x08)) {
            cur.batt_percent = (int)soc;
        } else if (cur.batt_mv >= 3200 && cur.batt_mv <= 4300) {
            int est = (cur.batt_mv - 3300) * 100 / 850;
            cur.batt_percent = est < 0 ? 0 : (est > 100 ? 100 : est);
        }
        cur.valid   = true;
        s_last_pmic = cur;
        *out        = cur;
    }
    oe_i2c_unlock();
}

void oe_pmic_read_telemetry(oe_pmic_telemetry_t *out) {
    if (!out) return;
    if (!oe_i2c_lock(30)) {
        memset(out, 0, sizeof(*out));
        return;
    }
    *out = s_last_telemetry;
    if (!s_axp_dev) {
        oe_i2c_unlock();
        return;
    }

    uint8_t st0 = 0, st1 = 0, soc = 0;
    uint8_t adc[10] = {0}; // 0x34..0x3D: VBAT, TS, VBUS, VSYS, TDIE
    if (oe_i2c_read_regs(s_axp_dev, 0x00, &st0, 1) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0x01, &st1, 1) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0xA4, &soc, 1) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0x34, adc, sizeof(adc)) == ESP_OK) {
        oe_pmic_telemetry_t cur = s_last_telemetry;
        cur.usb_plugged = ((st0 & 0x20) != 0) || ((st0 & 0x01) != 0);
        cur.charging    = (((st1 >> 5) & 0x03) == 1);
        cur.batt_mv     = ((adc[0] & 0x3F) << 8) | adc[1];
        cur.vbus_mv     = ((adc[4] & 0x3F) << 8) | adc[5];
        cur.vsys_mv     = ((adc[6] & 0x3F) << 8) | adc[7];
        uint16_t tdie   = (uint16_t)(((adc[8] & 0x3F) << 8) | adc[9]);
        cur.die_temp_c  = 22.0f + (7274.0f - (float)tdie) / 20.0f;

        if (soc <= 100 && (st0 & 0x08)) {
            cur.batt_percent = (int)soc;
        } else if (cur.batt_mv >= 3200 && cur.batt_mv <= 4300) {
            int est = (cur.batt_mv - 3300) * 100 / 850;
            cur.batt_percent = est < 0 ? 0 : (est > 100 ? 100 : est);
        }
        cur.valid        = true;
        s_last_telemetry = cur;

        s_last_pmic.batt_percent = cur.batt_percent;
        s_last_pmic.batt_mv      = cur.batt_mv;
        s_last_pmic.usb_plugged  = cur.usb_plugged;
        s_last_pmic.charging     = cur.charging;
        s_last_pmic.valid        = true;

        *out = cur;
    }
    oe_i2c_unlock();
}

esp_err_t oe_pmic_set_charge_current_ma(uint16_t ma) {
    if (ma > 500u) return ESP_ERR_INVALID_ARG;
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x62, &cur, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)((cur & 0xE0u) | (oe_axp2101_ichg_ma_to_reg(ma) & 0x1Fu));
        err = oe_i2c_write_reg(s_axp_dev, 0x62, val);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_set_charge_voltage_mv(uint16_t mv) {
    if (mv > 4200u) return ESP_ERR_INVALID_ARG;
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x64, &cur, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)((cur & 0xF8u) | (oe_axp2101_vchg_mv_to_reg(mv) & 0x07u));
        err = oe_i2c_write_reg(s_axp_dev, 0x64, val);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_poll_irq(oe_pmic_irq_events_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t st[3] = {0};
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x48, st, sizeof(st));
    if (err == ESP_OK) {
        if (st[0] || st[1] || st[2]) {
            uint8_t clr[4] = { 0x48, st[0], st[1], st[2] };
            i2c_master_transmit(s_axp_dev, clr, sizeof(clr), 40);
        }
        *out = oe_axp2101_decode_irq(st[0], st[1], st[2]);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_power_off(void) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(50)) return ESP_ERR_TIMEOUT;
    uint8_t cfg = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x10, &cfg, 1);
    if (err == ESP_OK) {
        err = oe_i2c_write_reg(s_axp_dev, 0x10, (uint8_t)(cfg | 0x01u));
    }
    oe_i2c_unlock();
    return err;
}
