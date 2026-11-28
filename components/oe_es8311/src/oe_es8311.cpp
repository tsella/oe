// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_es8311.h"
#include "oe_i2c_bus.h"

#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include <atomic>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_partition.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/i2s_std.h"

static const char *TAG = "oe_es8311";

static oe_es8311_cfg_t s_cfg = OE_ES8311_CFG_WAVESHARE_AMOLED_175(); // Active wiring (P2-2)
#define PIN_I2S_BCLK ((gpio_num_t)s_cfg.bclk_gpio)
#define PIN_I2S_WS   ((gpio_num_t)s_cfg.ws_gpio)
#define PIN_I2S_DOUT ((gpio_num_t)s_cfg.dout_gpio)
#define PIN_I2S_DIN  (s_cfg.din_gpio >= 0 ? (gpio_num_t)s_cfg.din_gpio : I2S_GPIO_UNUSED)
#define PIN_PA_CTRL  ((gpio_num_t)s_cfg.pa_ctrl_gpio)
static constexpr uint8_t    ADDR_ES8311  = 0x18;

static oe_audio_fsm_t              s_fsm               = {};
static SemaphoreHandle_t           s_audio_mutex       = NULL;
static i2c_master_dev_handle_t     s_es8311_dev        = NULL;
static i2s_chan_handle_t           s_i2s_tx            = NULL;
static i2s_chan_handle_t           s_i2s_rx            = NULL;
static const uint8_t              *s_voice_mmap_ptr    = NULL;
static esp_partition_mmap_handle_t s_voice_mmap_handle = 0;
static uint16_t                    s_voice_num_voices  = 0;
static uint16_t                    s_voice_num_tokens  = 0;
static uint32_t                    s_voice_pack_size   = 0;

// Code Review P0-4: shared module-static scratch buffers (serialized by s_audio_mutex) instead of
// 1-1.5 KB of per-call stack arrays, so small caller tasks (UI click, synth) cannot overflow.
static int16_t                     s_scratch_stereo[512];
static int16_t                     s_scratch_mono[256];

// Code Review P2-7: abort flag polled by every streaming/playback loop (per 16 ms chunk)
static std::atomic<bool>           s_abort{false};

typedef struct __attribute__((packed)) {
    uint32_t offset;
    uint32_t length;
} voice_entry_t;

static constexpr uint32_t VOICE_HEADER_SIZE = 8;

static esp_err_t es_write_reg(uint8_t reg, uint8_t val) {
    if (!s_es8311_dev) return ESP_ERR_INVALID_STATE;
    uint8_t buf[2] = { reg, val };
    return i2c_master_transmit(s_es8311_dev, buf, 2, 40);
}

static esp_err_t es_read_reg(uint8_t reg, uint8_t *out) {
    if (!s_es8311_dev) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(s_es8311_dev, &reg, 1, out, 1, 40);
}

static int s_live_vol_pct = 75;

static uint8_t es8311_vol_from_percent(int vol_pct) {
    return oe_es8311_vol_pct_to_reg(vol_pct);
}

static bool voice_pack_validate(const uint8_t *bytes, uint32_t size) {
    if (size < VOICE_HEADER_SIZE) return false;
    if (memcmp(bytes, "WSMV", 4) != 0) return false;
    uint16_t n_voices = (uint16_t)(bytes[4] | (bytes[5] << 8));
    uint16_t n_tokens = (uint16_t)(bytes[6] | (bytes[7] << 8));
    if (n_voices == 0 || n_tokens == 0) return false;

    uint64_t index_bytes = (uint64_t)VOICE_HEADER_SIZE +
                           (uint64_t)n_voices * n_tokens * sizeof(voice_entry_t);
    if (index_bytes > size) return false;

    const voice_entry_t *entries = (const voice_entry_t *)(bytes + VOICE_HEADER_SIZE);
    const int count = (int)n_voices * (int)n_tokens;
    for (int i = 0; i < count; i++) {
        uint32_t off = entries[i].offset;
        uint32_t len = entries[i].length;
        if (len == 0) continue;
        if (off < index_bytes || (off & 1u) != 0 || (uint64_t)off + len > size) return false;
    }

    s_voice_num_voices = n_voices;
    s_voice_num_tokens = n_tokens;
    s_voice_pack_size  = size;
    ESP_LOGI(TAG, "Voice pack validated: %u voices x %u tokens", n_voices, n_tokens);
    return true;
}

