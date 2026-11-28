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
static portMUX_TYPE            s_cache_mux      = portMUX_INITIALIZER_UNLOCKED;
static oe_pmic_status_t        s_last_pmic      = { 0, 0, false, false, false };
static oe_pmic_telemetry_t     s_last_telemetry = { 0, 0, 0, 0, 0.0f, 0, false, false, false };

esp_err_t oe_axp2101_init(uint8_t i2c_addr) {
    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(500)) return ESP_ERR_TIMEOUT;
    if (s_present) {
        oe_i2c_unlock();
        return ESP_OK;
    }

    i2c_device_config_t axp_cfg = {};
    axp_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    axp_cfg.device_address  = i2c_addr;
    axp_cfg.scl_speed_hz    = 400000;
    esp_err_t err = i2c_master_bus_add_device(bus, &axp_cfg, &s_axp_dev);
    if (err != ESP_OK) {
        s_axp_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    uint8_t ldo_en = 0;
    uint8_t ts_cfg = 0;
    // INV-B1 / Q-RAILS-NEVER: Power ALDO1/ALDO2 (3.3V) in one burst; NEVER touch ALDO4 or BLDO1!
    const uint8_t aldo12_3v3[3] = { 0x92u, 0x1Cu, 0x1Cu };
    err = oe_i2c_read_regs(s_axp_dev, 0x90, &ldo_en, 1);
    if (err == ESP_OK) {
        err = i2c_master_transmit(s_axp_dev, aldo12_3v3, sizeof(aldo12_3v3), 40);
    }
    if (err == ESP_OK) {
        err = oe_i2c_write_reg(s_axp_dev, 0x90, (uint8_t)(ldo_en | 0x0Fu));
    }
    if (err == ESP_OK) {
        err = oe_i2c_write_reg(s_axp_dev, 0x30, 0x3Fu); // ADC channels on
    }
    if (err == ESP_OK) {
        err = oe_i2c_write_reg(s_axp_dev, 0x68, 0x01u); // Fuel gauge / batt detect
    }
    if (err == ESP_OK) {
        err = oe_i2c_read_regs(s_axp_dev, 0x50, &ts_cfg, 1);
    }
    if (err == ESP_OK && (ts_cfg & 0x10u) == 0u) {
        // ts_chg_affect = 1 so floating TS pin on 2-pin MX1.25 LiPo never blocks charging
        err = oe_i2c_write_reg(s_axp_dev, 0x50, (uint8_t)(ts_cfg | 0x10u));
    }
    if (err != ESP_OK) {
        i2c_master_bus_rm_device(s_axp_dev);
        s_axp_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    s_present = true;
    oe_i2c_unlock();

    vTaskDelay(pdMS_TO_TICKS(25));
    ESP_LOGI(TAG, "AXP2101 ready @ 0x%02X (LDO0=0x%02X -> 0x%02X)", i2c_addr, ldo_en, ldo_en | 0x0Fu);
    return ESP_OK;
}

bool oe_axp2101_is_present(void) { return s_present; }

void oe_pmic_read_status(oe_pmic_status_t *out) {
    if (!out) return;
    oe_pmic_status_t cached;
    portENTER_CRITICAL(&s_cache_mux);
    cached = s_last_pmic;
    portEXIT_CRITICAL(&s_cache_mux);
    *out = cached;

    if (!s_axp_dev || !oe_i2c_lock(30)) {
        return;
    }
    if (!s_axp_dev) {
        oe_i2c_unlock();
        return;
    }

    uint8_t st[2]   = {0};
    uint8_t vbuf[2] = {0};
    uint8_t soc     = 0;
    if (oe_i2c_read_regs(s_axp_dev, 0x00, st, sizeof(st)) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0x34, vbuf, sizeof(vbuf)) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0xA4, &soc, 1) == ESP_OK) {
        oe_pmic_status_t cur = cached;
        cur.usb_plugged = (st[0] & 0x20u) != 0u;
        cur.charging    = (((st[1] >> 5) & 0x03u) == 1u);
        int raw_vbat_mv = ((vbuf[0] & 0x3Fu) << 8) | vbuf[1];
        if ((st[0] & 0x08u) == 0u) {
            cur.batt_mv      = 0;
            cur.batt_percent = 0;
        } else {
            cur.batt_mv = raw_vbat_mv;
            if (soc <= 100u) {
                cur.batt_percent = (int)soc;
            } else {
                int est = (cur.batt_mv - 3300) * 100 / 850;
                cur.batt_percent = est < 0 ? 0 : (est > 100 ? 100 : est);
            }
        }
        cur.valid = true;
        portENTER_CRITICAL(&s_cache_mux);
        s_last_pmic = cur;
        portEXIT_CRITICAL(&s_cache_mux);
        *out = cur;
    }
    oe_i2c_unlock();
}

