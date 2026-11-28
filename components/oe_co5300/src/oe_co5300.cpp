// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#include "oe_co5300.h"

#include <atomic>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = "oe_co5300";

static oe_co5300_cfg_t s_cfg = OE_CO5300_CFG_WAVESHARE_AMOLED_175(GPIO_NUM_NC); // Active wiring (P2-2)

static constexpr uint8_t OPCODE_WRITE_CMD   = 0x02;
static constexpr uint8_t OPCODE_WRITE_COLOR = 0x32;

static constexpr size_t DMA_BUF_PIXELS = 16384; // 32 KB x 2 ping-pong SRAM
static constexpr size_t DMA_BUF_BYTES  = DMA_BUF_PIXELS * sizeof(uint16_t);

static std::atomic<oe_co5300_state_t> s_state{OE_DISP_ST_UNINIT};
static std::atomic<bool>              s_inverted{false};
static SemaphoreHandle_t              s_disp_mutex    = NULL;
static spi_device_handle_t            s_spi           = NULL;
static uint16_t                      *s_dma_buf[2]    = { NULL, NULL };
static int                            s_actual_hz     = 0;
static bool                           s_idle_mode     = false;
static bool                           s_partial_mode  = false;
static std::atomic<uint8_t>           s_brightness{0xFFu};
static uint8_t                        s_madctl        = 0x00u;
static uint8_t                        s_wrctrld       = 0x20u;
static int64_t                        s_slpin_done_us = 0;
static std::atomic<uint16_t *>        s_capture_fb{NULL};    // Optional stream tee target (P2-4 / R2-P2-21)
static std::atomic<uint32_t>          s_capture_chunks{0};

// Copy a synthesized stream chunk (w x h at x0,y0) into the capture surface (if armed).
static inline void capture_chunk(const uint16_t *src, int x0, int y0, int w, int h) {
    uint16_t *fb = s_capture_fb.load(std::memory_order_acquire);
    if (!fb) return;
    s_capture_chunks.fetch_add(1, std::memory_order_relaxed);
    for (int r = 0; r < h; r++) {
        memcpy(&fb[(size_t)(y0 + r) * OE_DISP_W + x0], src + (size_t)r * w, (size_t)w * sizeof(uint16_t));
    }
}

void oe_co5300_set_stream_capture(uint16_t *fb_be) {
    if (fb_be) s_capture_chunks.store(0, std::memory_order_relaxed);
    s_capture_fb.store(fb_be, std::memory_order_release);
}

bool oe_co5300_stream_capture_armed(void) {
    return s_capture_fb.load(std::memory_order_acquire) != NULL;
}

uint32_t oe_co5300_stream_capture_chunks(void) {
    return s_capture_chunks.load(std::memory_order_acquire);
}

struct circle_band_t { int y0, y1, x0, x1; };
static constexpr int NUM_CIRCLE_BANDS = 16;
#ifndef OE_DISP_GRAM_W
#define OE_DISP_GRAM_W 480
#endif
static_assert(OE_DISP_W + OE_DISP_COL_OFFSET <= OE_DISP_GRAM_W, "Board display exceeds CO5300 GRAM width");
static_assert(OE_DISP_W * (((OE_DISP_H + NUM_CIRCLE_BANDS - 1) / NUM_CIRCLE_BANDS) + 2) <= DMA_BUF_PIXELS,
              "Band size exceeds 32KB DMA ping-pong buffer");

static circle_band_t s_circle_bands[NUM_CIRCLE_BANDS];

static void init_circle_bands(void) {
#if OE_DISP_SHAPE_ROUND
    static const int ref_h[NUM_CIRCLE_BANDS] = {
        22, 26, 28, 30, 32, 32, 32, 32,
        32, 32, 32, 32, 30, 28, 26, 20
    };
    const float cx = (OE_DISP_W - 1) * 0.5f;
    const float cy = (OE_DISP_H - 1) * 0.5f;
    const float r  = ((OE_DISP_W < OE_DISP_H ? OE_DISP_W : OE_DISP_H) * 0.5f) + 0.5f;
    const int pairs_total = OE_DISP_H / 2;
    const int base_pairs  = pairs_total / NUM_CIRCLE_BANDS;
    const int rem_pairs   = pairs_total % NUM_CIRCLE_BANDS;
    int y = 0;
    for (int i = 0; i < NUM_CIRCLE_BANDS; i++) {
        int bh = (OE_DISP_H == 466)
            ? ref_h[i]
            : ((base_pairs + (i < rem_pairs ? 1 : 0)) * 2);
        int y0 = y, y1 = y + bh - 1;
        if (i == NUM_CIRCLE_BANDS - 1 || y1 >= OE_DISP_H) y1 = OE_DISP_H - 1;
        y = y1 + 1;
        float min_dy = 1e9f;
        for (int yy = y0; yy <= y1; yy++) {
            float dy = fabsf((float)yy - cy);
            if (dy < min_dy) min_dy = dy;
        }
        float hw = (min_dy < r) ? sqrtf(r * r - min_dy * min_dy) : 0.0f;
        oe_co5300_rect_t aligned = oe_co5300_align_rect(
            (int)floorf(cx - hw) - 1, y0, (int)ceilf(cx + hw) + 1, y1);
        s_circle_bands[i] = { aligned.y0, aligned.y1, aligned.x0, aligned.x1 };
    }
#else
    const int pairs_total = OE_DISP_H / 2;
    const int base_pairs  = pairs_total / NUM_CIRCLE_BANDS;
    const int rem_pairs   = pairs_total % NUM_CIRCLE_BANDS;
    int y = 0;
    for (int i = 0; i < NUM_CIRCLE_BANDS; i++) {
        int bh = (base_pairs + (i < rem_pairs ? 1 : 0)) * 2;
        if (bh < 2) bh = 2;
        int y0 = y;
        int y1 = (i == NUM_CIRCLE_BANDS - 1) ? (OE_DISP_H - 1) : (y + bh - 1);
        if (y1 >= OE_DISP_H) y1 = OE_DISP_H - 1;
        y = y1 + 1;
        oe_co5300_rect_t aligned = oe_co5300_align_rect(0, y0, OE_DISP_W - 1, y1);
        s_circle_bands[i] = { aligned.y0, aligned.y1, aligned.x0, aligned.x1 };
    }
#endif
}

