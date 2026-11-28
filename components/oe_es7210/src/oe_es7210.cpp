// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_es7210.h"
#include "oe_es8311.h"
#include "oe_i2c_bus.h"

#include <atomic>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"

static const char *TAG = "oe_es7210";

// ES7210 I2C 7-bit address & register map
static constexpr uint8_t ADDR_ES7210       = 0x40;
static constexpr uint8_t REG_RESET         = 0x00;
static constexpr uint8_t REG_CLOCK_OFF     = 0x01;
static constexpr uint8_t REG_MAINCLK       = 0x02;
static constexpr uint8_t REG_MASTER_CLK    = 0x03;
static constexpr uint8_t REG_LRCK_DIVH     = 0x04;
static constexpr uint8_t REG_LRCK_DIVL     = 0x05;
static constexpr uint8_t REG_POWER_DOWN    = 0x06;
static constexpr uint8_t REG_OSR           = 0x07;
static constexpr uint8_t REG_MODE_CONFIG   = 0x08;
static constexpr uint8_t REG_TIME_CTL0     = 0x09;
static constexpr uint8_t REG_TIME_CTL1     = 0x0A;
static constexpr uint8_t REG_SDP_IF1       = 0x11;
static constexpr uint8_t REG_SDP_IF2       = 0x12;
static constexpr uint8_t REG_ADC34_MUTE    = 0x14;
static constexpr uint8_t REG_ADC12_MUTE    = 0x15;
static constexpr uint8_t REG_ALC_SEL       = 0x16;
static constexpr uint8_t REG_ALC_COM_CFG1  = 0x17;
static constexpr uint8_t REG_ADC1_MAX_GAIN = 0x1B;
static constexpr uint8_t REG_ADC2_MAX_GAIN = 0x1C;
static constexpr uint8_t REG_ADC3_MAX_GAIN = 0x1D;
static constexpr uint8_t REG_ADC4_MAX_GAIN = 0x1E;
static constexpr uint8_t REG_ADC_HPF4      = 0x20;
static constexpr uint8_t REG_ADC_HPF3      = 0x21;
static constexpr uint8_t REG_ADC_HPF2      = 0x22;
static constexpr uint8_t REG_ADC_HPF1      = 0x23;
static constexpr uint8_t REG_ANALOG        = 0x40;
static constexpr uint8_t REG_MIC12_BIAS    = 0x41;
static constexpr uint8_t REG_MIC34_BIAS    = 0x42;
static constexpr uint8_t REG_MIC1_GAIN     = 0x43;
static constexpr uint8_t REG_MIC2_GAIN     = 0x44;
static constexpr uint8_t REG_MIC3_GAIN     = 0x45;
static constexpr uint8_t REG_MIC4_GAIN     = 0x46;
static constexpr uint8_t REG_MIC1_POWER    = 0x47;
static constexpr uint8_t REG_MIC2_POWER    = 0x48;
static constexpr uint8_t REG_MIC3_POWER    = 0x49;
static constexpr uint8_t REG_MIC4_POWER    = 0x4A;
static constexpr uint8_t REG_MIC12_POWER   = 0x4B;
static constexpr uint8_t REG_MIC34_POWER   = 0x4C;

// Static PSRAM capture scratch buffer (16 ms @ 16 kHz x up to 4 channels = 2048 bytes)
static constexpr size_t CAPTURE_CHUNK_FRAMES = 256;
static constexpr size_t CAPTURE_MAX_CHANNELS = 4;
EXT_RAM_BSS_ATTR static int16_t s_capture_buf[CAPTURE_CHUNK_FRAMES * CAPTURE_MAX_CHANNELS];

static oe_mic_fsm_t            s_fsm          = {};
static oe_mic_meter_t          s_meter        = {};
static portMUX_TYPE            s_meter_mux    = portMUX_INITIALIZER_UNLOCKED;
static SemaphoreHandle_t       s_mic_mutex    = NULL;
static i2c_master_dev_handle_t s_es7210_dev   = NULL;
static i2s_chan_handle_t       s_i2s_rx       = NULL;
static bool                    s_in_standby   = false;