// Hardware callbacks wired into oe_audio_fsm_t
static bool hw_codec_unmute(int vol_pct, void *ctx) {
    (void)ctx;
    if (!s_es8311_dev) return false;
    if (!oe_i2c_lock(100)) return false;
    esp_err_t e1 = es_write_reg(0x31, 0x00);
    esp_err_t e2 = es_write_reg(0x32, es8311_vol_from_percent(vol_pct));
    oe_i2c_unlock();
    if (e1 == ESP_OK && e2 == ESP_OK) {
        s_live_vol_pct = (vol_pct < 0) ? 0 : (vol_pct > 100 ? 100 : vol_pct);
        return true;
    }
    return false;
}

static bool hw_codec_mute(void *ctx) {
    (void)ctx;
    if (!s_es8311_dev) return false;
    if (!oe_i2c_lock(100)) return false;
    esp_err_t e1 = es_write_reg(0x31, 0x60);
    oe_i2c_unlock();
    return (e1 == ESP_OK);
}

static void hw_set_pa(bool high, void *ctx) {
    (void)ctx;
    gpio_set_level(PIN_PA_CTRL, high ? 1 : 0);
}

static bool hw_write_silence(void *ctx) {
    (void)ctx;
    if (!s_i2s_tx) return false;
    // Always invoked from begin/end_play under s_audio_mutex -> shared scratch is safe.
    memset(s_scratch_stereo, 0, sizeof(s_scratch_stereo));
    bool ok = true;
    for (int p = 0; p < 6; p++) {
        size_t written = 0;
        if (i2s_channel_write(s_i2s_tx, s_scratch_stereo, sizeof(s_scratch_stereo), &written,
                              pdMS_TO_TICKS(100)) != ESP_OK) {
            ok = false;
        }
    }
    return ok;
}

static const oe_audio_ops_t s_hw_ops = {
    .codec_unmute  = hw_codec_unmute,
    .codec_mute    = hw_codec_mute,
    .set_pa        = hw_set_pa,
    .write_silence = hw_write_silence,
};

esp_err_t oe_es8311_init(int initial_volume_pct) {
    oe_es8311_cfg_t cfg = OE_ES8311_CFG_WAVESHARE_AMOLED_175();
    return oe_es8311_init_cfg(&cfg, initial_volume_pct);
}

