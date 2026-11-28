// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "oe_es7210_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    oe_mic_mode_t mode;            // OE_MIC_MODE_STEREO_2CH or OE_MIC_MODE_AEC_TDM_4CH
    uint8_t       enabled_ch_mask; // Bitmask of OE_MIC_CH1_MASK..OE_MIC_CH4_MASK
    float         initial_gain_db; // Initial PGA gain (0.0 .. 37.5 dB)
} oe_es7210_cfg_t;

// Default Waveshare 1.75 / 1.75C dual-mic stereo config (16 kHz, 16-bit, +24 dB PGA)
#define OE_ES7210_CFG_DEFAULT() \
    { OE_MIC_MODE_STEREO_2CH, (OE_MIC_CH1_MASK | OE_MIC_CH2_MASK), 24.0f }

// AEC 4-channel TDM config (MIC1 + MIC2 + AEC_REF loopback)
#define OE_ES7210_CFG_AEC_TDM() \
    { OE_MIC_MODE_AEC_TDM_4CH, (OE_MIC_CH1_MASK | OE_MIC_CH2_MASK | OE_MIC_CH3_MASK), 24.0f }

// Async capture callback invoked on the Core 0 capture worker with each 16 ms PCM chunk.
// IMPORTANT: Runs on a PSRAM-backed task stack — callbacks MUST NOT invoke SPI flash or NVS
// APIs (e.g. nvs_*, esp_flash_*, SPIFFS/FAT on flash), which disable the PSRAM cache.
typedef void (*oe_es7210_capture_cb_t)(const int16_t *pcm,
                                       size_t frames,
                                       int channels,
                                       const oe_mic_meter_t *meter,
                                       void *user_ctx);

// Idempotent ES7210 (I2C 0x40) initialization.
// Requires oe_i2c_bus_init() and oe_es8311_init() first (shared I2S_NUM_0 clocks & RX handle).
// Returns ESP_ERR_NOT_FOUND cleanly if 0x40 is absent on the I2C bus.
esp_err_t oe_es7210_init_cfg(const oe_es7210_cfg_t *cfg);
esp_err_t oe_es7210_init(void);

// Current capture state machine state.
oe_mic_state_t oe_es7210_get_state(void);

// Set PGA gain (0.0 .. 37.5 dB) on channels selected by ch_mask (OE_MIC_CH1_MASK..OE_MIC_CH4_MASK).
esp_err_t oe_es7210_set_gain_db(uint8_t ch_mask, float db);

// Soft-mute / unmute ADC channels (hardware digital mute + zeroed PCM output).
esp_err_t oe_es7210_set_mute(bool mute);

// Enable or bypass the 4-channel hardware DC-blocking High-Pass Filter (regs 0x20..0x23).
esp_err_t oe_es7210_set_hpf(bool enable);

// Enable or disable hardware Auto-Level Control (ALC) on selected channels (reg 0x16 ALC_SEL).
esp_err_t oe_es7210_set_alc(uint8_t ch_mask, bool enable);

// Enter or exit ultra-low-power standby (gates ES7210 clocks, analog rails, and I2S RX).
esp_err_t oe_es7210_set_standby(bool standby);

// Blocking PCM capture into caller buffer `dst` (interleaved 16-bit samples, `channels` per frame).
// Cannot be called while async capture is active.
esp_err_t oe_es7210_read_pcm(int16_t *dst,
                             size_t max_frames,
                             size_t *out_frames,
                             uint32_t timeout_ms);

// Start/stop continuous async microphone capture on a dedicated Core 0 task.
esp_err_t oe_es7210_start_capture(oe_es7210_capture_cb_t cb, void *ctx);
esp_err_t oe_es7210_stop_capture(void);

// Snapshot the latest fixed-point audio level / VAD meter (lock-free w.r.t. I2S reads).
void oe_es7210_get_meter(oe_mic_meter_t *out);

#ifdef __cplusplus
}
#endif
