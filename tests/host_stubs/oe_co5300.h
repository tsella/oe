// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
#pragma once
// Host stub for the CO5300 panel driver: records pushes so tests can assert flush behaviour
// (Code Review P3-2). Shadows components/oe_co5300/include/oe_co5300.h on the host only.
#include <stdint.h>
#include "oe_co5300_fsm.h"
#include "oe_co5300_compose.h"

#ifdef __cplusplus
extern "C" {
#endif
extern bool     g_stub_panel_accepts;   // false -> pushes return 0 (display asleep / mutex timeout)
extern uint32_t g_stub_push_calls;
extern uint16_t g_stub_panel[OE_DISP_W * OE_DISP_H];
uint32_t oe_co5300_push_rect(const uint16_t *fb_be, int x0, int y0, int x1, int y1);
uint32_t oe_co5300_push_circle_full(const uint16_t *fb_be);
// M6: composed with the real row compositors over full rows (no circle clip) into g_stub_panel
uint32_t oe_co5300_push_circle_compose(const oe_co5300_layers_t *layers);
// M6 tileview swipes: streamed in chunks of rows into g_stub_panel (the circle variant streams
// full rows; the device skips the corners)
typedef void (*oe_co5300_stream_cb_t)(uint16_t *dst_be, int x0, int y0, int w, int h, void *user_ctx);
extern uint32_t g_stub_stream_calls;
uint32_t oe_co5300_push_circle_stream(oe_co5300_stream_cb_t cb, void *user_ctx);
uint32_t oe_co5300_push_rect_stream(int x0, int y0, int x1, int y1, oe_co5300_stream_cb_t cb, void *user_ctx);
#define OE_CO5300_BANDS_ALL  0xFFFFu
#define OE_CO5300_BANDS_EVEN 0x5555u
#define OE_CO5300_BANDS_ODD  0xAAAAu
uint32_t oe_co5300_push_circle_crossfade(const uint16_t *a_be, const uint16_t *b_be, uint32_t alpha,
                                         uint32_t band_mask); // Host: the mask picks 16 equal row bands
#ifdef __cplusplus
}
#endif