void oe_pmic_read_telemetry(oe_pmic_telemetry_t *out) {
    if (!out) return;
    oe_pmic_telemetry_t cached;
    portENTER_CRITICAL(&s_cache_mux);
    cached = s_last_telemetry;
    portEXIT_CRITICAL(&s_cache_mux);
    *out = cached;

    if (!s_axp_dev || !oe_i2c_lock(30)) {
        return;
    }
    if (!s_axp_dev) {
        oe_i2c_unlock();
        return;
    }

    uint8_t st[2]   = {0};
    uint8_t adc[10] = {0}; // 0x34..0x3D: VBAT, TS, VBUS, VSYS, TDIE
    uint8_t soc     = 0;
    if (oe_i2c_read_regs(s_axp_dev, 0x00, st, sizeof(st)) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0x34, adc, sizeof(adc)) == ESP_OK &&
        oe_i2c_read_regs(s_axp_dev, 0xA4, &soc, 1) == ESP_OK) {
        oe_pmic_telemetry_t cur = cached;
        cur.usb_plugged = (st[0] & 0x20u) != 0u;
        cur.charging    = (((st[1] >> 5) & 0x03u) == 1u);
        int raw_vbat_mv = ((adc[0] & 0x3Fu) << 8) | adc[1];
        cur.ts_mv       = (((adc[2] & 0x3Fu) << 8) | adc[3]) / 2; // 0.5 mV/LSB
        cur.vbus_mv     = ((adc[4] & 0x3Fu) << 8) | adc[5];
        cur.vsys_mv     = ((adc[6] & 0x3Fu) << 8) | adc[7];
        uint16_t tdie   = (uint16_t)(((adc[8] & 0x3Fu) << 8) | adc[9]);
        cur.die_temp_c  = 22.0f + (7274.0f - (float)tdie) / 20.0f;

        if ((st[0] & 0x08u) == 0u) {
            cur.batt_mv      = 0;
            cur.batt_percent = 0;
        } else {
            cur.batt_mv = raw_vbat_mv;
            if (soc <= 100u) {
                cur.batt_percent = (int)soc;
            } else {
                int est = (cur.batt_mv - 3300) * 100 / 850;
                cur.batt_percent = est < 0 ? 0 : (est > 100 ? 100 : est);
            }
        }
        cur.valid = true;

        portENTER_CRITICAL(&s_cache_mux);
        s_last_telemetry         = cur;
        s_last_pmic.batt_percent = cur.batt_percent;
        s_last_pmic.batt_mv      = cur.batt_mv;
        s_last_pmic.usb_plugged  = cur.usb_plugged;
        s_last_pmic.charging     = cur.charging;
        s_last_pmic.valid        = true;
        portEXIT_CRITICAL(&s_cache_mux);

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
        if (val != cur) {
            err = oe_i2c_write_reg(s_axp_dev, 0x62, val);
        }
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
        if (val != cur) {
            err = oe_i2c_write_reg(s_axp_dev, 0x64, val);
        }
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
            err = i2c_master_transmit(s_axp_dev, clr, sizeof(clr), 40);
        }
        if (err == ESP_OK) {
            *out = oe_axp2101_decode_irq(st[0], st[1], st[2]);
        }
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

esp_err_t oe_pmic_read_rails(oe_pmic_rails_t *out) {
    if (!out) return ESP_ERR_INVALID_ARG;
    memset(out, 0, sizeof(*out));
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t dcdc = 0;
    uint8_t ldo_blk[6] = {0}; // 0x90..0x95: LDO_EN0, LDO_EN1, ALDO1..4
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x80, &dcdc, 1);
    if (err == ESP_OK) err = oe_i2c_read_regs(s_axp_dev, 0x90, ldo_blk, sizeof(ldo_blk));
    oe_i2c_unlock();

    if (err == ESP_OK) {
        out->dcdc_en_mask = dcdc;
        out->ldo_en0_mask = ldo_blk[0];
        out->ldo_en1_mask = ldo_blk[1];
        for (int i = 0; i < 4; i++) {
            out->aldo_mv[i] = oe_axp2101_ldo_reg_to_mv(ldo_blk[2 + i]);
        }
    }
    return err;
}