esp_err_t oe_es8311_init_cfg(const oe_es8311_cfg_t *cfg, int initial_volume_pct) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    // INV-A4: Idempotent init
    if (s_fsm.state != OE_AUD_ST_UNINIT) {
        return ESP_OK;
    }
    s_cfg = *cfg;
    oe_audio_fsm_init(&s_fsm);

    i2c_master_bus_handle_t bus = oe_i2c_get_bus();
    if (!bus) {
        ESP_LOGE(TAG, "oe_i2c_bus_init() must be called before oe_es8311_init()");
        return ESP_ERR_INVALID_STATE;
    }

    if (!s_audio_mutex) {
        s_audio_mutex = xSemaphoreCreateMutex();
        if (!s_audio_mutex) return ESP_ERR_NO_MEM;
    }

    // 1. Optional WSMV voice pack mmap + strict bounds validation
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "voice");
    if (part) {
        const void *ptr = NULL;
        if (esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &ptr, &s_voice_mmap_handle) == ESP_OK) {
            if (voice_pack_validate((const uint8_t *)ptr, part->size)) {
                s_voice_mmap_ptr = (const uint8_t *)ptr;
            } else {
                esp_partition_munmap(s_voice_mmap_handle);
                s_voice_mmap_handle = 0;
            }
        }
    }

    // 2. Drive PA_CTRL (GPIO 46) LOW first to eliminate boot pop (INV-A1)
    gpio_config_t pa_cfg = {};
    pa_cfg.pin_bit_mask = (1ULL << PIN_PA_CTRL);
    pa_cfg.mode         = GPIO_MODE_OUTPUT;
    gpio_config(&pa_cfg);
    gpio_set_level(PIN_PA_CTRL, 0);

    // 3. Allocate full-duplex I2S_NUM_0 (TX + RX) and start TX FIRST so 4.096 MHz MCLK is actively
    //    clocking ES8311 & ES7210 before I2C setup. Leave s_i2s_rx disabled until oe_es7210 enables it
    //    so idle DMA/power overhead is zero when the microphone is unused.
    gpio_num_t mclk_pin = (s_cfg.mclk_gpio >= 0) ? (gpio_num_t)s_cfg.mclk_gpio
                                                  : oe_board_get_info()->i2s_mclk_gpio;
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num  = 4;
    chan_cfg.dma_frame_num = 240;
    chan_cfg.auto_clear    = true;
    esp_err_t ret = i2s_new_channel(&chan_cfg, &s_i2s_tx, &s_i2s_rx);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel (full-duplex) failed: %s", esp_err_to_name(ret));
        return ret;
    }

    i2s_std_config_t std_cfg = {};
    std_cfg.clk_cfg.sample_rate_hz = 16000;
    std_cfg.clk_cfg.clk_src        = I2S_CLK_SRC_DEFAULT;
    std_cfg.clk_cfg.mclk_multiple  = I2S_MCLK_MULTIPLE_256; // 4.096 MHz
    std_cfg.slot_cfg = I2S_STD_PHILIP_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
    std_cfg.gpio_cfg.mclk = mclk_pin;
    std_cfg.gpio_cfg.bclk = PIN_I2S_BCLK;
    std_cfg.gpio_cfg.ws   = PIN_I2S_WS;
    std_cfg.gpio_cfg.dout = PIN_I2S_DOUT;
    std_cfg.gpio_cfg.din  = PIN_I2S_DIN;

    ret = i2s_channel_init_std_mode(s_i2s_tx, &std_cfg);
    if (ret == ESP_OK) ret = i2s_channel_init_std_mode(s_i2s_rx, &std_cfg);
    if (ret == ESP_OK) ret = i2s_channel_enable(s_i2s_tx);
    if (ret != ESP_OK) {
        if (s_i2s_rx) {
            i2s_del_channel(s_i2s_rx);
            s_i2s_rx = NULL;
        }
        if (s_i2s_tx) {
            i2s_del_channel(s_i2s_tx);
            s_i2s_tx = NULL;
        }
        return ret;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    // Code Review P1-9: never leak the enabled I2S channels / I2C device on an init failure path
    auto release_hw = [&]() {
        if (s_es8311_dev) {
            i2c_master_bus_rm_device(s_es8311_dev);
            s_es8311_dev = NULL;
        }
        if (s_i2s_rx) {
            i2s_del_channel(s_i2s_rx);
            s_i2s_rx = NULL;
        }
        if (s_i2s_tx) {
            i2s_channel_disable(s_i2s_tx);
            i2s_del_channel(s_i2s_tx);
            s_i2s_tx = NULL;
        }
    };

    // 4. Configure ES8311 DAC over shared I2C (0x18), leaving DAC muted until playback begins
    if (!oe_i2c_lock(500)) {
        release_hw();
        return ESP_ERR_TIMEOUT;
    }

    i2c_device_config_t es_cfg = {};
    es_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    es_cfg.device_address  = ADDR_ES8311;
    es_cfg.scl_speed_hz    = 400000;
    ret = i2c_master_bus_add_device(bus, &es_cfg, &s_es8311_dev);
    if (ret == ESP_OK) {
        if (ret == ESP_OK) ret = es_write_reg(0x00, 0x1F); // Soft reset
        if (ret == ESP_OK) vTaskDelay(pdMS_TO_TICKS(15));
        if (ret == ESP_OK) ret = es_write_reg(0x00, 0x00);
        if (ret == ESP_OK) ret = es_write_reg(0x00, 0x80); // CSM power on (slave mode)
        if (ret == ESP_OK) ret = es_write_reg(0x01, 0x3F); // Enable all clocks from external MCLK pin
        if (ret == ESP_OK) ret = es_write_reg(0x02, 0x00); // pre_div=1, pre_multi=1 (4.096 MHz)
        if (ret == ESP_OK) ret = es_write_reg(0x03, 0x10); // single speed, adc_osr=64
        if (ret == ESP_OK) ret = es_write_reg(0x04, 0x10); // dac_osr=64
        if (ret == ESP_OK) ret = es_write_reg(0x05, 0x00); // adc_div=1, dac_div=1 (16 kHz = MCLK/256)
        if (ret == ESP_OK) ret = es_write_reg(0x06, 0x03); // bclk_div=4
        if (ret == ESP_OK) ret = es_write_reg(0x07, 0x00); // lrck_h=0
        if (ret == ESP_OK) ret = es_write_reg(0x08, 0xFF); // lrck_l=255 (256 cycles/frame)
        if (ret == ESP_OK) ret = es_write_reg(0x09, 0x0C); // SDP IN: 16-bit Philips I2S
        if (ret == ESP_OK) ret = es_write_reg(0x0A, 0x0C); // SDP OUT: 16-bit Philips I2S
        if (ret == ESP_OK) ret = es_write_reg(0x0B, 0x00);
        if (ret == ESP_OK) ret = es_write_reg(0x0C, 0x00);
        if (ret == ESP_OK) ret = es_write_reg(0x0D, 0x01); // Power up analog / VMID
        if (ret == ESP_OK) ret = es_write_reg(0x0E, 0x02); // Enable analog DAC ref
        if (ret == ESP_OK) ret = es_write_reg(0x12, 0x00); // Power UP DAC
        if (ret == ESP_OK) ret = es_write_reg(0x13, 0x10); // Enable HP/SPK output drive
        if (ret == ESP_OK) ret = es_write_reg(0x14, 0x1A);
        if (ret == ESP_OK) ret = es_write_reg(0x31, 0x60); // Keep DAC muted in IDLE_MUTED (INV-A1)
        if (ret == ESP_OK) ret = es_write_reg(0x32, es8311_vol_from_percent(initial_volume_pct));
        if (ret == ESP_OK) ret = es_write_reg(0x37, 0x08); // Soft ramp

        uint8_t r00 = 0, r01 = 0, r31 = 0, r32 = 0, r37 = 0;
        es_read_reg(0x00, &r00);
        es_read_reg(0x01, &r01);
        es_read_reg(0x31, &r31);
        es_read_reg(0x32, &r32);
        es_read_reg(0x37, &r37);
        if (ret == ESP_OK) ESP_LOGI(TAG, "Direct ES8311 ready (MCLK=GPIO%d, 16kHz): 00:%02X 01:%02X 31:%02X 32:%02X 37:%02X",
                 (int)mclk_pin, r00, r01, r31, r32, r37);
    }
    oe_i2c_unlock();

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ES8311 I2C init failed: %s", esp_err_to_name(ret));
        release_hw();
        return ret;
    }
    s_live_vol_pct = (initial_volume_pct < 0) ? 0 : (initial_volume_pct > 100 ? 100 : initial_volume_pct);
    oe_audio_fsm_mark_ready(&s_fsm);
    return ESP_OK;
}

