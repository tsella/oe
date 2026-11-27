// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "oe_co5300_fsm.h"

#include "oe_co5300_compose.h"

#ifdef __cplusplus
extern "C" {
#endif

// Code Review P2-2: board wiring is data, not code. Fill an oe_co5300_cfg_t (or start from
// OE_CO5300_CFG_WAVESHARE_AMOLED_175(rst)) and call oe_co5300_init_cfg().
typedef struct {
    gpio_num_t cs, sck, d0, d1, d2, d3; // QSPI pins
    gpio_num_t rst;                     // GPIO_NUM_NC if reset is not wired
    int        pclk_mhz;                // 80 for CO5300 @ 466x466 60 FPS
} oe_co5300_cfg_t;

// Waveshare ESP32-S3-Touch-AMOLED-1.75 / 1.75C (LCD_RST differs: GPIO 1 on -1.75C, 39 on -1.75)
#define OE_CO5300_CFG_WAVESHARE_AMOLED_175(rst_gpio) \
    { GPIO_NUM_12, GPIO_NUM_38, GPIO_NUM_4, GPIO_NUM_5, GPIO_NUM_6, GPIO_NUM_7, (rst_gpio), 80 }

// Idempotent init of CO5300 QSPI bus (SPI2_HOST) + 2x32KB internal SRAM ping-pong DMA.
esp_err_t oe_co5300_init_cfg(const oe_co5300_cfg_t *cfg);
// Waveshare 1.75/1.75C convenience wrapper (default pins, given reset GPIO and clock).
esp_err_t oe_co5300_init(gpio_num_t rst_gpio, int pclk_mhz);
oe_co5300_state_t oe_co5300_get_state(void);
int oe_co5300_get_actual_clock_hz(void);

// Thread-safe hardware brightness (0..255 via DCS 0x51) and sleep (0x28/0x10 <-> 0x11/0x29).
void oe_co5300_set_brightness(uint8_t level);
void oe_co5300_set_sleep(bool sleep);

// Roadmap 2.4: CO5300 Always-On Display 8-color idle mode (0x39 IDMON / 0x38 IDMOFF)
// and partial active row window (0x30 PTLAR + 0x12 PTLON / 0x13 NORON) for ~60-70% panel power drop.
void oe_co5300_set_idle_mode(bool enabled);
void oe_co5300_set_partial_rows(int y0, int y1);
void oe_co5300_set_normal_mode(void);

// Push a single dirty rectangle (returns 0 immediately if SLEEPING or UNINIT).
uint32_t oe_co5300_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1);

// Push full visible round screen via 16 circular chord bands (~10.35 ms @ 80 MHz).
uint32_t oe_co5300_push_circle_full(const uint16_t *fb_be);

// Zero-PSRAM stripe-streamed callback: synthesizes each circular band directly into
// Internal SRAM ping-pong DMA buffers while the previous band transmits over QSPI (~10.3 ms)!
// Single-core: a measured dual-core band split cost 0.40-1.08 ms of IPI overhead and was reverted.
typedef void (*oe_co5300_stream_cb_t)(uint16_t *dst_be, int x0, int y0, int w, int h, void *user_ctx);
uint32_t oe_co5300_push_circle_stream(oe_co5300_stream_cb_t cb, void *user_ctx);

// Roadmap 1.1: Zero-PSRAM ping-pong DMA streaming over ANY dirty rectangle (x0..x1, y0..y1).
// Eliminates PSRAM clear & pixel writes for viewport demos (e.g. 320x320 Globe/Web -> ~5.6 ms!).
uint32_t oe_co5300_push_rect_stream(int x0, int y0, int x1, int y1,
                                    oe_co5300_stream_cb_t cb, void *user_ctx);

// Code Review P2-4: arm (fb_be != NULL) or disarm (NULL) a one-shot "tee" that also copies every
// streamed chunk into a 466x466 RGB565-BE PSRAM surface. Stream demos never write their live
// frame to PSRAM; arming this for ONE frame before a swipe / wake captures the exact current
// frame (costs PSRAM writes, so never leave it armed during normal rendering).
void oe_co5300_set_stream_capture(uint16_t *fb_be);
bool oe_co5300_stream_capture_armed(void);
uint32_t oe_co5300_stream_capture_chunks(void); // Partial-rect streamers should push full frames while armed

// Zero-copy horizontal swipe composite (~10.35 ms @ 80 MHz).
uint32_t oe_co5300_push_circle_swipe(const uint16_t *screen_l_be,
                                     const uint16_t *screen_r_be,
                                     int scroll_px,
                                     int bottom_bar_y,
                                     const uint16_t *overlay_bar_be);

// Zero-copy vertical slide composite (~10.35 ms @ 80 MHz).
uint32_t oe_co5300_push_circle_vslide(const uint16_t *top_be,
                                      const uint16_t *bot_be,
                                      int slide_y);

// LVGL Pro parity M6 (animated screen loads). Two-layer composite: `top` at (tdx, tdy) over `bot`
// at (bdx, bdy), black where neither covers (see oe_co5300_compose.h). Every MOVE / OVER / OUT
// direction is one call per frame; each visible source pixel is read once (~swipe cost).
uint32_t oe_co5300_push_circle_compose(const oe_co5300_layers_t *layers);
// Crossfade: a blended toward b by alpha/256 (0..256) per pixel. It reads both surfaces (~27 ms
// for all 16 bands), so pass OE_CO5300_BANDS_EVEN / _ODD on alternate frames (~14 ms each, every
// band refreshed at 30 Hz) and OE_CO5300_BANDS_ALL for the final frame (alpha 256 = one read).
#define OE_CO5300_BANDS_ALL  0xFFFFu
#define OE_CO5300_BANDS_EVEN 0x5555u
#define OE_CO5300_BANDS_ODD  0xAAAAu
uint32_t oe_co5300_push_circle_crossfade(const uint16_t *a_be, const uint16_t *b_be, uint32_t alpha,
                                         uint32_t band_mask);

// Role-level shape-aware display aliases (oe_disp_* -> oe_co5300_*, zero runtime overhead)
#define oe_disp_push_rect            oe_co5300_push_rect
#define oe_disp_push_frame_full      oe_co5300_push_circle_full
#define oe_disp_push_frame_stream    oe_co5300_push_circle_stream
#define oe_disp_push_rect_stream     oe_co5300_push_rect_stream
#define oe_disp_push_frame_swipe     oe_co5300_push_circle_swipe
#define oe_disp_push_frame_vslide    oe_co5300_push_circle_vslide
#define oe_disp_push_frame_compose   oe_co5300_push_circle_compose
#define oe_disp_push_frame_crossfade oe_co5300_push_circle_crossfade
#define oe_disp_set_brightness       oe_co5300_set_brightness
#define oe_disp_set_sleep            oe_co5300_set_sleep
#define oe_disp_set_idle_mode        oe_co5300_set_idle_mode
#define oe_disp_set_partial_rows     oe_co5300_set_partial_rows
#define oe_disp_set_normal_mode      oe_co5300_set_normal_mode

#ifdef __cplusplus
}
#endif