// Async capture worker state (Core 0)
static TaskHandle_t            s_cap_task     = NULL;
static SemaphoreHandle_t       s_cap_done_sem = NULL;
static std::atomic<bool>       s_cap_run{false};
static std::atomic<bool>       s_cap_stop_self{false};
static std::atomic<bool>       s_cap_standby_self{false};
static oe_es7210_capture_cb_t  s_cap_cb       = NULL;
static void                   *s_cap_ctx      = NULL;

// Caller must hold oe_i2c_lock()
static esp_err_t es7210_write_reg(uint8_t reg, uint8_t val) {
    if (!s_es7210_dev) return ESP_ERR_INVALID_STATE;
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_es7210_dev, buf, sizeof(buf), 40);
}

static esp_err_t es7210_read_reg(uint8_t reg, uint8_t *out) {
    if (!s_es7210_dev || !out) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(s_es7210_dev, &reg, 1, out, 1, 40);
}

static inline oe_mic_state_t read_fsm_state(void) {
    portENTER_CRITICAL(&s_meter_mux);
    oe_mic_state_t st = s_fsm.state;
    portEXIT_CRITICAL(&s_meter_mux);
    return st;
}

// Caller must hold s_mic_mutex
// NOTE (Everest Semi ES7210 silicon quirk): ES7210's I2C slave port does NOT auto-increment
// register addresses across multi-byte writes (it NACKs byte 2 with ESP_ERR_INVALID_STATE).
// Every register write MUST be a 2-byte [reg_addr, reg_data] transaction!
static esp_err_t hw_power_standby(bool enter_standby) {
    if (!s_es7210_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(200)) return ESP_ERR_TIMEOUT;

    esp_err_t ret = ESP_OK;
    if (enter_standby) {
        if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC12_POWER, 0xFF);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC34_POWER, 0xFF);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_POWER_DOWN,  0xFF);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_CLOCK_OFF,   0x3F);
    } else {
        const uint8_t pwr12 = (s_fsm.enabled_ch_mask & (OE_MIC_CH1_MASK | OE_MIC_CH2_MASK)) ? 0x00 : 0xFF;
        const uint8_t pwr34 = (s_fsm.enabled_ch_mask & (OE_MIC_CH3_MASK | OE_MIC_CH4_MASK)) ? 0x00 : 0xFF;
        if (ret == ESP_OK) ret = es7210_write_reg(REG_POWER_DOWN,  0x00);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC12_POWER, pwr12);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC34_POWER, pwr34);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_CLOCK_OFF,   0x00);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_RESET,       0x71);
        if (ret == ESP_OK) ret = es7210_write_reg(REG_RESET,       0x41);
    }
    oe_i2c_unlock();

    if (ret == ESP_OK) {
        s_in_standby = enter_standby;
        if (!enter_standby) {
            // Allow CSM / VMID / MICBIAS startup (~120 ms with TIME_CTL0/1=0x30) to settle
            vTaskDelay(pdMS_TO_TICKS(120));
        }
    } else {
        portENTER_CRITICAL(&s_meter_mux);
        s_fsm.i2c_error_count++;
        portEXIT_CRITICAL(&s_meter_mux);
    }
    return ret;
}

// Caller must hold s_mic_mutex
static esp_err_t hw_enable_rx(bool enable) {
    if (!s_i2s_rx) return ESP_ERR_INVALID_STATE;
    if (enable == s_fsm.i2s_rx_enabled) return ESP_OK;

    esp_err_t ret = enable ? i2s_channel_enable(s_i2s_rx)
                           : i2s_channel_disable(s_i2s_rx);
    if (ret != ESP_OK) {
        portENTER_CRITICAL(&s_meter_mux);
        s_fsm.i2s_error_count++;
        portEXIT_CRITICAL(&s_meter_mux);
        return ret;
    }
    portENTER_CRITICAL(&s_meter_mux);
    if (enable) {
        oe_mic_fsm_begin_capture(&s_fsm);
    } else {
        oe_mic_fsm_end_capture(&s_fsm);
    }
    portEXIT_CRITICAL(&s_meter_mux);
    return ESP_OK;
}

esp_err_t oe_es7210_init(void) {
    oe_es7210_cfg_t cfg = OE_ES7210_CFG_DEFAULT();
    return oe_es7210_init_cfg(&cfg);
}