// Inline <=4-byte command payloads into spi_transaction_t::tx_data via SPI_TRANS_USE_TXDATA so
// ESP-IDF spi_master never calls heap_caps_aligned_alloc() on PSRAM .rodata or unaligned stack bytes.
static esp_err_t IRAM_ATTR tx_cmd(uint8_t dcs_cmd, const uint8_t *params, size_t len) {
    spi_transaction_t t = {};
    t.cmd    = OPCODE_WRITE_CMD;
    t.addr   = ((uint32_t)dcs_cmd) << 8;
    t.length = len * 8;
    if (len > 0) {
        if (len <= 4) {
            t.flags = SPI_TRANS_USE_TXDATA;
            memcpy(t.tx_data, params, len);
        } else {
            t.tx_buffer = params;
        }
    }
    return spi_device_polling_transmit(s_spi, &t);
}

static inline void IRAM_ATTR set_window(int x0, int y0, int x1, int y1) {
    const int cx0 = x0 + OE_DISP_COL_OFFSET;
    const int cx1 = x1 + OE_DISP_COL_OFFSET;
    const int ry0 = y0 + OE_DISP_ROW_OFFSET;
    const int ry1 = y1 + OE_DISP_ROW_OFFSET;
    spi_transaction_t ct = {};
    ct.flags      = SPI_TRANS_USE_TXDATA;
    ct.cmd        = OPCODE_WRITE_CMD;
    ct.addr       = 0x002A00;
    ct.length     = 32;
    ct.tx_data[0] = (uint8_t)(cx0 >> 8);
    ct.tx_data[1] = (uint8_t)cx0;
    ct.tx_data[2] = (uint8_t)(cx1 >> 8);
    ct.tx_data[3] = (uint8_t)cx1;
    spi_device_polling_transmit(s_spi, &ct);

    spi_transaction_t rt = {};
    rt.flags      = SPI_TRANS_USE_TXDATA;
    rt.cmd        = OPCODE_WRITE_CMD;
    rt.addr       = 0x002B00;
    rt.length     = 32;
    rt.tx_data[0] = (uint8_t)(ry0 >> 8);
    rt.tx_data[1] = (uint8_t)ry0;
    rt.tx_data[2] = (uint8_t)(ry1 >> 8);
    rt.tx_data[3] = (uint8_t)ry1;
    spi_device_polling_transmit(s_spi, &rt);
}

esp_err_t oe_co5300_init(gpio_num_t rst_gpio, int pclk_mhz) {
    oe_co5300_cfg_t cfg = OE_CO5300_CFG_WAVESHARE_AMOLED_175(rst_gpio);
    cfg.pclk_mhz = pclk_mhz;
    return oe_co5300_init_cfg(&cfg);
}

