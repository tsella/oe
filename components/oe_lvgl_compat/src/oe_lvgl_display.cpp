// Copyright (c) 2026 Tom Sella (@tsella)
// SPDX-License-Identifier: MIT
// LVGL-style tick + frame driver for oe_lvgl_compat (LVGL Pro parity Phase 1, milestone M1).
// Kept out of oe_lvgl_compat.cpp because it needs the oe_ui renderer and oe_gfx flush, which the
// FSM-only host suite does not link.

#include "oe_lvgl_compat.h"
#include "oe_ui.h"

static oe_gfx_surface_t *s_front     = NULL;
static oe_gfx_surface_t *s_back      = NULL;
static lv_tick_get_cb_t  s_tick_cb   = NULL;
static uint32_t          s_tick_ms   = 0;     // lv_tick_inc() accumulator (used without a tick cb)
static uint32_t          s_last_ms   = 0;
static bool              s_have_last = false;
static oe_touch_sample_t s_touch     = {};
static bool              s_touch_new = false;

void oe_lvgl_bind_display(oe_gfx_surface_t *front, oe_gfx_surface_t *back) {
    s_front = front;
    s_back  = back;
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (ctx) oe_ui_set_back_surface(ctx, back); // Tileview swipes composite from it (SM-17)
}

oe_gfx_surface_t *oe_lvgl_get_back_surface(void) { return s_back; }
oe_gfx_surface_t *oe_lvgl_get_front_surface(void) { return s_front; }

void oe_lvgl_feed_touch(const oe_touch_sample_t *tp) {
    if (!tp) return;
    // Keep edge flags: a press and release between two frames must not be lost
    bool jp = s_touch_new && s_touch.just_pressed;
    bool jr = s_touch_new && s_touch.just_released;
    s_touch = *tp;
    s_touch.just_pressed  = s_touch.just_pressed || jp;
    s_touch.just_released = s_touch.just_released || jr;
    s_touch_new = true;
}

void lv_tick_inc(uint32_t tick_period_ms) { s_tick_ms += tick_period_ms; }
void lv_tick_set_cb(lv_tick_get_cb_t cb) { s_tick_cb = cb; }
uint32_t lv_tick_get(void) { return s_tick_cb ? s_tick_cb() : s_tick_ms; }
uint32_t lv_tick_elaps(uint32_t prev_tick) { return lv_tick_get() - prev_tick; } // Wrap-safe (u32)

uint32_t lv_timer_handler(void) {
    oe_ui_ctx_t *ctx = oe_lvgl_get_ctx();
    if (!ctx || !s_front) return LV_NO_TIMER_READY;
    uint32_t now_ms = lv_tick_get();
    uint32_t dt_ms  = s_have_last ? (now_ms - s_last_ms) : OE_LVGL_FRAME_PERIOD_MS;
    s_last_ms   = now_ms;
    s_have_last = true;
    const oe_touch_sample_t *tp = s_touch_new ? &s_touch : NULL;
    // M6: an animated screen load owns the frame (prep band or composite push; input ignored)
    oe_ui_scr_step_t st = oe_ui_screen_trans_step(ctx, s_front, s_back, (int64_t)now_ms * 1000);
    if (st != OE_UI_SCR_STEP_IDLE) {
        s_touch_new = false;
        if (st == OE_UI_SCR_STEP_DONE) { // Back holds the new screen and the panel shows it
            oe_gfx_surface_t *t = s_front;
            s_front = s_back;
            s_back  = t;
            oe_ui_set_back_surface(ctx, s_back);
        }
        return OE_LVGL_FRAME_PERIOD_MS;
    }
    bool busy = oe_ui_step_and_render(ctx, s_front, tp, (int64_t)now_ms * 1000, (float)dt_ms * 0.001f);
    s_touch_new = false;
    if (oe_gfx_is_dirty(s_front)) {
        int rects = 0;
        oe_gfx_flush(s_front, &rects);
    }
    // A held finger keeps the loop at frame rate (drag/long-press need continuous samples)
    bool finger_down = tp && tp->pressed;
    busy = busy || oe_ui_screen_trans_busy(ctx); // A load still in its delay needs the clock
    return (busy || finger_down) ? OE_LVGL_FRAME_PERIOD_MS : LV_NO_TIMER_READY;
}