esp_err_t oe_es7210_init_cfg(const oe_es7210_cfg_t *cfg) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    if (cfg->mode == OE_MIC_MODE_AEC_TDM_4CH) {
        ESP_LOGW(TAG, "OE_MIC_MODE_AEC_TDM_4CH is not supported on shared 2-slot STD I2S_NUM_0");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (read_fsm_state() != OE_MIC_ST_UNINIT) {
        return ESP_OK; // Idempotent
    }

    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) {
        ESP_LOGE(TAG, "oe_i2c_bus_init() must be called before oe_es7210_init()");
        return ESP_ERR_INVALID_STATE;
    }

    i2s_chan_handle_t rx = (i2s_chan_handle_t)oe_es8311_get_i2s_rx();
    if (!rx) {
        ESP_LOGE(TAG, "oe_es8311_init() must be called before oe_es7210_init() for shared I2S RX");
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_mic_mutex) {
        s_mic_mutex = xSemaphoreCreateMutex();
        if (!s_mic_mutex) return ESP_ERR_NO_MEM;
    }
    if (!s_cap_done_sem) {
        s_cap_done_sem = xSemaphoreCreateBinary();
        if (!s_cap_done_sem) return ESP_ERR_NO_MEM;
    }

    // 1. Probe 0x40 gracefully before attaching so missing hardware never crashes
    if (!oe_i2c_lock(300)) return ESP_ERR_TIMEOUT;
    esp_err_t probe_err = i2c_master_probe(bus, ADDR_ES7210, 40);
    oe_i2c_unlock();
    if (probe_err != ESP_OK) {
        ESP_LOGW(TAG, "ES7210 not detected at I2C 0x%02X (%s)", ADDR_ES7210, esp_err_to_name(probe_err));
        return ESP_ERR_NOT_FOUND;
    }

    i2c_device_config_t dev_cfg = {};
    dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev_cfg.device_address  = ADDR_ES7210;
    dev_cfg.scl_speed_hz    = 400000;
    esp_err_t ret = i2c_master_bus_add_device(bus, &dev_cfg, &s_es7210_dev);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device(0x40) failed: %s", esp_err_to_name(ret));
        return ret;
    }

    auto detach = [&]() {
        if (s_es7210_dev) {
            i2c_master_bus_rm_device(s_es7210_dev);
            s_es7210_dev = NULL;
        }
    };

    const uint8_t ch_mask  = (uint8_t)(cfg->enabled_ch_mask & OE_MIC_CH_ALL);
    const uint8_t gain_reg = oe_es7210_gain_db_to_reg(cfg->initial_gain_db);
    const uint8_t sdp_if2  = (cfg->mode == OE_MIC_MODE_AEC_TDM_4CH) ? 0x02 : 0x00;

    // 2. Soft reset ES7210 (requires active 4.096 MHz MCLK from oe_es8311)
    if (!oe_i2c_lock(500)) {
        detach();
        return ESP_ERR_TIMEOUT;
    }
    ret = es7210_write_reg(REG_RESET, 0xFF);
    oe_i2c_unlock();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES7210 soft reset failed: %s", esp_err_to_name(ret));
        detach();
        return ret;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    // 3. Full ES7210 register configuration for 16 kHz @ 4.096 MHz MCLK (MCLK/LRCK = 256)
    if (!oe_i2c_lock(500)) {
        detach();
        return ESP_ERR_TIMEOUT;
    }

    if (ret == ESP_OK) ret = es7210_write_reg(REG_RESET,       0x41); // Release reset, CSM normal
    if (ret == ESP_OK) ret = es7210_write_reg(REG_CLOCK_OFF,   0x3F); // Gate clocks during setup
    if (ret == ESP_OK) ret = es7210_write_reg(REG_TIME_CTL0,   0x30); // CSM startup timing
    if (ret == ESP_OK) ret = es7210_write_reg(REG_TIME_CTL1,   0x30);

    // Enable DC-blocking HPFs on all 4 ADC channels
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF1,    0x2A);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF2,    0x0A);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF3,    0x2A);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF4,    0x0A);

    // Slave mode (ESP32-S3 is I2S master), 16-bit Philips I2S / optional 4-slot TDM.
    // CRITICAL: REG_MODE_CONFIG (0x08) bits [7:4] set LRCK_RATE_MODE (1 = 2ch stereo,
    // 2 = 4ch TDM) and bit 0 is MS (0 = slave).
    const uint8_t mode_cfg = (cfg->mode == OE_MIC_MODE_AEC_TDM_4CH) ? 0x20 : 0x10;
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MODE_CONFIG, mode_cfg);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_SDP_IF1,     0x60);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_SDP_IF2,     sdp_if2);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC12_MUTE,  0x00);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC34_MUTE,  0x00);

    // Clocks: 4.096 MHz MCLK -> 16 kHz LRCK (DLL=1, doubler=1, adc_div=1, OSR=32, LRCK_DIV=256)
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MAINCLK,     0xC1);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MASTER_CLK,  0x20);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_LRCK_DIVH,   0x01);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_LRCK_DIVL,   0x00);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_OSR,         0x20); // OSR = 32

    // Analog VMID, MICBIAS (2.87 V), per-channel PGA gain, and channel analog power
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ANALOG,      0x43);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC12_BIAS,  0x70);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC34_BIAS,  0x70);

    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC1_GAIN,   (ch_mask & OE_MIC_CH1_MASK) ? gain_reg : 0x00u);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC2_GAIN,   (ch_mask & OE_MIC_CH2_MASK) ? gain_reg : 0x00u);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC3_GAIN,   (ch_mask & OE_MIC_CH3_MASK) ? gain_reg : 0x00u);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC4_GAIN,   (ch_mask & OE_MIC_CH4_MASK) ? gain_reg : 0x00u);

    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC1_POWER,  (ch_mask & OE_MIC_CH1_MASK) ? 0x08u : 0xFFu);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC2_POWER,  (ch_mask & OE_MIC_CH2_MASK) ? 0x08u : 0xFFu);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC3_POWER,  (ch_mask & OE_MIC_CH3_MASK) ? 0x08u : 0xFFu);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC4_POWER,  (ch_mask & OE_MIC_CH4_MASK) ? 0x08u : 0xFFu);

    const uint8_t pwr12 = (ch_mask & (OE_MIC_CH1_MASK | OE_MIC_CH2_MASK)) ? 0x00u : 0xFFu;
    const uint8_t pwr34 = (ch_mask & (OE_MIC_CH3_MASK | OE_MIC_CH4_MASK)) ? 0x00u : 0xFFu;
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC12_POWER, pwr12);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_MIC34_POWER, pwr34);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_POWER_DOWN,  0x00); // Power up analog & ADC
    if (ret == ESP_OK) ret = es7210_write_reg(REG_CLOCK_OFF,   0x00); // Enable all clocks
    if (ret == ESP_OK) ret = es7210_write_reg(REG_RESET,       0x71); // Trigger CSM power-up
    if (ret == ESP_OK) ret = es7210_write_reg(REG_RESET,       0x41);

    uint8_t r00 = 0, r02 = 0, r11 = 0, r43 = 0, r44 = 0;
    if (ret == ESP_OK) {
        es7210_read_reg(REG_RESET,     &r00);
        es7210_read_reg(REG_MAINCLK,   &r02);
        es7210_read_reg(REG_SDP_IF1,   &r11);
        es7210_read_reg(REG_MIC1_GAIN, &r43);
        es7210_read_reg(REG_MIC2_GAIN, &r44);
    }
    oe_i2c_unlock();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES7210 register init failed: %s", esp_err_to_name(ret));
        detach();
        return ret;
    }

    // Allow CSM / VMID / MICBIAS startup (~120 ms with TIME_CTL0/1=0x30) to settle
    // so the very first capture after cold init isn't all zeros.
    vTaskDelay(pdMS_TO_TICKS(120));

    s_i2s_rx     = rx;
    s_in_standby = false;
    portENTER_CRITICAL(&s_meter_mux);
    oe_mic_fsm_init(&s_fsm);
    oe_mic_fsm_mark_ready(&s_fsm, cfg->mode, ch_mask, gain_reg);
    oe_mic_meter_init(&s_meter);
    portEXIT_CRITICAL(&s_meter_mux);

    ESP_LOGI(TAG, "ES7210 ready @ 0x%02X (%dch, 16kHz, gain=%.1fdB): 00:%02X 02:%02X 11:%02X 43:%02X 44:%02X",
             ADDR_ES7210, oe_mic_mode_channels(cfg->mode), oe_es7210_reg_to_gain_db(gain_reg),
             r00, r02, r11, r43, r44);
    return ESP_OK;
}