esp_err_t oe_co5300_init_cfg(const oe_co5300_cfg_t *cfg) {
    if (!cfg) return ESP_ERR_INVALID_ARG;
    const gpio_num_t rst_gpio = cfg->rst;
    const int        pclk_mhz = cfg->pclk_mhz;
    if (pclk_mhz < 1 || pclk_mhz > 80) return ESP_ERR_INVALID_ARG;
    if (rst_gpio != GPIO_NUM_NC && !GPIO_IS_VALID_OUTPUT_GPIO(rst_gpio)) return ESP_ERR_INVALID_ARG;
    if (!GPIO_IS_VALID_OUTPUT_GPIO(cfg->cs) || !GPIO_IS_VALID_OUTPUT_GPIO(cfg->sck) ||
        !GPIO_IS_VALID_GPIO(cfg->d0) || !GPIO_IS_VALID_GPIO(cfg->d1) ||
        !GPIO_IS_VALID_GPIO(cfg->d2) || !GPIO_IS_VALID_GPIO(cfg->d3)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_state.load(std::memory_order_acquire) != OE_DISP_ST_UNINIT) return ESP_OK;
    s_cfg = *cfg;

    if (!s_disp_mutex) s_disp_mutex = xSemaphoreCreateMutex();
    if (!s_disp_mutex) return ESP_ERR_NO_MEM;

    init_circle_bands();

    for (int i = 0; i < 2; i++) {
        s_dma_buf[i] = (uint16_t *)heap_caps_aligned_alloc(32, DMA_BUF_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        if (!s_dma_buf[i]) {
            for (int j = 0; j < i; j++) { free(s_dma_buf[j]); s_dma_buf[j] = NULL; }
            return ESP_ERR_NO_MEM;
        }
    }

    if (rst_gpio != GPIO_NUM_NC) {
        gpio_config_t rst_cfg = {};
        rst_cfg.pin_bit_mask = (1ULL << rst_gpio);
        rst_cfg.mode = GPIO_MODE_OUTPUT;
        gpio_config(&rst_cfg);
        gpio_set_level(rst_gpio, 0);
        vTaskDelay(pdMS_TO_TICKS(15));
        gpio_set_level(rst_gpio, 1);
        vTaskDelay(pdMS_TO_TICKS(150));
    }

    spi_bus_config_t bus_cfg = {};
    bus_cfg.sclk_io_num     = s_cfg.sck;
    bus_cfg.data0_io_num    = s_cfg.d0;
    bus_cfg.data1_io_num    = s_cfg.d1;
    bus_cfg.data2_io_num    = s_cfg.d2;
    bus_cfg.data3_io_num    = s_cfg.d3;
    bus_cfg.data4_io_num    = -1;
    bus_cfg.data5_io_num    = -1;
    bus_cfg.data6_io_num    = -1;
    bus_cfg.data7_io_num    = -1;
    bus_cfg.max_transfer_sz = (int)DMA_BUF_BYTES + 16;
    bus_cfg.flags           = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD | SPICOMMON_BUSFLAG_GPIO_PINS;

    esp_err_t ret = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (ret != ESP_OK) {
        for (int i = 0; i < 2; i++) { free(s_dma_buf[i]); s_dma_buf[i] = NULL; }
        return ret;
    }

    spi_device_interface_config_t dev_cfg = {};
    dev_cfg.command_bits   = 8;
    dev_cfg.address_bits   = 24;
    dev_cfg.mode           = 0;
    dev_cfg.clock_speed_hz = pclk_mhz * 1000 * 1000;
    dev_cfg.spics_io_num   = s_cfg.cs;
    dev_cfg.flags          = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY;
    dev_cfg.queue_size     = 3;

    ret = spi_bus_add_device(SPI2_HOST, &dev_cfg, &s_spi);
    if (ret != ESP_OK) {
        spi_bus_free(SPI2_HOST);
        for (int i = 0; i < 2; i++) { free(s_dma_buf[i]); s_dma_buf[i] = NULL; }
        return ret;
    }

    int freq_khz = 0;
    spi_device_get_actual_freq(s_spi, &freq_khz);
    s_actual_hz = freq_khz * 1000;

    struct init_cmd_t { uint8_t cmd; uint8_t data[4]; uint8_t len; uint16_t delay_ms; };
    static const init_cmd_t seq[] = {
        { 0xFE, { 0x20 }, 1, 0 },
        { 0x19, { 0x10 }, 1, 0 },
        { 0x1C, { 0xA0 }, 1, 0 },
        { 0xFE, { 0x00 }, 1, 0 },
        { 0xC4, { 0x80 }, 1, 0 },
        { 0x36, { 0x00 }, 1, 0 },
        { 0x3A, { 0x55 }, 1, 0 },
        { 0x53, { 0x20 }, 1, 0 },
        { 0x51, { 0xFF }, 1, 0 },
        { 0x63, { 0xFF }, 1, 0 },
        { 0x2A, { (uint8_t)(OE_DISP_COL_OFFSET >> 8), (uint8_t)OE_DISP_COL_OFFSET,
                  (uint8_t)((OE_DISP_COL_OFFSET + OE_DISP_W - 1) >> 8), (uint8_t)(OE_DISP_COL_OFFSET + OE_DISP_W - 1) }, 4, 0 },
        { 0x2B, { (uint8_t)(OE_DISP_ROW_OFFSET >> 8), (uint8_t)OE_DISP_ROW_OFFSET,
                  (uint8_t)((OE_DISP_ROW_OFFSET + OE_DISP_H - 1) >> 8), (uint8_t)(OE_DISP_ROW_OFFSET + OE_DISP_H - 1) }, 4, 10 },
        { 0x11, { 0 }, 0, 120 },
        { 0x29, { 0 }, 0, 20 },
    };

    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    for (size_t i = 0; i < sizeof(seq) / sizeof(seq[0]); i++) {
        tx_cmd(seq[i].cmd, seq[i].data, seq[i].len);
        if (seq[i].delay_ms) vTaskDelay(pdMS_TO_TICKS(seq[i].delay_ms));
    }
    spi_device_release_bus(s_spi);

    s_brightness.store(0xFFu, std::memory_order_release);
    s_madctl        = 0x00u;
    s_wrctrld       = 0x20u;
    s_idle_mode     = false;
    s_partial_mode  = false;
    s_slpin_done_us = 0;
    s_inverted.store(false, std::memory_order_release);
    s_state.store(OE_DISP_ST_ACTIVE, std::memory_order_release);
    ESP_LOGI(TAG, "CO5300 ready @ %.2f MHz (RST=GPIO%d, IRAM ping-pong DMA)",
             s_actual_hz / 1e6f, (int)rst_gpio);
    return ESP_OK;
}

oe_co5300_state_t oe_co5300_get_state(void) {
    return s_state.load(std::memory_order_acquire);
}

int oe_co5300_get_actual_clock_hz(void) { return s_actual_hz; }

void oe_co5300_set_brightness(uint8_t level) {
    if (s_state.load(std::memory_order_acquire) == OE_DISP_ST_UNINIT) return;
    if (s_brightness.load(std::memory_order_acquire) == level) return;
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_brightness.load(std::memory_order_relaxed) == level) {
        xSemaphoreGive(s_disp_mutex);
        return;
    }
    s_brightness.store(level, std::memory_order_release);
    if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        tx_cmd(0x51, &level, 1);
        spi_device_release_bus(s_spi);
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_sleep(bool sleep) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(300)) != pdTRUE) return;
    const oe_co5300_state_t cur = s_state.load(std::memory_order_relaxed);
    if (sleep && cur == OE_DISP_ST_ACTIVE) {
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        tx_cmd(0x28, NULL, 0);
        tx_cmd(0x10, NULL, 0);
        spi_device_release_bus(s_spi);
        s_slpin_done_us = esp_timer_get_time() + 120000LL;
        s_state.store(OE_DISP_ST_SLEEPING, std::memory_order_release);
    } else if (!sleep && cur == OE_DISP_ST_SLEEPING) {
        int64_t now = esp_timer_get_time();
        if (now < s_slpin_done_us) {
            uint32_t wait_ms = (uint32_t)((s_slpin_done_us - now + 999LL) / 1000LL);
            if (wait_ms > 0) vTaskDelay(pdMS_TO_TICKS(wait_ms));
        }
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        tx_cmd(0x11, NULL, 0);
        spi_device_release_bus(s_spi);

        // Release SPI2_HOST hardware bus across the 120 ms SLPOUT charge-pump settle delay
        vTaskDelay(pdMS_TO_TICKS(120));

        uint8_t bri = s_brightness.load(std::memory_order_relaxed);
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        if (s_idle_mode) {
            tx_cmd(0x38, NULL, 0); // Exit 8-color idle mode cleanly on wake
            s_idle_mode = false;
        }
        if (s_partial_mode) {
            tx_cmd(0x13, NULL, 0); // NORON
            s_partial_mode = false;
        }
        tx_cmd(0x36, &s_madctl, 1);
        tx_cmd(0x53, &s_wrctrld, 1);
        tx_cmd(s_inverted.load(std::memory_order_relaxed) ? 0x21 : 0x20, NULL, 0);
        tx_cmd(0x51, &bri, 1);
        tx_cmd(0x29, NULL, 0);
        spi_device_release_bus(s_spi);
        s_state.store(OE_DISP_ST_ACTIVE, std::memory_order_release);
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_idle_mode(bool enabled) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE && enabled != s_idle_mode) {
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        tx_cmd(enabled ? 0x39 : 0x38, NULL, 0); // IDMON (8-color low-power AOD) / IDMOFF
        spi_device_release_bus(s_spi);
        s_idle_mode = enabled;
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_partial_rows(int y0, int y1) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
        if (y0 < 0) y0 = 0;
        if (y1 >= OE_DISP_H) y1 = OE_DISP_H - 1;
        y0 &= ~1;
        y1 |= 1;
        if (y1 >= OE_DISP_H) y1 = OE_DISP_H - 1;
        if (y0 < y1) {
            int gy0 = y0 + OE_DISP_ROW_OFFSET;
            int gy1 = y1 + OE_DISP_ROW_OFFSET;
            uint8_t ptlar[4] = { (uint8_t)(gy0 >> 8), (uint8_t)gy0, (uint8_t)(gy1 >> 8), (uint8_t)gy1 };
            spi_device_acquire_bus(s_spi, portMAX_DELAY);
            tx_cmd(0x30, ptlar, 4); // PTLAR
            tx_cmd(0x12, NULL, 0);  // PTLON
            spi_device_release_bus(s_spi);
            s_partial_mode = true;
        }
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_normal_mode(void) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        tx_cmd(0x13, NULL, 0); // NORON
        s_partial_mode = false;
        if (s_idle_mode) {
            tx_cmd(0x38, NULL, 0); // IDMOFF
            s_idle_mode = false;
        }
        spi_device_release_bus(s_spi);
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_invert(bool invert) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_inverted.load(std::memory_order_relaxed) != invert) {
        s_inverted.store(invert, std::memory_order_release);
        if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
            spi_device_acquire_bus(s_spi, portMAX_DELAY);
            tx_cmd(invert ? 0x21 : 0x20, NULL, 0); // INVON / INVOFF
            spi_device_release_bus(s_spi);
        }
    }
    xSemaphoreGive(s_disp_mutex);
}

