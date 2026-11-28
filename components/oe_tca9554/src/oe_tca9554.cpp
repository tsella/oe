// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_tca9554.h"
#include "oe_i2c_bus.h"

static i2c_master_dev_handle_t s_tca_dev = NULL;
static bool                    s_present = false;

esp_err_t oe_tca9554_init(uint8_t i2c_addr, uint8_t inputs_mask) {
    if (s_present) return ESP_OK;
    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(500)) return ESP_ERR_TIMEOUT;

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
        oe_i2c_unlock();
        return err;
    }

    uint8_t cfg = inputs_mask;
    oe_i2c_read_regs(s_tca_dev, 0x03, &cfg, 1);
    oe_i2c_write_reg(s_tca_dev, 0x03, (uint8_t)(cfg | inputs_mask));
    s_present = true;
    oe_i2c_unlock();
    return ESP_OK;
}

bool oe_tca9554_is_present(void) { return s_present; }

esp_err_t oe_tca9554_set_dir(uint8_t pin, bool is_input) {
    if (pin > 7u) return ESP_ERR_INVALID_ARG;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t cfg = 0;
    esp_err_t err = oe_i2c_read_regs(s_tca_dev, 0x03, &cfg, 1);
    if (err == ESP_OK) {
        uint8_t mask = (uint8_t)(1u << pin);
        cfg = is_input ? (uint8_t)(cfg | mask) : (uint8_t)(cfg & ~mask);
        err = oe_i2c_write_reg(s_tca_dev, 0x03, cfg);
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_tca9554_write_pin(uint8_t pin, bool high) {
    if (pin > 7u) return ESP_ERR_INVALID_ARG;
    if (!s_tca_dev) return ESP_ERR_NOT_SUPPORTED;
    if (!oe_i2c_lock(30)) return ESP_ERR_TIMEOUT;

    uint8_t out_reg = 0;
    esp_err_t err = oe_i2c_read_regs(s_tca_dev, 0x01, &out_reg, 1);
    if (err == ESP_OK) {
        uint8_t mask = (uint8_t)(1u << pin);
        out_reg = high ? (uint8_t)(out_reg | mask) : (uint8_t)(out_reg & ~mask);
        err = oe_i2c_write_reg(s_tca_dev, 0x01, out_reg);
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