oe_mic_state_t oe_es7210_get_state(void) {
    return read_fsm_state();
}

esp_err_t oe_es7210_set_gain_db(uint8_t ch_mask, float db) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex) return ESP_ERR_INVALID_STATE;
    ch_mask &= OE_MIC_CH_ALL;
    if (ch_mask == 0) return ESP_ERR_INVALID_ARG;

    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;

    const uint8_t reg_val  = oe_es7210_gain_db_to_reg(db);
    const uint8_t eff_mask = (uint8_t)(ch_mask & s_fsm.enabled_ch_mask);

    uint8_t next_gain[4];
    int first = -1;
    int last  = -1;
    for (int i = 0; i < 4; i++) {
        next_gain[i] = (eff_mask & (1u << i)) ? reg_val : s_fsm.gain_reg[i];
        if (next_gain[i] != s_fsm.gain_reg[i]) {
            if (first < 0) first = i;
            last = i;
        }
    }

    // Skip I2C completely when all masked enabled channels already match reg_val
    if (first < 0) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_OK;
    }

    if (!oe_i2c_lock(200)) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_TIMEOUT;
    }

    esp_err_t ret = ESP_OK;
    for (int i = first; i <= last && ret == ESP_OK; i++) {
        if (next_gain[i] != s_fsm.gain_reg[i]) {
            ret = es7210_write_reg((uint8_t)(REG_MIC1_GAIN + i), next_gain[i]);
        }
    }
    oe_i2c_unlock();

    portENTER_CRITICAL(&s_meter_mux);
    if (ret == ESP_OK) {
        memcpy(s_fsm.gain_reg, next_gain, sizeof(s_fsm.gain_reg));
    } else {
        s_fsm.i2c_error_count++;
    }
    portEXIT_CRITICAL(&s_meter_mux);

    xSemaphoreGive(s_mic_mutex);
    return ret;
}