bool oe_co5300_get_invert(void) {
    return s_inverted.load(std::memory_order_acquire);
}

void oe_co5300_set_mirror(bool mirror_x, bool mirror_y) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    uint8_t madctl = oe_co5300_madctl_encode(mirror_x, mirror_y, false);
    if (madctl != s_madctl) {
        s_madctl = madctl;
        if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
            spi_device_acquire_bus(s_spi, portMAX_DELAY);
            tx_cmd(0x36, &madctl, 1); // MADCTL
            spi_device_release_bus(s_spi);
        }
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_smooth_dimming(bool enabled) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    uint8_t val = oe_co5300_wrctrld_encode(true, enabled);
    if (val != s_wrctrld) {
        s_wrctrld = val;
        if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
            spi_device_acquire_bus(s_spi, portMAX_DELAY);
            tx_cmd(0x53, &val, 1); // WRCTRLD (BCTRL=1, DD=enabled)
            spi_device_release_bus(s_spi);
        }
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_all_pixels(bool on) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        tx_cmd(on ? 0x23 : 0x22, NULL, 0); // ALLPON / ALLPOFF
        spi_device_release_bus(s_spi);
    }
    xSemaphoreGive(s_disp_mutex);
}

void oe_co5300_set_te_scanline(bool enable, uint16_t scanline) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return;
    if (s_state.load(std::memory_order_relaxed) == OE_DISP_ST_ACTIVE) {
        spi_device_acquire_bus(s_spi, portMAX_DELAY);
        if (enable) {
            if (scanline >= (uint16_t)OE_DISP_H) scanline = (uint16_t)(OE_DISP_H - 1);
            uint16_t gsl = (uint16_t)(scanline + OE_DISP_ROW_OFFSET);
            uint8_t sl[2] = { (uint8_t)(gsl >> 8), (uint8_t)(gsl & 0xFFu) };
            uint8_t mode = 0x00u; // V-blanking only
            tx_cmd(0x44, sl, 2);   // STESL
            tx_cmd(0x35, &mode, 1); // TEON
        } else {
            tx_cmd(0x34, NULL, 0); // TEOFF
        }
        spi_device_release_bus(s_spi);
    }
    xSemaphoreGive(s_disp_mutex);
}

