#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "oe_es8311_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Idempotent direct I2S_NUM_0 + ES8311 (0x18) + NS4150B PA (GPIO 46) init.
// Requires oe_i2c_bus_init() first (reads board variant for MCLK = GPIO 16 vs GPIO 42).
esp_err_t oe_es8311_init(int initial_volume_pct);

oe_audio_state_t oe_es8311_get_state(void);

// Play a mono 16 kHz 16-bit signed PCM buffer (duplicated to stereo I2S).
esp_err_t oe_es8311_play_pcm_mono(const int16_t *mono_pcm, size_t sample_count, int volume_pct);

// Play synthesized Westminster clock chime (cached in PSRAM after first synthesis).
esp_err_t oe_es8311_play_chime(int volume_pct);

// Play a sequence of token IDs from an optional memory-mapped WSMV "voice" partition.
esp_err_t oe_es8311_play_voice_tokens(const uint16_t *tokens, int count, int voice_id, int volume_pct);

// Callback producing up to max_samples of 16 kHz mono 16-bit PCM; return 0 to stop streaming.
typedef size_t (*oe_audio_stream_cb_t)(int16_t *out_mono, size_t max_samples, void *user_ctx);

// Stream real-time synthesized audio under full oe_audio_fsm_t PA/mute protection (INV-A1..A3).
// Blocks calling task until fill_cb returns 0 or an I2S error occurs, then runs pop-free teardown.
esp_err_t oe_es8311_stream_run(oe_audio_stream_cb_t fill_cb, void *user_ctx, int volume_pct);

// ---- Non-blocking playback via the persistent oe_audio worker (Core 0, created on first use) ----
// Each call preempts the current playback: it ends at its next 16 ms chunk, runs the pop-free
// teardown, then the new request starts. fill_cb runs on the worker task.
esp_err_t oe_es8311_async_stream(oe_audio_stream_cb_t fill_cb, void *user_ctx, int volume_pct);
// Copies up to 2048 samples (128 ms) internally, so `mono_pcm` may live on the caller's stack.
esp_err_t oe_es8311_async_pcm(const int16_t *mono_pcm, size_t sample_count, int volume_pct);
// Stop async playback (non-blocking; teardown completes on the worker within ~30 ms).
void oe_es8311_stop(void);
// True while a request is queued or playing.
bool oe_es8311_is_busy(void);

#ifdef __cplusplus
}
#endif