esp_err_t oe_es7210_set_mute(bool mute) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;

    if (!oe_i2c_lock(200)) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_TIMEOUT;
    }
    const uint8_t mute_val = mute ? 0x03u : 0x00u;
    esp_err_t ret = es7210_write_reg(REG_ADC12_MUTE, mute_val);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC34_MUTE, mute_val);
    oe_i2c_unlock();

    portENTER_CRITICAL(&s_meter_mux);
    if (ret == ESP_OK) {
        oe_mic_fsm_set_mute(&s_fsm, mute);
    } else {
        s_fsm.i2c_error_count++;
    }
    portEXIT_CRITICAL(&s_meter_mux);

    xSemaphoreGive(s_mic_mutex);
    return ret;
}

esp_err_t oe_es7210_set_hpf(bool enable) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(200)) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_TIMEOUT;
    }
    const uint8_t hpf24 = enable ? 0x0Au : 0x00u;
    const uint8_t hpf13 = enable ? 0x2Au : 0x00u;
    esp_err_t ret = es7210_write_reg(REG_ADC_HPF1, hpf13);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF2, hpf24);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF3, hpf13);
    if (ret == ESP_OK) ret = es7210_write_reg(REG_ADC_HPF4, hpf24);
    oe_i2c_unlock();
    if (ret != ESP_OK) {
        portENTER_CRITICAL(&s_meter_mux);
        s_fsm.i2c_error_count++;
        portEXIT_CRITICAL(&s_meter_mux);
    }
    xSemaphoreGive(s_mic_mutex);
    return ret;
}