#if OE_DISP_SHAPE_ROUND
// Intersect [x0..x1] with the visible circular chord envelope across rows [y0..y1].
static inline oe_co5300_rect_t clip_rect_to_circle(int x0, int y0, int x1, int y1) {
    oe_co5300_rect_t base = oe_co5300_align_rect(x0, y0, x1, y1);
    if (!base.valid) return base;
    int min_cx0 = OE_DISP_W;
    int max_cx1 = -1;
    for (int b = 0; b < NUM_CIRCLE_BANDS; b++) {
        const circle_band_t &bd = s_circle_bands[b];
        if (bd.y1 < base.y0 || bd.y0 > base.y1) continue;
        if (bd.x0 < min_cx0) min_cx0 = bd.x0;
        if (bd.x1 > max_cx1) max_cx1 = bd.x1;
    }
    if (min_cx0 > max_cx1) {
        base.valid = false;
        return base;
    }
    int nx0 = (base.x0 > min_cx0) ? base.x0 : min_cx0;
    int nx1 = (base.x1 < max_cx1) ? base.x1 : max_cx1;
    if (nx0 > nx1) {
        base.valid = false;
        return base;
    }
    return oe_co5300_align_rect(nx0, base.y0, nx1, base.y1);
}
#endif

// Zero-ISR ping-pong GDMA rectangular RAMWR helper (overlaps PSRAM->SRAM copy/synthesis with QSPI DMA).
typedef void (*rect_fill_chunk_fn)(uint16_t *dst, const oe_co5300_rect_t *r, int row_off, int rows, void *arg);

static uint32_t IRAM_ATTR push_rect_polling_pingpong(const oe_co5300_rect_t &r,
                                                     int rows_per_chunk,
                                                     rect_fill_chunk_fn fill_fn,
                                                     void *arg) {
    const int num_chunks = (r.h + rows_per_chunk - 1) / rows_per_chunk;
    spi_transaction_ext_t tx[2];
    memset(tx, 0, sizeof(tx));
    int cur_buf = 0;
    bool dma_busy = false;
    bool aborted = false;
    uint32_t pushed_px = 0;

    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    set_window(r.x0, r.y0, r.x1, r.y1);

    for (int i = 0; i < num_chunks; i++) {
        const int row = i * rows_per_chunk;
        int chunk_rows = r.h - row;
        if (chunk_rows > rows_per_chunk) chunk_rows = rows_per_chunk;
        const bool first    = (i == 0);
        const bool has_more = (i + 1 < num_chunks);

        // Fill cur_buf in parallel with the previous chunk's active GDMA transfer
        fill_fn(s_dma_buf[cur_buf], &r, row, chunk_rows, arg);

        if (dma_busy) {
            spi_device_polling_end(s_spi, portMAX_DELAY);
            dma_busy = false;
        }

        spi_transaction_ext_t *t = &tx[cur_buf];
        memset(t, 0, sizeof(*t));
        t->base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR |
                        (has_more ? SPI_TRANS_CS_KEEP_ACTIVE : 0);
        if (first) {
            t->command_bits = 8;
            t->address_bits = 24;
            t->base.cmd     = OPCODE_WRITE_COLOR;
            t->base.addr    = 0x002C00;
        }
        t->base.tx_buffer = s_dma_buf[cur_buf];
        t->base.length    = (size_t)chunk_rows * (size_t)r.w * 16;

        if (spi_device_polling_start(s_spi, &t->base, portMAX_DELAY) != ESP_OK) {
            aborted = (i > 0);
            break;
        }
        dma_busy = true;
        cur_buf ^= 1;
        pushed_px += (uint32_t)(chunk_rows * r.w);
    }

    if (dma_busy) {
        spi_device_polling_end(s_spi, portMAX_DELAY);
    }
    if (aborted) {
        tx_cmd(0x00, NULL, 0); // Release CS_KEEP_ACTIVE cleanly via 1-wire DCS NOP
    }
    spi_device_release_bus(s_spi);
    return pushed_px;
}

static void IRAM_ATTR fill_rect_fb_chunk(uint16_t *dst, const oe_co5300_rect_t *r,
                                         int row_off, int chunk_rows, void *arg) {
    const uint16_t *fb_be = (const uint16_t *)arg;
    if (r->w == OE_DISP_W) {
        memcpy(dst, fb_be + (size_t)(r->y0 + row_off) * OE_DISP_W,
               (size_t)chunk_rows * OE_DISP_W * sizeof(uint16_t));
    } else {
        const uint16_t *src = fb_be + (size_t)(r->y0 + row_off) * OE_DISP_W + r->x0;
        const size_t rb = (size_t)r->w * sizeof(uint16_t);
        for (int k = 0; k < chunk_rows; k++) {
            memcpy(dst, src, rb);
            dst += r->w;
            src += OE_DISP_W;
        }
    }
}

