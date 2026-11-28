// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_tca9554.h"
#include "oe_i2c_bus.h"

static i2c_master_dev_handle_t s_tca_dev     = NULL;
static bool                    s_present     = false;
static uint8_t                 s_inputs_mask = 0;
static uint8_t                 s_out_shadow  = 0xFFu;
static uint8_t                 s_cfg_shadow  = 0xFFu;

esp_err_t oe_tca9554_init(uint8_t i2c_addr, uint8_t inputs_mask) {
    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(500)) return ESP_ERR_TIMEOUT;
    if (s_present) {
        oe_i2c_unlock();
        return ESP_OK;
    }

    if (i2c_master_probe(bus, i2c_addr, 15) != ESP_OK) {
        oe_i2c_unlock();
        return ESP_ERR_NOT_FOUND;
    }

    i2c_device_config_t tca_cfg = {};
    tca_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    tca_cfg.device_address  = i2c_addr;
    tca_cfg.scl_speed_hz    = 400000;
    esp_err_t err = i2c_master_bus_add_device(bus, &tca_cfg, &s_tca_dev);
    if (err != ESP_OK) {
        s_tca_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    // Note: TI TCA9554 command byte does NOT auto-increment across registers
    // (a multi-byte read repeats the same register), so read 0x01, 0x02, 0x03 individually.
    uint8_t out_reg = 0xFFu, pol = 0x00u, cfg = 0xFFu;
    err = oe_i2c_read_regs(s_tca_dev, 0x01, &out_reg, 1);
    if (err == ESP_OK) err = oe_i2c_read_regs(s_tca_dev, 0x02, &pol, 1);
    if (err == ESP_OK) err = oe_i2c_read_regs(s_tca_dev, 0x03, &cfg, 1);
    if (err == ESP_OK && pol != 0x00u) {
        err = oe_i2c_write_reg(s_tca_dev, 0x02, 0x00u);
    }
    uint8_t next_cfg = (uint8_t)(cfg | inputs_mask);
    if (err == ESP_OK) {
        err = oe_i2c_write_reg(s_tca_dev, 0x03, next_cfg);
    }
    if (err != ESP_OK) {
        i2c_master_bus_rm_device(s_tca_dev);
        s_tca_dev = NULL;
        oe_i2c_unlock();
        return err;
    }

    s_inputs_mask = inputs_mask;
    s_out_shadow  = out_reg;
    s_cfg_shadow  = next_cfg;
    s_present     = true;
    oe_i2c_unlock();
    return ESP_OK;
}

bool oe_tca9554_is_present(void) { return s_present; }

esp_err_t oe_tca9554_set_dir(uint8_t pin, bool is_input) {
    if (pin > 7u) return ESP_ERR_INVALID_ARG;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    uint8_t mask = (uint8_t)(1u << pin);
    if (!is_input && (s_inputs_mask & mask) != 0u) {
        return ESP_ERR_INVALID_ARG; // Q-IOEXP-INPUTS: protected input pin
    }
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t next = is_input ? (uint8_t)(s_cfg_shadow | mask) : (uint8_t)(s_cfg_shadow & ~mask);
    if (next == s_cfg_shadow) {
        oe_i2c_unlock();
        return ESP_OK;
    }
    esp_err_t err = oe_i2c_write_reg(s_tca_dev, 0x03, next);
    if (err == ESP_OK) {
        s_cfg_shadow = next;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_write_pin(uint8_t pin, bool high) {
    if (pin > 7u) return ESP_ERR_INVALID_ARG;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t mask = (uint8_t)(1u << pin);
    uint8_t next = high ? (uint8_t)(s_out_shadow | mask) : (uint8_t)(s_out_shadow & ~mask);
    if (next == s_out_shadow) {
        oe_i2c_unlock();
        return ESP_OK;
    }
    esp_err_t err = oe_i2c_write_reg(s_tca_dev, 0x01, next);
    if (err == ESP_OK) {
        s_out_shadow = next;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_read_pin(uint8_t pin, bool *out_high) {
    if (pin > 7u || !out_high) return ESP_ERR_INVALID_ARG;
    *out_high = false;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t in_reg = 0;
    esp_err_t err = oe_i2c_read_regs(s_tca_dev, 0x00, &in_reg, 1);
    if (err == ESP_OK) {
        *out_high = ((in_reg >> pin) & 1u) != 0u;
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_read_all(uint8_t *out_mask) {
    if (!out_mask) return ESP_ERR_INVALID_ARG;
    *out_mask = 0u;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t in_reg = 0;
    esp_err_t err = oe_i2c_read_regs(s_tca_dev, 0x00, &in_reg, 1);
    if (err == ESP_OK) {
        *out_mask = in_reg;
    }
    oe_i2c_unlock();
    return err;
}
