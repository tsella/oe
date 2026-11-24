#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "ws_es8311_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Idempotent direct I2S_NUM_0 + ES8311 (0x18) + NS4150B PA (GPIO 46) init.
// Requires ws_i2c_bus_init() first (reads board variant for MCLK = GPIO 16 vs GPIO 42).
esp_err_t ws_es8311_init(int initial_volume_pct);

ws_audio_state_t ws_es8311_get_state(void);

// Play a mono 16 kHz 16-bit signed PCM buffer (duplicated to stereo I2S).
esp_err_t ws_es8311_play_pcm_mono(const int16_t *mono_pcm, size_t sample_count, int volume_pct);

// Play synthesized Westminster clock chime (cached in PSRAM after first synthesis).
esp_err_t ws_es8311_play_chime(int volume_pct);

// Play a sequence of token IDs from an optional memory-mapped WSMV "voice" partition.
esp_err_t ws_es8311_play_voice_tokens(const uint16_t *tokens, int count, int voice_id, int volume_pct);

#ifdef __cplusplus
}
#endif