uint32_t oe_co5300_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1) {
    if (!fb_be || !s_disp_mutex) return 0;
#if OE_DISP_SHAPE_ROUND
    oe_co5300_rect_t r = clip_rect_to_circle(x0, y0, x1, y1);
#else
    oe_co5300_rect_t r = oe_co5300_align_rect(x0, y0, x1, y1);
#endif
    if (!r.valid) return 0;

    if (xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return 0;
    if (!oe_co5300_can_push(s_state.load(std::memory_order_relaxed))) {
        xSemaphoreGive(s_disp_mutex);
        return 0;
    }

    int rpc = (int)(DMA_BUF_PIXELS / (size_t)r.w);
    if (rpc < 1) rpc = 1;
    if (rpc > r.h) rpc = r.h;

    uint32_t pushed = push_rect_polling_pingpong(r, rpc, fill_rect_fb_chunk, (void *)fb_be);
    xSemaphoreGive(s_disp_mutex);
    return pushed;
}

struct rect_stream_arg_t {
    oe_co5300_stream_cb_t cb;
    void                 *user_ctx;
};

static void IRAM_ATTR fill_rect_stream_chunk(uint16_t *dst, const oe_co5300_rect_t *r,
                                             int row_off, int chunk_rows, void *arg) {
    const rect_stream_arg_t *sa = (const rect_stream_arg_t *)arg;
    sa->cb(dst, r->x0, r->y0 + row_off, r->w, chunk_rows, sa->user_ctx);
    capture_chunk(dst, r->x0, r->y0 + row_off, r->w, chunk_rows);
}

uint32_t oe_co5300_push_rect_stream(int x0, int y0, int x1, int y1,
                                    oe_co5300_stream_cb_t cb, void *user_ctx) {
    if (!cb || !s_disp_mutex) return 0;
    oe_co5300_rect_t r = oe_co5300_align_rect(x0, y0, x1, y1);
    if (!r.valid) return 0;

    if (xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return 0;
    if (!oe_co5300_can_push(s_state.load(std::memory_order_relaxed))) {
        xSemaphoreGive(s_disp_mutex);
        return 0;
    }

    // Use ~24-32 row chunks (even height) for crisp ping-pong overlap with QSPI DMA
    int max_rpc = (int)(DMA_BUF_PIXELS / (size_t)r.w);
    int rpc = (max_rpc > 32) ? 32 : (max_rpc & ~1);
    if (rpc < 2) rpc = 2;
    if (rpc > r.h) rpc = r.h;

    rect_stream_arg_t sa = { cb, user_ctx };
    uint32_t pushed = push_rect_polling_pingpong(r, rpc, fill_rect_stream_chunk, &sa);
    xSemaphoreGive(s_disp_mutex);
    return pushed;
}

static uint32_t IRAM_ATTR push_bands_generic(void (*fill_band)(uint16_t *dst, const circle_band_t *bd, void *arg), void *arg,
                                             uint32_t band_mask = 0xFFFFu) {
    if (!s_disp_mutex || xSemaphoreTake(s_disp_mutex, pdMS_TO_TICKS(250)) != pdTRUE) return 0;
    if (!oe_co5300_can_push(s_state.load(std::memory_order_relaxed))) {
        xSemaphoreGive(s_disp_mutex);
        return 0;
    }

    uint32_t total_px = 0;
    spi_transaction_ext_t tx[2];
    memset(tx, 0, sizeof(tx));
    int cur_buf = 0;
    bool dma_busy = false;
    bool aborted = false;
    int last_x0 = -1, last_x1 = -1;
    int run_end_y1 = -1;

    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    for (int b = 0; b < NUM_CIRCLE_BANDS; b++) {
        if (!(band_mask & (1u << b))) continue; // Interlaced pushes skip half the bands
        const circle_band_t *bd = &s_circle_bands[b];
        const int w = bd->x1 - bd->x0 + 1;
        const int h = bd->y1 - bd->y0 + 1;

        const bool starts_run = (bd->y0 > run_end_y1);
        int next_b = b + 1;
        while (next_b < NUM_CIRCLE_BANDS && !(band_mask & (1u << next_b))) {
            next_b++;
        }
        const bool continues_run = (next_b < NUM_CIRCLE_BANDS) &&
                                   (s_circle_bands[next_b].x0 == bd->x0) &&
                                   (s_circle_bands[next_b].x1 == bd->x1) &&
                                   (s_circle_bands[next_b].y0 == bd->y1 + 1);

        if (starts_run) {
            run_end_y1 = bd->y1;
            int scan = b;
            for (;;) {
                int nb = scan + 1;
                while (nb < NUM_CIRCLE_BANDS && !(band_mask & (1u << nb))) nb++;
                if (nb < NUM_CIRCLE_BANDS &&
                    s_circle_bands[nb].x0 == bd->x0 &&
                    s_circle_bands[nb].x1 == bd->x1 &&
                    s_circle_bands[nb].y0 == s_circle_bands[scan].y1 + 1) {
                    run_end_y1 = s_circle_bands[nb].y1;
                    scan = nb;
                } else {
                    break;
                }
            }
        }

        // Synthesize next band into s_dma_buf[cur_buf] in parallel with the previous band's
        // hardware GDMA transfer (zero SPI ISRs / FreeRTOS queue wakeups via polling_start/end).
        fill_band(s_dma_buf[cur_buf], bd, arg);

        if (dma_busy) {
            spi_device_polling_end(s_spi, portMAX_DELAY);
            dma_busy = false;
        }

        if (starts_run) {
            // 0x2A CASET (skip when consecutive runs share the same X span)
            if (bd->x0 != last_x0 || bd->x1 != last_x1) {
                const int cx0 = bd->x0 + OE_DISP_COL_OFFSET;
                const int cx1 = bd->x1 + OE_DISP_COL_OFFSET;
                spi_transaction_t ct = {};
                ct.flags      = SPI_TRANS_USE_TXDATA;
                ct.cmd        = OPCODE_WRITE_CMD;
                ct.addr       = 0x002A00;
                ct.length     = 32;
                ct.tx_data[0] = (uint8_t)(cx0 >> 8);
                ct.tx_data[1] = (uint8_t)cx0;
                ct.tx_data[2] = (uint8_t)(cx1 >> 8);
                ct.tx_data[3] = (uint8_t)cx1;
                spi_device_polling_transmit(s_spi, &ct);
                last_x0 = bd->x0;
                last_x1 = bd->x1;
            }

            // 0x2B RASET covering the entire contiguous same-[x0..x1] band run!
            const int ry0 = bd->y0 + OE_DISP_ROW_OFFSET;
            const int ry1 = run_end_y1 + OE_DISP_ROW_OFFSET;
            spi_transaction_t rt = {};
            rt.flags      = SPI_TRANS_USE_TXDATA;
            rt.cmd        = OPCODE_WRITE_CMD;
            rt.addr       = 0x002B00;
            rt.length     = 32;
            rt.tx_data[0] = (uint8_t)(ry0 >> 8);
            rt.tx_data[1] = (uint8_t)ry0;
            rt.tx_data[2] = (uint8_t)(ry1 >> 8);
            rt.tx_data[3] = (uint8_t)ry1;
            spi_device_polling_transmit(s_spi, &rt);
        }

        // 0x2C RAMWR — stream same-[x0..x1] runs via CS_KEEP_ACTIVE with zero inter-band headers!
        spi_transaction_ext_t *t = &tx[cur_buf];
        memset(t, 0, sizeof(*t));
        t->base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR |
                        (continues_run ? SPI_TRANS_CS_KEEP_ACTIVE : 0);
        if (starts_run) {
            t->command_bits = 8;
            t->address_bits = 24;
            t->base.cmd     = OPCODE_WRITE_COLOR;
            t->base.addr    = 0x002C00;
        }
        t->base.tx_buffer = s_dma_buf[cur_buf];
        t->base.length    = (size_t)w * (size_t)h * 16;

        if (spi_device_polling_start(s_spi, &t->base, portMAX_DELAY) != ESP_OK) {
            aborted = !starts_run;
            break;
        }
        dma_busy = true;
        cur_buf ^= 1;
        total_px += (uint32_t)(w * h);
    }
    if (dma_busy) {
        spi_device_polling_end(s_spi, portMAX_DELAY);
    }
    if (aborted) {
        tx_cmd(0x00, NULL, 0);
    }
    spi_device_release_bus(s_spi);
    xSemaphoreGive(s_disp_mutex);
    return total_px;
}

static void IRAM_ATTR fill_circle_full(uint16_t *dst, const circle_band_t *bd, void *arg) {
    const uint16_t *fb = (const uint16_t *)arg;
    int w = bd->x1 - bd->x0 + 1;
    int h = bd->y1 - bd->y0 + 1;
    const uint16_t *src = fb + (size_t)bd->y0 * OE_DISP_W + bd->x0;
    if (w == OE_DISP_W) {
        memcpy(dst, src, (size_t)h * OE_DISP_W * sizeof(uint16_t));
    } else {
        size_t rb = (size_t)w * sizeof(uint16_t);
        for (int r = 0; r < h; r++) {
            memcpy(dst, src, rb);
            dst += w;
            src += OE_DISP_W;
        }
    }
}

uint32_t oe_co5300_push_circle_full(const uint16_t *fb_be) {
    if (!fb_be) return 0;
    return push_bands_generic(fill_circle_full, (void *)fb_be);
}

struct circle_stream_arg_t {
    oe_co5300_stream_cb_t cb;
    void *user_ctx;
};

static void IRAM_ATTR fill_circle_stream(uint16_t *dst, const circle_band_t *bd, void *varg) {
    const circle_stream_arg_t *sa = (const circle_stream_arg_t *)varg;
    int w = bd->x1 - bd->x0 + 1;
    int h = bd->y1 - bd->y0 + 1;
    sa->cb(dst, bd->x0, bd->y0, w, h, sa->user_ctx);
    capture_chunk(dst, bd->x0, bd->y0, w, h);
}

uint32_t oe_co5300_push_circle_stream(oe_co5300_stream_cb_t cb, void *user_ctx) {
    if (!cb) return 0;
    circle_stream_arg_t a = { cb, user_ctx };
    return push_bands_generic(fill_circle_stream, &a);
}

struct circle_swipe_arg_t {
    const uint16_t *l, *r, *ov;
    int scroll_px, split_x, ov_y;
};

static void IRAM_ATTR fill_circle_swipe(uint16_t *dst, const circle_band_t *bd, void *varg) {
    const circle_swipe_arg_t *s = (const circle_swipe_arg_t *)varg;
    int bx0 = bd->x0, bx1 = bd->x1, w = bx1 - bx0 + 1;
    int h = bd->y1 - bd->y0 + 1;
    uint16_t *row = dst;
    for (int y = bd->y0; y <= bd->y1; y++) {
        const uint16_t *rl = s->l + (size_t)y * OE_DISP_W;
        const uint16_t *rr = s->r + (size_t)y * OE_DISP_W;
        if (s->ov && y >= s->ov_y) {
            memcpy(row, s->ov + (size_t)(y - s->ov_y) * OE_DISP_W + bx0, (size_t)w * sizeof(uint16_t));
        } else if (s->split_x <= bx0) {
            memcpy(row, rr + (bx0 - s->split_x), (size_t)w * sizeof(uint16_t));
        } else if (s->split_x > bx1) {
            memcpy(row, rl + (bx0 + s->scroll_px), (size_t)w * sizeof(uint16_t));
        } else {
            int lw = s->split_x - bx0;
            memcpy(row, rl + (bx0 + s->scroll_px), (size_t)lw * sizeof(uint16_t));
            memcpy(row + lw, rr, (size_t)(w - lw) * sizeof(uint16_t));
        }
        row += w;
    }
    capture_chunk(dst, bd->x0, bd->y0, w, h);
}

uint32_t oe_co5300_push_circle_swipe(const uint16_t *screen_l_be, const uint16_t *screen_r_be,
                                     int scroll_px, int bottom_bar_y, const uint16_t *overlay_bar_be) {
    if (!screen_l_be || !screen_r_be) return 0;
    if (scroll_px < 0) scroll_px = 0;
    if (scroll_px > OE_DISP_W) scroll_px = OE_DISP_W;
    if (!overlay_bar_be || bottom_bar_y < 0 || bottom_bar_y >= OE_DISP_H) {
        bottom_bar_y = OE_DISP_H;
        overlay_bar_be = NULL;
    }
    circle_swipe_arg_t a = { screen_l_be, screen_r_be, overlay_bar_be, scroll_px, OE_DISP_W - scroll_px, bottom_bar_y };
    return push_bands_generic(fill_circle_swipe, &a);
}

static void IRAM_ATTR fill_circle_compose(uint16_t *dst, const circle_band_t *bd, void *varg) {
    const oe_co5300_layers_t *l = (const oe_co5300_layers_t *)varg;
    int w = bd->x1 - bd->x0 + 1;
    int h = bd->y1 - bd->y0 + 1;
    uint16_t *row = dst;
    for (int y = bd->y0; y <= bd->y1; y++) {
        oe_co5300_compose_row(row, bd->x0, bd->x1, y, l);
        row += w;
    }
    capture_chunk(dst, bd->x0, bd->y0, w, h);
}

uint32_t oe_co5300_push_circle_compose(const oe_co5300_layers_t *layers) {
    if (!layers || (!layers->bot && !layers->top)) return 0;
    return push_bands_generic(fill_circle_compose, (void *)layers);
}

struct circle_fade_arg_t {
    const uint16_t *a, *b;
    uint32_t alpha;
};

static void IRAM_ATTR fill_circle_crossfade(uint16_t *dst, const circle_band_t *bd, void *varg) {
    const circle_fade_arg_t *fa = (const circle_fade_arg_t *)varg;
    int w = bd->x1 - bd->x0 + 1;
    int h = bd->y1 - bd->y0 + 1;
    uint16_t *row = dst;
    for (int y = bd->y0; y <= bd->y1; y++) {
        size_t o = (size_t)y * OE_DISP_W + bd->x0;
        oe_co5300_crossfade_row(row, fa->a + o, fa->b + o, w, fa->alpha);
        row += w;
    }
    capture_chunk(dst, bd->x0, bd->y0, w, h);
}

uint32_t oe_co5300_push_circle_crossfade(const uint16_t *a_be, const uint16_t *b_be, uint32_t alpha,
                                         uint32_t band_mask) {
    if (!a_be || !b_be) return 0;
    circle_fade_arg_t f = { a_be, b_be, alpha };
    return push_bands_generic(fill_circle_crossfade, &f, band_mask);
}

struct circle_vslide_arg_t {
    const uint16_t *top, *bot;
    int slide_y, split_y;
};

static void IRAM_ATTR fill_circle_vslide(uint16_t *dst, const circle_band_t *bd, void *varg) {
    const circle_vslide_arg_t *v = (const circle_vslide_arg_t *)varg;
    int bx0 = bd->x0, w = bd->x1 - bx0 + 1;
    int h = bd->y1 - bd->y0 + 1;
    size_t rb = (size_t)w * sizeof(uint16_t);
    uint16_t *row = dst;
    for (int y = bd->y0; y <= bd->y1; y++) {
        const uint16_t *src = (y < v->split_y)
            ? (v->top + (size_t)(y + v->slide_y) * OE_DISP_W + bx0)
            : (v->bot + (size_t)(y - v->split_y) * OE_DISP_W + bx0);
        memcpy(row, src, rb);
        row += w;
    }
    capture_chunk(dst, bd->x0, bd->y0, w, h);
}

uint32_t oe_co5300_push_circle_vslide(const uint16_t *top_be, const uint16_t *bot_be, int slide_y) {
    if (!top_be || !bot_be) return 0;
    if (slide_y < 0) slide_y = 0;
    if (slide_y > OE_DISP_H) slide_y = OE_DISP_H;
    circle_vslide_arg_t a = { top_be, bot_be, slide_y, OE_DISP_H - slide_y };
    return push_bands_generic(fill_circle_vslide, &a);
}
