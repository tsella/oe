#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"
#include "ws_co5300_fsm.h"

#ifdef __cplusplus
extern "C" {
#endif

// Idempotent init of CO5300 QSPI bus (SPI2_HOST @ 80 MHz) + 2x32KB internal SRAM ping-pong DMA.
esp_err_t ws_co5300_init(gpio_num_t rst_gpio, int pclk_mhz);
ws_co5300_state_t ws_co5300_get_state(void);
int ws_co5300_get_actual_clock_hz(void);

// Thread-safe hardware brightness (0..255 via DCS 0x51) and sleep (0x28/0x10 <-> 0x11/0x29).
void ws_co5300_set_brightness(uint8_t level);
void ws_co5300_set_sleep(bool sleep);

// Push a single dirty rectangle (returns 0 immediately if SLEEPING or UNINIT).
uint32_t ws_co5300_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1);

// Push full visible round screen via 16 circular chord bands (~10.35 ms @ 80 MHz).
uint32_t ws_co5300_push_circle_full(const uint16_t *fb_be);

// Zero-copy horizontal swipe composite (~10.35 ms @ 80 MHz).
uint32_t ws_co5300_push_circle_swipe(const uint16_t *screen_l_be,
                                     const uint16_t *screen_r_be,
                                     int scroll_px,
                                     int bottom_bar_y,
                                     const uint16_t *overlay_bar_be);

// Zero-copy vertical slide composite (~10.35 ms @ 80 MHz).
uint32_t ws_co5300_push_circle_vslide(const uint16_t *top_be,
                                      const uint16_t *bot_be,
                                      int slide_y);

#ifdef __cplusplus
}
#endif