esp_err_t oe_es7210_set_alc(uint8_t ch_mask, bool enable) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex) return ESP_ERR_INVALID_STATE;
    ch_mask &= OE_MIC_CH_ALL;
    if (ch_mask == 0) return ESP_ERR_INVALID_ARG;
    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!oe_i2c_lock(200)) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_TIMEOUT;
    }
    uint8_t cur = 0;
    esp_err_t ret = es7210_read_reg(REG_ALC_SEL, &cur); // 0x16 ALC_SEL
    if (ret == ESP_OK) {
        const uint8_t bits = oe_es7210_alc_sel_mask(ch_mask);
        const uint8_t next = enable ? (uint8_t)(cur | bits) : (uint8_t)(cur & ~bits);
        const uint8_t mg   = enable ? 0xCFu : 0xBFu;
        if (ch_mask & OE_MIC_CH1_MASK) ret = es7210_write_reg(REG_ADC1_MAX_GAIN, mg);
        if (ret == ESP_OK && (ch_mask & OE_MIC_CH2_MASK)) ret = es7210_write_reg(REG_ADC2_MAX_GAIN, mg);
        if (ret == ESP_OK && (ch_mask & OE_MIC_CH3_MASK)) ret = es7210_write_reg(REG_ADC3_MAX_GAIN, mg);
        if (ret == ESP_OK && (ch_mask & OE_MIC_CH4_MASK)) ret = es7210_write_reg(REG_ADC4_MAX_GAIN, mg);
        if (ret == ESP_OK && next != 0u) {
            ret = es7210_write_reg(REG_ALC_COM_CFG1, 0x11u); // 0x17 ALC timing/level
        }
        if (ret == ESP_OK) {
            ret = es7210_write_reg(REG_ALC_SEL, next);
        }
    }
    oe_i2c_unlock();
    if (ret != ESP_OK) {
        portENTER_CRITICAL(&s_meter_mux);
        s_fsm.i2c_error_count++;
        portEXIT_CRITICAL(&s_meter_mux);
    }
    xSemaphoreGive(s_mic_mutex);
    return ret;
}

esp_err_t oe_es7210_set_standby(bool standby) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex) return ESP_ERR_INVALID_STATE;
    if (standby && s_cap_task != NULL) {
        if (xTaskGetCurrentTaskHandle() == s_cap_task) {
            s_cap_standby_self.store(true, std::memory_order_release);
            return oe_es7210_stop_capture();
        }
        esp_err_t stop_err = oe_es7210_stop_capture();
        if (stop_err != ESP_OK) return stop_err;
    }
    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(300)) != pdTRUE) return ESP_ERR_TIMEOUT;

    esp_err_t ret = ESP_OK;
    if (standby) {
        ret = hw_enable_rx(false);
        if (ret == ESP_OK && !s_in_standby) {
            ret = hw_power_standby(true);
        }
    } else if (s_in_standby) {
        ret = hw_power_standby(false);
    }
    xSemaphoreGive(s_mic_mutex);
    return ret;
}