esp_err_t oe_pmic_set_vbus_current_limit_ma(uint16_t ma) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x16, &cur, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)((cur & 0xF8u) | (oe_axp2101_iinlim_ma_to_reg(ma) & 0x07u));
        if (val != cur) {
            err = oe_i2c_write_reg(s_axp_dev, 0x16, val);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_set_low_batt_thresholds(uint8_t level1_pct, uint8_t level2_pct) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    esp_err_t err = oe_i2c_write_reg(s_axp_dev, 0x1A, oe_axp2101_low_batt_encode(level1_pct, level2_pct));
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_set_chgled(oe_pmic_led_mode_t mode) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    uint8_t val = 0x01u; // AUTO_CHG
    switch (mode) {
        case OE_PMIC_LED_OFF:       val = 0x05u; break;
        case OE_PMIC_LED_BLINK_1HZ: val = 0x15u; break;
        case OE_PMIC_LED_BLINK_4HZ: val = 0x25u; break;
        case OE_PMIC_LED_ON:        val = 0x35u; break;
        case OE_PMIC_LED_AUTO_CHG:  val = 0x01u; break;
        default: return ESP_ERR_INVALID_ARG;
    }
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x69, &cur, 1);
    if (err == ESP_OK) {
        uint8_t next = (uint8_t)((cur & 0xC0u) | (val & 0x3Fu));
        if (next != cur) {
            err = oe_i2c_write_reg(s_axp_dev, 0x69, next);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_set_pwr_key_timing(uint8_t irq_long_ds, uint8_t off_hold_s) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    uint8_t long_bits = (irq_long_ds <= 10u) ? 0u : (irq_long_ds <= 15u ? 1u : (irq_long_ds <= 20u ? 2u : 3u));
    uint8_t off_bits  = (off_hold_s  <= 4u)  ? 0u : (off_hold_s  <= 6u  ? 1u : (off_hold_s  <= 8u  ? 2u : 3u));
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cur = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x27, &cur, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)((cur & 0xC3u) | (long_bits << 4) | (off_bits << 2));
        if (val != cur) {
            err = oe_i2c_write_reg(s_axp_dev, 0x27, val);
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_wdt_enable(uint16_t timeout_sec, oe_pmic_wdt_action_t action) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if ((unsigned)action > (unsigned)OE_PMIC_WDT_IRQ_AND_POWER_CYCLE) return ESP_ERR_INVALID_ARG;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    // Reg 0x19: bits 5:4 = action (11b for full power cycle), bit 3 (0x08) = WDT_CLR, bits 2:0 = timeout
    uint8_t wdt_cfg = (uint8_t)((oe_axp2101_wdt_action_bits(action) << 4) |
                                0x08u |
                                (oe_axp2101_wdt_sec_to_reg(timeout_sec) & 0x07u));
    esp_err_t err = oe_i2c_write_reg(s_axp_dev, 0x19, wdt_cfg);
    if (err == ESP_OK) {
        uint8_t en = 0;
        err = oe_i2c_read_regs(s_axp_dev, 0x18, &en, 1);
        if (err == ESP_OK) {
            uint8_t next_en = (uint8_t)(en | 0x01u); // bit 0 = WDT_EN
            if (next_en != en) {
                err = oe_i2c_write_reg(s_axp_dev, 0x18, next_en);
            }
        }
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_wdt_feed(void) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t cfg = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x19, &cfg, 1);
    if (err == ESP_OK) err = oe_i2c_write_reg(s_axp_dev, 0x19, (uint8_t)(cfg | 0x08u)); // bit 3 of 0x19 = WDT_CLR
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_pmic_wdt_disable(void) {
    if (!s_axp_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;
    uint8_t en = 0;
    esp_err_t err = oe_i2c_read_regs(s_axp_dev, 0x18, &en, 1);
    if (err == ESP_OK) {
        uint8_t val = (uint8_t)(en & ~0x01u);
        if (val != en) {
            err = oe_i2c_write_reg(s_axp_dev, 0x18, val);
        }
    }
    oe_i2c_unlock();
    return err;
}