oe_audio_state_t oe_es8311_get_state(void) {
    return s_fsm.state;
}

void *oe_es8311_get_i2s_rx(void) {
    if (s_fsm.state == OE_AUD_ST_UNINIT) return NULL;
    return (void *)s_i2s_rx;
}

esp_err_t oe_es8311_set_volume(int vol_pct) {
    if (s_fsm.state == OE_AUD_ST_UNINIT || !s_es8311_dev) return ESP_ERR_INVALID_STATE;
    if (vol_pct < 0) vol_pct = 0;
    if (vol_pct > 100) vol_pct = 100;
    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;
    esp_err_t err = es_write_reg(0x32, es8311_vol_from_percent(vol_pct));
    oe_i2c_unlock();
    if (err == ESP_OK) s_live_vol_pct = vol_pct;
    return err;
}

int oe_es8311_get_volume(void) {
    return s_live_vol_pct;
}

esp_err_t oe_es8311_set_mute(bool mute) {
    if (s_fsm.state == OE_AUD_ST_UNINIT || !s_es8311_dev) return ESP_ERR_INVALID_STATE;
    // INV-A1: Never unmute DAC while IDLE_MUTED (only unmute during active playback).
    if (!mute && s_fsm.state != OE_AUD_ST_PLAYING) return ESP_OK;
    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;
    esp_err_t err = es_write_reg(0x31, mute ? 0x60 : 0x00);
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_es8311_set_drc(bool enable) {
    if (s_fsm.state == OE_AUD_ST_UNINIT || !s_es8311_dev) return ESP_ERR_INVALID_STATE;
    if (!oe_i2c_lock(100)) return ESP_ERR_TIMEOUT;
    esp_err_t err = ESP_OK;
    if (enable) {
        // ES8311 DAC DRC limiter (regs 0x34..0x35):
        //   0x35: DRC_MAXLEVEL=15 (-6.0 dB), DRC_MINLEVEL=2 (-20.6 dB)
        //   0x34: DRC_EN=1 (bit 7), DRC_WINSIZE=4 (0.25 dB / 32 LRCK = 2 ms @ 16 kHz)
        err = es_write_reg(0x35, 0xF2);
        if (err == ESP_OK) err = es_write_reg(0x34, 0x84);
    } else {
        err = es_write_reg(0x34, 0x00); // DRC_EN=0
    }
    oe_i2c_unlock();
    return err;
}

esp_err_t oe_es8311_play_tone_hz(uint16_t freq_hz, uint16_t duration_ms, int volume_pct) {
    if (freq_hz < 50u || freq_hz > 7500u || duration_ms == 0u) return ESP_ERR_INVALID_ARG;
    if (duration_ms > 2000u) duration_ms = 2000u;
    const size_t total = (size_t)duration_ms * 16u; // 16 kHz
    const size_t fade  = total < 160u ? (total / 2u) : 80u; // 5 ms fade-in/out
    int16_t *buf = (int16_t *)heap_caps_malloc(total * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return ESP_ERR_NO_MEM;
    const float w = 2.0f * 3.14159265f * (float)freq_hz / 16000.0f;
    for (size_t i = 0; i < total; i++) {
        float env = 1.0f;
        if (i < fade) env = (float)i / (float)fade;
        else if (i >= total - fade) env = (float)(total - 1u - i) / (float)fade;
        buf[i] = (int16_t)(sinf(w * (float)i) * 16000.0f * env);
    }
    esp_err_t err = oe_es8311_play_pcm_mono(buf, total, volume_pct);
    free(buf);
    return err;
}

// Caller must hold s_audio_mutex (uses shared s_scratch_stereo).
static bool write_mono_stream(const int16_t *mono, size_t sample_count) {
    int16_t *stereo = s_scratch_stereo;
    size_t idx = 0;
    while (idx < sample_count) {
        if (s_abort.load(std::memory_order_acquire)) return true; // Preempted: stop cleanly
        size_t batch = sample_count - idx;
        if (batch > 256) batch = 256;
        for (size_t k = 0; k < batch; k++) {
            int16_t s = mono[idx + k];
            stereo[2 * k]     = s;
            stereo[2 * k + 1] = s;
        }
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_i2s_tx, stereo, batch * 4, &written, pdMS_TO_TICKS(200));
        if (err != ESP_OK) {
            return false;
        }
        idx += batch;
    }
    return true;
}

esp_err_t oe_es8311_play_pcm_mono(const int16_t *mono_pcm, size_t sample_count, int volume_pct) {
    if (!mono_pcm || sample_count == 0) return ESP_ERR_INVALID_ARG;
    if (s_fsm.state == OE_AUD_ST_UNINIT || !s_audio_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;

    if (!oe_audio_fsm_begin_play(&s_fsm, volume_pct, &s_hw_ops, NULL)) {
        xSemaphoreGive(s_audio_mutex);
        return ESP_FAIL;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    bool ok = write_mono_stream(mono_pcm, sample_count);
    oe_audio_fsm_end_play(&s_fsm, !ok, &s_hw_ops, NULL);

    xSemaphoreGive(s_audio_mutex);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t oe_es8311_play_voice_tokens(const uint16_t *tokens, int count, int voice_id, int volume_pct) {
    if (!tokens || count <= 0) return ESP_ERR_INVALID_ARG;
    if (!s_voice_mmap_ptr || s_fsm.state == OE_AUD_ST_UNINIT || !s_audio_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;

    if (!oe_audio_fsm_begin_play(&s_fsm, volume_pct, &s_hw_ops, NULL)) {
        xSemaphoreGive(s_audio_mutex);
        return ESP_FAIL;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    int vid = (voice_id >= 0 && voice_id < (int)s_voice_num_voices) ? voice_id : 0;
    const uint16_t num_tokens = s_voice_num_tokens;
    const voice_entry_t *index_base = (const voice_entry_t *)(s_voice_mmap_ptr + VOICE_HEADER_SIZE);

    bool ok = true;

    for (int i = 0; i < count && ok; i++) {
        if (s_abort.load(std::memory_order_acquire)) break;
        uint16_t tok = tokens[i];
        if (tok >= num_tokens) continue;
        const voice_entry_t *ent = &index_base[(size_t)vid * num_tokens + tok];
        if (ent->length > 0 && ent->offset >= VOICE_HEADER_SIZE && (ent->offset & 1u) == 0 &&
            (uint64_t)ent->offset + ent->length <= s_voice_pack_size) {
            const int16_t *mono = (const int16_t *)(s_voice_mmap_ptr + ent->offset);
            size_t total_samples = ent->length / sizeof(int16_t);
            if (!write_mono_stream(mono, total_samples)) {
                ok = false;
                break;
            }
            size_t written = 0;
            memset(s_scratch_stereo, 0, sizeof(s_scratch_stereo));
            for (int g = 0; g < 2 && ok; g++) {
                if (i2s_channel_write(s_i2s_tx, s_scratch_stereo, sizeof(s_scratch_stereo), &written,
                                      pdMS_TO_TICKS(100)) != ESP_OK) {
                    ok = false;
                }
            }
        }
    }

    oe_audio_fsm_end_play(&s_fsm, !ok, &s_hw_ops, NULL);
    xSemaphoreGive(s_audio_mutex);
    return ok ? ESP_OK : ESP_FAIL;
}

esp_err_t oe_es8311_play_chime(int volume_pct) {
    if (s_fsm.state == OE_AUD_ST_UNINIT || !s_audio_mutex) return ESP_ERR_INVALID_STATE;

    static int16_t *s_chime_pcm = NULL;
    static constexpr int CHIME_WIND_SAMPLES  = 9200;
    static constexpr int CHIME_BELL_SAMPLES  = 56000;
    static constexpr int CHIME_TOTAL_SAMPLES = CHIME_WIND_SAMPLES + CHIME_BELL_SAMPLES;

    // Code Review P1-9: lazy allocation + synthesis under s_audio_mutex (no concurrent double-synth).
    if (xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;
    if (!s_chime_pcm) {
        int16_t *pcm = (int16_t *)heap_caps_calloc(CHIME_TOTAL_SAMPLES, sizeof(int16_t), MALLOC_CAP_SPIRAM);
        if (!pcm) {
            xSemaphoreGive(s_audio_mutex);
            return ESP_ERR_NO_MEM;
        }

        const float sr = 16000.0f;
        const float two_pi = 6.283185307f;
        const int click_offsets[11] = {
            200, 920, 1600, 2240, 2860, 3480, 4120, 4780, 5480, 6220, 7040
        };
        for (int c = 0; c < 11; c++) {
            int start = click_offsets[c];
            for (int dt = 0; dt < 360 && (start + dt) < CHIME_WIND_SAMPLES; dt++) {
                float t = dt / sr;
                float env = expf(-t * 170.0f);
                float gear = sinf(two_pi * 2450.0f * t) * 0.60f +
                             sinf(two_pi * 3820.0f * t) * 0.30f +
                             sinf(two_pi * 1180.0f * t) * 0.25f;
                int32_t v = pcm[start + dt] + (int32_t)(env * gear * 22000.0f);
                if (v > 32000) v = 32000;
                if (v < -32000) v = -32000;
                pcm[start + dt] = (int16_t)v;
            }
        }

        struct bell_note_t { float freq; int start_sample; int dur_samples; };
        const bell_note_t notes[4] = {
            { 659.25f,     0, 18000 },
            { 587.33f,  8800, 18000 },
            { 523.25f, 17600, 18000 },
            { 392.00f, 26400, 29600 },
        };
        const float ratios[5] = { 1.000f, 2.000f, 2.756f, 4.070f, 5.410f };
        const float decays[5] = { 2.4f,   4.5f,   8.0f,   15.0f,  95.0f  };
        const float amps[5]   = { 0.52f,  0.24f,  0.14f,  0.08f,  0.18f  };
        int16_t *bell_dst = pcm + CHIME_WIND_SAMPLES;
        for (int b = 0; b < 4; b++) {
            float re[5], im[5], m_re[5], m_im[5];
            for (int p = 0; p < 5; p++) {
                re[p] = 0.0f; im[p] = amps[p];
                float w = two_pi * (notes[b].freq * ratios[p]) / sr;
                float d = expf(-decays[p] / sr);
                m_re[p] = d * cosf(w); m_im[p] = d * sinf(w);
            }
            for (int dn = 0; dn < notes[b].dur_samples && (notes[b].start_sample + dn) < CHIME_BELL_SAMPLES; dn++) {
                float sum = 0.0f;
                for (int p = 0; p < 5; p++) {
                    float nr = re[p] * m_re[p] - im[p] * m_im[p];
                    float ni = re[p] * m_im[p] + im[p] * m_re[p];
                    re[p] = nr; im[p] = ni; sum += nr;
                }
                float attack = (dn < 64) ? (dn / 64.0f) : 1.0f;
                int32_t v = bell_dst[notes[b].start_sample + dn] + (int32_t)(attack * sum * 26000.0f);
                if (v > 32000) v = 32000;
                if (v < -32000) v = -32000;
                bell_dst[notes[b].start_sample + dn] = (int16_t)v;
            }
        }
        s_chime_pcm = pcm; // publish only after synthesis completes
    }
    xSemaphoreGive(s_audio_mutex);

    return oe_es8311_play_pcm_mono(s_chime_pcm, CHIME_TOTAL_SAMPLES, volume_pct);
}

esp_err_t oe_es8311_stream_run(oe_audio_stream_cb_t fill_cb, void *user_ctx, int volume_pct) {
    if (!fill_cb) return ESP_ERR_INVALID_ARG;
    if (s_fsm.state == OE_AUD_ST_UNINIT || !s_audio_mutex) return ESP_ERR_INVALID_STATE;
    if (xSemaphoreTake(s_audio_mutex, pdMS_TO_TICKS(100)) != pdTRUE) return ESP_ERR_TIMEOUT;

    if (!oe_audio_fsm_begin_play(&s_fsm, volume_pct, &s_hw_ops, NULL)) {
        xSemaphoreGive(s_audio_mutex);
        return ESP_FAIL;
    }
    vTaskDelay(pdMS_TO_TICKS(15));

    int16_t *mono   = s_scratch_mono;   // Code Review P0-4: no 1.5 KB caller-stack arrays
    int16_t *stereo = s_scratch_stereo;
    bool ok = true;

    while (ok) {
        if (s_abort.load(std::memory_order_acquire)) break; // Preempted by stop / new command
        size_t n = fill_cb(mono, 256, user_ctx);
        if (n == 0) break;
        if (n > 256) n = 256;
        for (size_t k = 0; k < n; k++) {
            int16_t s = mono[k];
            stereo[2 * k]     = s;
            stereo[2 * k + 1] = s;
        }
        size_t written = 0;
        if (i2s_channel_write(s_i2s_tx, stereo, n * 4, &written, pdMS_TO_TICKS(200)) != ESP_OK) {
            ok = false;
        }
    }

    oe_audio_fsm_end_play(&s_fsm, !ok, &s_hw_ops, NULL);
    xSemaphoreGive(s_audio_mutex);
    return ok ? ESP_OK : ESP_FAIL;
}

// ============================================================================
// Code Review P2-7: persistent async playback worker (single pinned Core 0 task)
// Replaces per-demo xTaskCreate/vTaskDelete audio tasks. A one-slot command queue is
// overwritten by newer requests; any new request or oe_es8311_stop() raises s_abort so the
// running stream/clip ends at its next 16 ms chunk and the pop-free teardown
// (silence -> mute -> PA LOW, INV-A3) always completes before the next playback starts.
// ============================================================================
static constexpr size_t OE_ES8311_ASYNC_PCM_MAX = 2048; // 128 ms @ 16 kHz

typedef enum { AUD_CMD_STREAM = 0, AUD_CMD_PCM } aud_cmd_kind_t;
typedef struct {
    aud_cmd_kind_t       kind;
    oe_audio_stream_cb_t cb;
    void                *ctx;
    int                  volume_pct;
    size_t               pcm_count;
    int                  pcm_slot;
} aud_cmd_t;

static QueueHandle_t     s_aud_queue = NULL;
static TaskHandle_t      s_aud_task  = NULL;
static std::atomic<bool> s_aud_busy{false};
static EXT_RAM_BSS_ATTR int16_t s_async_pcm[2][OE_ES8311_ASYNC_PCM_MAX]; // Double buffer in PSRAM (saves 8 KB DRAM)
static portMUX_TYPE      s_async_pcm_mux = portMUX_INITIALIZER_UNLOCKED;
static int               s_async_pcm_slot = 0;
static bool              s_async_slot_busy[2] = { false, false };

static void drain_queued_pcm_slot(void) {
    if (!s_aud_queue) return;
    aud_cmd_t dropped;
    if (xQueueReceive(s_aud_queue, &dropped, 0) == pdTRUE) {
        if (dropped.kind == AUD_CMD_PCM && (dropped.pcm_slot == 0 || dropped.pcm_slot == 1)) {
            portENTER_CRITICAL(&s_async_pcm_mux);
            s_async_slot_busy[dropped.pcm_slot] = false;
            portEXIT_CRITICAL(&s_async_pcm_mux);
        }
    }
}

static void audio_worker(void *arg) {
    (void)arg;
    aud_cmd_t cmd;
    for (;;) {
        if (xQueueReceive(s_aud_queue, &cmd, portMAX_DELAY) != pdTRUE) continue;
        s_aud_busy.store(true, std::memory_order_release);
        s_abort.store(false, std::memory_order_release);
        if (cmd.kind == AUD_CMD_STREAM) {
            oe_es8311_stream_run(cmd.cb, cmd.ctx, cmd.volume_pct);
        } else {
            oe_es8311_play_pcm_mono((const int16_t *)cmd.ctx, cmd.pcm_count, cmd.volume_pct);
            if (cmd.pcm_slot == 0 || cmd.pcm_slot == 1) {
                portENTER_CRITICAL(&s_async_pcm_mux);
                s_async_slot_busy[cmd.pcm_slot] = false;
                portEXIT_CRITICAL(&s_async_pcm_mux);
            }
        }
        s_aud_busy.store(uxQueueMessagesWaiting(s_aud_queue) > 0, std::memory_order_release);
    }
}

static esp_err_t ensure_worker(void) {
    if (s_aud_task) return ESP_OK;
    if (s_fsm.state == OE_AUD_ST_UNINIT) return ESP_ERR_INVALID_STATE;
    if (!s_aud_queue) {
        s_aud_queue = xQueueCreate(1, sizeof(aud_cmd_t));
        if (!s_aud_queue) return ESP_ERR_NO_MEM;
    }
    if (xTaskCreatePinnedToCore(audio_worker, "oe_audio", 3584, NULL, 4, &s_aud_task, 0) != pdPASS) {
        s_aud_task = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

static esp_err_t submit(const aud_cmd_t *cmd) {
    esp_err_t err = ensure_worker();
    if (err != ESP_OK) return err;
    s_abort.store(true, std::memory_order_release); // Preempt whatever is playing now
    s_aud_busy.store(true, std::memory_order_release);
    drain_queued_pcm_slot();
    xQueueOverwrite(s_aud_queue, cmd);
    return ESP_OK;
}

esp_err_t oe_es8311_async_stream(oe_audio_stream_cb_t fill_cb, void *user_ctx, int volume_pct) {
    if (!fill_cb) return ESP_ERR_INVALID_ARG;
    aud_cmd_t cmd = { AUD_CMD_STREAM, fill_cb, user_ctx, volume_pct, 0, -1 };
    return submit(&cmd);
}

esp_err_t oe_es8311_async_pcm(const int16_t *mono_pcm, size_t sample_count, int volume_pct) {
    if (!mono_pcm || sample_count == 0) return ESP_ERR_INVALID_ARG;
    if (sample_count > OE_ES8311_ASYNC_PCM_MAX) sample_count = OE_ES8311_ASYNC_PCM_MAX;
    drain_queued_pcm_slot();
    // Pick a slot the worker is NOT currently playing from (caller buffer may be stack)
    int slot = -1;
    portENTER_CRITICAL(&s_async_pcm_mux);
    int cand = s_async_pcm_slot ^ 1;
    if (!s_async_slot_busy[cand]) {
        slot = cand;
    } else if (!s_async_slot_busy[s_async_pcm_slot]) {
        slot = s_async_pcm_slot;
    }
    if (slot >= 0) {
        s_async_pcm_slot = slot;
        s_async_slot_busy[slot] = true;
    }
    portEXIT_CRITICAL(&s_async_pcm_mux);
    if (slot < 0) {
        return ESP_ERR_INVALID_STATE;
    }
    memcpy(s_async_pcm[slot], mono_pcm, sample_count * sizeof(int16_t));
    aud_cmd_t cmd = { AUD_CMD_PCM, NULL, s_async_pcm[slot], volume_pct, sample_count, slot };
    esp_err_t err = submit(&cmd);
    if (err != ESP_OK) {
        portENTER_CRITICAL(&s_async_pcm_mux);
        s_async_slot_busy[slot] = false;
        portEXIT_CRITICAL(&s_async_pcm_mux);
    }
    return err;
}

void oe_es8311_stop(void) {
    drain_queued_pcm_slot(); // Drop any not-yet-started request and release its PCM slot
    s_abort.store(true, std::memory_order_release);
}

bool oe_es8311_is_busy(void) {
    return s_aud_busy.load(std::memory_order_acquire);
}