esp_err_t oe_es7210_read_pcm(int16_t *dst,
                             size_t max_frames,
                             size_t *out_frames,
                             uint32_t timeout_ms) {
    if (out_frames) *out_frames = 0;
    if (!dst || max_frames == 0) return ESP_ERR_INVALID_ARG;
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex || !s_i2s_rx) return ESP_ERR_INVALID_STATE;
    if (s_cap_task) return ESP_ERR_INVALID_STATE; // Async worker owns I2S RX

    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (s_cap_task) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_INVALID_STATE;
    }

    const int channels       = oe_mic_mode_channels(s_fsm.mode);
    const size_t frame_bytes = (size_t)channels * sizeof(int16_t);
    if (frame_bytes == 0 || max_frames > SIZE_MAX / frame_bytes) {
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t ret = ESP_OK;
    if (s_in_standby) {
        ret = hw_power_standby(false);
    }
    if (ret == ESP_OK && !s_fsm.i2s_rx_enabled) {
        ret = hw_enable_rx(true);
    }
    if (ret != ESP_OK) {
        xSemaphoreGive(s_mic_mutex);
        return ret;
    }

    const size_t req_bytes = max_frames * frame_bytes;
    size_t bytes_read      = 0;

    ret = i2s_channel_read(s_i2s_rx, dst, req_bytes, &bytes_read, pdMS_TO_TICKS(timeout_ms));
    if (ret != ESP_OK) {
        if (ret != ESP_ERR_TIMEOUT) {
            portENTER_CRITICAL(&s_meter_mux);
            s_fsm.i2s_error_count++;
            portEXIT_CRITICAL(&s_meter_mux);
        }
        (void)hw_enable_rx(false);
        xSemaphoreGive(s_mic_mutex);
        return ret;
    }

    const size_t frames = bytes_read / frame_bytes;
    portENTER_CRITICAL(&s_meter_mux);
    const bool muted       = s_fsm.muted;
    const uint8_t ch_mask  = s_fsm.enabled_ch_mask;
    if (frames > 0) {
        s_fsm.frames_captured += (uint32_t)frames;
    }
    oe_mic_meter_t local_meter = s_meter;
    portEXIT_CRITICAL(&s_meter_mux);

    if (muted && frames > 0) {
        memset(dst, 0, frames * frame_bytes);
    }

    if (frames > 0) {
        const bool ch2_only = !(ch_mask & OE_MIC_CH1_MASK) &&
                              (ch_mask & OE_MIC_CH2_MASK) &&
                              (channels >= 2);
        const int16_t *meter_src = ch2_only ? (dst + 1) : dst;
        oe_mic_meter_process(&local_meter, meter_src, frames, channels);
        portENTER_CRITICAL(&s_meter_mux);
        s_meter = local_meter;
        portEXIT_CRITICAL(&s_meter_mux);
    }

    // Disable I2S RX after one-shot read so idle GDMA RX never runs at 66.7 ISRs/s or buffers stale audio
    (void)hw_enable_rx(false);
    if (out_frames) *out_frames = frames;
    xSemaphoreGive(s_mic_mutex);
    return ESP_OK;
}

static void capture_worker(void *arg) {
    (void)arg;
    const int channels       = oe_mic_mode_channels(s_fsm.mode);
    const size_t frame_bytes = (size_t)channels * sizeof(int16_t);
    const size_t chunk_bytes = CAPTURE_CHUNK_FRAMES * frame_bytes;

    while (s_cap_run.load(std::memory_order_acquire)) {
        size_t bytes_read = 0;
        esp_err_t err = i2s_channel_read(s_i2s_rx, s_capture_buf, chunk_bytes,
                                         &bytes_read, pdMS_TO_TICKS(50));
        if (err == ESP_ERR_TIMEOUT) {
            continue;
        }
        if (err != ESP_OK) {
            portENTER_CRITICAL(&s_meter_mux);
            s_fsm.i2s_error_count++;
            portEXIT_CRITICAL(&s_meter_mux);
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        const size_t frames = bytes_read / frame_bytes;
        if (frames == 0) continue;

        portENTER_CRITICAL(&s_meter_mux);
        const bool muted      = s_fsm.muted;
        const uint8_t ch_mask = s_fsm.enabled_ch_mask;
        s_fsm.frames_captured += (uint32_t)frames;
        oe_mic_meter_t snap = s_meter;
        portEXIT_CRITICAL(&s_meter_mux);

        if (muted) {
            memset(s_capture_buf, 0, frames * frame_bytes);
        }

        const bool ch2_only = !(ch_mask & OE_MIC_CH1_MASK) &&
                              (ch_mask & OE_MIC_CH2_MASK) &&
                              (channels >= 2);
        const int16_t *meter_src = ch2_only ? (s_capture_buf + 1) : s_capture_buf;
        oe_mic_meter_process(&snap, meter_src, frames, channels);

        oe_es7210_capture_cb_t cb  = NULL;
        void                  *ctx = NULL;
        portENTER_CRITICAL(&s_meter_mux);
        s_meter = snap;
        cb      = s_cap_cb;
        ctx     = s_cap_ctx;
        portEXIT_CRITICAL(&s_meter_mux);

        if (cb) {
            cb(s_capture_buf, frames, channels, &snap, ctx);
        }
    }

    if (s_cap_stop_self.exchange(false, std::memory_order_acq_rel)) {
        if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(300)) == pdTRUE) {
            s_cap_task = NULL;
            (void)hw_enable_rx(false);
            if (s_cap_standby_self.exchange(false, std::memory_order_acq_rel) && !s_in_standby) {
                (void)hw_power_standby(true);
            }
            xSemaphoreGive(s_mic_mutex);
        } else {
            s_cap_standby_self.store(false, std::memory_order_release);
            s_cap_task = NULL;
        }
    }

    xSemaphoreGive(s_cap_done_sem);
    vTaskDelete(NULL);
}

