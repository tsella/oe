// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// Link-time Display HAL bindings (oe_hal/include/oe_disp.h -> oe_co5300_*).
// Kept in a separate translation unit from oe_co5300.cpp so GNU ld --wrap=oe_co5300_push_*
// (used by bench/oe and bench/oe_native) intercepts every external call cleanly.
#include "oe_disp.h"
#include "oe_co5300.h"

void oe_disp_set_brightness(uint8_t level) { oe_co5300_set_brightness(level); }
void oe_disp_set_sleep(bool sleep) { oe_co5300_set_sleep(sleep); }
void oe_disp_set_idle_mode(bool enabled) { oe_co5300_set_idle_mode(enabled); }
void oe_disp_set_partial_rows(int y0, int y1) { oe_co5300_set_partial_rows(y0, y1); }
void oe_disp_set_normal_mode(void) { oe_co5300_set_normal_mode(); }

uint32_t oe_disp_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1) {
    return oe_co5300_push_rect(fb_be, x0, y0, x1, y1);
}
uint32_t oe_disp_push_frame_full(const uint16_t *fb_be) {
    return oe_co5300_push_circle_full(fb_be);
}
uint32_t oe_disp_push_frame_stream(oe_disp_stream_cb_t cb, void *user_ctx) {
    return oe_co5300_push_circle_stream(cb, user_ctx);
}
uint32_t oe_disp_push_rect_stream(int x0, int y0, int x1, int y1, oe_disp_stream_cb_t cb, void *user_ctx) {
    return oe_co5300_push_rect_stream(x0, y0, x1, y1, cb, user_ctx);
}
uint32_t oe_disp_push_frame_swipe(const uint16_t *l, const uint16_t *r, int scroll_px,
                                  int bottom_bar_y, const uint16_t *overlay_bar_be) {
    return oe_co5300_push_circle_swipe(l, r, scroll_px, bottom_bar_y, overlay_bar_be);
}
uint32_t oe_disp_push_frame_vslide(const uint16_t *top_be, const uint16_t *bot_be, int slide_y) {
    return oe_co5300_push_circle_vslide(top_be, bot_be, slide_y);
}
uint32_t oe_disp_push_frame_compose(const oe_disp_layers_t *layers) {
    return oe_co5300_push_circle_compose(layers);
}
uint32_t oe_disp_push_frame_crossfade(const uint16_t *a_be, const uint16_t *b_be,
                                      uint32_t alpha, uint32_t band_mask) {
    return oe_co5300_push_circle_crossfade(a_be, b_be, alpha, band_mask);
}
