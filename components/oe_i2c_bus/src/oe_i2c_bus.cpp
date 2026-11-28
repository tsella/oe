// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Pure shared I2C_NUM_0 master bus + mutex + register helpers (zero chip-specific logic).
#include "oe_i2c_bus.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"

static const char *TAG = "oe_i2c_bus";

static SemaphoreHandle_t       s_mutex = NULL;
static i2c_master_bus_handle_t s_bus   = NULL;
static oe_board_info_t         s_info  = {};

esp_err_t oe_i2c_bus_open(gpio_num_t sda, gpio_num_t scl) {
    if (s_bus) return ESP_OK;

    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) return ESP_ERR_NO_MEM;

    i2c_master_bus_config_t bus_cfg = {};
    bus_cfg.i2c_port = I2C_NUM_0;
    bus_cfg.sda_io_num = sda;
    bus_cfg.scl_io_num = scl;
    bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    bus_cfg.glitch_ignore_cnt = 7;
    bus_cfg.flags.enable_internal_pullup = true;

    esp_err_t ret = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus(SDA=%d, SCL=%d) failed: %s",
                 (int)sda, (int)scl, esp_err_to_name(ret));
        return ret;
    }
    return ESP_OK;
}

i2c_master_bus_handle_t oe_i2c_get_bus(void) { return s_bus; }

bool oe_i2c_lock(uint32_t timeout_ms) {
    if (!s_mutex) return false;
    return xSemaphoreTake(s_mutex, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void oe_i2c_unlock(void) {
    if (s_mutex) xSemaphoreGive(s_mutex);
}

esp_err_t oe_i2c_bus_recover(void) {
    if (!s_bus) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;
    esp_err_t err = i2c_master_bus_reset(s_bus);
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_i2c_write_reg(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t val) {
    if (!dev) return ESP_FAIL;
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(dev, buf, 2, 40);
}

esp_err_t oe_i2c_read_regs(i2c_master_dev_handle_t dev, uint8_t reg, uint8_t *out, size_t len) {
    if (!dev) return ESP_FAIL;
    return i2c_master_transmit_receive(dev, &reg, 1, out, len, 40);
}

void oe_board_set_info(const oe_board_info_t *info) {
    if (info) s_info = *info;
}

const oe_board_info_t *oe_board_get_info(void) { return &s_info; }