esp_err_t oe_es7210_start_capture(oe_es7210_capture_cb_t cb, void *ctx) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex || !s_i2s_rx) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(300)) != pdTRUE) return ESP_ERR_TIMEOUT;

    if (s_cap_task) {
        // Already running: update callback atomically under s_meter_mux
        portENTER_CRITICAL(&s_meter_mux);
        s_cap_cb  = cb;
        s_cap_ctx = ctx;
        portEXIT_CRITICAL(&s_meter_mux);
        xSemaphoreGive(s_mic_mutex);
        return ESP_OK;
    }

    esp_err_t ret = ESP_OK;
    if (s_in_standby) {
        ret = hw_power_standby(false);
    }
    if (ret == ESP_OK) {
        ret = hw_enable_rx(true);
    }
    if (ret != ESP_OK) {
        xSemaphoreGive(s_mic_mutex);
        return ret;
    }

    portENTER_CRITICAL(&s_meter_mux);
    s_cap_cb  = cb;
    s_cap_ctx = ctx;
    portEXIT_CRITICAL(&s_meter_mux);
    // Clear any stale flags/tokens before launching
    xSemaphoreTake(s_cap_done_sem, 0);
    s_cap_stop_self.store(false, std::memory_order_release);
    s_cap_standby_self.store(false, std::memory_order_release);
    s_cap_run.store(true, std::memory_order_release);

    if (xTaskCreatePinnedToCoreWithCaps(capture_worker, "oe_mic", 4096, NULL, 5, &s_cap_task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_cap_run.store(false, std::memory_order_release);
        s_cap_task = NULL;
        portENTER_CRITICAL(&s_meter_mux);
        s_cap_cb  = NULL;
        s_cap_ctx = NULL;
        portEXIT_CRITICAL(&s_meter_mux);
        (void)hw_enable_rx(false);
        xSemaphoreGive(s_mic_mutex);
        return ESP_ERR_NO_MEM;
    }

    xSemaphoreGive(s_mic_mutex);
    return ESP_OK;
}

esp_err_t oe_es7210_stop_capture(void) {
    if (read_fsm_state() == OE_MIC_ST_UNINIT || !s_mic_mutex) return ESP_ERR_INVALID_STATE;

    // Self-call guard: if invoked directly from capture_worker's callback, signal async teardown
    if (s_cap_task != NULL && xTaskGetCurrentTaskHandle() == s_cap_task) {
        s_cap_stop_self.store(true, std::memory_order_release);
        s_cap_run.store(false, std::memory_order_release);
        portENTER_CRITICAL(&s_meter_mux);
        s_cap_cb  = NULL;
        s_cap_ctx = NULL;
        portEXIT_CRITICAL(&s_meter_mux);
        return ESP_OK;
    }

    if (xSemaphoreTake(s_mic_mutex, pdMS_TO_TICKS(300)) != pdTRUE) return ESP_ERR_TIMEOUT;

    if (s_cap_task) {
        s_cap_run.store(false, std::memory_order_release);
        // Wait for capture_worker to exit its 50 ms i2s_channel_read loop
        if (xSemaphoreTake(s_cap_done_sem, pdMS_TO_TICKS(500)) != pdTRUE) {
            ESP_LOGE(TAG, "capture_worker did not exit within 500 ms; leaving RX active");
            xSemaphoreGive(s_mic_mutex);
            return ESP_ERR_TIMEOUT;
        }
        s_cap_task = NULL;
        portENTER_CRITICAL(&s_meter_mux);
        s_cap_cb  = NULL;
        s_cap_ctx = NULL;
        portEXIT_CRITICAL(&s_meter_mux);
    }

    esp_err_t ret = hw_enable_rx(false);
    xSemaphoreGive(s_mic_mutex);
    return ret;
}

void oe_es7210_get_meter(oe_mic_meter_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_meter_mux);
    *out = s_meter;
    portEXIT_CRITICAL(&s_meter_mux);
}
